#include "sdk/amxxmodule.h"

#include <cstdint>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>

#include "curl_class.h"
#include "amx_curl_manager_class.h"
#include "amx_curl_controller_class.h"

int g_len;

// No exception may cross a native into KTPAMXX core: it is built without exception
// support, so anything that escapes is std::terminate.
template<class F>
static cell GuardNative(AMX* amx, cell on_error, F&& body)
{
    try
    {
        return body();
    }
    catch (const CurlAmxManagerInvalidHandleException&)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Invalid curl handle");
    }
    catch (const std::exception& ex)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "%s", ex.what());
    }
    catch (...)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Unknown exception");
    }
    return on_error;
}

// MF_GetAmxString copies into a fixed shared buffer and cuts a longer string without an error.
// This reads all of it, stopping at the top of the plugin's memory.
static std::string ReadAmxString(AMX* amx, cell amx_addr)
{
    if (amx_addr < 0 || amx_addr >= amx->stp)
        throw std::runtime_error("string is outside the plugin's memory");

    const cell* source = MF_GetAmxAddr(amx, amx_addr);
    const size_t max_length = static_cast<size_t>(amx->stp - amx_addr) / sizeof(cell);
    size_t length = 0;
    while (length < max_length && source[length] != 0)
        ++length;
    if (length == max_length)
        throw std::runtime_error("string has no terminator");

    std::string result(length, '\0');
    for (size_t i = 0; i < length; ++i)
        result[i] = static_cast<char>(source[i]);
    return result;
}

// params[1]		CURL handle     cell
// params[2]		char* url		str
// params[3]						str ref | escaped url
// params[4]		int len			cell | ������ ���������� �������
static cell AMX_NATIVE_CALL amx_curl_easy_escape(AMX* amx, cell* params)
{
    return GuardNative(amx, 0, [&]() -> cell
    {
        AmxCurlManager& manager = AmxCurlController::Instance().get_curl_manager();

        std::string escaped_str;
        char* str_to_escape = MF_GetAmxString(amx, params[2], 0, &g_len);
        if (!manager.CurlEscapeUrl(params[1], str_to_escape, escaped_str))
            MF_LogError(amx, AMX_ERR_NATIVE, "curl_easy_escape failed");

        MF_SetAmxString(amx, params[3], escaped_str.c_str(), params[4]);
        return 0;
    });
}

// params[1]		CURL handle		    cell
// params[2]		char* url			str
// params[3]							str ref | escaped url
// params[4]		int len				cell | ������ ���������� �������
// ret				int new_len			cell | �������� ������ ������ �������
static cell AMX_NATIVE_CALL amx_curl_easy_unescape(AMX* amx, cell* params)
{
    return GuardNative(amx, 0, [&]() -> cell
    {
        AmxCurlManager& manager = AmxCurlController::Instance().get_curl_manager();

        std::string unescaped_str;
        char* str_to_unescape = MF_GetAmxString(amx, params[2], 0, &g_len);
        if (!manager.CurlUnescapeUrl(params[1], str_to_unescape, unescaped_str))
            MF_LogError(amx, AMX_ERR_NATIVE, "curl_easy_unescape failed");

        MF_SetAmxString(amx, params[3], unescaped_str.c_str(), params[4]);
        return static_cast<cell>(unescaped_str.size());
    });
}

// ret              CURL                cell
static cell AMX_NATIVE_CALL amx_curl_easy_init(AMX* amx, cell* params)
{
    return GuardNative(amx, 0, [&]() -> cell
    {
        try
        {
            return static_cast<cell>(AmxCurlController::Instance().get_curl_manager().CreateCurl(amx));
        }
        catch (const CurlInitFailtureException&)
        {
            return 0;
        }
    });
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

            if (option == CURLOPT_HTTPPOST)
                return manager.CurlSetOption(curl_handle, option, reinterpret_cast<curl_httppost*>(*MF_GetAmxAddr(amx, params[3])));

            switch (CurlUtils::ClassifyPointerOption(option)) {
            case CurlUtils::PointerOptionKind::List:
                return manager.CurlSetOption(curl_handle, option, reinterpret_cast<curl_slist*>(*MF_GetAmxAddr(amx, params[3])));

            case CurlUtils::PointerOptionKind::Unsupported:
                throw CurlInvalidOptionException(option, "option takes a pointer that is not a string or list; not supported");

            case CurlUtils::PointerOptionKind::String:
            {
                std::string str = ReadAmxString(amx, params[3]);
                // CURLOPT_POSTFIELDS keeps the pointer and reads it during the async
                // perform, when str is gone. CURLOPT_COPYPOSTFIELDS copies it here.
                if (option == CURLOPT_POSTFIELDS)
                    option = CURLOPT_COPYPOSTFIELDS;
                // It copies CURLOPT_POSTFIELDSIZE bytes, whatever the string's real length is.
                if (option == CURLOPT_COPYPOSTFIELDS)
                {
                    const CURLcode size_code = manager.CurlSetOption(curl_handle, CURLOPT_POSTFIELDSIZE_LARGE,
                                                                     static_cast<curl_off_t>(str.size()));
                    if (size_code != CURLE_OK)
                        return size_code;
                }
                return manager.CurlSetOption(curl_handle, option, &str[0]);
            }
            }
            throw CurlInvalidOptionException(option, "unclassified pointer option");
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
        // Final net, matching the C-callback boundary: a throw that is not a
        // std::exception must not escape into -fno-exceptions core either.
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
            // Same mask as CURLINFO_PTR: the rest return structs libcurl owns, which
            // curl_slist_free_all would free.
            if (!CurlUtils::IsListInfo(curl_info))
            {
                MF_LogError(amx, AMX_ERR_NATIVE, "CURLINFO %d returns a struct, not a list; not supported", params[2]);
                return 0;
            }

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
    catch (const std::exception& ex)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "%s", ex.what());
    }
    catch (...)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Unknown exception");
    }

    return 0;
}

// params[1]		CURL  handle		cell
// params[2]							str  | complite callback  public callback(CURL:curl, CURLcode:code, data);
// params[3]              data[]        cells arr
// params[3]              data len      cell
static cell AMX_NATIVE_CALL amx_curl_easy_perform(AMX* amx, cell* params)
{
    return GuardNative(amx, -1, [&]() -> cell
    {
        AmxCurlManager& manager = AmxCurlController::Instance().get_curl_manager();

        std::unique_ptr<cell[]> data;
        int data_len = static_cast<int>(params[4]);

        if (data_len > 0)
        {
            data.reset(new cell[data_len]);
            MF_CopyAmxMemory(data.get(), MF_GetAmxAddr(amx, params[3]), data_len);
        }

        try
        {
            return manager.CurlPerformTask(params[1], MF_GetAmxString(amx, params[2], 0, &g_len), std::move(data), data_len);
        }
        catch (const CurlTaskCallbackNotFoundException&)
        {
            MF_LogError(amx, AMX_ERR_NATIVE, "Callback function not found in plugin");
            return -1;
        }
    });
}

// params[1]		CURL  handle	   cell
static cell AMX_NATIVE_CALL amx_curl_easy_cleanup(AMX* amx, cell* params)
{
    return GuardNative(amx, 0, [&]() -> cell
    {
        AmxCurlController::Instance().get_curl_manager().RemoveTask(params[1]);
        return 0;
    });
}

// params[1]		CURL  handle	    cell
static cell AMX_NATIVE_CALL amx_curl_easy_reset(AMX* amx, cell* params)
{
    return GuardNative(amx, 0, [&]() -> cell
    {
        AmxCurlController::Instance().get_curl_manager().CurlReset(params[1]);
        return 0;
    });
}

// params[1]		CURLcode err		cell
// params[2]		char* strerr		str
// params[3]		int len				cell
// ret
static cell AMX_NATIVE_CALL amx_curl_easy_strerror(AMX* amx, cell* params)
{
    return GuardNative(amx, 0, [&]() -> cell
    {
        MF_SetAmxString(amx, params[2], curl_easy_strerror(static_cast<CURLcode>(params[1])), params[3]);
        return 0;
    });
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
    std::unique_ptr<char[][16384]> strings;
    std::unique_ptr<curl_forms[]> forms;
    try
    {
        strings.reset(new char[14][16384]);
        forms.reset(new curl_forms[pairs + 1]);
    }
    catch (const std::bad_alloc&)
    {
        MF_LogError(amx, AMX_ERR_NATIVE, "Out of memory");
        return -1;
    }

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
    return curl_formadd(first, last, CURLFORM_ARRAY, forms.get(), CURLFORM_END);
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
    return GuardNative(amx, 0, [&]() -> cell
    {
        const std::string& body = AmxCurlController::Instance().get_curl_manager().CurlGetResponseBody(params[1]);
        return MF_SetAmxString(amx, params[2], body.c_str(), params[3]);
    });
}

// params[1]		CURL handle		cell
// ret				1 if the captured body was cut at the cap, else 0
static cell AMX_NATIVE_CALL amx_curl_get_response_truncated(AMX* amx, cell* params)
{
    return GuardNative(amx, 0, [&]() -> cell
    {
        return AmxCurlController::Instance().get_curl_manager().CurlIsResponseTruncated(params[1]) ? 1 : 0;
    });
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
