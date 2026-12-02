#!/bin/bash
# Rebuilds the vendored i386 static libraries under deps/ (zlib, OpenSSL, c-ares,
# libcurl and the libcurl headers) from pinned, sha256-checked upstream releases.
#
# This is the ONLY way the files in deps/{zlib,openssl,cares,curl} are produced.
# Commit its output together with any change to the pins below, and record the
# versions in README.md § Bundled libraries.
#
#   bash build_deps.sh            build and install into deps/
#   bash build_deps.sh --check    build into a scratch dir and compare with deps/:
#                                 prints DEPS-REPRODUCED or DEPS-DIFFER, changes nothing
#
# Needs: gcc/g++ multilib (-m32), make, perl, curl, xz. Run from WSL or Linux on
# a native filesystem, never on a /mnt/ drive (OpenSSL's build is slow there).
# KTP_DEPS_SRC=<dir> reuses downloaded tarballs instead of fetching them.
#
# Reproducible: fixed work and install paths, SOURCE_DATE_EPOCH, -ffile-prefix-map
# and deterministic archives, so two runs from different checkouts produce
# byte-identical .a files on the same toolchain (gcc 11.4, Ubuntu 22.04).
set -euo pipefail

ZLIB_VER=1.3.2
ZLIB_SHA256=bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16
ZLIB_URL=https://zlib.net/fossils/zlib-${ZLIB_VER}.tar.gz

OPENSSL_VER=3.5.10
OPENSSL_SHA256=809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03
OPENSSL_URL=https://github.com/openssl/openssl/releases/download/openssl-${OPENSSL_VER}/openssl-${OPENSSL_VER}.tar.gz

CARES_VER=1.34.9
CARES_SHA256=9364b70a12eb59a06830fb488d9357f90100dff0d98b23ea3593a183d43e6f2f
CARES_URL=https://github.com/c-ares/c-ares/releases/download/v${CARES_VER}/c-ares-${CARES_VER}.tar.gz

CURL_VER=8.23.0
CURL_SHA256=8dadd7d2536a314f982ad05a651b713f426bf7d02cc2c76cffb9796f2218e6c5
CURL_URL=https://curl.se/download/curl-${CURL_VER}.tar.xz

MODE=install
[ "${1:-}" = "--check" ] && MODE=check

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
case "$REPO" in /mnt/*) echo "Refusing to build on a /mnt/ path: clone to a native filesystem first."; exit 2;; esac

# A FIXED work path: OpenSSL embeds its full compiler command line (this path
# included, via -ffile-prefix-map) in libcrypto, so a random one breaks reproducibility.
WORK=/tmp/ktp-build-deps
rm -rf "$WORK"
mkdir "$WORK" || { echo "could not create $WORK"; exit 2; }
trap 'rm -rf /tmp/ktp-build-deps' EXIT
SRC="${KTP_DEPS_SRC:-$WORK/src}"
mkdir -p "$SRC" "$WORK/build"

# The prefix is baked into OpenSSL (ENGINESDIR/MODULESDIR), so it is fixed and the
# real files go to DESTDIR. Nothing ever installs to it on a game server.
PREFIX=/usr/local/ktp-deps
STAGE="$WORK/stage"
P="$STAGE$PREFIX"

export SOURCE_DATE_EPOCH=1764547200   # 2025-12-01T00:00:00Z
export LC_ALL=C TZ=UTC
export ZERO_AR_DATE=1
BASE_CFLAGS="-m32 -O2 -fPIC -ffile-prefix-map=$WORK=/ktp-deps"

fetch() {  # url sha256 file
    local url="$1" sum="$2" file="$SRC/$3"
    [ -f "$file" ] || curl -fsSL --retry 3 -o "$file" "$url"
    echo "$sum  $file" | sha256sum -c --quiet - || { echo "SHA256 MISMATCH: $file"; exit 2; }
}

fetch "$ZLIB_URL"    "$ZLIB_SHA256"    "zlib-$ZLIB_VER.tar.gz"
fetch "$OPENSSL_URL" "$OPENSSL_SHA256" "openssl-$OPENSSL_VER.tar.gz"
fetch "$CARES_URL"   "$CARES_SHA256"   "c-ares-$CARES_VER.tar.gz"
fetch "$CURL_URL"    "$CURL_SHA256"    "curl-$CURL_VER.tar.xz"

cd "$WORK/build"
for f in "$SRC"/zlib-$ZLIB_VER.tar.gz "$SRC"/openssl-$OPENSSL_VER.tar.gz "$SRC"/c-ares-$CARES_VER.tar.gz "$SRC"/curl-$CURL_VER.tar.xz; do
    tar xf "$f"
done
JOBS=$(nproc)

echo "== zlib $ZLIB_VER"
( cd zlib-$ZLIB_VER
  CFLAGS="$BASE_CFLAGS" ./configure --static --prefix=$PREFIX >/dev/null
  make -j"$JOBS" libz.a >/dev/null
  make install DESTDIR="$STAGE" >/dev/null )

echo "== OpenSSL $OPENSSL_VER"
# no-dso/no-async: nothing here loads engines at run time or needs fibers.
# --openssldir is Ubuntu's own; libcurl is built not to auto-load its openssl.cnf.
( cd openssl-$OPENSSL_VER
  ./Configure linux-x86 no-shared no-dso no-async no-tests no-docs \
      --prefix=$PREFIX --libdir=lib --openssldir=/usr/lib/ssl \
      $BASE_CFLAGS -Wa,--noexecstack >/dev/null
  make -j"$JOBS" build_libs >/dev/null
  make install_dev DESTDIR="$STAGE" >/dev/null )

echo "== c-ares $CARES_VER"
( cd c-ares-$CARES_VER
  CFLAGS="$BASE_CFLAGS" ./configure --host=i686-pc-linux-gnu --prefix=$PREFIX \
      --disable-shared --enable-static --disable-tests >/dev/null
  make -j"$JOBS" >/dev/null
  make install DESTDIR="$STAGE" >/dev/null )

echo "== curl $CURL_VER"
# No CA bundle or path compiled in: the module chooses the bundle at run time
# (src/ca_bundle.h), so the library carries no host path of its own.
( cd curl-$CURL_VER
  CFLAGS="$BASE_CFLAGS" CPPFLAGS="-I$P/include" LDFLAGS="-m32 -L$P/lib" LIBS="-ldl -lpthread" \
  PKG_CONFIG_PATH="$P/lib/pkgconfig" PKG_CONFIG_SYSROOT_DIR="$STAGE" \
  ./configure --host=i686-pc-linux-gnu --prefix=$PREFIX \
      --disable-shared --enable-static --disable-dependency-tracking \
      --with-openssl="$P" --with-zlib="$P" --enable-ares="$P" \
      --without-ca-bundle --without-ca-path --without-ca-fallback \
      --disable-openssl-auto-load-config \
      --disable-ldap --disable-ldaps --disable-manual --disable-docs \
      --without-libpsl --without-brotli --without-zstd --without-libidn2 \
      --without-nghttp2 --without-nghttp3 --without-ngtcp2 \
      --without-librtmp --without-libssh2 --without-libssh --without-libgsasl >/dev/null
  make -j"$JOBS" -C lib libcurl.la >/dev/null
  make -C lib install-libLTLIBRARIES DESTDIR="$STAGE" >/dev/null
  make -C include install DESTDIR="$STAGE" >/dev/null )

OUT="$WORK/out"
mkdir -p "$OUT"/{zlib,openssl,cares,curl}/lib "$OUT/curl/include"
cp "$P/lib/libz.a"                     "$OUT/zlib/lib/"
cp "$P/lib/libssl.a" "$P/lib/libcrypto.a" "$OUT/openssl/lib/"
cp "$P/lib/libcares.a"                 "$OUT/cares/lib/"
cp "$P/lib/libcurl.a"                  "$OUT/curl/lib/"
cp -r "$P/include/curl"                "$OUT/curl/include/"

# Deterministic archive members (zero timestamps, uids and modes).
for a in "$OUT"/*/lib/*.a; do
    objcopy --enable-deterministic-archives "$a"
done

LIST="zlib/lib/libz.a openssl/lib/libssl.a openssl/lib/libcrypto.a cares/lib/libcares.a curl/lib/libcurl.a"

if [ "$MODE" = check ]; then
    differ=0
    for f in $LIST; do
        a=$(sha256sum < "$OUT/$f" | cut -c1-64); b=$(sha256sum < "$REPO/deps/$f" | cut -c1-64)
        printf '%-26s %s %s\n' "$f" "$a" "$([ "$a" = "$b" ] && echo same || echo DIFFERS)"
        [ "$a" = "$b" ] || differ=1
    done
    diff -r "$OUT/curl/include/curl" "$REPO/deps/curl/include/curl" >/dev/null || { echo "curl headers DIFFER"; differ=1; }
    [ $differ -eq 0 ] && echo "DEPS-REPRODUCED" || echo "DEPS-DIFFER"
    exit $differ
fi

for d in zlib openssl cares; do
    rm -rf "$REPO/deps/$d/lib"; cp -r "$OUT/$d/lib" "$REPO/deps/$d/lib"
done
rm -rf "$REPO/deps/curl/lib" "$REPO/deps/curl/include"
cp -r "$OUT/curl/lib" "$OUT/curl/include" "$REPO/deps/curl/"

for f in $LIST; do printf '%s  deps/%s\n' "$(sha256sum < "$REPO/deps/$f" | cut -c1-64)" "$f"; done
echo "[KTP-DEPS] OK: zlib $ZLIB_VER, OpenSSL $OPENSSL_VER, c-ares $CARES_VER, curl $CURL_VER"
