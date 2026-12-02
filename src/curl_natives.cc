#include "sdk/amxxmodule.h"

#include <cstdint>

#include "curl_class.h"
#include "amx_curl_manager_class.h"
#include "amx_curl_controller_class.h"

int g_len;

// params[1]		CURL handle     cell
// params[2]		char* url		str
// params[3]						str ref | escaped url
// params[4]		int len			cell | ������ ���������� �������
static cell AMX_NATIVE_CALL amx_curl_easy_escape(AMX* amx, cell* params)
{
    AmxCurlManager& manager = AmxCurlController::Instance().get_curl_manager();

    AmxCurlManager::AmxCurlHandle curl_handle = params[1];

    try
    {
        std::string escaped_str;
        char* str_to_escape = MF_GetAmxString(amx, params[2], 0, &g_len);
        manager.CurlEscapeUrl(curl_handle, str_to_escape, escaped_str);

        MF_SetAmxString(amx, params[3], escaped_str.c_str(), params[4]);
    }
    catch(const CurlAmxManagerInvalidHandleException&)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid curl handle");
    }

    return 0;
}

// params[1]		CURL handle		    cell
// params[2]		char* url			str
// params[3]							str ref | escaped url
// params[4]		int len				cell | ������ ���������� �������
// ret				int new_len			cell | �������� ������ ������ �������
static cell AMX_NATIVE_CALL amx_curl_easy_unescape(AMX* amx, cell* params)
{
    AmxCurlManager& manager = AmxCurlController::Instance().get_curl_manager();

    AmxCurlManager::AmxCurlHandle curl_handle = params[1];

    try
    {
        std::string unescaped_str;
        char* str_to_unescape = MF_GetAmxString(amx, params[2], 0, &g_len);
        manager.CurlUnescapeUrl(curl_handle, str_to_unescape, unescaped_str);

        MF_SetAmxString(amx, params[3], unescaped_str.c_str(), params[4]);

        return unescaped_str.size();
    }
    catch (const CurlAmxManagerInvalidHandleException&)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid curl handle");
    }

    return 0;
}

// ret              CURL                cell
static cell AMX_NATIVE_CALL amx_curl_easy_init(AMX* amx, cell* params)
{
    try
    {
        return static_cast<cell>(AmxCurlController::Instance().get_curl_manager().CreateCurl(amx));
    }
    catch(const CurlInitFailtureException&)
    {
        return 0;
    }
}

// params[1]		CURL  handle		cell
// params[2]		CURLoption option	cell
// params[3]		...					str,cell
// ret				CURLcode			cell
static cell AMX_NATIVE_CALL amx_curl_easy_setopt(AMX* amx, cell* params)
{
    AmxCurlManager& manager = AmxCurlController::Instance().get_curl_manager();

    AmxCurlManager::AmxCurlHandle curl_handle = params[1];
    CURLoption option = static_cast<CURLoption>(params[2]);

    try
    {
        // CURLOPTTYPE_LONG
        if (option < CURLOPTTYPE_OBJECTPOINT)
            return manager.CurlSetOption(curl_handle, option, static_cast<long>(*MF_GetAmxAddr(amx, params[3])));

        // CURLOPTTYPE_OBJECTPOINT
        if (option < CURLOPT_WRITEFUNCTION)
        {
            if (CurlUtils::IsDataOption(option)) {
                return manager.CurlSetOption(curl_handle, option, reinterpret_cast<void*>(*MF_GetAmxAddr(amx, params[3])));
            }

            switch (option) {
            case CURLOPT_HTTPPOST:
                return manager.CurlSetOption(curl_handle, option, reinterpret_cast<curl_httppost*>(*MF_GetAmxAddr(amx, params[3])));
            case CURLOPT_HTTPHEADER:
            case CURLOPT_PROXYHEADER:
            case CURLOPT_HTTP200ALIASES:
            case CURLOPT_MAIL_RCPT:
            case CURLOPT_QUOTE:
            case CURLOPT_POSTQUOTE:
            case CURLOPT_RESOLVE:
            case CURLOPT_TELNETOPTIONS:
                return manager.CurlSetOption(curl_handle, option, reinterpret_cast<curl_slist*>(*MF_GetAmxAddr(amx, params[3])));

            default:
            {
                char* str = MF_GetAmxString(amx, params[3], 0, &g_len);
                // MF_GetAmxString returns a pointer to a static internal buffer that gets
                // overwritten on the next call.  CURLOPT_POSTFIELDS stores the pointer and
                // reads it later during async perform — by which time the buffer is stale.
                // CURLOPT_COPYPOSTFIELDS makes libcurl copy the data immediately.
                if (option == CURLOPT_POSTFIELDS)
                    option = CURLOPT_COPYPOSTFIELDS;
                return manager.CurlSetOption(curl_handle, option, str);
            }
            }
        }

        // CURLOPT_WRITEFUNCTION
        if (option < CURLOPTTYPE_OFF_T)
        {
            manager.CurlSetupAmxCallback(curl_handle, option, MF_GetAmxString(amx, params[3], 0, &g_len)); 
            return CURLE_OK;
        }

        // CURLOPTTYPE_OFF_T — Pawn passes the 64-bit value as two cells
        // {high, low} (see curl_off_t in curl.inc).
        //
        // Assemble through uint64_t. `cell` is a SIGNED 32-bit int, so the old
        // `val |= p[1]` sign-extended the low word: any low word with bit 31 set
        // (>= 0x80000000) became 0xFFFFFFFF_xxxxxxxx and smeared ones across the
        // high word, silently corrupting the value. Shifting the signed high word
        // left by 32 was UB on top of that.
        cell* p = MF_GetAmxAddr(amx, params[3]);

        uint64_t hi = static_cast<uint32_t>(p[0]);
        uint64_t lo = static_cast<uint32_t>(p[1]);
        curl_off_t val = static_cast<curl_off_t>((hi << 32) | lo);

        return manager.CurlSetOption(curl_handle, option, val);
    }
    catch (const CurlInvalidOptionException& ex)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "%s. Option: %d", ex.what(), ex.get_option());
    }
    catch(const CurlAmxManagerInvalidHandleException&)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid curl handle");
    }
    catch (const std::exception& ex)
    {
        // An exported-but-unsupported FUNCTIONPOINT option (e.g. XFERINFOFUNCTION)
        // makes SetupAmxCallback / GetMethodPointerForCallbackOption throw
        // std::runtime_error from their default case. Without this catch it escapes
        // the native boundary into -fno-exceptions KTPAMXX core = std::terminate
        // (the 1.3.11 CHI1 SIGABRT class, at the native boundary instead of the
        // C-callback one). Must stay AFTER the typed catches above.
        MF_LogError(amx, AMX_ERR_NATIVE, "%s. Option: %d", ex.what(), params[2]);
    }
    catch (...)
    {
        // Final net, matching the C-callback boundary's catch(...): a
        // privately-derived-from-std::exception type (this codebase has some) or
        // a non-std::exception throw must not escape into -fno-exceptions core.
        MF_LogError(amx, AMX_ERR_NATIVE, "Unknown exception. Option: %d", params[2]);
    }

    return -1;
}

// params[1]		CURL handle		cell
// params[2]		CURLINFO info	cell
// params[3]		...				cell,str,float ref
// params[4]		int				len | for string in third param
// ret				CURLcode		cell
static cell AMX_NATIVE_CALL amx_curl_easy_getinfo(AMX* amx, cell* params)
{
    AmxCurlManager& manager = AmxCurlController::Instance().get_curl_manager();

    AmxCurlManager::AmxCurlHandle curl_handle = params[1];
    CURLINFO curl_info = static_cast<CURLINFO>(params[2]);

    CURLcode ret_code;

    int curlinfo_mask = curl_info & CURLINFO_TYPEMASK;

    try
    {
        if (curlinfo_mask == CURLINFO_STRING)
        {
            // Initialized, and NULL-checked on the way out: libcurl returns
            // CURLE_OK with a null pointer for an absent header (a missing
            // Content-Type is enough), and the value is remote-controlled.
            char* str = nullptr;
            ret_code = manager.CurlGetInfo(curl_handle, curl_info, str);

            if (ret_code == CURLE_OK)
                MF_SetAmxString(amx, params[3], str ? str : "", params[4]);
        }
        else if (curlinfo_mask == CURLINFO_LONG || curlinfo_mask == CURLINFO_SOCKET)
        {
            long num = 0;
            ret_code = manager.CurlGetInfo(curl_handle, curl_info, num);

            if (ret_code == CURLE_OK)
            {
                cell* ret = MF_GetAmxAddr(amx, params[3]);
                *ret = num;
            }
        }
        else if (curlinfo_mask == CURLINFO_DOUBLE)
        {
            double num = 0.0;
            ret_code = manager.CurlGetInfo(curl_handle, curl_info, num);

            if (ret_code == CURLE_OK)
            {
                cell* ret = MF_GetAmxAddr(amx, params[3]);
                *ret = amx_ftoc(num);
            }
        }
        else if (curlinfo_mask == CURLINFO_SLIST) {
            // curl_slist_free_all casts this cell straight back and frees it --
            // never hand Pawn an ungated pointer.
            curl_slist* csl = nullptr;
            ret_code = manager.CurlGetInfo(curl_handle, curl_info, csl);

            if (ret_code == CURLE_OK)
            {
                cell* ret = MF_GetAmxAddr(amx, params[3]);
                *ret = reinterpret_cast<cell>(csl);
            }
        }
        else
        {
            MF_LogError(amx, AMX_ERR_NATIVE, "Invalid CURLINFO");
            return 0;
        }

        return static_cast<cell>(ret_code);
    }
    catch(const CurlAmxManagerInvalidHandleException&)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid curl handle");
    }

    return 0;
}

// params[1]		CURL  handle		cell
// params[2]							str  | complite callback  public callback(CURL:curl, CURLcode:code, data);
// params[3]              data[]        cells arr
// params[3]              data len      cell
static cell AMX_NATIVE_CALL amx_curl_easy_perform(AMX* amx, cell* params)
{
    AmxCurlManager& manager = AmxCurlController::Instance().get_curl_manager();

    AmxCurlManager::AmxCurlHandle curl_handle = params[1];
    cell* data = nullptr;
    int data_len = static_cast<int>(params[4]);

    if (data_len > 0)
    {
        data = new cell[data_len];
        MF_CopyAmxMemory(data, MF_GetAmxAddr(amx, params[3]), data_len);
    }

    try
    {
        manager.CurlPerformTask(curl_handle, MF_GetAmxString(amx, params[2], 0, &g_len), data, data_len);
    }
    catch (const CurlTaskCallbackNotFoundException&)
    {
        delete[] data;
        MF_LogError(amx, AMX_ERR_NATIVE, "Callback function not found in plugin");
    }
    catch (const CurlAmxManagerInvalidHandleException&)
    {
        delete[] data;
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid curl handle");
    }
    catch (...)
    {
        // KTP: Catch-all to prevent data leak on unexpected exceptions
        delete[] data;
        MF_LogError(amx, AMX_ERR_NATIVE, "Unexpected error during curl perform");
    }

    return 0;
}

// params[1]		CURL  handle	   cell
static cell AMX_NATIVE_CALL amx_curl_easy_cleanup(AMX* amx, cell* params)
{
    AmxCurlManager& manager = AmxCurlController::Instance().get_curl_manager();

    AmxCurlManager::AmxCurlHandle curl_handle = params[1];

    try
    {
        manager.RemoveTask(curl_handle);
    }
    catch (const CurlAmxManagerInvalidHandleException&)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid curl handle");
    }

    return 0;
}

// params[1]		CURL  handle	    cell
static cell AMX_NATIVE_CALL amx_curl_easy_reset(AMX* amx, cell* params)
{
    AmxCurlManager& manager = AmxCurlController::Instance().get_curl_manager();

    AmxCurlManager::AmxCurlHandle curl_handle = params[1];

    try
    {
        manager.CurlReset(curl_handle);
    }
    catch (const CurlAmxManagerInvalidHandleException&)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid curl handle");
    }

    return 0;
}

// params[1]		CURLcode err		cell
// params[2]		char* strerr		str
// params[3]		int len				cell
// ret
static cell AMX_NATIVE_CALL amx_curl_easy_strerror(AMX* amx, cell* params)
{
    MF_SetAmxString(amx, params[2], curl_easy_strerror(static_cast<CURLcode>(params[1])), params[3]);

    return 0;
}

// params[1]		curl_httppost*first	cell
// params[2]		curl_httppost*last	cell
// ...
// ret				CURLFORMcode		cell
static cell AMX_NATIVE_CALL amx_curl_formadd(AMX* amx, cell* params)
{
    curl_httppost** first = reinterpret_cast<curl_httppost**>(MF_GetAmxAddr(amx, params[1]));
    curl_httppost** last = reinterpret_cast<curl_httppost**>(MF_GetAmxAddr(amx, params[2]));

    int i = 3, pairs = 0;
    int paramCount = static_cast<int>(params[0] / sizeof(cell));
    while (i <= paramCount && static_cast<CURLformoption>(*MF_GetAmxAddr(amx, params[i])) != CURLFORM_END) { i += 2; pairs++; }

    if (pairs == 0 || pairs > 14)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid params count, get %d, must be in range 0 - 14", pairs);

        return -1;
    }

    // MF_GetAmxString returns from a 16384-byte internal buffer (KTPAMXX MAX_BUFFER_LENGTH).
    // Heap-allocate to avoid 224KB stack usage and static aliasing risk with CURLFORM_PTRCONTENTS.
    char (*strings)[16384] = new char[14][16384];

    curl_forms* forms = new curl_forms[pairs + 1];
    for (i = 0; i < pairs; i++)
    {
        // KTP: strncpy instead of strcpy — prevent buffer overflow from oversized AMX strings
        strncpy(strings[i], MF_GetAmxString(amx, params[i * 2 + 4], 0, &g_len), 16383);
        strings[i][16383] = '\0';

        forms[i].option = static_cast<CURLformoption>(*MF_GetAmxAddr(amx, params[i * 2 + 3]));
        forms[i].value = strings[i];
    }
    forms[pairs].option = CURLFORM_END;

    // KTP: curl_formadd with CURLFORM_ARRAY copies the forms struct but stores pointers
    // to the form values. The strings buffer must stay alive until this call completes.
    CURLFORMcode code = curl_formadd(first, last, CURLFORM_ARRAY, forms, CURLFORM_END);

    delete[] forms;
    delete[] strings;

    return code;
}

// params[1]		curl_httppost*first	cell
static cell AMX_NATIVE_CALL amx_curl_formfree(AMX* amx, cell* params)
{
    curl_formfree(reinterpret_cast<curl_httppost*>(*MF_GetAmxAddr(amx, params[1])));

    return 0;
}

// params[1]		curl_slist* list	cell
// params[2]		char* string		arr
// ret				curl_slist* list	cell
static cell AMX_NATIVE_CALL amx_curl_slist_append(AMX* amx, cell* params)
{
    return reinterpret_cast<cell>(curl_slist_append(reinterpret_cast<curl_slist*>(params[1]), MF_GetAmxString(amx, params[2], 0, &g_len)));
}

// params[1]		curl_slist* list	cell
static cell AMX_NATIVE_CALL amx_curl_slist_free_all(AMX* amx, cell* params)
{
    curl_slist_free_all(reinterpret_cast<curl_slist*>(params[1]));

    return 0;
}

// params[1]		char* buf			str
// params[2]		int len				cell
// ret
static cell AMX_NATIVE_CALL amx_curl_version(AMX* amx, cell* params)
{
    MF_SetAmxString(amx, params[1], curl_version(), params[2]);

    return 0;
}

// params[1]		CURL handle		cell
// params[2]		buffer[]		string ref
// params[3]		maxlen			cell
// ret				bytes copied	cell
static cell AMX_NATIVE_CALL amx_curl_get_response_body(AMX* amx, cell* params)
{
    AmxCurlManager& manager = AmxCurlController::Instance().get_curl_manager();
    AmxCurlManager::AmxCurlHandle curl_handle = params[1];

    try
    {
        const std::string& body = manager.CurlGetResponseBody(curl_handle);
        return MF_SetAmxString(amx, params[2], body.c_str(), params[3]);
    }
    catch (const CurlAmxManagerInvalidHandleException&)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid curl handle");
    }

    return 0;
}

// params[1]		CURL handle		cell
// ret				1 if the captured body was cut at the cap, else 0
static cell AMX_NATIVE_CALL amx_curl_get_response_truncated(AMX* amx, cell* params)
{
    AmxCurlManager& manager = AmxCurlController::Instance().get_curl_manager();
    AmxCurlManager::AmxCurlHandle curl_handle = params[1];

    try
    {
        return manager.CurlIsResponseTruncated(curl_handle) ? 1 : 0;
    }
    catch (const CurlAmxManagerInvalidHandleException&)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid curl handle");
    }
    catch (...)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Unknown exception");
    }

    return 0;
}

AMX_NATIVE_INFO g_amx_curl_natives[] =
{
    { "curl_easy_escape",		amx_curl_easy_escape },
    { "curl_easy_unescape",		amx_curl_easy_unescape },
    { "curl_easy_init",			amx_curl_easy_init },
    { "curl_easy_perform",		amx_curl_easy_perform },
    { "curl_easy_setopt",		amx_curl_easy_setopt },
    { "curl_easy_cleanup",      amx_curl_easy_cleanup },
    { "curl_easy_reset",        amx_curl_easy_reset },
    { "curl_easy_getinfo",      amx_curl_easy_getinfo },
    { "curl_easy_strerror",		amx_curl_easy_strerror },
    { "curl_formadd",			amx_curl_formadd },
    { "curl_formfree",			amx_curl_formfree },
    { "curl_slist_append",		amx_curl_slist_append },
    { "curl_slist_free_all",	amx_curl_slist_free_all },
    { "curl_version",			amx_curl_version },
    { "curl_get_response_body",	amx_curl_get_response_body },
    { "curl_get_response_truncated",	amx_curl_get_response_truncated },
    { NULL,						NULL },
};
