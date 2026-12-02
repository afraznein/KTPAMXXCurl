// Contract test for curl_easy_perform's return and curl_easy_cleanup on an in-flight
// handle, driven through the real AmxCurlManager, CurlMulti and AsioPoller against a
// loopback listener that accepts and never answers. AMXX is stubbed at its function
// pointers; the completion forward is counted.
//
//   control   a transfer left alone completes once, with 28, at its own timeout
//   start     perform on an idle handle returns 0
//   busy      perform on an in-flight handle returns -1 instead of 0
//   nocb      perform with a missing completion public throws (the native maps it to -1)
//   gone      cleanup on an in-flight handle frees the handle at once
//   closed    ...and the server sees the connection close well before the timeout
//   silent    ...and the completion forward never fires
//   deferred  cleanup from inside a libcurl callback keeps the handle until it ends
//   swept     ...after which the sweeper frees it, again with no completion
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>

#include "amx_curl_manager_class.h"

namespace {

int g_completions = 0;
int g_last_code = -1;

void StubPrint(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    va_end(args);
}
int StubFindScript(const AMX*) { return 0; }
int StubFindPublic(AMX*, const char* name, int* index)
{
    *index = 1;
    return std::strcmp(name, "missing") == 0 ? AMX_ERR_NOTFOUND : AMX_ERR_NONE;
}
int StubRegister(AMX*, int, ...) { return 7; }
void StubUnregister(int) { }
int StubExecute(int id, ...)
{
    va_list args;
    va_start(args, id);
    va_arg(args, cell);
    g_last_code = static_cast<int>(va_arg(args, cell));
    va_end(args);
    ++g_completions;
    return 0;
}

} // namespace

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

namespace {

int g_failures = 0;

void Check(const char* name, bool ok, const char* detail = "")
{
    std::printf("%-9s %s  %s\n", name, ok ? "PASS" : "FAIL", detail);
    if (!ok)
        ++g_failures;
}

AMX g_amx;

struct Rig
{
    AsioPoller poller;
    AmxCurlManager manager{poller};

    void Pump(int ms, const std::function<bool()>& until = nullptr)
    {
        auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < end)
        {
            poller.Poll();
            manager.SweepDeferredCleanups();
            if (until && until())
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    bool Valid(AmxCurlManager::AmxCurlHandle h)
    {
        try { manager.CurlGetResponseBody(h); return true; }
        catch (const CurlAmxManagerInvalidHandleException&) { return false; }
    }

    AmxCurlManager::AmxCurlHandle Start(const std::string& url, long timeout)
    {
        auto h = manager.CreateCurl(&g_amx);
        manager.CurlSetOption(h, CURLOPT_URL, const_cast<char*>(url.c_str()));
        manager.CurlSetOption(h, CURLOPT_TIMEOUT, timeout);
        return h;
    }
};

int AcceptWithin(Rig& rig, int listener, int ms)
{
    int fd = -1;
    rig.Pump(ms, [&] { fd = accept(listener, nullptr, nullptr); return fd >= 0; });
    return fd;
}

// True once the peer has closed: recv returns 0 (EOF) or a reset.
bool PeerClosed(int fd)
{
    char b[256];
    for (;;)
    {
        ssize_t n = recv(fd, b, sizeof(b), MSG_DONTWAIT);
        if (n == 0) return true;
        if (n > 0) continue;  // the request line; drain it
        return errno != EAGAIN && errno != EWOULDBLOCK;
    }
}

} // namespace

int main()
{
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    if (listener < 0 || bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0
        || listen(listener, 16) != 0 || getsockname(listener, reinterpret_cast<sockaddr*>(&addr), &len) != 0)
    {
        std::printf("INCONCLUSIVE: could not open a loopback listener\n");
        return 2;
    }
    fcntl(listener, F_SETFL, O_NONBLOCK);
    std::string url = "http://127.0.0.1:" + std::to_string(ntohs(addr.sin_port)) + "/";

    curl_global_init(CURL_GLOBAL_ALL);
    {
        Rig rig;
        char detail[96];

        // Positive control: the forward stub is wired, and a silent server ends at the timeout.
        auto c = rig.Start(url, 1);
        rig.manager.CurlPerformTask(c, "done", nullptr, 0);
        int cfd = AcceptWithin(rig, listener, 2000);
        rig.Pump(3000, [] { return g_completions > 0; });
        std::snprintf(detail, sizeof(detail), "completions=%d code=%d", g_completions, g_last_code);
        Check("control", cfd >= 0 && g_completions == 1 && g_last_code == CURLE_OPERATION_TIMEDOUT, detail);
        if (cfd >= 0) close(cfd);
        rig.manager.RemoveTask(c);
        g_completions = 0;

        auto h = rig.Start(url, 3);
        Check("start", rig.manager.CurlPerformTask(h, "done", nullptr, 0) == 0);
        int fd = AcceptWithin(rig, listener, 2000);
        Check("busy", rig.manager.CurlPerformTask(h, "done", nullptr, 0) == -1);

        auto n = rig.manager.CreateCurl(&g_amx);
        bool threw = false;
        try { rig.manager.CurlPerformTask(n, "missing", nullptr, 0); }
        catch (const CurlTaskCallbackNotFoundException&) { threw = true; }
        Check("nocb", threw);
        rig.manager.RemoveTask(n);

        auto t0 = std::chrono::steady_clock::now();
        rig.manager.RemoveTask(h);
        Check("gone", !rig.Valid(h));
        bool closed = false;
        rig.Pump(1000, [&] { return closed = (fd >= 0 && PeerClosed(fd)); });
        long close_ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
        std::snprintf(detail, sizeof(detail), "accepted=%d closed after %ld ms", fd >= 0, close_ms);
        Check("closed", closed, detail);
        rig.Pump(3500);
        std::snprintf(detail, sizeof(detail), "completions=%d", g_completions);
        Check("silent", g_completions == 0, detail);
        if (fd >= 0) close(fd);

        // A cleanup made from inside a libcurl callback must not touch the multi.
        auto d = rig.Start(url, 2);
        rig.manager.CurlPerformTask(d, "done", nullptr, 0);
        int dfd = AcceptWithin(rig, listener, 2000);
        ++CurlCallback::ActiveDepth();
        rig.manager.RemoveTask(d);
        --CurlCallback::ActiveDepth();
        Check("deferred", rig.Valid(d));
        rig.Pump(3500, [&] { return !rig.Valid(d); });
        rig.Pump(200);
        std::snprintf(detail, sizeof(detail), "valid=%d completions=%d", rig.Valid(d), g_completions);
        Check("swept", !rig.Valid(d) && g_completions == 0, detail);
        if (dfd >= 0) close(dfd);

        rig.manager.RemoveAllTasks();
        rig.manager.get_curl_multi().Shutdown();
    }
    close(listener);
    curl_global_cleanup();

    std::printf("%s\n", g_failures == 0 ? "CLEANUP TEST GREEN" : "CLEANUP TEST RED");
    return g_failures == 0 ? 0 : 1;
}
