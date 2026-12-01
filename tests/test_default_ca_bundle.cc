// Proves the module's default CA bundle makes certificate verification work with
// the vendored libcurl, against real HTTPS hosts. Needs outbound network.
//
// The vendored libcurl looks for CAs at the Red Hat path, which Ubuntu does not
// have, so every fleet plugin turned SSL_VERIFYPEER off. Each check below fails on
// the pre-fix code except the RED control, which must fail on both:
//
//   control   raw handle, VERIFYPEER 1          -> fails (the bug, still present underneath)
//   default   Curl handle, VERIFYPEER 1          -> CURLE_OK
//   reset     Curl handle after Reset()          -> CURLE_OK
//   flip      VERIFYPEER 0 then 1 restores it    -> CURLE_OK
//   override  plugin's own CAINFO wins           -> CA file error, not CURLE_OK
//   badcert   untrusted cert with the default    -> verification error, not CURLE_OK
//
// "badcert" is what separates "verification works" from "verification is skipped".
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

#include "curl_class.h"
#include "curl_callback_class.h"

extern "C" {
// deps/openssl ships no headers; these are the stable 1.1.1 signatures.
typedef struct x509_store_st X509_STORE;
X509_STORE* X509_STORE_new(void);
int X509_STORE_load_locations(X509_STORE* store, const char* file, const char* dir);
void X509_STORE_free(X509_STORE* store);
}

namespace {

class DiscardCallback : public CurlCallback
{
protected:
    size_t WriteCallback(char*, size_t size, size_t nmemb) override { return size * nmemb; }
};

int g_failures = 0;

void Check(const char* name, bool ok, const char* detail)
{
    std::printf("%-9s %s  %s\n", name, ok ? "PASS" : "FAIL", detail);
    if (!ok)
        ++g_failures;
}

CURLcode PerformVerified(const Curl& curl, const char* url)
{
    curl.SetOption(CURLOPT_URL, url);
    curl.SetOption(CURLOPT_SSL_VERIFYPEER, 1L);
    curl.SetOption(CURLOPT_SSL_VERIFYHOST, 2L);
    curl.SetOption(CURLOPT_NOBODY, 1L);
    curl.SetOption(CURLOPT_TIMEOUT, 15L);
    return curl.Perform();
}

std::string Describe(CURLcode code)
{
    return std::to_string(static_cast<int>(code)) + " " + curl_easy_strerror(code);
}

} // namespace

int main(int argc, char** argv)
{
    const char* good_url = argc > 1 ? argv[1] : "https://example.com/";
    const char* bad_url = argc > 2 ? argv[2] : "https://self-signed.badssl.com/";

    if (curl_global_init(CURL_GLOBAL_ALL) != CURLE_OK)
    {
        std::printf("curl_global_init failed\n");
        return 2;
    }

    std::printf("libcurl  %s\n", curl_version());
    const char* bundle = DefaultCaBundle();
    std::printf("bundle   %s\n", bundle ? bundle : "(none found)");
    if (bundle == nullptr)
    {
        std::printf("INCONCLUSIVE: no CA bundle on this machine, nothing to prove.\n");
        return 2;
    }

    {
        CURL* raw = curl_easy_init();
        curl_easy_setopt(raw, CURLOPT_URL, good_url);
        curl_easy_setopt(raw, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(raw, CURLOPT_NOBODY, 1L);
        curl_easy_setopt(raw, CURLOPT_TIMEOUT, 15L);
        CURLcode code = curl_easy_perform(raw);
        curl_easy_cleanup(raw);
        // Must fail on a CA problem. A network failure would also be non-OK, so name the codes.
        bool is_ca_failure = code == CURLE_SSL_CACERT_BADFILE || code == CURLE_PEER_FAILED_VERIFICATION;
        Check("control", is_ca_failure, Describe(code).c_str());
    }

    {
        Curl curl(std::make_shared<DiscardCallback>());
        CURLcode code = PerformVerified(curl, good_url);
        Check("default", code == CURLE_OK, Describe(code).c_str());
    }

    {
        Curl curl(std::make_shared<DiscardCallback>());
        curl.SetOption(CURLOPT_CAINFO, "/nonexistent/ca.pem");
        curl.Reset();
        curl.BindCallback(CURLOPT_WRITEFUNCTION);
        CURLcode code = PerformVerified(curl, good_url);
        Check("reset", code == CURLE_OK, Describe(code).c_str());
    }

    {
        Curl curl(std::make_shared<DiscardCallback>());
        curl.SetOption(CURLOPT_SSL_VERIFYPEER, 0L);
        CURLcode code = PerformVerified(curl, good_url);
        Check("flip", code == CURLE_OK, Describe(code).c_str());
    }

    {
        // CAINFO set before the VERIFYPEER flip inside PerformVerified, so this also
        // proves the flip does not overwrite a caller's bundle.
        Curl curl(std::make_shared<DiscardCallback>());
        curl.SetOption(CURLOPT_CAINFO, "/nonexistent/ca.pem");
        CURLcode code = PerformVerified(curl, good_url);
        Check("override", code == CURLE_SSL_CACERT_BADFILE, Describe(code).c_str());
    }

    {
        Curl curl(std::make_shared<DiscardCallback>());
        CURLcode code = PerformVerified(curl, bad_url);
        bool rejected = code == CURLE_PEER_FAILED_VERIFICATION;
        Check("badcert", rejected, Describe(code).c_str());
    }

    // Cost of parsing the bundle, which libcurl pays per new TLS connection on the game thread.
    {
        const int runs = 20;
        auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < runs; ++i)
        {
            X509_STORE* store = X509_STORE_new();
            X509_STORE_load_locations(store, bundle, nullptr);
            X509_STORE_free(store);
        }
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / runs;
        std::printf("loadcost %.2f ms per bundle parse (mean of %d)\n", ms, runs);
    }

    curl_global_cleanup();
    std::printf("%s\n", g_failures == 0 ? "CA TEST GREEN" : "CA TEST RED");
    return g_failures == 0 ? 0 : 1;
}
