#ifndef _AMX_CURL_MANAGER_CLASS_H_
#define _AMX_CURL_MANAGER_CLASS_H_

#include <unordered_map>
#include <map>
#include <queue>
#include <chrono>
#include <algorithm>
#include <utility>

#include "curl_class.h"
#include "curl_multi_class.h"
#include "amx_curl_class.h"
#include "amx_curl_callback_class.h"
#include "curl_utils_class.h"

class CurlAmxManagerInvalidHandleException : public std::exception
{ };

class AmxCurlManager
{
public:
    using AmxCurlHandle = int;

private:
    struct CurlHandleHash
    {
        size_t operator()(const AmxCurlHandle& key) const
        {
            return static_cast<size_t>(key);
        }
    };

public:
    AmxCurlManager(AsioPoller& asio_poller) :
        curl_multi_(asio_poller)
    { }

    // For OnAmxxDetach: tear the CURLM* down BEFORE curl_global_cleanup().
    CurlMulti& get_curl_multi() { return curl_multi_; }

    AmxCurlHandle CreateCurl(AMX* amx)
    {
        AmxCurlHandle handle = GetCurlHandle();
        amx_curl_.emplace(handle, AmxCurl(amx, curl_multi_));
        
        return handle;
    }

    void RemoveTask(AmxCurlHandle handle)
    {
        CheckHandle(handle);

        AmxCurl& task = amx_curl_.at(handle);
        if (task.get_is_transfer_in_progress())
        {
            // Inside a libcurl callback (a Pawn data callback calling cleanup) the
            // handle cannot leave the multi: interrupt it, and the sweeper collects it
            // once it ends. Its Pawn completion callback is suppressed either way.
            if (CurlCallback::ActiveDepth() > 0)
            {
                task.set_cleanup_deferred();
                task.get_curl_callback_amx().TryInterrupt();
                return;
            }

            // Cleanup means cancel: a transfer stuck in DNS, connect or the TLS
            // handshake never reaches a data callback, so an interrupt alone cannot stop it.
            task.Cancel();
        }

        amx_curl_.erase(handle);
        FreeCurlHandle(handle);
    }

    void RemoveAllTasks()
    {
        // Remove in-flight transfers from curl_multi before destroying handles.
        // Without this, curl_easy_cleanup runs while the handle is still attached
        // to the multi, which is undefined behavior per libcurl docs.
        for (auto& pair : amx_curl_)
        {
            if (pair.second.get_is_transfer_in_progress())
                curl_multi_.RemoveCurl(pair.second.get_curl());
        }

        amx_curl_.clear();

        std::queue<AmxCurlHandle> empty;
        std::swap(free_handles_, empty);
    }

    void CurlSetupAmxCallback(AmxCurlHandle handle, CURLoption callback_option, const char* function_name)
    {
        CheckHandle(handle);

        amx_curl_.at(handle).get_curl_callback_amx().SetupAmxCallback(callback_option, function_name);
        amx_curl_.at(handle).get_curl().BindCallback(callback_option);
    }

    template<class T>
    CURLcode CurlSetOption(AmxCurlHandle handle, CURLoption option, T data)
    {
        CheckHandle(handle);

        if (CurlUtils::IsDataOption(option))
        {
            amx_curl_.at(handle).get_curl_callback_amx().SetData(option, reinterpret_cast<void*>(data));
            return CURLE_OK;
        }

        return amx_curl_.at(handle).get_curl().SetOption(option, data);
    }

    // 0 when the transfer started; otherwise the CURLMcode, or -1 if it was refused.
    int CurlPerformTask(AmxCurlHandle handle, const char* complete_callback, std::unique_ptr<cell[]> data, int data_len)
    {
        CheckHandle(handle);

        // Re-performing an in-flight handle is not supported and silently
        // destroys the first transfer: curl_multi_add_handle returns
        // CURLM_ADDED_ALREADY, and AddCurl's error path then erases the live
        // completion callback — so the running transfer finishes with nobody to
        // call, is_transfer_in_progress_ stays true forever, and the handle
        // becomes a zombie RemoveTask defers on and the sweeper never collects.
        // Refuse it, like CurlReset does.
        if (amx_curl_.at(handle).get_is_transfer_in_progress())
        {
            MF_PrintSrvConsole("[CURL] WARNING: curl_easy_perform called on handle %d while a transfer is already in progress — ignoring\n", handle);
            return -1;
        }

        return amx_curl_.at(handle).Perform(complete_callback, handle, std::move(data), data_len);
    }

    template<class T>
    CURLcode CurlGetInfo(AmxCurlHandle handle, CURLINFO curl_info, T& out_data)
    {
        CheckHandle(handle);

        return amx_curl_.at(handle).get_curl().GetInfo(curl_info, out_data);
    }

    void CurlReset(AmxCurlHandle handle)
    {
        CheckHandle(handle);

        // curl_easy_reset on a handle still attached to the multi is undefined
        // behavior per libcurl — it rips out the options (including our socket
        // callbacks) while the transfer is mid-flight. Same hazard RemoveTask
        // already guards, so refuse it the same way rather than corrupting the
        // transfer.
        if (amx_curl_.at(handle).get_is_transfer_in_progress())
        {
            MF_PrintSrvConsole("[CURL] WARNING: curl_easy_reset called on handle %d while transfer is in progress — ignoring\n", handle);
            return;
        }

        amx_curl_.at(handle).get_curl_callback_amx().ResetAmxCallbacks();
        amx_curl_.at(handle).get_curl().Reset();
        // curl_easy_reset removes WRITEFUNCTION — re-bind so response_body_ buffering works
        amx_curl_.at(handle).get_curl().BindCallback(CURLOPT_WRITEFUNCTION);
    }

    const std::string& CurlGetResponseBody(AmxCurlHandle handle)
    {
        CheckHandle(handle);
        return amx_curl_.at(handle).get_curl_callback_amx().GetResponseBody();
    }

    bool CurlIsResponseTruncated(AmxCurlHandle handle)
    {
        CheckHandle(handle);
        return amx_curl_.at(handle).get_curl_callback_amx().IsResponseTruncated();
    }

    bool CurlEscapeUrl(AmxCurlHandle handle, const char* url, std::string& out_escaped_url)
    {
        CheckHandle(handle);

        return amx_curl_.at(handle).get_curl().EscapeUrl(url, out_escaped_url);
    }

    bool CurlUnescapeUrl(AmxCurlHandle handle, const char* url, std::string& out_unescaped_url)
    {
        CheckHandle(handle);

        return amx_curl_.at(handle).get_curl().UnescapeUrl(url, out_unescaped_url);
    }

    //---------------------------

    // Clean up handles that were deferred because they were in-flight when
    // curl_easy_cleanup was called.  Should be called periodically (e.g., each frame).
    void SweepDeferredCleanups()
    {
        for (auto it = amx_curl_.begin(); it != amx_curl_.end(); )
        {
            if (it->second.get_cleanup_deferred() && !it->second.get_is_transfer_in_progress())
            {
                FreeCurlHandle(it->first);
                it = amx_curl_.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void TryInterruptAllTransfers()
    {
        std::for_each(amx_curl_.begin(), amx_curl_.end(), [](auto& pair)
        {
            pair.second.get_curl_callback_amx().TryInterrupt();
        });
    }

    bool IsAllTransfersCompleted()
    {
        return std::all_of(amx_curl_.begin(), amx_curl_.end(), [](auto& pair)
        {
            return !pair.second.get_is_transfer_in_progress();
        });
    }

private:
    AmxCurlHandle GetCurlHandle()
    {
        AmxCurlHandle handle = amx_curl_.size() + 1;
        if (!free_handles_.empty())
        {
            handle = free_handles_.front();
            free_handles_.pop();
        }
        else
        {
            // Fix: count() returns 0 or 1, not > 1
            while (amx_curl_.count(handle) != 0)
                handle++;
        }

        return handle;
    }
    
    void FreeCurlHandle(AmxCurlHandle handle)
    {
        free_handles_.push(handle);
    }

    void CheckHandle(AmxCurlHandle handle) const
    {
        if (amx_curl_.count(handle) == 0)
            throw CurlAmxManagerInvalidHandleException();
    }

    CurlMulti curl_multi_;
    std::unordered_map<AmxCurlHandle, AmxCurl, CurlHandleHash> amx_curl_;
    std::queue<AmxCurlHandle> free_handles_;
};

#endif // _AMX_CURL_MANAGER_CLASS_H_
