# Generates the game's C++ code on Windows, from your own game files: README.md steps 2 and 3 (no Linux needed).
#   .\codegen.ps1             Zombies and Multiplayer      .\codegen.ps1 zm | mp    only one of them
# First run: downloads the SDK's third-party sources and builds the code generator (rexglue.exe, xexdump.exe).
#   -Jobs N         compile jobs (default: logical CPUs - 2)
#   -Rebuild        build the code generator again (after a change in sdk\src\codegen or sdk\src\rexglue)
# Input:  <dev>\work\load_tu11\default.xex, default.xexp (Zombies), default_mp.xex, default_mp.xexp (Multiplayer).
#         Missing ones are copied from <game>\game and <game>\update when they are there.
# Output: zm\generated\, mp\generated\ (never in git).   Layout: docs\building-windows.md
param(
  [ValidateSet('all', 'zm', 'mp')][string]$Target = 'all',
  [int]$Jobs = [Math]::Max(1, [Environment]::ProcessorCount - 2),
  [switch]$Rebuild,
  [string]$Game = ''
)
$ErrorActionPreference = 'Stop'
$Dev = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not $Game) { $Game = Split-Path -Parent $Dev }
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$Tools = Join-Path $Dev 'tools'
$env:PATH = "$Tools\cmake\bin;$Tools;$Tools\llvm\bin;$env:PATH"
$py = if (Get-Command py -ErrorAction SilentlyContinue) { 'py' } else { 'python' }
function Invoke-Python { & $py -I @args; if ($LASTEXITCODE) { throw "failed: $($args[0])" } }

$targets = if ($Target -eq 'all') { 'zm', 'mp' } else { , $Target }
$xex = @{ zm = 'default'; mp = 'default_mp' }

# 1. Game code: the executable from the disc and its Title Update 11 patch.
$load = Join-Path $Dev 'work\load_tu11'
New-Item -ItemType Directory -Force $load | Out-Null
foreach ($t in $targets) {
  foreach ($f in "$($xex[$t]).xex", "$($xex[$t]).xexp") {
    if (Test-Path "$load\$f") { continue }
    $from = "$Game\game\$f", "$Game\update\$f" | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $from) { throw "$f not found in $load, $Game\game or $Game\update (README.md step 1)" }
    Copy-Item $from $load
  }
}

# 2. The code generator.
if (-not (Test-Path "$Root\sdk\thirdparty\cli11\include")) { Invoke-Python "$Root\tools\fetch_thirdparty.py" }
foreach ($d in Get-ChildItem "$Root\sdk\thirdparty" -Directory) {   # the SDK wants a .git in each of them
  if (-not (Test-Path "$($d.FullName)\.git")) { New-Item -ItemType Directory "$($d.FullName)\.git" | Out-Null }
}
$out = Join-Path $Dev 'out\build-win-host'
$gen = "$out\sdk-out\rexglue.exe"
if ($Rebuild -or -not (Test-Path $gen)) {
  $fwd = { param($p) $p -replace '\\', '/' }
  $env:BO1_MARCH = 'x86-64-v2'
  $env:BO1_DEBUG_LINES = ''
  if (-not (Test-Path "$out\build.ninja")) {
    cmake -S "$Root\sdk" -B $out -G Ninja `
      "-DCMAKE_TOOLCHAIN_FILE=$(& $fwd "$Root\cmake\windows-xwin.cmake")" `
      "-DBO1_LLVM=$(& $fwd "$Tools\llvm")" "-DBO1_XWIN=$(& $fwd "$Tools\xwin-sdk")" `
      "-DCMAKE_MAKE_PROGRAM=$(& $fwd "$Tools\ninja.exe")" `
      -DCMAKE_BUILD_TYPE=Release -DREXGLUE_BUILD_TESTS=OFF -DREXGLUE_ENABLE_TRACY=OFF `
      -DGIT_EXECUTABLE=C:/nonexistent/git "-DREXGLUE_OUTPUT_DIR=$(& $fwd "$out\sdk-out")" `
      "-DCMAKE_PROJECT_ReXGlue_INCLUDE=$(& $fwd "$Root\cmake\host_tools_inject.cmake")"
    if ($LASTEXITCODE) { throw 'cmake configure failed' }
  }
  cmake --build $out --target rexglue xexdump -j $Jobs
  if ($LASTEXITCODE) { throw 'building the code generator failed' }
}

# 3. Generate, then the fix-ups on the generated code.
$env:PATH = "$out\sdk-out;$env:PATH"
foreach ($t in $targets) {
  $dir = Join-Path $Root $t
  $log = "$dir\codegen.log"
  Push-Location $dir
  try { & $gen codegen --ignore-stamp "bo1${t}_manifest.toml" *> $log } finally { Pop-Location }
  if ($LASTEXITCODE) { throw "code generation failed, see $log" }
  $g = "$dir\generated\$($xex[$t])"
  Invoke-Python "$Root\tools\setjmp_locals.py" --gen $g --fix
  if ($t -eq 'zm') { Invoke-Python "$Root\tools\party_widen.py" --gen $g --fix }
  & $py -I "$Root\tools\read_before_write.py" --gen $g --strict | Out-Null
  if ($LASTEXITCODE) { Write-Warning "new early register reads: py -I tools\read_before_write.py --gen $t\generated\$($xex[$t])" }
  Write-Host "Generated $g"
}