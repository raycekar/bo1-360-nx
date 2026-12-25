# Builds bo1zm.exe / bo1mp.exe natively on Windows (clang + lld-link with the xwin CRT/SDK splat).
# Folders: layout.ps1. setup.bat runs this; after a change in the code it is all you need.
#   .\build.ps1 zm            Zombies   -> <dev>\out\build-win-zm
#   .\build.ps1 mp            Multiplayer
#   -Jobs N (default: logical CPUs - 2, less with little memory)   -March x86-64-v3 (AVX2, default) or x86-64-v2
#   -Deploy  copies the exe + DLLs to the game folder (your settings toml is kept)
param(
  [ValidateSet('zm', 'mp')][string]$Target = 'zm',
  [int]$Jobs = 0,
  [string]$March = 'x86-64-v3',
  [switch]$Deploy,
  [switch]$Reconfigure,
  [string]$Game = ''
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'layout.ps1')
if ($Jobs -lt 1) { $Jobs = Get-DefaultJobs }
$env:BO1_MARCH = $March
$env:BO1_DEBUG_LINES = '1'  # PDBs with line tables for the exe and the DLLs (profiling, crash triage)
$src = Join-Path $Root $Target
$out = Join-Path $Dev "out\build-win-$Target"
$gen = if ($Target -eq 'zm') { 'generated\default' } else { 'generated\default_mp' }
if (-not (Test-Path (Join-Path $src "$gen\sources.cmake"))) { throw "No $gen\sources.cmake: run codegen first" }
foreach ($d in Get-ChildItem (Join-Path $Root 'sdk\thirdparty') -Directory) {
  $g = Join-Path $d.FullName '.git'; if (-not (Test-Path $g)) { New-Item -ItemType Directory $g | Out-Null }
}
$py = ConvertTo-Slash (Get-Python)
if ($Reconfigure -or -not (Test-Path (Join-Path $out 'build.ninja'))) {
  cmake -S $src -B $out -G Ninja `
    "-DCMAKE_TOOLCHAIN_FILE=$(ConvertTo-Slash "$Root\cmake\windows-xwin.cmake")" `
    "-DBO1_LLVM=$(ConvertTo-Slash "$Tools\llvm")" "-DBO1_XWIN=$(ConvertTo-Slash "$Tools\xwin-sdk")" `
    "-DCMAKE_MAKE_PROGRAM=$(ConvertTo-Slash "$Tools\ninja.exe")" `
    -DCMAKE_BUILD_TYPE=Release "-DPython3_EXECUTABLE=$py" "-DPYTHON_EXECUTABLE=$py" `
    -DREXGLUE_BUILD_HOST_TOOLS=OFF -DREXGLUE_BUILD_TESTS=OFF -DREXGLUE_ENABLE_TRACY=OFF `
    -DREXGLUE_USE_VULKAN=ON -DREXGLUE_RECOMP_DEBUG_INFO=line-tables-only `
    -DGIT_EXECUTABLE=C:/nonexistent/git "-DREXGLUE_OUTPUT_DIR=$(ConvertTo-Slash "$out\sdk-out")" `
    "-DREXSDK_DIR=$(ConvertTo-Slash "$Root\sdk")"
  if ($LASTEXITCODE) { throw "cmake configure failed" }
}
$sw = [Diagnostics.Stopwatch]::StartNew()
cmake --build $out --target "bo1$Target" -j $Jobs
if ($LASTEXITCODE) { throw "build failed" }
Write-Host ("Built bo1$Target in {0:N0} s" -f $sw.Elapsed.TotalSeconds)
if ($Deploy) {
  New-Item -ItemType Directory -Force $Game | Out-Null
  $running = Get-Process "bo1$Target" -ErrorAction SilentlyContinue
  if ($running) { $running | Stop-Process -Force; $running | Wait-Process -Timeout 20 -ErrorAction SilentlyContinue }
  $files = @(Get-Item (Join-Path $out "bo1$Target.exe"), (Join-Path $out "bo1$Target.pdb")) +
    @(Get-ChildItem -Path (Join-Path $out 'sdk-out\*') -Include *.dll, *.pdb -File)
  foreach ($f in $files) {
    for ($try = 1; ; $try++) {  # the exe stays locked for a moment after the game exits
      try { Copy-Item $f.FullName (Join-Path $Game $f.Name) -Force -ErrorAction Stop; break }
      catch { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 500 }
    }
  }
  Write-Host "Deployed $($files.Count) file(s) to ${Game}: $($files.Name -join ', ')"
}
