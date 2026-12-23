#!/bin/bash
# Build + run the module-level tests against the vendored libcurl.
#
#   run_module_tests.sh [--offline | --online] [<trusted https url> <untrusted https url>]
#
# No flag runs both sets. CI gates on --offline; --online needs outbound HTTPS.
#
# Offline:
#   test_response_truncated   instant
#   test_default_timeouts     ~60 s (waits out the default total timeout twice)
#   test_callback_boundary    instant
#   test_long_post_body       instant (loopback server that counts the body)
#   test_cleanup_cancels      ~10 s (loopback listener that never answers)
#   test_stale_socket_reuse   instant (plants a stale socket_map_ entry)
#   test_pointer_options      instant
#   test_idle_connection_reuse ~8 s (local TLS server; needs python3 and openssl)
# Online:
#   test_ca_cache             the CA bundle is read once, not per connect
#   test_default_ca_bundle    the optional URL args are passed to it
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

RUN_OFFLINE=1
RUN_ONLINE=1
case "${1:-}" in
    --offline) RUN_ONLINE=0; shift ;;
    --online)  RUN_OFFLINE=0; shift ;;
    --*)       echo "unknown option: $1"; rm -rf "$OUT"; exit 2 ;;
esac

failed=0
if [ $RUN_OFFLINE -eq 1 ]; then
    build test_response_truncated src/amx_curl_callback_class.cc src/curl_utils_class.cc || failed=1
    build test_default_timeouts src/curl_utils_class.cc || failed=1
    build test_callback_boundary || failed=1
    build test_long_post_body -Ideps/asio -DASIO_STANDALONE \
        src/curl_natives.cc src/amx_curl_callback_class.cc src/curl_multi_class.cc src/asio_poller.cc src/curl_utils_class.cc || failed=1
    build test_cleanup_cancels -Ideps/asio -DASIO_STANDALONE \
        src/amx_curl_callback_class.cc src/curl_multi_class.cc src/asio_poller.cc src/curl_utils_class.cc || failed=1
    build test_stale_socket_reuse -Ideps/asio -DASIO_STANDALONE \
        src/curl_multi_class.cc src/asio_poller.cc src/curl_utils_class.cc || failed=1
    build test_pointer_options src/curl_utils_class.cc || failed=1
    build test_idle_connection_reuse -Ideps/asio -DASIO_STANDALONE \
        tests/harness_stubs.cc src/curl_multi_class.cc src/asio_poller.cc src/curl_utils_class.cc || failed=1
fi
if [ $RUN_ONLINE -eq 1 ]; then
    build test_default_ca_bundle src/curl_utils_class.cc || failed=1
    build test_ca_cache -Ideps/asio -DASIO_STANDALONE \
        tests/harness_stubs.cc src/curl_multi_class.cc src/asio_poller.cc src/curl_utils_class.cc || failed=1
fi

if [ $failed -eq 0 ] && [ $RUN_OFFLINE -eq 1 ]; then
    "$OUT/test_response_truncated" || failed=1
    "$OUT/test_default_timeouts" || failed=1
    "$OUT/test_callback_boundary" || failed=1
    "$OUT/test_long_post_body" || failed=1
    "$OUT/test_cleanup_cancels" || failed=1
    "$OUT/test_stale_socket_reuse" || failed=1
    "$OUT/test_pointer_options" || failed=1
    python3 tests/keepalive_server.py "$OUT/test_idle_connection_reuse" || failed=1
fi
if [ $failed -eq 0 ] && [ $RUN_ONLINE -eq 1 ]; then
    "$OUT/test_ca_cache" || failed=1
    "$OUT/test_default_ca_bundle" "$@" || failed=1
fi

rm -rf "$OUT"
if [ $failed -eq 0 ]; then echo "[KTP-MODULE-TESTS] GREEN"; else echo "[KTP-MODULE-TESTS] NOT GREEN"; fi
exit $failed
