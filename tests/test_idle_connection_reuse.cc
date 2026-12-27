// Connections a periodic sender reuses must survive other plugins' traffic, or each of
// its flushes repeats the TLS handshakes on the game thread. Drives the real CurlMulti
// and AsioPoller; run it through tests/keepalive_server.py.
//
//   control   the first flush opens its connections and exceeds the CPU bound, so the
//             certificate chain is expensive enough here for the bound to mean something
//   reused    every later flush opens no connection
//   bounded   at most one later flush has a Poll() or perform over the bound: a cost that
//             belongs to the code comes back every flush, a hiccup of the machine does not
//
//   exit 0 green, 1 red, 2 inconclusive
#include <time.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "asio_poller.h"
#include "curl_callback_class.h"
#include "curl_class.h"
#include "curl_multi_class.h"

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kFlushes = 4;
constexpr int kSendersPerFlush = 3;
// Longer than the second libcurl leaves a connection idle before it may evict it.
constexpr auto kFlushInterval = std::chrono::milliseconds(2000);
constexpr auto kBackgroundInterval = std::chrono::milliseconds(100);
constexpr double kMaxCallMs = 3.0;
// On a slow machine the bound grows with the control, and stays under one of its three handshakes.
constexpr double kControlShare = 0.2;

// CPU time, not wall time: a loaded machine must not turn preemption into a failure.
double ThreadCpuMs()
{
    timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

class DiscardCallback : public CurlCallback
{
protected:
    size_t WriteCallback(char*, size_t size, size_t nmemb) override { return size * nmemb; }
};

struct Request
{
    std::unique_ptr<Curl> curl;
    bool done = false;
    CURLcode code = CURLE_OK;
    long new_connections = 0;
};

struct FlushResult
{
    int completed = 0;
    long new_connections = 0;
    double longest_call_ms = 0;
};

template<class F>
void Timed(double& longest, F&& call)
{
    const double start = ThreadCpuMs();
    call();
    longest = std::max(longest, ThreadCpuMs() - start);
}

std::unique_ptr<Request> Start(CurlMulti& multi, const std::string& url, const char* ca, size_t body_size)
{
    std::unique_ptr<Request> request(new Request);
    Request* r = request.get();
    r->curl.reset(new Curl(std::make_shared<DiscardCallback>()));
    const std::string body(body_size, 'x');
    r->curl->SetOption(CURLOPT_URL, url.c_str());
    r->curl->SetOption(CURLOPT_SSL_VERIFYPEER, 1L);
    r->curl->SetOption(CURLOPT_SSL_VERIFYHOST, 2L);
    r->curl->SetOption(CURLOPT_CAINFO, ca);
    r->curl->SetOption(CURLOPT_COPYPOSTFIELDS, body.c_str());
    r->curl->SetOption(CURLOPT_TIMEOUT, 5L);
    multi.AddCurl(*r->curl, [r, &multi](CURLcode code) {
        r->code = code;
        r->curl->GetInfo(CURLINFO_NUM_CONNECTS, r->new_connections);
        multi.RemoveCurl(*r->curl);
        r->done = true;
    });
    return request;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 4)
    {
        std::printf("usage: test_idle_connection_reuse <https url> <http url> <ca bundle>\n");
        return 2;
    }

    curl_global_init(CURL_GLOBAL_DEFAULT);
    std::vector<FlushResult> results;
    int background_ok = 0;
    {
        AsioPoller poller;
        CurlMulti multi(poller);
        std::vector<std::unique_ptr<Request>> background;
        auto next_background = Clock::now();

        for (int flush = 0; flush < kFlushes; ++flush)
        {
            FlushResult result;
            std::vector<std::unique_ptr<Request>> senders;
            for (int i = 0; i < kSendersPerFlush; ++i)
                Timed(result.longest_call_ms, [&] { senders.push_back(Start(multi, argv[1], argv[3], 8000)); });

            const auto flush_end = Clock::now() + kFlushInterval;
            while (Clock::now() < flush_end)
            {
                if (Clock::now() >= next_background)
                {
                    next_background += kBackgroundInterval;
                    background.push_back(Start(multi, argv[2], argv[3], 200));
                }
                Timed(result.longest_call_ms, [&] { poller.Poll(); });
                background.erase(std::remove_if(background.begin(), background.end(),
                    [&](const std::unique_ptr<Request>& r) {
                        if (r->done && r->code == CURLE_OK)
                            ++background_ok;
                        return r->done;
                    }), background.end());
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }

            for (const auto& r : senders)
            {
                if (r->done && r->code == CURLE_OK)
                    ++result.completed;
                if (!r->done)
                    multi.RemoveCurl(*r->curl);
                result.new_connections += r->new_connections;
            }
            std::printf("flush %d  completed %d of %d  new connections %ld  longest call %.2f ms CPU\n",
                        flush + 1, result.completed, kSendersPerFlush, result.new_connections, result.longest_call_ms);
            results.push_back(result);
        }

        for (const auto& r : background)
            multi.RemoveCurl(*r->curl);
        background.clear();
        multi.Shutdown();
    }
    curl_global_cleanup();
    std::printf("background transfers completed: %d\n", background_ok);

    for (const auto& r : results)
    {
        if (r.completed != kSendersPerFlush)
        {
            std::printf("INCONCLUSIVE: a transfer failed\n");
            return 2;
        }
    }
    if (background_ok == 0 || results[0].new_connections != kSendersPerFlush || results[0].longest_call_ms <= kMaxCallMs)
    {
        std::printf("INCONCLUSIVE: the control did not hold, so the bound proves nothing here\n");
        return 2;
    }

    bool reused = true;
    int over_bound = 0;
    const double limit_ms = std::max(kMaxCallMs, results[0].longest_call_ms * kControlShare);
    for (size_t i = 1; i < results.size(); ++i)
    {
        reused = reused && results[i].new_connections == 0;
        over_bound += results[i].longest_call_ms > limit_ms;
    }
    const bool bounded = over_bound <= 1;
    std::printf("reused   %s\nbounded  %s (%d over %.1f ms)\n", reused ? "ok" : "FAIL", bounded ? "ok" : "FAIL", over_bound, limit_ms);
    std::printf("%s\n", reused && bounded ? "IDLE REUSE GREEN" : "IDLE REUSE RED");
    return reused && bounded ? 0 : 1;
}
