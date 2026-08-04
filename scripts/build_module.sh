#!/usr/bin/env bash
# ============================================================================
# scripts/build_module.sh — build alien_signals.cppm (C++20 module) with clang
# ============================================================================
# Produces (in the project root, one level above this script):
#   alien_signals.cppm   module interface (regenerated from alien_signals.hxx)
#   alien_signals.pcm    precompiled module interface
#   alien_signals.o      module object (link this into your app)
#   test/module_demo.exe demo consumer binary
#
# Usage in your own project:
#   clang++ -std=c++20 -fmodule-file=alien_signals=alien_signals.pcm \
#           main.cpp alien_signals.o -o app
#
# Windows PowerShell equivalent: scripts/build_module.ps1
# ============================================================================
set -euo pipefail
cd "$(dirname "$0")/.."   # project root

STD=-std=c++20

echo "[1/4] regenerating module interface from alien_signals.hxx"
bash scripts/generate_module.sh

echo "[2/4] precompiling module interface alien_signals.cppm"
clang++ $STD --precompile alien_signals.cppm -o alien_signals.pcm

echo "[3/4] compiling module object"
clang++ $STD -c alien_signals.pcm -o alien_signals.o

echo "[4/4] building demo"
clang++ $STD -fmodule-file=alien_signals=alien_signals.pcm test/module_demo.cpp alien_signals.o -o test/module_demo.exe

echo "done. run ./test/module_demo.exe"
