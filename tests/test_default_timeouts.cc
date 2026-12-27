// Proves Curl's default timeouts apply to new and reset handles and that a caller's
// own setopt replaces them. Uses a loopback listener that never answers, so the
// default cases each take the full default total timeout; they run in parallel.
//
//   new       no timeout set                     -> code 28 at the default total
//   reset     caller set 0 (none), then Reset()  -> code 28 at the default total
//   override  caller sets 2 s                    -> code 28 at ~2 s
//
// The connect default is not exercised: a reliably silent connect needs a
// blackholed route, which a test cannot assume.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <cstdio>
#include <memory>
#include <string>
#include <thread>

#include "curl_class.h"
#include "curl_callback_class.h"

namespace {

class DiscardCallback : public CurlCallback
{
protected:
    size_t WriteCallback(char*, size_t size, size_t nmemb) override { return size * nmemb; }
};

struct Result
{
    CURLcode code = CURLE_OK;
    double seconds = 0;
};

// libcurl times with this clock. Under WSL the adjusted one can run several percent off it.
double RawSeconds()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

Result Run(const Curl& curl, const std::string& url)
{
    curl.SetOption(CURLOPT_URL, url.c_str());
    // Backstop so a missing default fails the test at ~45 s instead of hanging it.
    curl.SetOption(CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl.SetOption(CURLOPT_LOW_SPEED_TIME, 45L);
    const double start = RawSeconds();
    Result r;
    r.code = curl.Perform();
    r.seconds = RawSeconds() - start;
    return r;
}

int g_failures = 0;

void Check(const char* name, const Result& r, double want_seconds)
{
    bool ok = r.code == CURLE_OPERATION_TIMEDOUT && r.seconds > want_seconds - 1 && r.seconds < want_seconds + 3;
    std::printf("%-9s %s  code %d after %.1f s (want 28 at ~%.0f s)\n", name, ok ? "PASS" : "FAIL",
        static_cast<int>(r.code), r.seconds, want_seconds);
    if (!ok)
        ++g_failures;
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
    std::string url = "http://127.0.0.1:" + std::to_string(ntohs(addr.sin_port)) + "/";

    curl_global_init(CURL_GLOBAL_ALL);
    const double total = static_cast<double>(Curl::kDefaultTimeoutSeconds);

    Result fresh, reset, override_result;
    std::thread t1([&] {
        Curl curl(std::make_shared<DiscardCallback>());
        fresh = Run(curl, url);
    });
    std::thread t2([&] {
        Curl curl(std::make_shared<DiscardCallback>());
        curl.SetOption(CURLOPT_TIMEOUT, 0L);
        curl.Reset();
        curl.BindCallback(CURLOPT_WRITEFUNCTION);
        reset = Run(curl, url);
    });
    std::thread t3([&] {
        Curl curl(std::make_shared<DiscardCallback>());
        curl.SetOption(CURLOPT_TIMEOUT, 2L);
        override_result = Run(curl, url);
    });
    t1.join();
    t2.join();
    t3.join();

    Check("new", fresh, total);
    Check("reset", reset, total);
    Check("override", override_result, 2);

    close(listener);
    curl_global_cleanup();
    std::printf("%s\n", g_failures == 0 ? "TIMEOUT TEST GREEN" : "TIMEOUT TEST RED");
    return g_failures == 0 ? 0 : 1;
}
