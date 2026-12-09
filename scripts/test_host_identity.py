#!/usr/bin/env python3
"""Check that the placeholder MAC Sunshine sends before pairing is not an identity.

Sunshine answers serverinfo over HTTP with 00:00:00:00:00:00, so a host added
before pairing is saved with it and only reports its real MAC once paired.
Host matching, add_host and the host key are extracted from the sources.
"""

import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

PRELUDE = r"""
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <string>
#include <vector>

struct App {
    std::string name;
    int app_id;
};
"""

SCENARIOS = r"""
static std::vector<Host> m_hosts;
static void save() {}

static Host host(const std::string& address, const std::string& mac) {
    Host value;
    value.address = address;
    value.mac = mac;
    return value;
}

int main() {
    const std::string zero = "00:00:00:00:00:00";
    const std::string real = "9c:6b:00:00:00:01";

    assert(!is_known_mac(""));
    assert(!is_known_mac(zero));
    assert(is_known_mac(real));

    // Paired before, re-added once the host reports its real MAC.
    add_host(host("10.0.0.2", zero));
    add_host(host("10.0.0.2", real));
    assert(m_hosts.size() == 1);
    assert(m_hosts[0].mac == real);

    // An unpaired answer does not wipe a MAC we already know.
    add_host(host("10.0.0.2", zero));
    assert(m_hosts.size() == 1);
    assert(m_hosts[0].mac == real);

    // Two unpaired hosts are two hosts.
    add_host(host("10.0.0.3", zero));
    add_host(host("10.0.0.4", zero));
    assert(m_hosts.size() == 3);
    assert(m_hosts[1].address == "10.0.0.3");
    assert(m_hosts[2].address == "10.0.0.4");
    assert(host_key(m_hosts[1]) != host_key(m_hosts[2]));

    // A real MAC still identifies a host that moved.
    add_host(host("10.0.0.9", real));
    assert(m_hosts.size() == 3);
    assert(m_hosts[0].address == "10.0.0.9");
    assert(host_key(m_hosts[0]) == "mac:" + real);
}
"""


def block(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end] + "\n"


def main():
    cxx = shutil.which("c++") or shutil.which("g++")
    if not cxx:
        raise SystemExit("A host C++ compiler is required for host identity tests")
    header = (ROOT / "app/src/utils/Settings.hpp").read_text()
    settings = (ROOT / "app/src/utils/Settings.cpp").read_text()
    client = (ROOT / "app/src/streaming/GameStreamClient.cpp").read_text()
    code = (
        header[header.index("struct Host {"):header.index("class Settings")]
        + block(settings, "Host* find_host(std::vector<Host>& hosts")
        + block(settings, "void merge_host(")
        + block(client, "std::string host_key(")
    )
    add_host = block(settings, "void Settings::add_host(").replace("Settings::", "")
    with tempfile.TemporaryDirectory(prefix="moonlight-hosts-") as name:
        tmp = Path(name)
        test = tmp / "test.cpp"
        marker = "int main() {"
        scenarios = SCENARIOS.replace(marker, add_host + marker)
        test.write_text(PRELUDE + code + scenarios)
        binary = tmp / "test.exe"
        subprocess.run(
            [cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", str(test), "-o", str(binary)],
            check=True,
        )
        subprocess.run([str(binary)], check=True)
    print("Host identity: placeholder MAC ignored, re-added hosts merged, unpaired hosts kept apart")


if __name__ == "__main__":
    main()
