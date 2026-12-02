// Unit test for the exception boundary on libcurl's data-callback trampolines.
// Calls each static trampoline directly with a callback object whose body throws,
// so no transfer and no network is involved.
//
//   abort     every trampoline on the base class (each body throws) returns its
//             callback's abort value instead of unwinding into libcurl
//   nonstd    a throw that is not a std::exception is caught too
//   report    OnBoundaryException hears about each caught throw
//   depth     ActiveDepth() is 1 inside a callback body and back to 0 after a throw
//
// Without the try in CurlCallback::Guard this binary dies in std::terminate on the
// first trampoline, so a crash here is the failing result.
#include <cstdio>
#include <stdexcept>

#include "curl_callback_class.h"

namespace {

int g_failures = 0;

void Check(const char* name, bool ok)
{
    std::printf("%-8s %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok)
        ++g_failures;
}

class CountingBase : public CurlCallback
{
public:
    int reports = 0;

protected:
    void OnBoundaryException(const char*) noexcept override { ++reports; }
};

class NonStdThrower : public CountingBase
{
public:
    int depth_seen = -1;

protected:
    size_t WriteCallback(char*, size_t, size_t) override
    {
        depth_seen = CurlCallback::ActiveDepth();
        throw 42;
    }
};

} // namespace

int main()
{
    CountingBase cb;
    void* p = &cb;
    char buf[8] = {};

    bool all = true;
    all &= CurlCallback::WriteCallbackStatic(buf, 1, sizeof(buf), p) == 0;
    all &= CurlCallback::ReadCallbackStatic(buf, 1, sizeof(buf), p) == CURL_READFUNC_ABORT;
    all &= CurlCallback::IoctlCallbackStatic(nullptr, 0, p) == CURLIOE_FAILRESTART;
    all &= CurlCallback::SeekCallbackStatic(p, 0, 0) == CURL_SEEKFUNC_FAIL;
    all &= CurlCallback::SockoptCallbackStatic(p, 0, CURLSOCKTYPE_IPCXN) == CURL_SOCKOPT_ERROR;
    all &= CurlCallback::ProgressCallbackStatic(p, 0, 0, 0, 0) != 0;
    all &= CurlCallback::ProgressCallbackxStatic(p, 0, 0, 0, 0) != 0;
    all &= CurlCallback::HeaderCallbackStatic(buf, 1, sizeof(buf), p) == 0;
    all &= CurlCallback::DebugCallbackStatic(nullptr, CURLINFO_TEXT, buf, 0, p) == 0;
    all &= CurlCallback::SslCtxCallbackStatic(nullptr, nullptr, p) == CURLE_ABORTED_BY_CALLBACK;
    all &= CurlCallback::InterleaveCallbackStatic(buf, 1, sizeof(buf), p) == 0;
    all &= CurlCallback::ChunkBgnCallbackStatic(nullptr, p, 0) == CURL_CHUNK_BGN_FUNC_FAIL;
    all &= CurlCallback::ChunkEndCallbackStatic(p) == CURL_CHUNK_END_FUNC_FAIL;
    all &= CurlCallback::FnmatchCallbackStatic(p, "a", "b") == CURL_FNMATCHFUNC_FAIL;
    Check("abort", all);
    Check("report", cb.reports == 14);

    NonStdThrower thrower;
    Check("nonstd", CurlCallback::WriteCallbackStatic(buf, 1, sizeof(buf), &thrower) == 0 && thrower.reports == 1);
    Check("depth", thrower.depth_seen == 1 && CurlCallback::ActiveDepth() == 0);

    std::printf("%s\n", g_failures == 0 ? "BOUNDARY TEST GREEN" : "BOUNDARY TEST RED");
    return g_failures == 0 ? 0 : 1;
}
