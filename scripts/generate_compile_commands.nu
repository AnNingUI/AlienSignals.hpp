#!/usr/bin/env nu
# ============================================================================
# scripts/generate_compile_commands.nu — emit compile_commands.json for clangd
# ============================================================================
# Nushell equivalent of scripts/generate_compile_commands.{sh,ps1}.
#
# clangd needs a compilation database to know the flags per file. This script
# writes compile_commands.json (absolute, forward-slash paths) covering:
#   alien_signals.hxx            reactive core header
#   alien_signals.cppm           C++20 module interface (generated)
#   test/module_demo.cpp         module consumer example
#   test/test_comprehensive.cpp  correctness regression tests
#   test/test_fixes.cpp          fix regression tests
#   bench/bench.cpp              benchmark harness
#
# Prerequisite: run build_module.nu first — it regenerates alien_signals.cppm
# and produces alien_signals.pcm, which test/module_demo.cpp's entry references
# via -fmodule-file (mirroring the real build).
#
# Re-run this script after moving the project or changing the toolchain.
# ============================================================================

# One compilation-database entry, formatted exactly like the sh/ps1 scripts.
def emit-entry [root: string, file: string, extra: list<string>] {
    let argv = (['"clang++"', '"-std=c++20"']
        | append ($extra | each {|a| '"' + $a + '"'})
        | str join ', ')

    # NB: concatenations are bound first — inside a list literal nushell would
    # treat each `+` as a separate element.
    let dir_line = ('    "directory": "' + $root + '",')
    let file_line = ('    "file": "' + $root + '/' + $file + '",')
    let args_line = ('    "arguments": [' + $argv + ']')

    ["  {", $dir_line, $file_line, $args_line, "  }"] | str join "\n"
}

def main [] {
    let root_dir = ($env.FILE_PWD | path dirname | path expand)
    cd $root_dir
    let root = ($root_dir | str replace --all '\' '/')

    let entries = [
        (emit-entry $root 'alien_signals.hxx'            ['-Wall' '-Wextra' '-pedantic'])
        (emit-entry $root 'alien_signals.cppm'           ['-Wall' '-Wextra' '-pedantic'])
        (emit-entry $root 'test/module_demo.cpp'         ['-I.' '-Wall' '-Wextra' '-pedantic' '-fmodule-file=alien_signals=alien_signals.pcm'])
        (emit-entry $root 'test/test_comprehensive.cpp'  ['-I.' '-Wall' '-Wextra' '-pedantic'])
        (emit-entry $root 'test/test_fixes.cpp'          ['-I.' '-Wall' '-Wextra' '-pedantic'])
        (emit-entry $root 'bench/bench.cpp'              ['-I.' '-Wall' '-Wextra' '-pedantic'])
    ]

    let json = "[\n" + ($entries | str join ",\n") + "\n]\n"
    $json | save --force --raw compile_commands.json

    print $"wrote compile_commands.json \(root: ($root)\)"
}