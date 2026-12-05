// Which object-pointer options and SLIST-class infos may take a Pawn argument.
// curl_easy_setopt / curl_easy_getinfo hand these straight to libcurl, so a
// misclassified one is a crash or a free of libcurl-owned memory, not an error code.
//
//   named     the options curl_consts.inc exports that are not strings are refused
//   strings   URL and the POST body stay strings
//   lists     every list option goes down the slist path
//   sweep     every pointer option libcurl knows, checked against its own type table
//   infos     only SSL_ENGINES and COOKIELIST return a list Pawn may free
#include <cstdio>

#include "curl_utils_class.h"

namespace {

int g_exit = 0;
using Kind = CurlUtils::PointerOptionKind;

void Check(bool ok, const char* what)
{
    std::printf("  %s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_exit = 1;
}

bool HandledBeforeClassify(CURLoption id)
{
    return CurlUtils::IsDataOption(id) || id == CURLOPT_HTTPPOST;
}

}  // namespace

int main()
{
    std::printf("KTPAmxxCurl :: pointer option classification\n");

    Check(CurlUtils::ClassifyPointerOption(CURLOPT_ERRORBUFFER) == Kind::Unsupported, "ERRORBUFFER refused");
    Check(CurlUtils::ClassifyPointerOption(CURLOPT_STDERR) == Kind::Unsupported, "STDERR refused");
    Check(CurlUtils::ClassifyPointerOption(CURLOPT_SHARE) == Kind::Unsupported, "SHARE refused");
    Check(CurlUtils::ClassifyPointerOption(CURLOPT_PRIVATE) == Kind::Unsupported, "PRIVATE refused");

    Check(CurlUtils::ClassifyPointerOption(CURLOPT_URL) == Kind::String, "URL is a string");
    Check(CurlUtils::ClassifyPointerOption(CURLOPT_CAINFO) == Kind::String, "CAINFO is a string");
    Check(CurlUtils::ClassifyPointerOption(CURLOPT_POSTFIELDS) == Kind::String, "POSTFIELDS is a string");
    Check(CurlUtils::ClassifyPointerOption(CURLOPT_COPYPOSTFIELDS) == Kind::String, "COPYPOSTFIELDS is a string");

    Check(CurlUtils::ClassifyPointerOption(CURLOPT_HTTPHEADER) == Kind::List, "HTTPHEADER is a list");
    Check(CurlUtils::ClassifyPointerOption(CURLOPT_CONNECT_TO) == Kind::List, "CONNECT_TO is a list");
    Check(CurlUtils::ClassifyPointerOption(CURLOPT_PREQUOTE) == Kind::List, "PREQUOTE is a list");

    int swept = 0, wrong = 0;
    for (const curl_easyoption* o = curl_easy_option_next(nullptr); o; o = curl_easy_option_next(o))
    {
        if (o->id < CURLOPTTYPE_OBJECTPOINT || o->id >= CURLOPTTYPE_FUNCTIONPOINT)
            continue;
        if (HandledBeforeClassify(o->id))
            continue;
        ++swept;
        const Kind got = CurlUtils::ClassifyPointerOption(o->id);
        Kind want = Kind::Unsupported;
        if (o->type == CURLOT_STRING || o->id == CURLOPT_POSTFIELDS || o->id == CURLOPT_COPYPOSTFIELDS)
            want = Kind::String;
        else if (o->type == CURLOT_SLIST)
            want = Kind::List;
        if (got != want)
        {
            std::printf("    misclassified: CURLOPT_%s (%d)\n", o->name, (int)o->id);
            ++wrong;
        }
    }
    std::printf("  swept %d pointer options\n", swept);
    // A libcurl built without its option table would sweep nothing and pass.
    Check(swept > 50, "sweep saw libcurl's option table");
    Check(wrong == 0, "every pointer option matches libcurl's own type");

    Check(CurlUtils::IsListInfo(CURLINFO_SSL_ENGINES), "SSL_ENGINES is a list");
    Check(CurlUtils::IsListInfo(CURLINFO_COOKIELIST), "COOKIELIST is a list");
    Check(!CurlUtils::IsListInfo(CURLINFO_CERTINFO), "CERTINFO refused");
    Check(!CurlUtils::IsListInfo(CURLINFO_TLS_SESSION), "TLS_SESSION refused");
    Check(!CurlUtils::IsListInfo(CURLINFO_TLS_SSL_PTR), "TLS_SSL_PTR refused");

    std::printf("%s\n", g_exit ? "POINTER-OPTIONS RED" : "POINTER-OPTIONS GREEN");
    return g_exit;
}
