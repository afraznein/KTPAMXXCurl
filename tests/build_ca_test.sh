#!/bin/bash
# Build + run tests/test_default_ca_bundle.cc against the vendored libcurl.
# Needs outbound HTTPS. Optional args: <trusted https url> <untrusted https url>.
# Builds into a verified scratch dir; never touches build/ or the staging tree.
set -u

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO" || exit 1

OUT="$(mktemp -d)" || exit 1
[ -n "$OUT" ] && [ -d "$OUT" ] || { echo "scratch dir not created"; exit 1; }

g++ -m32 -std=c++14 -O1 -g \
    -Isrc -Ideps/curl/include \
    -DCURL_STATICLIB \
    tests/test_default_ca_bundle.cc \
    src/curl_utils_class.cc \
    -Wl,--start-group \
      deps/curl/lib/libcurl.a \
      deps/openssl/lib/libssl.a \
      deps/openssl/lib/libcrypto.a \
      deps/zlib/lib/libz.a \
      deps/cares/lib/libcares.a \
    -Wl,--end-group \
    -lpthread -ldl \
    -o "$OUT/ca_test"
rc=$?
if [ $rc -ne 0 ]; then
    echo "BUILD FAILED (rc=$rc)"
    rm -rf "$OUT"
    exit $rc
fi

"$OUT/ca_test" "$@"
run_rc=$?
rm -rf "$OUT"
if [ $run_rc -eq 0 ]; then echo "[KTP-CA-TEST] GREEN"; else echo "[KTP-CA-TEST] NOT GREEN (rc=$run_rc)"; fi
exit $run_rc
