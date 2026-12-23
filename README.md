# KTP CURL AMXX

**Version 1.4.2-ktp** - libcurl wrapper module for AMX Mod X with non-blocking async HTTP/FTP support

A fork of [AmxxCurl](https://github.com/Polarhigh/AmxxCurl) modified to work without Metamod by using KTPAMXX's module frame callback API. Provides full libcurl easy interface functionality with SSL support for making HTTP requests, FTP uploads, and other network operations from AMX plugins.

Part of the [KTP Competitive Infrastructure](https://github.com/afraznein).

---

## What's New in v1.4.2-ktp

Idle connections now survive between requests. libcurl's default connection cache
holds twice the number of transfers running at that moment, so on a server that
also sends frequent small requests, a plugin posting every 30 seconds had to
reconnect each time. Over HTTPS each reconnect verifies the certificate chain on the
game thread, and several at once add up in a single frame. The module now keeps up to
32 connections, active and idle together. The first request to a host still pays for a
handshake, and so does one after the server has closed the idle connection. libcurl by
default also never reuses a connection idle for more than 118 seconds, so a sender with
a longer gap handshakes every time, whatever the server's keep-alive is.

Request bodies over 16,383 characters are now sent whole. They used to be cut at that
length without an error, so a JSON receiver rejected them.

## What's New in v1.4.1-ktp

`curl_easy_setopt` now refuses pointer options that are not strings or lists
(`CURLOPT_ERRORBUFFER`, `CURLOPT_STDERR`, `CURLOPT_SHARE`, `CURLOPT_PRIVATE` and the
like) with a native error and -1, instead of handing libcurl a Pawn string where it
expects a buffer, `FILE*` or handle. `curl_easy_getinfo` refuses `CURLINFO_CERTINFO`,
`CURLINFO_TLS_SESSION` and `CURLINFO_TLS_SSL_PTR` the same way. No fleet plugin uses
any of them.

The rare stale-socket recovery no longer stalls the transfer it recovers, the poller
leaves libcurl's timer to libcurl, and the module exports only its `AMXX_*` entry
points (plus C++ runtime template statics) instead of all of OpenSSL, c-ares and zlib.

## What's New in v1.4.0-ktp

The bundled libraries are current again: libcurl 8.23.0, OpenSSL 3.5.10 (LTS),
c-ares 1.34.9 and zlib 1.3.2, replacing libcurl 7.63.0 and OpenSSL 1.1.1a from 2018.
No native or `.inc` change. See [Bundled libraries](#bundled-libraries).

What a plugin can notice: with `CURLOPT_SSL_VERIFYPEER 1`, libcurl now reads and
parses the CA bundle once per process (its CA store cache, 24 h) instead of on every
new connection. On the old stack each verified connect stalled the game thread for
about 8–14 ms; now only the first one after a restart does, and the rest stay
under about 2 ms. This is what makes turning verification back on in the plugins
affordable. That figure covers the bundle only, and was measured one request at a time
to a single host: checking the server's own certificate chain is a separate cost on
every new connection (see 1.4.2-ktp).

The module is now built one way only. `build_deps.sh` rebuilds `deps/` from pinned,
checksummed upstream releases, reproducibly; the old `Dockerfile` /
`docker-build.sh` (which built a different stack) and `premake5.lua` are gone, as
are the Windows `.lib` files, so this repository builds the Linux module only.

1.4.0-ktp includes everything below from 1.3.19-ktp and 1.3.18-ktp, which have not
shipped on their own.

## What's New in v1.3.19-ktp

`curl_easy_perform` now says whether the transfer started: 0 if it did, -1 if the
handle is still in flight, or the `CURLMcode` from adding it. When it is not 0 the
completion callback will not fire. An invalid handle or a missing completion public
stays a native error, as before.
Plugins that ignore the return behave exactly as before.

`curl_easy_cleanup` on a handle still in flight now cancels the transfer: the
connection closes at once and the completion callback never fires. Before, the
transfer ran on to its timeout and then called back for a handle the plugin had
already released.

Every libcurl callback and every native now has an exception boundary, so an
allocation failure inside the module is an aborted transfer or a native error, never
a server crash.

1.3.19-ktp includes everything below from 1.3.18-ktp, which has not shipped on its own.

## What's New in v1.3.18-ktp

HTTPS certificate verification now works by default. The bundled libcurl was built
to look for CA certificates at the Red Hat path `/etc/pki/tls/certs/ca-bundle.crt`,
which Ubuntu and Debian do not have, so every `CURLOPT_SSL_VERIFYPEER 1` request
failed with curl code 77 and plugins had to turn verification off. Every new or reset
handle now gets `CURLOPT_CAINFO` set to the first system bundle that exists
(Debian/Ubuntu, then RHEL/Fedora, openSUSE, Alpine). A plugin that sets its own
`CURLOPT_CAINFO` keeps it. A handle with `CURLOPT_SSL_VERIFYPEER 0` gets no bundle,
because libcurl would otherwise parse the whole file on every new TLS connection for
nothing. The chosen path is printed at load (see [Diagnostics](#diagnostics)).
Plugins that pass `CURLOPT_SSL_VERIFYPEER 0` behave exactly as before, and can drop
that line once this build is live.

Every new or reset handle also gets default timeouts: 10 s to connect and 30 s in
total. libcurl's own default is no total timeout at all, so a call site that forgot
one could hold a handle and its socket until the next restart. A plugin's own
`CURLOPT_CONNECTTIMEOUT` / `CURLOPT_TIMEOUT` (including `0` for none) replaces them.

New native `curl_get_response_truncated(handle)` says whether the captured body was
cut at the 64KB cap. The transfer still ends with `CURLE_OK` either way, so before
this a plugin parsing a large reply could not tell a cut document from a whole one.
A plugin that calls it needs this module or newer; no other `.inc` change.

`tests/run_module_tests.sh` covers all three: the CA checks against real HTTPS hosts,
the timeout defaults against a loopback listener that never answers, and the
truncation flag offline.

See [CHANGELOG.md](CHANGELOG.md) for the full history. Behavior worth knowing
about that arrived in earlier releases is documented as current behavior under
[Features](#features), [API Reference](#api-reference) and
[Diagnostics](#diagnostics) rather than repeated here.

---

## Features

### Core Capabilities

- **Full libcurl easy interface** - All curl_easy_* functions available as natives
- **Non-blocking transfers** - Async HTTP/FTP operations using curl multi + ASIO
- **SSL/TLS support** - HTTPS and FTPS with OpenSSL, verifying certificates against the system CA bundle by default
- **No Metamod dependency** - Runs as pure AMXX module via KTPAMXX

### For Plugin Developers

- **Familiar API** - Same behavior as [libcurl C functions](https://curl.haxx.se/libcurl/c/)
- **Callback support** - Write, read, progress, header, and debug callbacks
- **URL encoding** - Built-in escape/unescape functions
- **slist support** - For custom headers and other list options

### For Server Operators

- **Simple deployment** - Single module, no Metamod setup required
- **Linux i386** - one self-contained `.so`; libcurl, OpenSSL, c-ares and zlib are linked in statically
- **Reliable networking** - Production-tested libcurl library

---

## Installation

### Prerequisites

- **KTPAMXX** - Modified AMX Mod X with module frame callback API
- **NOT compatible** with standard AMX Mod X (module will load but async won't work)

### Step 1: Build Module

There are no published release binaries; build `amxxcurl_ktp_i386.so` as described in [Building from Source](#building-from-source).

### Step 2: Install Module

```bash
cp amxxcurl_ktp_i386.so "<game>/addons/ktpamx/modules/"
```

### Step 3: Enable in modules.ini

Edit `<game>/addons/ktpamx/configs/modules.ini`:
```ini
; KTP CURL module — the bare name is platform-independent;
; KTPAMXX appends the _ktp_i386.so / .dll suffix itself.
amxxcurl
```

### Step 4: Install Include Files

Copy `curl.inc` and `curl_consts.inc` to your scripting include directory:
```bash
cp amx_includes/*.inc "<amxmodx>/scripting/include/"
```

### Step 5: Verify Installation

Check server console on startup:
```
[CURL] Module loaded (extension mode, using frame callbacks)
```

That is the line to expect on KTPAMXX. If you instead see the bare
`[CURL] Module loaded`, the frame-callback API was not found — the module is
loaded but async transfers will never be processed. See [Diagnostics](#diagnostics).

---

## API Reference

All natives mirror the [libcurl C API](https://curl.haxx.se/libcurl/c/) with AMXX-specific adaptations.

### Core Functions

```pawn
// Initialize a curl handle
native CURL:curl_easy_init();

// Perform the transfer (async, calls callback on completion).
// Returns 0 if it started; anything else means the callback will not fire.
native curl_easy_perform(const CURL:handle, const callback[], const data[] = {}, const len = 0);

// Set options
native CURLcode:curl_easy_setopt(const CURL:handle, const CURLoption:option, any:...);

// Get info after transfer
native CURLcode:curl_easy_getinfo(const CURL:handle, const CURLINFO:info, any:...);

// Cleanup handle. On a handle in flight this cancels the transfer, with no callback.
native curl_easy_cleanup(const CURL:handle);

// Reset handle to defaults
native curl_easy_reset(const CURL:handle);
```

### Caller contracts

Three ways a plugin can use this module correctly by the compiler's reckoning and
still be wrong. Each one has shipped to the fleet.

**A `CURLcode` of `CURLE_OK` says nothing about the HTTP status.** It reports that
the transfer completed, so 401, 403, 429 and 500 all arrive looking like success —
a callback that checks only the `CURLcode` logs rejected auth and rate limits as
sends. Always follow up with `curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, ...)`.
Check that call's own return too: on anything other than `CURLE_OK` the out-param is
**not written**, so a freshly declared Pawn local keeps its zero-init value and reads
as a legitimate response code of 0.

**Give every callback its own Pawn function.** A function registered both as a menu
callback and as a curl completion callback can resolve to the wrong forward, because
the registration dedup has matched on plugin plus function name without regard to
parameter types — at which point a menu selection integer is handed to native code
expecting a string pointer. Cheap to avoid, expensive to diagnose.

**Every handle starts with a 10 s connect and 30 s total timeout** (1.3.18-ktp+), and
gets them again after `curl_easy_reset`. Set your own if a transfer legitimately runs
longer, such as a large upload; `CURLOPT_TIMEOUT 0` restores libcurl's no-limit default.

**A header `curl_slist` shared by async transfers cannot be freed.** Freeing one
while an in-flight handle still points at it takes the engine down, so the usual
shape is a list built once at `plugin_init` and deliberately never released. The
consequence to plan for: those header values are then fixed for the process. Re-reading
a config file updates the plugin's own globals while the headers on the wire stay
exactly as they were at init, which looks like the reload silently doing nothing.

### URL Encoding

```pawn
// URL encode a string
native curl_easy_escape(const CURL:handle, const url[], buffer[], const maxlen);

// URL decode a string
native curl_easy_unescape(const CURL:handle, const url[], buffer[], const maxlen);
```

### String Lists

```pawn
// Append to slist (for headers, etc.)
native curl_slist:curl_slist_append(curl_slist:list, string[]);

// Free slist
native curl_slist_free_all(curl_slist:list);
```

### Utility

```pawn
// Get error message for code
native curl_easy_strerror(const CURLcode:code, buffer[], const maxlen);

// Get libcurl version string
native curl_version(buffer[], const maxlen);

// Read the captured response body — no WRITEFUNCTION callback needed.
// Captured up to a 64KB cap; beyond that the body is truncated and a
// [CURL] WARNING is printed.
native curl_get_response_body(const CURL:handle, buffer[], const maxlen);

// true if the captured body was cut at the 64KB cap (the transfer still
// reports CURLE_OK). Cleared when the next transfer starts. 1.3.18-ktp+.
native bool:curl_get_response_truncated(const CURL:handle);
```

### Forms (deprecated)

Both are registered and functional, but carry libcurl's upstream deprecation —
`#pragma deprecated` in `curl.inc`. Prefer building the body yourself.

```pawn
native CURLFORMcode: curl_formadd(&curl_httppost: first, &curl_httppost: last, any: ...);
native curl_formfree(&curl_httppost: first);
```

### Callback Signatures

**Completion callback:**
```pawn
// With user data
public myCallback(CURL:curl, CURLcode:code, data[])

// Without user data
public myCallback(CURL:curl, CURLcode:code)
```

---

## Usage Examples

### HTTP GET Request

```pawn
#include <amxmodx>
#include <curl>

public plugin_init() {
    register_plugin("HTTP Example", "1.0", "KTP")
}

public test_http_get() {
    new CURL:curl = curl_easy_init()

    if (curl) {
        curl_easy_setopt(curl, CURLOPT_URL, "https://example.com/api/data")
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, "write_callback")

        curl_easy_perform(curl, "on_complete")
    }
}

public write_callback(data[], size, nmemb, userdata) {
    // Process received data
    server_print("Received: %s", data)
    return size * nmemb
}

public on_complete(CURL:curl, CURLcode:code) {
    if (code == CURLE_OK) {
        server_print("Request completed successfully")
    } else {
        new error[128]
        curl_easy_strerror(code, error, charsmax(error))
        server_print("Request failed: %s", error)
    }

    curl_easy_cleanup(curl)
}
```

### HTTP POST with JSON

```pawn
// Built once and never freed: an in-flight transfer may still point at it.
new curl_slist:g_jsonHeaders = SList_Empty

public plugin_init() {
    g_jsonHeaders = curl_slist_append(SList_Empty, "Content-Type: application/json")
}

public send_json_post() {
    new CURL:curl = curl_easy_init()

    if (curl) {
        new json[256]
        formatex(json, charsmax(json), "{\"player\": \"TestPlayer\", \"score\": 100}")

        curl_easy_setopt(curl, CURLOPT_URL, "https://api.example.com/scores")
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, g_jsonHeaders)
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, json)

        curl_easy_perform(curl, "on_post_complete")
    }
}
```

### FTP Upload

```pawn
public upload_file_ftp() {
    new CURL:curl = curl_easy_init()

    if (curl) {
        curl_easy_setopt(curl, CURLOPT_URL, "ftp://ftp.example.com/uploads/file.txt")
        curl_easy_setopt(curl, CURLOPT_USERPWD, "username:password")
        curl_easy_setopt(curl, CURLOPT_UPLOAD, 1)
        curl_easy_setopt(curl, CURLOPT_READFUNCTION, "read_callback")

        curl_easy_perform(curl, "on_upload_complete")
    }
}
```

---

## Building from Source

### Prerequisites

- **CMake** >= 3.10
- **GCC** with 32-bit multilib (`sudo apt-get install gcc-multilib g++-multilib`)

### Build

```bash
bash build_linux.sh
```

That is the canonical entry point: it runs `cmake .. && make -j$(nproc)` in a
clean `build/` dir, then auto-stages the module into the local
`KTP DoD Server/serverfiles/` test tree if that tree exists.

To build without staging, do it directly:

```bash
mkdir -p build && cd build && cmake .. && make -j$(nproc)
```

### Build Output

`build/amxxcurl_ktp_i386.so`

### Bundled libraries

The module links these statically from `deps/`. They are produced only by
`build_deps.sh`, which downloads each release, checks its sha256 (each tarball's
upstream signature was also verified when the pin was set), and builds i386 static
libraries:

| Library | Version |
|---------|---------|
| libcurl | 8.23.0 (with c-ares, OpenSSL, zlib; no compiled-in CA path) |
| OpenSSL | 3.5.10 (LTS) |
| c-ares  | 1.34.9 |
| zlib    | 1.3.2 |

```bash
bash build_deps.sh           # rebuild deps/ (commit the result with the pin change)
bash build_deps.sh --check   # rebuild in scratch and compare: DEPS-REPRODUCED / DEPS-DIFFER
```

Run it on a native Linux filesystem (in WSL, a clone under `$HOME`, not `/mnt/`).
The output is byte-identical across runs and checkouts on the same toolchain
(gcc 11.4, Ubuntu 22.04); a different compiler gives working but different bytes.
To upgrade a library, change its version and sha256 at the top of the script, run
it, run `tests/run_module_tests.sh` and `tests/build_harness.sh`, and update this
table.

---

## Architecture

### How Non-Blocking Works

```
┌─────────────────────────────────────────────────┐
│  AMX Plugin                                     │
│  - Calls curl_easy_perform() with callback      │
│  - Continues execution immediately              │
└────────────────┬────────────────────────────────┘
                 │ Native call
                 ↓
┌─────────────────────────────────────────────────┐
│  KTP CURL AMXX Module                           │
│  - Queues transfer with curl_multi              │
│  - ASIO polls for socket activity               │
│  - CurlFrameCallback() called each frame        │
└────────────────┬────────────────────────────────┘
                 │ Frame callback (KTPAMXX API)
                 ↓
┌─────────────────────────────────────────────────┐
│  KTPAMXX                                        │
│  - Calls registered frame callbacks each frame  │
│  - Provides MF_RegModuleFrameFunc() API         │
└────────────────┬────────────────────────────────┘
                 │ On transfer complete
                 ↓
┌─────────────────────────────────────────────────┐
│  AMX Plugin Callback                            │
│  - Receives CURL handle and result code         │
│  - Can query CURLINFO_* for response data       │
└─────────────────────────────────────────────────┘
```

### Key Components

| Component | Purpose |
|-----------|---------|
| `curl_multi_class` | Manages multiple concurrent transfers |
| `asio_poller` | Non-blocking socket polling via ASIO |
| `amx_curl_callback_class` | Bridges libcurl callbacks to AMX forwards |
| `callbacks.cc` | Module lifecycle and frame callback registration |

---

## Compatibility

### Requirements

| Component | Required |
|-----------|----------|
| KTPAMXX | Yes (for frame callback API) |
| Standard AMX Mod X | Partial (module loads, async won't work) |
| Metamod | Not needed |

### Known Limitations

- **Requires KTPAMXX** for proper async operation
- Standard AMX Mod X lacks `MF_RegModuleFrameFunc()` API
- Module gracefully handles missing API but transfers won't process

---

## Diagnostics

Every console line the module emits is prefixed `[CURL]`. Most are informational;
one is not.

### Startup

| Line | Meaning |
|------|---------|
| `[CURL] Module loaded (extension mode, using frame callbacks)` | Expected on KTPAMXX. Async transfers will be processed. |
| `[CURL] Module loaded` | `MF_RegModuleFrameFunc()` was not found. The module loaded, but **nothing drives transfers to completion** — async will not run. |
| `[CURL] Default CA bundle: <path>` | The CA file every handle verifies against unless its plugin sets `CURLOPT_CAINFO`. |
| `[CURL] WARNING: no system CA bundle found; ...` | None of the known bundle paths exists, so HTTPS with `CURLOPT_SSL_VERIFYPEER 1` fails with code 60 (`CURLE_PEER_FAILED_VERIFICATION`; it was 77 before 1.4.0-ktp). A plugin `CURLOPT_CAINFO` naming a missing file still fails with 77. Install the distro's `ca-certificates` package. |

### Warnings

| Line | Action |
|------|--------|
| `WARNING: stale socket_map_ entry for fd N on open — close callback was missed` | **Investigate immediately.** It means libcurl violated its own close-callback contract. It has never fired in the field. Do not silence it. |
| `WARNING: Detach timeout after 5s, forcing cleanup` | A transfer did not wind down during shutdown. Cleanup proceeds; worth noting if it recurs. |
| `WARNING: detach-guard atexit registration failed (N)` | The shutdown guard could not register. Raises the risk of a segfault at process exit. |
| `WARNING: Plugin unloaded during async transfer (AMX ... no longer valid)` | Benign. The completion callback is skipped because its owner is gone. |
| `WARNING: Response body reached NB cap — truncating further data` | Benign. The response exceeded the 64KB `curl_get_response_body` buffer. |
| `WARNING: curl_easy_cleanup called on handle N while transfer is in progress — deferring cleanup` | Benign. Cleanup runs when the transfer finishes. |
| `WARNING: curl_easy_perform called on handle N while a transfer is already in progress — ignoring` | Plugin bug. The call is **refused** (1.3.14+) rather than corrupting the in-flight transfer. |
| `WARNING: curl_easy_reset called on handle N while transfer is in progress — ignoring` | Plugin bug, same contract as above. |

### Transfer timeouts (curl code 28)

A code 28 on a request the plugin fires during map load is almost always the caller's
budget, not the network: the map-load stall on a busy host can outlast a short
per-request timeout on its own, and the request that trips it is usually one a plugin
re-fires on every map. It is cosmetic where the payload does not matter — hosts have
logged bursts of these on days with no player traffic at all.

**Raise the caller's latch, not the timeout.** A longer timeout buries the one signal
that distinguishes a slow host from a hung transfer, and this class of 28 is the
cheapest evidence there is that a host's map-load stall is growing.

### Fatal

`[CURL] FATAL ERROR caught at asio-poll boundary` / `at C-callback boundary` — an
exception reached a C callback boundary and was contained there. Escaping it would
unwind through C and take the server down, so this line means the crash was
prevented, not that it happened. Report it.

---

## Version History

See [CHANGELOG.md](CHANGELOG.md) for full version history.

---

## Related Projects

### KTP Competitive Infrastructure

**Engine Layer:**
- **[KTP-ReHLDS](https://github.com/afraznein/KTP-ReHLDS)** - Modified ReHLDS engine
- **[KTP-ReAPI](https://github.com/afraznein/KTP-ReAPI)** - ReAPI without Metamod

**Module Layer:**
- **[KTPAMXX](https://github.com/afraznein/KTPAMXX)** - AMX Mod X with frame callbacks
- **[KTP CURL AMXX](https://github.com/afraznein/KTPAmxxCurl)** - This project

**Plugin Layer:**
- **[KTP Cvar Checker](https://github.com/afraznein/KTPCvarChecker)** - Uses curl for Discord webhooks
- **[KTP Match Handler](https://github.com/afraznein/KTPMatchHandler)** - Match management

### Upstream

- **[AmxxCurl](https://github.com/Polarhigh/AmxxCurl)** - Original project by Polarhigh
- **[libcurl](https://curl.haxx.se/libcurl/)** - Underlying HTTP library
- **[AMX Mod X](https://github.com/alliedmodders/amxmodx)** - Plugin platform

---

## License

**MIT License**

Based on [AmxxCurl](https://github.com/Polarhigh/AmxxCurl) by Igor Minin (Polarhigh).

See [LICENSE.txt](LICENSE.txt) for full text.

---

## Credits

**KTP Fork:**
- **Nein_** ([@afraznein](https://github.com/afraznein)) - KTPAMXX integration, Metamod removal

**Upstream AmxxCurl:**
- **Polarhigh** (Igor Minin) - Original module development
- **libcurl Team** - HTTP library
- **ASIO** - Async I/O library

---

## Links

- **Repository**: https://github.com/afraznein/KTPAmxxCurl
- **Upstream**: https://github.com/Polarhigh/AmxxCurl
- **Issues**: https://github.com/afraznein/KTPAmxxCurl/issues
- **libcurl Docs**: https://curl.haxx.se/libcurl/c/
