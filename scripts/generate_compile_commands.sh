#!/usr/bin/env bash
# ============================================================================
# scripts/generate_compile_commands.sh — emit compile_commands.json for clangd
# ============================================================================
# clangd needs a compilation database to know the flags per file. This script
# writes compile_commands.json (absolute, Windows-style paths) covering:
#   alien_signals.hxx       reactive core header
#   alien_signals.cppm      C++20 module interface (generated)
#   test/module_demo.cpp    module consumer example
#   test/test_comprehensive.cpp   correctness regression tests
#   bench/bench.cpp         benchmark harness
#
# Prerequisite: run build_module.sh first — it regenerates alien_signals.cppm
# and produces alien_signals.pcm, which test/module_demo.cpp's entry references
# via -fmodule-file (mirroring the real build). Re-run build_module.sh after
# editing alien_signals.hxx / alien_signals.cppm.
#
# Re-run this script after moving the project or changing the toolchain.
#
# Windows PowerShell equivalent: scripts/generate_compile_commands.ps1
# ============================================================================
set -euo pipefail
cd "$(dirname "$0")/.."   # project root

ROOT="$(cygpath -m "$PWD" 2>/dev/null || pwd)"

# emit <file-path> [args...]
emit() {
  local f="$1"; shift
  printf '  {\n    "directory": "%s",\n    "file": "%s",\n    "arguments": ["clang++", "-std=c++20"' "$ROOT" "$ROOT/$f"
  for a in "$@"; do printf ', "%s"' "$a"; done
  printf ']\n  }'
}

{
  echo '['
  emit alien_signals.hxx -Wall -Wextra -pedantic
  echo ','
  emit alien_signals.cppm -Wall -Wextra -pedantic
  echo ','
  emit test/module_demo.cpp -I. -Wall -Wextra -pedantic -fmodule-file=alien_signals=alien_signals.pcm
  echo ','
  emit test/test_comprehensive.cpp -I. -Wall -Wextra -pedantic
  echo ','
  emit bench/bench.cpp -I. -Wall -Wextra -pedantic
  echo ''
  echo ']'
} > compile_commands.json

echo "wrote compile_commands.json (root: $ROOT)"
