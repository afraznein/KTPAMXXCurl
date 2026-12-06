#ifndef _CURL_UTILS_CLASS_H_
#define _CURL_UTILS_CLASS_H_

#include <curl/curl.h>

class CurlUtils
{
public:
    enum class PointerOptionKind { String, List, Unsupported };

    static int GetInterruptCodeForCurlCallback(CURLoption callback_option);
    static CURLoption GetDataOptionForCallbackOption(CURLoption callback_option);
    static bool IsDataOption(CURLoption option) noexcept;
    static bool IsCallbackOption(CURLoption option) noexcept;
    // For object-pointer options that are neither data nor callback options:
    // what a Pawn argument may be passed to libcurl as.
    static PointerOptionKind ClassifyPointerOption(CURLoption option) noexcept;
    // CURLINFO_SLIST-class infos that really return a curl_slist the caller frees.
    static bool IsListInfo(CURLINFO info) noexcept;
};

#endif // _CURL_UTILS_CLASS_H_
