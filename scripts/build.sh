#!/usr/bin/env bash
set -e
mkdir -p build
cd build
cmake .. -DENABLE_ASAN=ON "$@"
make -j
