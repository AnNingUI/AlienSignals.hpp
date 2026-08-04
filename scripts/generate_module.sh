#!/usr/bin/env bash
# ============================================================================
# scripts/generate_module.sh — regenerate alien_signals.cppm from the header
# ============================================================================
# The module interface is GENERATED so alien_signals.hxx stays the single
# source of truth. Structure of the output (written to the project root):
#
#   module;                                  <- global module fragment
#   <standard includes from the header>
#   export module alien_signals;
#   export namespace alien_signals {
#     <entire header body>                   <- module-attached, exported
#   }
#
# This avoids clangd's header-unit crash (clangd 22 cannot load module PCMs
# that import header units) and makes the module self-contained.
#
# Re-run this after editing alien_signals.hxx. build_module.sh does this
# automatically.
#
# Windows PowerShell equivalent: scripts/generate_module.ps1
# ============================================================================
set -euo pipefail
cd "$(dirname "$0")/.."   # project root

OUT=alien_signals.cppm

{
  cat <<'HEADER'
// ============================================================================
// alien_signals.cppm - C++20 module interface unit for the reactive core
// ============================================================================
// !!! GENERATED FILE - do not edit by hand !!!
// Regenerate with: scripts/generate_module.sh or scripts/generate_module.ps1
//
// Usage:
//   import alien_signals;
//   alien_signals::Signal<int> s(1);
//   auto d = alien_signals::make_effect([] { ... });
//
// Build (clang):
//   clang++ -std=c++20 --precompile alien_signals.cppm -o alien_signals.pcm
//   clang++ -std=c++20 -c alien_signals.pcm -o alien_signals.o
//   clang++ -std=c++20 -fmodule-file=alien_signals=alien_signals.pcm main.cpp alien_signals.o -o app
//
// Note: do not mix `#include "alien_signals.hxx"` and `import alien_signals;`
// in the same program.
// ============================================================================

module;

HEADER
  awk '
/^#ifndef ALIEN_SIGNALS_HXX/ { next }
/^#define ALIEN_SIGNALS_HXX/  { next }
/^#endif \/\/ ALIEN_SIGNALS_HXX/ { next }
/^namespace alien_signals \{/ {
    print "export module alien_signals;\n\nexport namespace alien_signals {";
    next;
}
/^\} \/\/ namespace alien_signals/ {
    print "} // export namespace alien_signals";
    next;
}
{ print }
' alien_signals.hxx
} > "$OUT"

echo "regenerated $OUT ($(wc -l < "$OUT") lines)"
