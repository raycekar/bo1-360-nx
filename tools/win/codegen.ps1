# Generates the game's C++ code from your own game files. setup.bat runs this.
#   .\codegen.ps1             Zombies and Multiplayer      .\codegen.ps1 zm | mp    only one of them
# First run: downloads the SDK's third-party sources and builds the code generator (rexglue.exe, xexdump.exe).
#   -Jobs N         compile jobs (default: logical CPUs - 2, less with little memory)
#   -Rebuild        build the code generator again (after a change in sdk\src\codegen or sdk\src\rexglue)
#   -WithoutGame    only build the generator and the engine's DLLs, to test the build on a PC without game files
# Input:  <dev>\work\load_tu11\default.xex, default.xexp (Zombies), default_mp.xex, default_mp.xexp (Multiplayer).
#         Missing ones are copied from <game>\game or <game>\update.   Folders: layout.ps1
# Output: zm\generated\, mp\generated\ (never in git).
param(
  [ValidateSet('all', 'zm', 'mp')][string]$Target = 'all',
  [int]$Jobs = 0,
  [switch]$Rebuild,
  [switch]$WithoutGame,
  [string]$Game = ''
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'layout.ps1')
if ($Jobs -lt 1) { $Jobs = Get-DefaultJobs }
$py = Get-Python
function Invoke-Python { & $py -I @args; if ($LASTEXITCODE) { throw "failed: $($args[0])" } }

$targets = if ($Target -eq 'all') { 'zm', 'mp' } else { , $Target }
$xex = @{ zm = 'default'; mp = 'default_mp' }

# 1. Game code: the executable from the disc and its Title Update 11 patch.
$load = Join-Path $Dev 'work\load_tu11'
New-Item -ItemType Directory -Force $load | Out-Null
if ($WithoutGame) { $targets = @() }
foreach ($t in $targets) {
  foreach ($f in "$($xex[$t]).xex", "$($xex[$t]).xexp") {
    if (Test-Path "$load\$f") { continue }
    $from = "$Game\game\$f", "$Game\update\$f" | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $from) { throw "$f not found in $load, $Game\game or $Game\update" }
    Copy-Item $from "$load\$f.part"
    Move-Item "$load\$f.part" "$load\$f"
  }
}

# 2. The code generator.
if (-not (Test-Path "$Root\sdk\thirdparty\.fetched")) { Invoke-Python "$Root\tools\fetch_thirdparty.py" "$Dev\work\downloads" }
foreach ($d in Get-ChildItem "$Root\sdk\thirdparty" -Directory) {   # the SDK wants a .git in each of them
  if (-not (Test-Path "$($d.FullName)\.git")) { New-Item -ItemType Directory "$($d.FullName)\.git" | Out-Null }
}
$out = Join-Path $Dev 'out\build-win-host'
$gen = "$out\sdk-out\rexglue.exe"
if ($Rebuild -or -not (Test-Path $gen)) {
  $pyc = ConvertTo-Slash $py
  $env:BO1_MARCH = 'x86-64-v2'
  $env:BO1_DEBUG_LINES = ''
  if (-not (Test-Path "$out\build.ninja")) {
    cmake -S "$Root\sdk" -B $out -G Ninja `
      "-DCMAKE_TOOLCHAIN_FILE=$(ConvertTo-Slash "$Root\cmake\windows-xwin.cmake")" `
      "-DBO1_LLVM=$(ConvertTo-Slash "$Tools\llvm")" "-DBO1_XWIN=$(ConvertTo-Slash "$Tools\xwin-sdk")" `
      "-DCMAKE_MAKE_PROGRAM=$(ConvertTo-Slash "$Tools\ninja.exe")" `
      -DCMAKE_BUILD_TYPE=Release "-DPython3_EXECUTABLE=$pyc" "-DPYTHON_EXECUTABLE=$pyc" -DREXGLUE_BUILD_TESTS=OFF -DREXGLUE_ENABLE_TRACY=OFF `
      -DGIT_EXECUTABLE=C:/nonexistent/git "-DREXGLUE_OUTPUT_DIR=$(ConvertTo-Slash "$out\sdk-out")" `
      "-DCMAKE_PROJECT_ReXGlue_INCLUDE=$(ConvertTo-Slash "$Root\cmake\host_tools_inject.cmake")"
    if ($LASTEXITCODE) { throw 'cmake configure failed' }
  }
  cmake --build $out --target rexglue xexdump -j $Jobs
  if ($LASTEXITCODE) { throw 'building the code generator failed' }
}

if ($WithoutGame) {
  cmake --build $out --target rexruntime rexgpu-xenos -j $Jobs
  if ($LASTEXITCODE) { throw 'building the engine failed' }
  Invoke-Tool 'Starting the code generator' $gen @('--help') | Select-Object -First 3
  Write-Host 'Built the code generator and the engine'
  return
}

# 3. Generate, then the fix-ups on the generated code.
$env:PATH = "$out\sdk-out;$env:PATH"
foreach ($t in $targets) {
  $dir = Join-Path $Root $t
  $log = "$dir\codegen.log"
  Write-Host "Generating $t"
  # The manifest with this PC's folder for the game code (the committed one is for the development folder).
  $manifest = "$dir\bo1${t}_local.toml"
  $text = [IO.File]::ReadAllText("$dir\bo1${t}_manifest.toml").Replace('../../work/load_tu11', (ConvertTo-Slash $load))
  [IO.File]::WriteAllText($manifest, $text)
  Push-Location $dir
  try { Invoke-Tool "Code generation (see $log)" $gen @('codegen', '--ignore-stamp', "bo1${t}_local.toml") | Set-Content $log } finally { Pop-Location }
  $g = "$dir\generated\$($xex[$t])"
  Invoke-Python "$Root\tools\setjmp_locals.py" --gen $g --fix
  if ($t -eq 'zm') { Invoke-Python "$Root\tools\party_widen.py" --gen $g --fix }
  & $py -I "$Root\tools\read_before_write.py" --gen $g --strict | Out-Null
  if ($LASTEXITCODE) { Write-Warning "new early register reads: py -I tools\read_before_write.py --gen $t\generated\$($xex[$t])" }
  Write-Host "Generated $g"
}
