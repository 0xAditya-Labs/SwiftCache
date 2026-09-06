#!/usr/bin/env bash
# =============================================================================
# SwiftCache — Environment Pre-flight Check
# Run this BEFORE build.sh, especially on a fresh Ubuntu or WSL install.
# It checks that every tool needed to build AND benchmark is present.
# =============================================================================
set -euo pipefail

fail=0

# Helper: check if a command exists. If not, print install instructions.
check() {
    local cmd="$1"
    local apt_pkg="$2"
    local hint="${3:-}"  # optional extra hint shown after the install line

    if ! command -v "$cmd" &> /dev/null; then
        echo "MISSING: $cmd — install with: sudo apt install $apt_pkg"
        [ -n "$hint" ] && echo "         $hint"
        fail=1
    else
        echo "OK: $cmd found ($($cmd --version 2>&1 | head -n1))"
    fi
}

echo ""
echo "========================================="
echo " SwiftCache — Environment Pre-flight Check"
echo "========================================="
echo ""

# ── 1. Platform check ──────────────────────────────────────────────────────
echo "[ Platform ]"
if grep -qi microsoft /proc/version 2>/dev/null; then
    echo "OK: Running inside WSL (Linux kernel confirmed)"
elif [ "$(uname)" = "Linux" ]; then
    echo "OK: Running on native Linux"
else
    echo "WARNING: Not running on Linux/WSL."
    echo "         POSIX sockets and epoll will not compile natively on Windows."
    echo "         See README > Prerequisites."
    fail=1
fi
echo ""

# ── 2. C++ build tools (required for the cache server) ──────────────────────
echo "[ C++ Build Tools — required for: swiftcache_server, swiftcache_bench ]"
echo "  C++ standard used: C++17 (set in CMakeLists.txt via CMAKE_CXX_STANDARD=17)"
check g++   build-essential
check cmake cmake "Minimum version: 3.16"
check git   git
echo ""

# ── 3. Python tools (required for benchmark graph generation) ───────────────
echo "[ Python Tools — required for: results/graphs/plot_results.py ]"
echo "  Python version used: Python 3.8+ (f-strings, dataclasses, typing)"
echo ""

# python3 — check version is >= 3.8
if ! command -v python3 &> /dev/null; then
    echo "MISSING: python3 — install with: sudo apt install python3"
    echo "         (Python 3.8 or newer required)"
    fail=1
else
    PY_VERSION=$(python3 -c "import sys; print(f'{sys.version_info.major}.{sys.version_info.minor}')")
    PY_MAJOR=$(python3 -c "import sys; print(sys.version_info.major)")
    PY_MINOR=$(python3 -c "import sys; print(sys.version_info.minor)")
    if [ "$PY_MAJOR" -lt 3 ] || { [ "$PY_MAJOR" -eq 3 ] && [ "$PY_MINOR" -lt 8 ]; }; then
        echo "OUTDATED: python3 version $PY_VERSION found — need 3.8 or newer"
        echo "          Install newer Python: sudo apt install python3.10"
        fail=1
    else
        echo "OK: python3 found (version $PY_VERSION — meets 3.8+ requirement)"
    fi
fi

# pip3 — may not be present on minimal Ubuntu/WSL installs
# Note: pip is NOT included in the standard python3 package on Ubuntu.
# It lives in a separate 'python3-pip' package and must be installed explicitly.
if ! command -v pip3 &> /dev/null; then
    echo "MISSING: pip3 — install with: sudo apt install python3-pip"
    echo "         pip3 is NOT bundled with python3 on Ubuntu — it is a"
    echo "         separate package and must be installed explicitly."
    fail=1
else
    echo "OK: pip3 found ($(pip3 --version | head -n1))"
fi

# python3-venv — needed to create isolated virtual environments
# Also NOT bundled with python3 on Ubuntu. We check if ensurepip is available.
if ! python3 -c "import ensurepip" &> /dev/null; then
    PY_MINOR=$(python3 -c "import sys; print(sys.version_info.minor)")
    echo "MISSING: python3-venv (or ensurepip) — install with:"
    echo "         sudo apt install python3-venv python3.${PY_MINOR}-venv"
    echo "         python3-venv is required to create the isolated .venv/"
    echo "         folder that keeps matplotlib separate from your system Python."
    fail=1
else
    echo "OK: python3-venv available"
fi
echo ""

# ── 4. Optional: taskset (for benchmark CPU pinning) ──────────────────────
echo "[ Optional Tools ]"
if ! command -v taskset &> /dev/null; then
    echo "NOTE: taskset not found — install with: sudo apt install util-linux"
    echo "      taskset pins server/client to separate CPU cores during benchmarks."
    echo "      The benchmark script will run without it but results will be noisier."
else
    echo "OK: taskset found (CPU affinity pinning available)"
fi
echo ""

# ── 5. Final result ───────────────────────────────────────────────────────
if [ "$fail" -eq 0 ]; then
    echo "========================================="
    echo " All checks passed!"
    echo " Next steps:"
    echo "   1. ./scripts/build.sh             # builds server + bench binaries"
    echo "   2. ./scripts/end_to_end_benchmark.sh  # runs full benchmark suite"
    echo "========================================="
else
    echo "========================================="
    echo " Fix the MISSING items above, then re-run this script."
    echo " Quick fix for a fresh Ubuntu/WSL install:"
    echo "   sudo apt update"
    echo "   sudo apt install -y build-essential cmake git python3 python3-pip python3-venv util-linux"
    echo "========================================="
    exit 1
fi
