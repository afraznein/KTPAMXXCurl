// Unit test for the captured-body cap flag behind curl_get_response_truncated().
// Drives CurlCallbackAmx's real WriteCallback through libcurl's static trampoline,
// with null AMXX pointers except the two the capture path and destructor touch.
//
//   under     64 KB exactly                      -> not truncated, all bytes kept
//   over      one byte past the cap              -> truncated, write still accepted
//   after     further data once full             -> truncated stays set
//   clear     ClearResponseBody()                -> flag and body reset
//   reset     ResetAmxCallbacks()                -> flag reset
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <string>

#include "amx_curl_callback_class.h"

static void TestPrintSrvConsole(const char*, ...) { }
static int TestFindScriptByAmx(const AMX*) { return 0; }

PFN_PRINT_SRVCONSOLE g_fn_PrintSrvConsole = &TestPrintSrvConsole;
PFN_FIND_AMXSCRIPT_BYAMX g_fn_FindAmxScriptByAmx = &TestFindScriptByAmx;
PFN_EXECUTE_FORWARD g_fn_ExecuteForward = nullptr;
PFN_PREPARE_CHARARRAY g_fn_PrepareCharArray = nullptr;
PFN_PREPARE_CHARARRAY_A g_fn_PrepareCharArrayA = nullptr;
PFN_REGISTER_SPFORWARD_BYNAME g_fn_RegisterSPForwardByName = nullptr;
PFN_UNREGISTER_SPFORWARD g_fn_UnregisterSPForward = nullptr;
std::atomic<bool> g_amxxcurl_detached{false};

namespace {

int g_failures = 0;

void Check(const char* name, bool ok)
{
    std::printf("%-6s %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok)
        ++g_failures;
}

size_t Feed(CurlCallbackAmx& cb, size_t bytes)
{
    std::string chunk(bytes, 'x');
    return CurlCallback::WriteCallbackStatic(&chunk[0], 1, chunk.size(), &cb);
}

} // namespace

int main()
{
    const size_t cap = 65536;
    CurlCallbackAmx cb(nullptr);

    Check("under", Feed(cb, cap) == cap && cb.GetResponseBody().size() == cap && !cb.IsResponseTruncated());

    cb.ClearResponseBody();
    Feed(cb, cap - 1);
    Check("over", Feed(cb, 2) == 2 && cb.GetResponseBody().size() == cap && cb.IsResponseTruncated());

    Check("after", Feed(cb, 100) == 100 && cb.GetResponseBody().size() == cap && cb.IsResponseTruncated());

    cb.ClearResponseBody();
    Check("clear", cb.GetResponseBody().empty() && !cb.IsResponseTruncated());

    Feed(cb, cap + 1);
    cb.ResetAmxCallbacks();
    Check("reset", cb.GetResponseBody().empty() && !cb.IsResponseTruncated());

    std::printf("%s\n", g_failures == 0 ? "TRUNC TEST GREEN" : "TRUNC TEST RED");
    return g_failures == 0 ? 0 : 1;
}
