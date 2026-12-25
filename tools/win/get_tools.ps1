# Downloads the build tools into the project's tools folder (about 1.5 GB of downloads, 6 GB on disk): Python, LLVM,
# CMake, Ninja, and the Microsoft C++ and Windows SDK files that xwin fetches from Microsoft. Nothing is installed in
# Windows. Tools already there are left alone. setup.bat runs this.
#   .\get_tools.ps1 [-Only python] -AcceptMicrosoftLicense
# The switch means that you accept Microsoft's license for the C++ and Windows SDK files:
# https://go.microsoft.com/fwlink/?LinkId=2086102
# Versions are the ones this project is built and tested with; every download is checked against its SHA-256.
param([switch]$AcceptMicrosoftLicense, [string]$ToolsDir = '', [string]$XwinCache = '', [string]$Only = '')
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'  # much faster downloads
. (Join-Path $PSScriptRoot 'layout.ps1')
if ($ToolsDir) { $Tools = $ToolsDir }
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
$tmp = Join-Path $Tools '_download'
New-Item -ItemType Directory -Force $Tools, $tmp | Out-Null

function Get-Archive($url, $sha256) {  # downloads, checks and unpacks; returns the unpacked folder
  $file = Join-Path $tmp (Split-Path -Leaf $url)
  if (-not (Test-Path $file) -or (Get-FileHash $file).Hash -ne $sha256) {
    Write-Host "  downloading $(Split-Path -Leaf $url)"
    Get-File $url $file
  }
  if ((Get-FileHash $file).Hash -ne $sha256) { throw "wrong SHA-256: $file" }
  $dir = "$tmp\x"  # short: LLVM has long paths, and Windows stops at 260 characters
  if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
  New-Item -ItemType Directory $dir | Out-Null
  if ($file -like '*.xz') {  # Windows 10's tar cannot read these
    Write-Host "  unpacking $(Split-Path -Leaf $file) (a few minutes)"
    Invoke-Tool "Unpacking $file" (Get-Python) @('-I', '-c',
      "import sys, tarfile; tarfile.open(sys.argv[1]).extractall(sys.argv[2], filter='tar')", $file, $dir)
  } else {
    Invoke-Tool "Unpacking $file" "$env:SystemRoot\System32\tar.exe" @('-xf', $file, '-C', $dir)
  }
  $dir
}

if (-not (Test-Path "$Tools\python\python.exe")) {
  $d = Get-Archive 'https://www.python.org/ftp/python/3.13.5/python-3.13.5-embed-amd64.zip' `
    '7d2650fd9d1b9d002d4a315d5f354247fd6a44f30517c7ef577b08f57a0fb6d9'
  Remove-Item "$d\*._pth"  # with it Python ignores the folders of the scripts it runs
  Move-Item $d "$Tools\python"
}
if ($Only -eq 'python') { return }

if (-not (Test-Path "$Tools\ninja.exe")) {
  $d = Get-Archive 'https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip' `
    '07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65'
  Move-Item "$d\ninja.exe" $Tools
}
if (-not (Test-Path "$Tools\cmake\bin\cmake.exe")) {
  $d = Get-Archive 'https://github.com/Kitware/CMake/releases/download/v4.4.5/cmake-4.4.5-windows-x86_64.zip' `
    '326c826486d46a23cf9d5a1c9ee3a567d427bdd02c4a34071937a2a675cff004'
  Move-Item "$d\cmake-4.4.5-windows-x86_64" "$Tools\cmake"
}
if (-not (Test-Path "$Tools\llvm\bin\clang.exe")) {
  $d = Get-Archive ('https://github.com/llvm/llvm-project/releases/download/llvmorg-23.1.5/' +
    'clang+llvm-23.1.5-x86_64-pc-windows-msvc.tar.xz') '62fdada7f6fa2b73856486dfbbdba3d2c1882991621615bcb55c60207611c6d4'
  Move-Item "$d\clang+llvm-23.1.5-x86_64-pc-windows-msvc" "$Tools\llvm"
}
if (-not (Test-Path "$Tools\xwin-sdk\sdk\include\um\windows.h")) {
  if (-not $AcceptMicrosoftLicense) { throw 'The Microsoft files need -AcceptMicrosoftLicense, see the top of this script.' }
  $d = Get-Archive 'https://github.com/Jake-Shadle/xwin/releases/download/0.10.0/xwin-0.10.0-x86_64-pc-windows-msvc.tar.gz' `
    '96e83665ef5c1406aabd0be603a8d08e67e604f36fda630b6807ee948a614e26'
  if (-not $XwinCache) { $XwinCache = "$tmp\xwin-cache" }
  $s = "$tmp\splat"
  if (Test-Path $s) { Remove-Item -Recurse -Force $s }
  # CMake's compiler check needs the debug libraries.
  # The default layout needs the right to make symlinks; this one does not. The folders are moved into place below.
  Write-Host '  downloading and unpacking the Microsoft files (several minutes)'
  Invoke-Tool 'Getting the Microsoft files' "$d\xwin-0.10.0-x86_64-pc-windows-msvc\xwin.exe" @(
    '--accept-license', '--log-level', 'warn', '--arch', 'x86_64', '--cache-dir', $XwinCache, '--sdk-version', '10.0.26100',
    '--crt-version', '14.44.17.14', 'splat', '--use-winsysroot-style', '--preserve-ms-arch-notation', '--disable-symlinks', '--include-debug-libs',
    '--copy', '--output', $s)
  $crt = (Get-ChildItem "$s\VC\Tools\MSVC" -Directory | Select-Object -First 1).FullName
  $inc = (Get-ChildItem "$s\Windows Kits\10\Include" -Directory | Select-Object -First 1).FullName
  $lib = (Get-ChildItem "$s\Windows Kits\10\Lib" -Directory | Select-Object -First 1).FullName
  $o = "$tmp\xwin-sdk"  # moved into place when complete
  if (Test-Path $o) { Remove-Item -Recurse -Force $o }
  New-Item -ItemType Directory "$o\crt\lib", "$o\sdk\lib\um", "$o\sdk\lib\ucrt" | Out-Null
  Move-Item "$crt\include" "$o\crt\include"
  Move-Item "$crt\lib\x64" "$o\crt\lib\x86_64"
  Move-Item $inc "$o\sdk\include"
  Move-Item "$lib\um\x64" "$o\sdk\lib\um\x86_64"
  Move-Item "$lib\ucrt\x64" "$o\sdk\lib\ucrt\x86_64"
  if (Test-Path "$Tools\xwin-sdk") { Remove-Item -Recurse -Force "$Tools\xwin-sdk" }
  Move-Item $o "$Tools\xwin-sdk"
}
Remove-Item -Recurse -Force $tmp
Write-Host "  build tools are ready in $Tools"
