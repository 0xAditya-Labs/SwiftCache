#!/usr/bin/env bash
# Verifies the environment can build this project. Run this BEFORE
# ./scripts/build.sh, especially on Windows/WSL — see README > Prerequisites.

fail=0

check() {
    if ! command -v "$1" &> /dev/null; then
        echo "MISSING: $1 — install with: sudo apt install $2"
        fail=1
    else
        echo "OK: $1 found ($($1 --version | head -n1))"
    fi
}

echo "--- SwiftCache environment check ---"

if grep -qi microsoft /proc/version 2>/dev/null; then
    echo "OK: running inside WSL"
elif [ "$(uname)" != "Linux" ]; then
    echo "WARNING: not running on Linux/WSL — POSIX sockets and epoll will not"
    echo "         compile natively on Windows. See README > Prerequisites."
    fail=1
fi

check g++ build-essential
check cmake cmake
check git git

if [ "$fail" -eq 0 ]; then
    echo "--- All checks passed. Run ./scripts/build.sh next. ---"
else
    echo "--- Fix the items above before running build.sh. ---"
    exit 1
fi