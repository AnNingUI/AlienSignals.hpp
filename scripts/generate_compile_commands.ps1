# ============================================================================
# scripts\generate_compile_commands.ps1 — emit compile_commands.json for clangd
# ============================================================================
# clangd needs a compilation database to know the flags per file. This script
# writes compile_commands.json (absolute, Windows-style paths) covering:
#   alien_signals.hxx       reactive core header
#   alien_signals.cppm      C++20 module interface (generated)
#   test\module_demo.cpp    module consumer example
#   test\test_comprehensive.cpp   correctness regression tests
#   bench\bench.cpp         benchmark harness
#
# Prerequisite: run build_module.ps1 first — it regenerates alien_signals.cppm
# and produces alien_signals.pcm, which test\module_demo.cpp's entry references
# via -fmodule-file (mirroring the real build). Re-run build_module.ps1 after
# editing alien_signals.hxx / alien_signals.cppm.
#
# Re-run this script after moving the project or changing the toolchain.
#
# Bash equivalent: scripts\generate_compile_commands.sh
# ============================================================================
$ErrorActionPreference = 'Stop'
Set-Location "$PSScriptRoot\.."   # project root

$root = ((Get-Location).Path) -replace '\\', '/'

function Emit([string]$file, [string[]]$extra) {
    $argsList = @('"clang++"', '"-std=c++20"')
    foreach ($a in $extra) { $argsList += ('"' + $a + '"') }
    $argsJson = $argsList -join ', '
    $dir = '"' + $root + '"'
    $f   = '"' + $root + '/' + $file + '"'
    return ('  {' + "`n" +
        "    `"directory`": $dir,`n" +
        "    `"file`": $f,`n" +
        "    `"arguments`": [$argsJson]`n" +
        '  }')
}

$entries = @(
    (Emit 'alien_signals.hxx'                @('-Wall', '-Wextra', '-pedantic')),
    (Emit 'alien_signals.cppm'               @('-Wall', '-Wextra', '-pedantic')),
    (Emit 'test/module_demo.cpp'             @('-I.', '-Wall', '-Wextra', '-pedantic', '-fmodule-file=alien_signals=alien_signals.pcm')),
    (Emit 'test/test_comprehensive.cpp'      @('-I.', '-Wall', '-Wextra', '-pedantic')),
    (Emit 'bench/bench.cpp'                  @('-I.', '-Wall', '-Wextra', '-pedantic'))
)

$json = '[' + "`n" + ($entries -join ",`n") + "`n]" + "`n"
$outPath = Join-Path (Get-Location) 'compile_commands.json'
[System.IO.File]::WriteAllText($outPath, $json, (New-Object System.Text.UTF8Encoding($false)))
Write-Host "wrote compile_commands.json (root: $root)"
