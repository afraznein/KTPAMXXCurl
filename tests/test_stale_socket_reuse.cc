// Contract test for CurlMulti's stale-socket recovery, driven through the real
// CurlMulti and AsioPoller against a loopback HTTP/1.1 listener.
//
// The stale path runs when the kernel hands CurlOpenSocketCallback an fd number that
// socket_map_ still holds, i.e. libcurl closed a connection without the close
// callback reaching the module. The test plants exactly that: it opens a socket
// through the callback, then closes the fd behind asio's back, so the next connect
// gets the same number.
//
//   control   a transfer with nothing planted completes with CURLE_OK
//   planted   the next open really did land on the planted fd (the WARNING fired);
//             without this the run proves nothing, so it fails rather than passes
//   recovers  the transfer on the recycled fd completes with CURLE_OK
//   prompt    ...well inside its timeout, not by luck at the end of it
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include "asio_poller.h"
#include "curl_class.h"
#include "curl_callback_class.h"
#include "curl_multi_class.h"

typedef void (*PFN_PRINT_SRVCONSOLE)(const char*, ...);

namespace {

int g_exit = 0;
int g_stale_warnings = 0;

void CountingPrint(const char* fmt, ...)
{
    if (std::strstr(fmt, "stale socket_map_ entry") != nullptr)
        ++g_stale_warnings;
    va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    va_end(args);
}

constexpr int kTimeoutSeconds = 5;
constexpr long kMaxHealthyMs = 2000;
constexpr int kConnections = 2;

class BodyCallback : public CurlCallback
{
public:
    std::string body;
protected:
    size_t WriteCallback(char* ptr, size_t size, size_t nmemb) override
    {
        body.append(ptr, size * nmemb);
        return size * nmemb;
    }
};

void Check(bool ok, const char* what)
{
    std::printf("  %s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_exit = 1;
}

// HTTP/1.1, and the whole request is drained before the reply on every path.
void RunServer(std::atomic<int>& port)
{
    asio::io_context io;
    asio::ip::tcp::acceptor acceptor(
        io, asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0));
    port = acceptor.local_endpoint().port();

    for (int i = 0; i < kConnections; ++i)
    {
        asio::ip::tcp::socket sock(io);
        asio::error_code ec;
        acceptor.accept(sock, ec);
        if (ec) return;

        std::string buf;
        char tmp[1024];
        while (buf.find("\r\n\r\n") == std::string::npos)
        {
            std::size_t n = sock.read_some(asio::buffer(tmp, sizeof(tmp)), ec);
            if (ec) break;
            buf.append(tmp, n);
        }
        const std::string resp =
            "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";
        asio::write(sock, asio::buffer(resp), ec);
        sock.shutdown(asio::ip::tcp::socket::shutdown_both, ec);
    }
}

struct Outcome
{
    bool done = false;
    int code = -1;
    long elapsed_ms = 0;
    std::string body;
};

Outcome RunTransfer(AsioPoller& poller, CurlMulti& multi, int port, int plant_fd_first)
{
    Outcome out;
    auto cb = std::make_shared<BodyCallback>();
    Curl curl(cb);
    const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/";
    curl.SetOption(CURLOPT_URL, url.c_str());
    curl.SetOption(CURLOPT_TIMEOUT, (long)kTimeoutSeconds);
    curl.BindCallback(CURLOPT_WRITEFUNCTION);

    // Planted after the easy handle exists, so nothing libcurl opens and closes at
    // init can take the number first.
    if (plant_fd_first)
    {
        curl_sockaddr addr;
        std::memset(&addr, 0, sizeof(addr));
        addr.family = AF_INET;
        addr.socktype = SOCK_STREAM;
        addr.protocol = IPPROTO_TCP;
        const curl_socket_t planted = multi.CurlOpenSocketCallback(CURLSOCKTYPE_IPCXN, &addr);
        std::printf("  planted fd %d, closing it behind asio's back\n", (int)planted);
        ::close(planted);
    }

    const auto started = std::chrono::steady_clock::now();
    if (multi.AddCurl(curl, [&](CURLcode c) { out.code = (int)c; out.done = true; }) != CURLM_OK)
        return out;

    const auto deadline = started + std::chrono::seconds(kTimeoutSeconds + 5);
    while (!out.done && std::chrono::steady_clock::now() < deadline)
    {
        poller.Poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    out.elapsed_ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    out.body = cb->body;
    multi.RemoveCurl(curl);
    return out;
}

}  // namespace

PFN_PRINT_SRVCONSOLE g_fn_PrintSrvConsole = &CountingPrint;
std::atomic<bool> g_amxxcurl_detached{false};

int main()
{
    std::printf("KTPAmxxCurl :: stale-socket recovery\n");
    curl_global_init(CURL_GLOBAL_DEFAULT);

    std::atomic<int> port{0};
    std::thread server(RunServer, std::ref(port));
    while (port == 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));

    {
        AsioPoller poller;
        CurlMulti multi(poller);

        Outcome control = RunTransfer(poller, multi, port, 0);
        std::printf("  control: done=%d code=%d %ld ms\n", control.done, control.code, control.elapsed_ms);
        Check(control.done && control.code == CURLE_OK && control.body == "ok",
              "control transfer completes with CURLE_OK");

        Outcome reuse = RunTransfer(poller, multi, port, 1);
        std::printf("  recycled: done=%d code=%d %ld ms, stale warnings=%d\n",
                    reuse.done, reuse.code, reuse.elapsed_ms, g_stale_warnings);
        Check(g_stale_warnings == 1, "the connect landed on the planted fd (stale path ran)");
        Check(reuse.done && reuse.code == CURLE_OK && reuse.body == "ok",
              "transfer on the recycled fd completes with CURLE_OK");
        Check(reuse.elapsed_ms < kMaxHealthyMs, "...well inside its timeout");

        multi.Shutdown();
    }

    if (server.joinable())
    {
        // A red run leaves the listener waiting for a connection that never came.
        int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in sa;
        std::memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_port = htons((uint16_t)port.load());
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (g_exit && ::connect(fd, (sockaddr*)&sa, sizeof(sa)) == 0)
            ::send(fd, "GET / HTTP/1.1\r\n\r\n", 18, 0);
        ::close(fd);
        server.join();
    }
    curl_global_cleanup();

    std::printf("%s\n", g_exit ? "STALE-SOCKET RED" : "STALE-SOCKET GREEN");
    return g_exit;
}
