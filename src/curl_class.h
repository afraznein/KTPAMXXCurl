#ifndef _CURL_CLASS_H_
#define _CURL_CLASS_H_

#include <string>
#include <memory>
#include <type_traits>

#include <curl/curl.h>
#include "curl_callback_class.h"
#include "curl_utils_class.h"
#include "ca_bundle.h"

class CurlInvalidOptionException : public std::exception
{
public:
    CurlInvalidOptionException(CURLoption option, const char* message) :
        message_(message), option_(option)
    {  }

    const char* what() const noexcept override { return message_.c_str(); }
    CURLoption get_option() const { return option_; }

private:
    std::string message_;
    CURLoption option_;
};

class CurlInitFailtureException : public std::exception
{
};

// wrapper for easy interface
class Curl
{
public:
    // curl_callback - класс в котором реализованы фунции обратного вызова для курла
    // Исключения: CurlInitFailtureException
    Curl(std::shared_ptr<CurlCallback> curl_callback) :
        curl_callback_(curl_callback)
    {
        InitCurl();
    }

    Curl(Curl&& other) :
        curl_(other.curl_),
        curl_callback_(other.curl_callback_),
        caller_set_cainfo_(other.caller_set_cainfo_),
        verify_peer_(other.verify_peer_)
    {
        other.curl_ = nullptr;
    }

    ~Curl()
    {
        if (curl_ != nullptr)
            curl_easy_cleanup(curl_);
    }

    // Установить значение опциии
    // Исключения: CurlInvalidOptionException
    template<class T>
    CURLcode SetOption(CURLoption option, T data) const
    {
        if(CurlUtils::IsDataOption(option) && option != CURLOPT_OPENSOCKETDATA && option != CURLOPT_CLOSESOCKETDATA)
            throw CurlInvalidOptionException(option, "can't set data option, use CurlCallback derived class to store data");

        if(CurlUtils::IsCallbackOption(option) && option != CURLOPT_OPENSOCKETFUNCTION && option != CURLOPT_CLOSESOCKETFUNCTION)
            throw CurlInvalidOptionException(option, "can't set callback option, use Curl::BindCallback to enable callbacks");

        CURLcode code = curl_easy_setopt(curl_, option, data);
        if (code == CURLE_OK)
        {
            if (option == CURLOPT_CAINFO)
                caller_set_cainfo_ = true;
            else if (option == CURLOPT_SSL_VERIFYPEER)
            {
                verify_peer_ = OptionAsLong(data, std::is_integral<T>{}) != 0;
                ApplyDefaultCaBundle();
            }
        }
        return code;
    }

    // По умолчанию колбэки переданные в объекте curl_callback через конструктор
    // не связаны с дескриптором CURL*. Для связи используется этот метод.
    // Исключения: CurlInvalidOptionException
    void BindCallback(CURLoption option) const
    {
        if (!CurlUtils::IsCallbackOption(option))
            throw CurlInvalidOptionException(option, "callback option needed");

        CURLcode code;
        
        code = curl_easy_setopt(curl_, CurlUtils::GetDataOptionForCallbackOption(option), curl_callback_.get());
        if (code != CURLE_OK)
            throw CurlInvalidOptionException(option, curl_easy_strerror(code));

        code = curl_easy_setopt(curl_, option, CurlCallback::GetMethodPointerForCallbackOption(option));
        if (code != CURLE_OK)
            throw CurlInvalidOptionException(option, curl_easy_strerror(code));
    }

    CURLcode Perform() const noexcept
    {
        return curl_easy_perform(curl_);
    }

    template<class T>
    CURLcode GetInfo(CURLINFO curl_info, T& out_data) const noexcept
    {
        // TODO проеврка маски curl_info & CURLINFO_TYPEMASK ?

        return curl_easy_getinfo(curl_, curl_info, &out_data);
    }

    void Reset() const noexcept
    {
        curl_easy_reset(curl_);
        caller_set_cainfo_ = false;
        verify_peer_ = true;
        ApplyDefaultCaBundle();
        ApplyDefaultTimeouts();
    }

    // False when libcurl returns NULL (allocation failure); the output is then empty.
    bool EscapeUrl(const char* url, std::string& out_escaped_url) const
    {
        out_escaped_url.clear();
        std::unique_ptr<char, decltype(&curl_free)> escaped_url(curl_easy_escape(curl_, url, 0), &curl_free);
        if (!escaped_url)
            return false;
        out_escaped_url.assign(escaped_url.get());
        return true;
    }

    bool UnescapeUrl(const char* url, std::string& out_unescaped_url) const
    {
        out_unescaped_url.clear();
        int outlen = 0;
        std::unique_ptr<char, decltype(&curl_free)> unescaped_url(curl_easy_unescape(curl_, url, 0, &outlen), &curl_free);
        if (!unescaped_url)
            return false;
        out_unescaped_url.assign(unescaped_url.get(), outlen);
        return true;
    }

    CURL* get_handle() const noexcept { return curl_; }
    std::shared_ptr<CurlCallback> get_curl_callback() const noexcept { return curl_callback_; }

private:
    void InitCurl()
    {
        curl_ = curl_easy_init();

        if (curl_ == nullptr)
            throw CurlInitFailtureException();

        // Always bind WriteCallback so auto-buffering of response body works.
        // Without this, curl_get_response_body() returns empty when no Pawn
        // WRITEFUNCTION is set, because libcurl's default writer bypasses our
        // C++ WriteCallback entirely.
        BindCallback(CURLOPT_WRITEFUNCTION);

        ApplyDefaultCaBundle();
        ApplyDefaultTimeouts();
    }

    // libcurl has no total timeout by default, so a call site that forgets one can hold a
    // handle and socket until the nightly restart. A plugin's own setopt replaces these.
    void ApplyDefaultTimeouts() const noexcept
    {
        curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, kDefaultConnectTimeoutSeconds);
        curl_easy_setopt(curl_, CURLOPT_TIMEOUT, kDefaultTimeoutSeconds);
    }

    // A caller's own CAINFO always wins. With verification off the bundle is cleared, so
    // nothing reads it for no purpose (libcurl before 7.87 parsed it on every connect).
    void ApplyDefaultCaBundle() const noexcept
    {
        const char* bundle = DefaultCaBundle();
        if (caller_set_cainfo_ || bundle == nullptr)
            return;
        curl_easy_setopt(curl_, CURLOPT_CAINFO, verify_peer_ ? bundle : nullptr);
    }

    template<class U>
    static long OptionAsLong(U value, std::true_type) noexcept { return static_cast<long>(value); }

    template<class U>
    static long OptionAsLong(U, std::false_type) noexcept { return 1; }

public:
    static constexpr long kDefaultConnectTimeoutSeconds = 10;
    static constexpr long kDefaultTimeoutSeconds = 30;

private:
    CURL* curl_;
    std::shared_ptr<CurlCallback> curl_callback_;
    mutable bool caller_set_cainfo_ = false;
    mutable bool verify_peer_ = true;
};

#endif // _CURL_CLASS_H_
