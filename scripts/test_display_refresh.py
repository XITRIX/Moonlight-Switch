#!/usr/bin/env python3
"""Check the stream frame rate chosen for the display's refresh rate."""

import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

SCENARIOS = r"""
#include "DisplayRefresh.hpp"
#include <cassert>

using namespace DisplayRefresh;

int main() {
    // Docked at 4K60 with 120 fps set: ask for 60 once the display has
    // had its chance to switch.
    assert(streamFps(120, 60) == 60);
    assert(settling(120, 60, 120, 0));
    assert(settling(120, 60, 120, settleMs - 1));
    assert(!settling(120, 60, 120, settleMs));

    // A display already at 120 Hz takes 120 fps without waiting.
    assert(streamFps(120, 120) == 120);
    assert(!settling(120, 120, 120, 0));

    // Nothing was asked above 60 Hz (2160p docked, Switch 1): no wait.
    assert(!settling(120, 60, 60, 0));
    assert(streamFps(120, 60) == 60);

    // Rates the display shows are left alone.
    assert(streamFps(60, 60) == 60);
    assert(streamFps(40, 60) == 40);
    assert(streamFps(30, 120) == 30);
    assert(!settling(60, 60, 120, 0));
    assert(!settling(40, 60, 120, 0));

    // Unknown refresh rate: ask for the setting.
    assert(streamFps(120, 0) == 120);
    assert(!settling(120, 0, 120, 0));
}
"""


def main():
    cxx = shutil.which("c++") or shutil.which("g++")
    if not cxx:
        raise SystemExit("A host C++ compiler is required for display refresh tests")
    with tempfile.TemporaryDirectory() as directory:
        test = Path(directory) / "test.cpp"
        binary = Path(directory) / "test"
        test.write_text(SCENARIOS)
        subprocess.run(
            [cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror",
             "-I", str(ROOT / "app/src/streaming"),
             str(test), "-o", str(binary)],
            check=True,
        )
        subprocess.run([str(binary)], check=True)
    print("display refresh tests passed")


if __name__ == "__main__":
    main()
