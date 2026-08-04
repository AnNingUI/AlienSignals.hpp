# ============================================================================
# scripts\build_module.ps1 — build alien_signals.cppm (C++20 module) with clang
# ============================================================================
# Produces (in the project root, one level above this script):
#   alien_signals.cppm   module interface (regenerated from alien_signals.hxx)
#   alien_signals.pcm    precompiled module interface
#   alien_signals.o      module object (link this into your app)
#   test\module_demo.exe demo consumer binary
#
# Usage in your own project:
#   clang++ -std=c++20 -fmodule-file=alien_signals=alien_signals.pcm `
#           main.cpp alien_signals.o -o app
#
# Bash equivalent: scripts\build_module.sh
# ============================================================================
$ErrorActionPreference = 'Stop'
Set-Location "$PSScriptRoot\.."   # project root

Write-Host "[1/4] regenerating module interface from alien_signals.hxx"
& "$PSScriptRoot\generate_module.ps1"
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Host "[2/4] precompiling module interface alien_signals.cppm"
clang++ -std=c++20 --precompile alien_signals.cppm -o alien_signals.pcm
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Host "[3/4] compiling module object"
clang++ -std=c++20 -c alien_signals.pcm -o alien_signals.o
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Host "[4/4] building demo"
# NB: single quotes required — PS 5.1 splits a bare token at the last '='
clang++ -std=c++20 '-fmodule-file=alien_signals=alien_signals.pcm' test/module_demo.cpp alien_signals.o -o test/module_demo.exe
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Host "done. run .\test\module_demo.exe"
