// Measures how often a verified HTTPS transfer reads the CA bundle, through the real
// CurlMulti and AsioPoller (so DNS goes through c-ares sockets on the module's own
// event loop). Needs outbound HTTPS.
//
//   usage: test_ca_cache [https url] [transfers]      default https://example.com/ 5
//
// Each transfer opens a fresh connection (FORBID_REUSE) with VERIFYPEER on, against
// a private copy of the system bundle watched with inotify. libcurl before 7.87 parses
// the bundle on every connect, on the game thread; with the CA store cache it is read
// once. Also reports the longest single Poll() call, which is the frame stall.
//
//   exit 0  every transfer OK and the bundle was opened at most once
//   exit 1  every transfer OK but the bundle was opened more than once
//   exit 2  could not look (no network, no bundle, inotify unavailable)
#include <sys/inotify.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "asio_poller.h"
#include "ca_bundle.h"
#include "curl_callback_class.h"
#include "curl_class.h"
#include "curl_multi_class.h"

namespace {

class DiscardCallback : public CurlCallback
{
protected:
    size_t WriteCallback(char*, size_t size, size_t nmemb) override { return size * nmemb; }
};

int CountOpens(int fd)
{
    int opens = 0;
    alignas(inotify_event) char buf[4096];
    for (;;)
    {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n <= 0)
            return opens;
        for (char* p = buf; p < buf + n; )
        {
            auto* ev = reinterpret_cast<inotify_event*>(p);
            if (ev->mask & IN_OPEN)
                ++opens;
            p += sizeof(inotify_event) + ev->len;
        }
    }
}

} // namespace

int main(int argc, char** argv)
{
    const std::string url = argc > 1 ? argv[1] : "https://example.com/";
    const int transfers = argc > 2 ? std::atoi(argv[2]) : 5;

    const char* system_bundle = DefaultCaBundle();
    if (system_bundle == nullptr)
    {
        std::printf("INCONCLUSIVE: no system CA bundle\n");
        return 2;
    }
    char dir[] = "/tmp/ktp-ca-cache-XXXXXX";
    if (mkdtemp(dir) == nullptr)
        return 2;
    const std::string bundle = std::string(dir) + "/bundle.crt";
    {
        std::ifstream in(system_bundle, std::ios::binary);
        std::ofstream out(bundle, std::ios::binary);
        out << in.rdbuf();
    }

    int ino = inotify_init1(IN_NONBLOCK);
    if (ino < 0 || inotify_add_watch(ino, bundle.c_str(), IN_OPEN) < 0)
    {
        std::printf("INCONCLUSIVE: inotify unavailable\n");
        return 2;
    }

    curl_global_init(CURL_GLOBAL_DEFAULT);
    std::printf("libcurl  %s\n", curl_version());

    int ok = 0;
    double worst_poll_ms = 0;
    double worst_later_ms = 0;
    std::vector<int> opens_per_transfer;
    {
        AsioPoller poller;
        CurlMulti multi(poller);

        for (int i = 0; i < transfers; ++i)
        {
            Curl curl(std::make_shared<DiscardCallback>());
            curl.SetOption(CURLOPT_URL, url.c_str());
            curl.SetOption(CURLOPT_SSL_VERIFYPEER, 1L);
            curl.SetOption(CURLOPT_SSL_VERIFYHOST, 2L);
            curl.SetOption(CURLOPT_CAINFO, bundle.c_str());
            curl.SetOption(CURLOPT_FORBID_REUSE, 1L);
            curl.SetOption(CURLOPT_NOBODY, 1L);
            curl.SetOption(CURLOPT_TIMEOUT, 15L);

            double transfer_worst_ms = 0;
            std::atomic<bool> done{false};
            CURLcode result = CURLE_OK;
            multi.AddCurl(curl, [&](CURLcode code) { result = code; done = true; multi.RemoveCurl(curl); });

            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            while (!done && std::chrono::steady_clock::now() < deadline)
            {
                auto t0 = std::chrono::steady_clock::now();
                poller.Poll();
                double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                if (ms > transfer_worst_ms)
                    transfer_worst_ms = ms;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (!done)
                multi.RemoveCurl(curl);
            if (transfer_worst_ms > worst_poll_ms)
                worst_poll_ms = transfer_worst_ms;
            if (i > 0 && transfer_worst_ms > worst_later_ms)
                worst_later_ms = transfer_worst_ms;

            int opens = CountOpens(ino);
            opens_per_transfer.push_back(opens);
            std::printf("transfer %d  code %d  bundle opens %d  longest Poll() %.2f ms\n",
                        i + 1, done ? static_cast<int>(result) : -1, opens, transfer_worst_ms);
            if (done && result == CURLE_OK)
                ++ok;
        }
        multi.Shutdown();
    }
    curl_global_cleanup();
    close(ino);
    std::remove(bundle.c_str());
    rmdir(dir);

    int total = 0;
    for (int n : opens_per_transfer)
        total += n;
    std::printf("bundle opens %d over %d verified connects; longest Poll() %.2f ms, %.2f ms after the first\n",
                total, transfers, worst_poll_ms, worst_later_ms);

    if (ok != transfers)
    {
        std::printf("INCONCLUSIVE: %d of %d transfers failed (network?)\n", transfers - ok, transfers);
        return 2;
    }
    std::printf("%s\n", total <= 1 ? "CA CACHE GREEN" : "CA CACHE RED: bundle read per connect");
    return total <= 1 ? 0 : 1;
}
