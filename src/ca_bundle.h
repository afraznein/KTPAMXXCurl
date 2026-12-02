#ifndef _CA_BUNDLE_H_
#define _CA_BUNDLE_H_

#ifndef _WIN32
#include <unistd.h>
#endif

// The vendored libcurl was built with a Red Hat CA path, which Ubuntu does not have,
// so without this every certificate check fails. Debian/Ubuntu first: that is the fleet.
inline const char* DefaultCaBundle() noexcept
{
#ifdef _WIN32
    return nullptr;
#else
    static const char* const resolved = []() noexcept -> const char* {
        static const char* const candidates[] = {
            "/etc/ssl/certs/ca-certificates.crt",   // Debian, Ubuntu
            "/etc/pki/tls/certs/ca-bundle.crt",     // RHEL, Fedora
            "/etc/ssl/ca-bundle.pem",               // openSUSE
            "/etc/ssl/cert.pem",                    // Alpine
        };
        for (const char* path : candidates)
        {
            if (access(path, R_OK) == 0)
                return path;
        }
        return nullptr;
    }();
    return resolved;
#endif
}

#endif // _CA_BUNDLE_H_
