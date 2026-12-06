#include "curl_utils_class.h"
#include <stdexcept>

int CurlUtils::GetInterruptCodeForCurlCallback(CURLoption callback_option)
{
    switch (callback_option) {
    case CURLOPT_WRITEFUNCTION:         return 0;
    case CURLOPT_READFUNCTION:          return CURL_READFUNC_ABORT;
    case CURLOPT_IOCTLFUNCTION:         return CURLIOE_FAILRESTART;
    case CURLOPT_SEEKFUNCTION:          return 1;
    case CURLOPT_SOCKOPTFUNCTION:       return 1;
    case CURLOPT_OPENSOCKETFUNCTION:    return CURL_SOCKET_BAD;
    case CURLOPT_CLOSESOCKETFUNCTION:   return 1;
    case CURLOPT_PROGRESSFUNCTION:      return 1;
    case CURLOPT_XFERINFOFUNCTION:      return 1;
    case CURLOPT_HEADERFUNCTION:        return 0;
    case CURLOPT_DEBUGFUNCTION:         return 1; // ??
    case CURLOPT_SSL_CTX_FUNCTION:      return CURLE_GOT_NOTHING;
    case CURLOPT_INTERLEAVEFUNCTION:    return 0; // ??
    case CURLOPT_CHUNK_BGN_FUNCTION:    return CURL_CHUNK_BGN_FUNC_FAIL;
    case CURLOPT_CHUNK_END_FUNCTION:    return CURL_CHUNK_END_FUNC_FAIL;
    case CURLOPT_FNMATCH_FUNCTION:      return CURL_FNMATCHFUNC_FAIL;

    default:
        throw std::runtime_error("Invalid option");
    }
}

CURLoption CurlUtils::GetDataOptionForCallbackOption(CURLoption callback_option)
{
    switch (callback_option) {
    case CURLOPT_WRITEFUNCTION:         return CURLOPT_WRITEDATA;
    case CURLOPT_READFUNCTION:          return CURLOPT_READDATA;
    case CURLOPT_IOCTLFUNCTION:         return CURLOPT_IOCTLDATA;
    case CURLOPT_SEEKFUNCTION:          return CURLOPT_SEEKDATA;
    case CURLOPT_SOCKOPTFUNCTION:       return CURLOPT_SOCKOPTDATA;
    case CURLOPT_OPENSOCKETFUNCTION:    return CURLOPT_OPENSOCKETDATA;
    case CURLOPT_CLOSESOCKETFUNCTION:   return CURLOPT_CLOSESOCKETDATA;
    case CURLOPT_PROGRESSFUNCTION:      return CURLOPT_PROGRESSDATA;
    case CURLOPT_XFERINFOFUNCTION:      return CURLOPT_XFERINFODATA;
    case CURLOPT_HEADERFUNCTION:        return CURLOPT_HEADERDATA;
    case CURLOPT_DEBUGFUNCTION:         return CURLOPT_DEBUGDATA;
    case CURLOPT_SSL_CTX_FUNCTION:      return CURLOPT_SSL_CTX_DATA;
    case CURLOPT_INTERLEAVEFUNCTION:    return CURLOPT_INTERLEAVEDATA;
    case CURLOPT_CHUNK_BGN_FUNCTION:    return CURLOPT_CHUNK_DATA;
    case CURLOPT_CHUNK_END_FUNCTION:    return CURLOPT_CHUNK_DATA;
    case CURLOPT_FNMATCH_FUNCTION:      return CURLOPT_FNMATCH_DATA;
    default:
        throw std::runtime_error("Unsupported callback option");
    }
}

bool CurlUtils::IsDataOption(CURLoption option) noexcept
{
    switch (option)
    {
    case CURLOPT_WRITEDATA:
    case CURLOPT_READDATA:
    case CURLOPT_IOCTLDATA:
    case CURLOPT_SEEKDATA:
    case CURLOPT_SOCKOPTDATA:
    case CURLOPT_OPENSOCKETDATA:
    case CURLOPT_CLOSESOCKETDATA:
    case CURLOPT_PROGRESSDATA:
        //case CURLOPT_XFERINFODATA:
    case CURLOPT_HEADERDATA:
    case CURLOPT_DEBUGDATA:
    case CURLOPT_SSL_CTX_DATA:
    case CURLOPT_INTERLEAVEDATA:
    case CURLOPT_CHUNK_DATA:
    case CURLOPT_FNMATCH_DATA:
        return true;

    default:
        return false;
    }
}

bool CurlUtils::IsCallbackOption(CURLoption option) noexcept
{
    switch (option) {
    case CURLOPT_WRITEFUNCTION:
    case CURLOPT_READFUNCTION:
    case CURLOPT_IOCTLFUNCTION:
    case CURLOPT_SEEKFUNCTION:
    case CURLOPT_SOCKOPTFUNCTION:
    case CURLOPT_OPENSOCKETFUNCTION:
    case CURLOPT_CLOSESOCKETFUNCTION:
    case CURLOPT_PROGRESSFUNCTION:
    case CURLOPT_XFERINFOFUNCTION:
    case CURLOPT_HEADERFUNCTION:
    case CURLOPT_DEBUGFUNCTION:
    case CURLOPT_SSL_CTX_FUNCTION:
    case CURLOPT_INTERLEAVEFUNCTION:
    case CURLOPT_CHUNK_BGN_FUNCTION:
    case CURLOPT_CHUNK_END_FUNCTION:
    case CURLOPT_FNMATCH_FUNCTION:
        return true;

    default:
        return false;
    }
}

CurlUtils::PointerOptionKind CurlUtils::ClassifyPointerOption(CURLoption option) noexcept
{
    switch (option) {
    // libcurl types these as objects, but they take the POST body as a string.
    case CURLOPT_POSTFIELDS:
    case CURLOPT_COPYPOSTFIELDS:
        return PointerOptionKind::String;

    case CURLOPT_HTTPHEADER:
    case CURLOPT_PROXYHEADER:
    case CURLOPT_HTTP200ALIASES:
    case CURLOPT_MAIL_RCPT:
    case CURLOPT_QUOTE:
    case CURLOPT_POSTQUOTE:
    case CURLOPT_PREQUOTE:
    case CURLOPT_RESOLVE:
    case CURLOPT_CONNECT_TO:
    case CURLOPT_TELNETOPTIONS:
        return PointerOptionKind::List;

    // A Pawn string here is read or written as a buffer, FILE*, share or handle.
    case CURLOPT_ERRORBUFFER:
    case CURLOPT_STDERR:
    case CURLOPT_SHARE:
    case CURLOPT_PRIVATE:
    case CURLOPT_CURLU:
    case CURLOPT_MIMEPOST:
    case CURLOPT_STREAM_DEPENDS:
    case CURLOPT_STREAM_DEPENDS_E:
        return PointerOptionKind::Unsupported;

    default:
        break;
    }

    // An id libcurl does not know is passed through so libcurl rejects it as before.
    const curl_easyoption* meta = curl_easy_option_by_id(option);
    if (meta == nullptr)
        return PointerOptionKind::String;

    switch (meta->type) {
    case CURLOT_STRING: return PointerOptionKind::String;
    case CURLOT_SLIST:  return PointerOptionKind::List;
    default:            return PointerOptionKind::Unsupported;
    }
}

bool CurlUtils::IsListInfo(CURLINFO info) noexcept
{
    switch (info) {
    case CURLINFO_SSL_ENGINES:
    case CURLINFO_COOKIELIST:
        return true;

    default:
        return false;
    }
}
