# ============================================================================
# scripts\generate_module.ps1 — regenerate alien_signals.cppm from the header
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
# Re-run this after editing alien_signals.hxx. build_module.ps1 does this
# automatically.
#
# Bash equivalent: scripts\generate_module.sh
# ============================================================================
$ErrorActionPreference = 'Stop'
Set-Location "$PSScriptRoot\.."   # project root

$banner = @(
'// ============================================================================',
'// alien_signals.cppm - C++20 module interface unit for the reactive core',
'// ============================================================================',
'// !!! GENERATED FILE - do not edit by hand !!!',
'// Regenerate with: scripts/generate_module.sh or scripts/generate_module.ps1',
'//',
'// Usage:',
'//   import alien_signals;',
'//   alien_signals::Signal<int> s(1);',
'//   auto d = alien_signals::make_effect([] { ... });',
'//',
'// Build (clang):',
'//   clang++ -std=c++20 --precompile alien_signals.cppm -o alien_signals.pcm',
'//   clang++ -std=c++20 -c alien_signals.pcm -o alien_signals.o',
'//   clang++ -std=c++20 -fmodule-file=alien_signals=alien_signals.pcm main.cpp alien_signals.o -o app',
'//',
'// Note: do not mix `#include "alien_signals.hxx"` and `import alien_signals;`',
'// in the same program.',
'// ============================================================================',
'',
'module;',
''
)

$headerLines = [System.IO.File]::ReadAllLines(
    (Join-Path (Get-Location) 'alien_signals.hxx'),
    [System.Text.Encoding]::UTF8)

$out = [System.Collections.Generic.List[string]]::new()
$out.AddRange([string[]]$banner)
foreach ($line in $headerLines) {
    if ($line -match '^#ifndef ALIEN_SIGNALS_HXX')  { continue }
    if ($line -match '^#define ALIEN_SIGNALS_HXX')   { continue }
    if ($line -match '^#endif // ALIEN_SIGNALS_HXX') { continue }
    if ($line -match '^namespace alien_signals \{') {
        $out.Add('export module alien_signals;')
        $out.Add('')
        $out.Add('export namespace alien_signals {')
        continue
    }
    if ($line -match '^\} // namespace alien_signals') {
        $out.Add('} // export namespace alien_signals')
        continue
    }
    $out.Add($line)
}

$outPath = Join-Path (Get-Location) 'alien_signals.cppm'
# join with LF so the output is byte-identical to the bash generator (WriteAllLines
# would use CRLF on Windows)
$text = ($out.ToArray() -join "`n") + "`n"
[System.IO.File]::WriteAllText($outPath, $text, (New-Object System.Text.UTF8Encoding($false)))
Write-Host "regenerated alien_signals.cppm ($($out.Count) lines)"
