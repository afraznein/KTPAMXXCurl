// curl_easy_setopt must hand libcurl a plugin's whole string. Calls the module's own
// natives with a fake AMX image, against a loopback server that keeps the body it got.
//
//   control   the MF_GetAmxString stub cuts at the size of KTPAMXX's buffer
//   whole     a body of each length arrives byte for byte, by COPYPOSTFIELDS and POSTFIELDS
//   sized     so does one sent after CURLOPT_POSTFIELDSIZE said more or less than its length
//   reported  CURLINFO_SIZE_UPLOAD gives the plugin that length in the completion callback
//   unending  a string with no terminator is a native error, not a read past the image
//   outside   so is an address above the plugin's memory
//
//   exit 0 green, 1 red, 2 inconclusive
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <strings.h>
#include <thread>
#include <vector>

#include "amx_curl_controller_class.h"

extern AMX_NATIVE_INFO g_amx_curl_natives[];

namespace {

constexpr int kCoreBufferSize = 16384;
constexpr size_t kImageCells = 100000;
constexpr cell kUrlAddr = 0;
constexpr cell kArgAddr = 1024 * sizeof(cell);
constexpr cell kNameAddr = 1100 * sizeof(cell);
constexpr cell kBodyAddr = 2048 * sizeof(cell);

std::vector<cell> g_image;
AMX g_amx;
int g_native_errors = 0;
int g_completions = 0;
int g_last_code = -1;
float g_uploaded = -1;

cell* StubGetAddr(AMX*, cell addr) { return reinterpret_cast<cell*>(reinterpret_cast<char*>(g_image.data()) + addr); }

char* StubGetString(AMX* amx, cell addr, int, int* length)
{
    static char buffer[kCoreBufferSize];
    const cell* source = StubGetAddr(amx, addr);
    int n = 0;
    for (; n < kCoreBufferSize - 1 && source[n]; ++n)
        buffer[n] = static_cast<char>(source[n]);
    buffer[n] = '\0';
    *length = n;
    return buffer;
}

void StubPrint(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    va_end(args);
}

cell StubRealToCell(REAL value)
{
    cell out;
    std::memcpy(&out, &value, sizeof(out));
    return out;
}

int StubFindScript(const AMX*) { return 0; }
int StubFindPublic(AMX*, const char*, int* index) { *index = 1; return AMX_ERR_NONE; }
int StubRegister(AMX*, int, ...) { return 7; }
void StubUnregister(int) { }

cell CallNative(const char* name, std::vector<cell> args)
{
    args.insert(args.begin(), static_cast<cell>(args.size() * sizeof(cell)));
    for (AMX_NATIVE_INFO* native = g_amx_curl_natives; native->name; ++native)
        if (std::strcmp(native->name, name) == 0)
            return native->func(&g_amx, args.data());
    std::printf("INCONCLUSIVE: no native %s\n", name);
    std::exit(2);
}

// The completion callback, where a plugin reads the transfer's info.
int StubExecute(int id, ...)
{
    va_list args;
    va_start(args, id);
    const cell handle = va_arg(args, cell);
    g_last_code = static_cast<int>(va_arg(args, cell));
    va_end(args);
    CallNative("curl_easy_getinfo", { handle, CURLINFO_SIZE_UPLOAD, kArgAddr });
    std::memcpy(&g_uploaded, StubGetAddr(&g_amx, kArgAddr), sizeof(g_uploaded));
    ++g_completions;
    return 0;
}

} // namespace

PFN_GET_AMXADDR g_fn_GetAmxAddr = &StubGetAddr;
PFN_GET_AMXSTRING g_fn_GetAmxString = &StubGetString;
PFN_SET_AMXSTRING g_fn_SetAmxString = nullptr;
PFN_COPY_AMXMEMORY g_fn_CopyAmxMemory = nullptr;
PFN_REAL_TO_CELL g_fn_RealToCell = &StubRealToCell;
PFN_PRINT_SRVCONSOLE g_fn_PrintSrvConsole = &StubPrint;
PFN_FIND_AMXSCRIPT_BYAMX g_fn_FindAmxScriptByAmx = &StubFindScript;
PFN_AMX_FINDPUBLIC g_fn_AmxFindPublic = &StubFindPublic;
PFN_REGISTER_SPFORWARD g_fn_RegisterSPForward = &StubRegister;
PFN_UNREGISTER_SPFORWARD g_fn_UnregisterSPForward = &StubUnregister;
PFN_EXECUTE_FORWARD g_fn_ExecuteForward = &StubExecute;
PFN_PREPARE_CELLARRAY g_fn_PrepareCellArray = nullptr;
PFN_PREPARE_CHARARRAY g_fn_PrepareCharArray = nullptr;
PFN_PREPARE_CHARARRAY_A g_fn_PrepareCharArrayA = nullptr;
PFN_REGISTER_SPFORWARD_BYNAME g_fn_RegisterSPForwardByName = nullptr;
std::atomic<bool> g_amxxcurl_detached{false};

// A function, unlike the pointers above.
void MF_LogError(AMX*, int, const char*, ...) { ++g_native_errors; }

namespace {

int g_failures = 0;

void Check(const char* name, bool ok, const std::string& detail = "")
{
    std::printf("%-9s %s  %s\n", name, ok ? "PASS" : "FAIL", detail.c_str());
    if (!ok)
        ++g_failures;
}

void PutString(cell addr, const std::string& text)
{
    cell* out = StubGetAddr(&g_amx, addr);
    for (size_t i = 0; i < text.size(); ++i)
        out[i] = static_cast<unsigned char>(text[i]);
    out[text.size()] = 0;
}

// High-bit bytes included: the cells hold them unsigned.
std::string MakeBody(size_t length)
{
    std::string body(length, '\0');
    for (size_t i = 0; i < length; ++i)
        body[i] = static_cast<char>(1 + (i * 7) % 255);
    return body;
}

// Answers one request on a new connection and returns its body.
std::string ServeOne(int listener)
{
    const int fd = accept(listener, nullptr, nullptr);
    if (fd < 0)
        return "";
    timeval limit{5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    std::string data;
    size_t header_end = std::string::npos;
    size_t expected = 0;
    char buffer[8192];
    while (header_end == std::string::npos || data.size() < header_end + expected)
    {
        const ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
        if (n <= 0)
            break;
        data.append(buffer, n);
        if (header_end == std::string::npos && (header_end = data.find("\r\n\r\n")) != std::string::npos)
        {
            header_end += 4;
            const char* field = strcasestr(data.c_str(), "content-length:");
            expected = field ? std::strtoul(field + 15, nullptr, 10) : 0;
        }
    }
    static const char reply[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";
    send(fd, reply, sizeof(reply) - 1, MSG_NOSIGNAL);
    close(fd);
    return header_end == std::string::npos ? "" : data.substr(header_end);
}

cell SetLong(cell handle, CURLoption option, cell value)
{
    *StubGetAddr(&g_amx, kArgAddr) = value;
    return CallNative("curl_easy_setopt", { handle, option, kArgAddr });
}

// A plugin_size of 0 leaves CURLOPT_POSTFIELDSIZE unset.
void PostAndCompare(int listener, CURLoption option, size_t length, cell plugin_size = 0)
{
    const std::string body = MakeBody(length);
    PutString(kBodyAddr, body);
    const cell handle = CallNative("curl_easy_init", {});
    CallNative("curl_easy_setopt", { handle, CURLOPT_URL, kUrlAddr });
    SetLong(handle, CURLOPT_TIMEOUT, 5);
    if (plugin_size)
        SetLong(handle, CURLOPT_POSTFIELDSIZE, plugin_size);
    const cell set = CallNative("curl_easy_setopt", { handle, option, kBodyAddr });
    // The plugin's buffer is reused before the transfer runs.
    PutString(kBodyAddr, "overwritten");

    std::string received;
    std::thread server([&] { received = ServeOne(listener); });
    g_completions = 0;
    g_uploaded = -1;
    CallNative("curl_easy_perform", { handle, kNameAddr, kArgAddr, 0 });
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(6);
    while (g_completions == 0 && std::chrono::steady_clock::now() < end)
    {
        AmxCurlController::Instance().get_asio_poller().Poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    server.join();
    CallNative("curl_easy_cleanup", { handle });

    const std::string label = (option == CURLOPT_POSTFIELDS ? "POSTFIELDS " : "COPYPOSTFIELDS ") + std::to_string(length)
        + (plugin_size ? " with size " + std::to_string(plugin_size) : "");
    Check(plugin_size ? "sized" : "whole", set == CURLE_OK && g_last_code == CURLE_OK && received == body,
          label + " received " + std::to_string(received.size()));
    Check("reported", g_uploaded == static_cast<float>(length),
          label + " reported " + std::to_string(static_cast<long>(g_uploaded)));
}

} // namespace

int main()
{
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof(addr);
    timeval limit{8, 0};
    if (listener < 0 || bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0
        || listen(listener, 16) != 0 || getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &size) != 0
        || setsockopt(listener, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit)) != 0)
    {
        std::printf("INCONCLUSIVE: could not open a loopback listener\n");
        return 2;
    }

    // Past stp there is more text and then a terminator, so a read that ignores the limit succeeds.
    g_image.assign(kImageCells + 1000, 0);
    std::fill(g_image.begin() + kImageCells, g_image.end(), 'x');
    g_image.back() = 0;
    g_amx.stp = kImageCells * sizeof(cell);
    PutString(kUrlAddr, "http://127.0.0.1:" + std::to_string(ntohs(addr.sin_port)) + "/");
    PutString(kNameAddr, "done");

    curl_global_init(CURL_GLOBAL_ALL);

    PutString(kBodyAddr, MakeBody(20000));
    int cut = 0;
    StubGetString(&g_amx, kBodyAddr, 0, &cut);
    Check("control", cut == kCoreBufferSize - 1, "20000 read as " + std::to_string(cut));

    for (size_t length : { 200, 16383, 16384, 25875, 61000 })
        PostAndCompare(listener, CURLOPT_COPYPOSTFIELDS, length);
    PostAndCompare(listener, CURLOPT_POSTFIELDS, 25875);
    for (CURLoption option : { CURLOPT_POSTFIELDS, CURLOPT_COPYPOSTFIELDS })
        for (cell plugin_size : { 4096, 50 })
            PostAndCompare(listener, option, 200, plugin_size);

    const cell handle = CallNative("curl_easy_init", {});
    std::fill(g_image.begin() + kBodyAddr / sizeof(cell), g_image.begin() + kImageCells, 'x');
    g_native_errors = 0;
    cell ret = CallNative("curl_easy_setopt", { handle, CURLOPT_COPYPOSTFIELDS, kBodyAddr });
    Check("unending", ret == -1 && g_native_errors == 1, "returned " + std::to_string(ret));
    g_native_errors = 0;
    ret = CallNative("curl_easy_setopt", { handle, CURLOPT_COPYPOSTFIELDS, static_cast<cell>(g_amx.stp + 4 * sizeof(cell)) });
    Check("outside", ret == -1 && g_native_errors == 1, "returned " + std::to_string(ret));
    CallNative("curl_easy_cleanup", { handle });

    AmxCurlController::Instance().get_curl_manager().RemoveAllTasks();
    AmxCurlController::Instance().get_curl_manager().get_curl_multi().Shutdown();
    g_amxxcurl_detached = true;
    curl_global_cleanup();
    close(listener);

    std::printf("%s\n", g_failures == 0 ? "LONG BODY TEST GREEN" : "LONG BODY TEST RED");
    return g_failures == 0 ? 0 : 1;
}
