#!/usr/bin/env nu
# ============================================================================
# scripts/build_module.nu — build alien_signals.cppm (C++20 module) with clang
# ============================================================================
# Nushell equivalent of scripts/build_module.{sh,ps1}.
#
# Produces (in the project root, one level above this script):
#   alien_signals.cppm   module interface (regenerated from alien_signals.hxx)
#   alien_signals.pcm    precompiled module interface
#   alien_signals.o      module object (link this into your app)
#   test/module_demo.exe demo consumer binary
#
# Usage in your own project:
#   clang++ -std=c++20 -fmodule-file=alien_signals=alien_signals.pcm \
#           main.cpp alien_signals.o -o app
# ============================================================================

def main [] {
    let root = ($env.FILE_PWD | path dirname | path expand)
    cd $root

    print "[1/4] regenerating module interface from alien_signals.hxx"
    ^nu ($root | path join "scripts" "generate_module.nu") "alien_signals.hxx" "alien_signals.cppm"

    print "[2/4] precompiling module interface alien_signals.cppm"
    ^clang++ -std=c++20 --precompile alien_signals.cppm -o alien_signals.pcm

    print "[3/4] compiling module object"
    ^clang++ -std=c++20 -c alien_signals.pcm -o alien_signals.o

    print "[4/4] building demo"
    ^clang++ -std=c++20 '-fmodule-file=alien_signals=alien_signals.pcm' test/module_demo.cpp alien_signals.o -o test/module_demo.exe

    print "done. run ./test/module_demo.exe"
}