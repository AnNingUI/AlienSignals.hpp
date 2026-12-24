#!/usr/bin/env nu
# ============================================================================
# scripts/generate_module.nu — regenerate alien_signals.cppm from the header
# ============================================================================
# Nushell equivalent of scripts/generate_module.{py,sh,ps1}.
#
# The module interface is GENERATED so alien_signals.hxx stays the single
# source of truth. Structure of the output:
#
#   module;                                  <- global module fragment
#   <standard includes from the header>
#   export module alien_signals;
#   export namespace alien_signals {
#     <entire header body>                   <- module-attached, exported
#   }
#
# Output is byte-identical to scripts/generate_module.py (the variant the Meson
# and CMake builds call), so regenerating with this script does not churn the
# committed file.
#
# Usage:
#   nu scripts/generate_module.nu alien_signals.hxx alien_signals.cppm
#   nu scripts/generate_module.nu --imports alien_signals.hxx alien_signals.cppm
#
# --imports emits the GCC Modules TS variant (standard headers as
# `import <...>;` in the module purview instead of #include in the global
# module fragment) — GCC consumers must import everything.
#
# Re-run this after editing alien_signals.hxx. build_module.nu does it for you.
# ============================================================================

# Banner text is deliberately identical to generate_module.sh / generate_module.ps1 so
# all three CLI generators produce the same bytes; the build systems call the .py
# variant, whose banner is shorter (documented divergence).
const BANNER = r#'// ============================================================================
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

'#

def main [
    --imports                    # GCC Modules TS variant
    input: path                  # source header, e.g. alien_signals.hxx
    output: path                 # destination, e.g. alien_signals.cppm
] {
    if not ($input | path exists) {
        error make {msg: $"input header not found: ($input)"}
    }

    # Normalise line endings, then drop the include guard.
    let src = (open --raw $input
        | str replace --all "\r\n" "\n"
        | str replace --all "#ifndef ALIEN_SIGNALS_HXX\n#define ALIEN_SIGNALS_HXX\n" ""
        | str replace --all "\n#endif // ALIEN_SIGNALS_HXX\n" "\n")

    let body = if $imports {
        let headers = ($src
            | lines
            | where {|l| $l =~ '^#include <'}
            | each {|l| $l | str replace --regex '^#include <([^>]+)>' '$1'})

        let stripped = ($src | str replace --all --multiline '^#include <[^>]+>\n' '')

        let marker = ('export module alien_signals;'
            + "\n"
            + ($headers | each {|h| $"import <($h)>;\n"} | str join)
            + "\nexport namespace alien_signals {")

        $stripped | str replace --all "namespace alien_signals {" $marker
    } else {
        $src | str replace --all "namespace alien_signals {" "export module alien_signals;\n\nexport namespace alien_signals {"
    }

    let out = ($body | str replace --all "} // namespace alien_signals" "} // export namespace alien_signals")

    $BANNER + $out | save --force --raw $output

    let lines = (open --raw $output | lines | length)
    print $"regenerated ($output) \(($lines) lines\)"
}