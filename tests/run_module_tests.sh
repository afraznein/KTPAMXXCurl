#!/bin/bash
# Build + run the module-level tests against the vendored libcurl:
#   test_response_truncated   offline, instant
#   test_default_timeouts     offline, ~30 s (waits out the default total timeout)
#   test_callback_boundary    offline, instant
#   test_cleanup_cancels      offline, ~10 s (loopback listener that never answers)
#   test_stale_socket_reuse   offline, instant (plants a stale socket_map_ entry)
#   test_pointer_options      offline, instant
#   test_ca_cache             needs outbound HTTPS: the CA bundle is read once, not per connect
#   test_default_ca_bundle    needs outbound HTTPS; optional args are passed to it:
#                             <trusted https url> <untrusted https url>
# Builds into a verified scratch dir; never touches build/ or the staging tree.
# Gate on the last line, not the exit code, when piping.
set -u

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO" || exit 1

OUT="$(mktemp -d)" || exit 1
[ -n "$OUT" ] && [ -d "$OUT" ] || { echo "scratch dir not created"; exit 1; }

CXXFLAGS=(-m32 -std=c++14 -O1 -g
    -Isrc -Ideps/curl/include
    -Ideps/halflife/common -Ideps/halflife/dlls -Ideps/halflife/engine
    -Ideps/halflife/public -Ideps/metamod
    -DCURL_STATICLIB)
LIBS=(-Wl,--start-group
    deps/curl/lib/libcurl.a deps/openssl/lib/libssl.a deps/openssl/lib/libcrypto.a
    deps/zlib/lib/libz.a deps/cares/lib/libcares.a
    -Wl,--end-group -lpthread -ldl)

build() {
    local name="$1"; shift
    if ! g++ "${CXXFLAGS[@]}" "tests/$name.cc" "$@" "${LIBS[@]}" -o "$OUT/$name" 2>"$OUT/$name.log"; then
        grep -v ' warning: ' "$OUT/$name.log"
        echo "BUILD FAILED: $name"
        return 1
    fi
}

failed=0
build test_response_truncated src/amx_curl_callback_class.cc src/curl_utils_class.cc || failed=1
build test_default_timeouts src/curl_utils_class.cc || failed=1
build test_default_ca_bundle src/curl_utils_class.cc || failed=1
build test_callback_boundary || failed=1
build test_ca_cache -Ideps/asio -DASIO_STANDALONE \
    tests/harness_stubs.cc src/curl_multi_class.cc src/asio_poller.cc src/curl_utils_class.cc || failed=1
build test_cleanup_cancels -Ideps/asio -DASIO_STANDALONE \
    src/amx_curl_callback_class.cc src/curl_multi_class.cc src/asio_poller.cc src/curl_utils_class.cc || failed=1
build test_stale_socket_reuse -Ideps/asio -DASIO_STANDALONE     src/curl_multi_class.cc src/asio_poller.cc src/curl_utils_class.cc || failed=1
build test_pointer_options src/curl_utils_class.cc || failed=1

if [ $failed -eq 0 ]; then
    "$OUT/test_response_truncated" || failed=1
    "$OUT/test_default_timeouts" || failed=1
    "$OUT/test_callback_boundary" || failed=1
    "$OUT/test_cleanup_cancels" || failed=1
    "$OUT/test_stale_socket_reuse" || failed=1
    "$OUT/test_pointer_options" || failed=1
    "$OUT/test_ca_cache" || failed=1
    "$OUT/test_default_ca_bundle" "$@" || failed=1
fi

rm -rf "$OUT"
if [ $failed -eq 0 ]; then echo "[KTP-MODULE-TESTS] GREEN"; else echo "[KTP-MODULE-TESTS] NOT GREEN"; fi
exit $failed
