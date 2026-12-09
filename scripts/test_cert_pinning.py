#!/usr/bin/env python3
"""Run the production certificate pinning paths against a fake curl.

http_request, load_server_status and connect_to_addresses_sync are
extracted from the sources and built with stubs, so this checks how the
pin result is handled, not the TLS backend itself.
"""

import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

PRELUDE = r"""
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "errors.h"

namespace brls { struct Logger {
    template <typename... A> static void info(A&&...) {}
    template <typename... A> static void warning(A&&...) {}
    template <typename... A> static void error(A&&...) {}
}; }

struct Data {
    Data() = default;
    Data(char*, size_t) {}
};

enum HTTPRequestTimeout : long { HTTPRequestTimeoutLow = 1 };
int http_request(const std::string& url, Data* data, HTTPRequestTimeout timeout,
                 const std::atomic_bool* cancelled = nullptr,
                 const std::string& pinned_key = "");

struct HTTP_DATA {
    char* memory;
    size_t size;
};

static std::string lastError;
void gs_set_error(const std::string& error) { lastError = error; }
const std::string& gs_error() { return lastError; }

typedef void CURL;
typedef long long curl_off_t;
enum CURLcode {
    CURLE_OK = 0,
    CURLE_NOT_BUILT_IN = 4,
    CURLE_OPERATION_TIMEDOUT = 28,
    CURLE_ABORTED_BY_CALLBACK = 42,
    CURLE_SSL_PINNEDPUBKEYNOTMATCH = 90,
};
enum CURLoption {
    CURLOPT_WRITEDATA, CURLOPT_URL, CURLOPT_TIMEOUT, CURLOPT_XFERINFOFUNCTION,
    CURLOPT_XFERINFODATA, CURLOPT_NOPROGRESS, CURLOPT_PINNEDPUBLICKEY,
};

static CURLcode pinResult = CURLE_OK;
static CURLcode performResult = CURLE_OK;
static int performs = 0;
static std::string pinned;
static int curlFrees = 0;

CURLcode curl_easy_setopt(CURL*, CURLoption option, ...) {
    if (option != CURLOPT_PINNEDPUBLICKEY)
        return CURLE_OK;
    va_list args;
    va_start(args, option);
    pinned = va_arg(args, const char*);
    va_end(args);
    return pinResult;
}
CURLcode curl_easy_perform(CURL*) { performs++; return performResult; }
const char* curl_easy_strerror(CURLcode) { return "curl error"; }
static int curlHandle;
CURL* makeCurl() { return &curlHandle; }
void freeCurl(CURL*) { curlFrees++; }

static int reset(CURLcode pin, CURLcode perform) {
    pinResult = pin;
    performResult = perform;
    performs = 0;
    curlFrees = 0;
    pinned.clear();
    return 0;
}
"""

SERVER = r"""
#define MAX_SUPPORTED_GFE_VERSION 7
#define MIN_SUPPORTED_GFE_VERSION 3
struct SERVER_DATA {
    int httpsPort = 47984;
    int serverMajorVersion = 7;
};
typedef SERVER_DATA* PSERVER_DATA;
static std::vector<int> serverinfoResults;
static std::vector<bool> serverinfoHttps;
static int load_serverinfo(PSERVER_DATA, bool https) {
    serverinfoHttps.push_back(https);
    int ret = serverinfoResults.front();
    serverinfoResults.erase(serverinfoResults.begin());
    return ret;
}

static std::vector<int> initResults;
static std::vector<std::string> initCerts;
int gs_init(SERVER_DATA*, const std::string address, const std::string& cert) {
    initCerts.push_back(cert);
    int ret = initResults.front();
    initResults.erase(initResults.begin());
    gs_set_error("failed " + address);
    return ret;
}
"""

SCENARIOS = r"""
int main() {
    Data data;

    reset(CURLE_OK, CURLE_OK);
    assert(http_request("https://host", &data, HTTPRequestTimeoutLow) == GS_OK);
    assert(pinned.empty() && performs == 1);

    reset(CURLE_OK, CURLE_OK);
    assert(http_request("https://host", &data, HTTPRequestTimeoutLow, nullptr,
                        "sha256//key") == GS_OK);
    assert(pinned == "sha256//key" && performs == 1);

    reset(CURLE_OK, CURLE_SSL_PINNEDPUBKEYNOTMATCH);
    assert(http_request("https://host", &data, HTTPRequestTimeoutLow, nullptr,
                        "sha256//key") == GS_CERT_MISMATCH);

    // A backend that can't pin must not send the request unpinned
    reset(CURLE_NOT_BUILT_IN, CURLE_OK);
    assert(http_request("https://host", &data, HTTPRequestTimeoutLow, nullptr,
                        "sha256//key") == GS_CERT_UNCHECKED);
    assert(performs == 0 && curlFrees == 1);

    // Without a pin the option is never set, so any backend works
    reset(CURLE_NOT_BUILT_IN, CURLE_OK);
    assert(http_request("https://host", &data, HTTPRequestTimeoutLow) == GS_OK);

    SERVER_DATA server;
    for (int failure : {GS_CERT_MISMATCH, GS_CERT_UNCHECKED}) {
        serverinfoResults = {failure, GS_OK};
        serverinfoHttps.clear();
        assert(load_server_status(&server) == failure);
        assert(serverinfoHttps == std::vector<bool>{true});
    }
    serverinfoResults = {GS_IO_ERROR, GS_OK};
    serverinfoHttps.clear();
    assert(load_server_status(&server) == GS_OK);
    assert((serverinfoHttps == std::vector<bool>{true, false}));

    std::string address, error;
    SERVER_DATA connected;
    for (int failure : {GS_CERT_MISMATCH, GS_CERT_UNCHECKED}) {
        initResults = {failure, GS_IO_ERROR};
        initCerts.clear();
        assert(connect_to_addresses_sync({"local", "remote"}, "cert", address,
                                         connected, error) == failure);
        assert(error == "failed local");
        assert((initCerts == std::vector<std::string>{"cert", "cert"}));
    }
}
"""


def method(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def main():
    cxx = shutil.which("c++") or shutil.which("g++")
    if not cxx:
        raise SystemExit("A host C++ compiler is required for pinning tests")
    gamestream = ROOT / "app/src/libgamestream"
    http = (gamestream / "http.cpp").read_text()
    client = (gamestream / "client.cpp").read_text()
    streaming = (ROOT / "app/src/streaming/GameStreamClient.cpp").read_text()
    code = "\n".join([
        method(http, "static int _cancel_curl("),
        method(http, "int http_request("),
        SERVER,
        method(client, "static int load_server_status("),
        method(streaming, "int connect_to_addresses_sync("),
    ])
    with tempfile.TemporaryDirectory(prefix="moonlight-pinning-") as name:
        tmp = Path(name)
        test = tmp / "test.cpp"
        test.write_text(PRELUDE + code + SCENARIOS)
        binary = tmp / "test.exe"
        subprocess.run(
            [cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror",
             "-Wno-unused-function", "-I", str(gamestream), str(test),
             "-o", str(binary)],
            check=True,
        )
        subprocess.run([str(binary)], check=True)
    print("Pinning: mismatch and unpinnable backends refused, no HTTP fallback")


if __name__ == "__main__":
    main()
