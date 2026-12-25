# From your own game files to a playable game; setup.bat in the project's main folder starts this.
#   setup.bat [-AcceptMicrosoftLicense] [-CheckOnly] [-NoShortcuts]
#   setup.bat -WithoutGame   everything that works without game files; for the test on GitHub (.github\workflows)
# Steps that are done are skipped, so after an error or a restart just run it again. Everything stays in the project's
# folder: game_files\ (yours, not changed), BlackOps\ (the game), build\ (tools, build files, logs).
param([switch]$AcceptMicrosoftLicense, [switch]$CheckOnly, [switch]$NoShortcuts, [switch]$WithoutGame)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$Game = ''
. (Join-Path $PSScriptRoot 'layout.ps1')
$Files = Join-Path $Root 'game_files'
$Logs = Join-Path $Dev 'logs'
$started = Get-Date

function Stop-Setup([string]$Message) {
  Write-Host ''
  Write-Host $Message -ForegroundColor Yellow
  Write-Host ''
  exit 1
}

# Runs one of our scripts as its own process with a log file; shows its progress on one line.
function Invoke-Step([string]$Name, [string]$Log, [string]$Exe, [string]$Arguments) {
  New-Item -ItemType Directory -Force $Logs | Out-Null
  $file = Join-Path $Logs "$Log.log"
  Write-Host "$Name" -ForegroundColor Cyan
  $t = Get-Date
  $p = Start-Process $Exe $Arguments -NoNewWindow -PassThru -RedirectStandardOutput $file -RedirectStandardError "$file.err"
  $null = $p.Handle  # keeps the exit code readable
  $last = ''
  while (-not $p.WaitForExit(1000)) {
    $line = Get-Content $file -Tail 1 -ErrorAction SilentlyContinue
    if ($line -match '^\[(\d+)/(\d+)\]') { $line = "compiling: $([Math]::Floor(100 * [int]$Matches[1] / [int]$Matches[2])) %" }
    elseif ($line -notmatch '^  \S|^Generating') { $line = $last -replace '^\s*\[.*?\]\s*', '' }
    $last = "$line".Trim()
    $text = "  [{0:mm\:ss}] {1}" -f ((Get-Date) - $t), $last
    Write-Host ("`r" + $text.Substring(0, [Math]::Min(100, $text.Length)).PadRight(100)) -NoNewline
  }
  $p.WaitForExit()
  Write-Host ("`r" + ("  done in {0:mm\:ss}" -f ((Get-Date) - $t)).PadRight(100))
  if ($p.ExitCode) {
    $lines = @(Get-Content $file -ErrorAction SilentlyContinue)
    $show = @($lines | Where-Object { $_ -match '\berror\b|failed|No space' } | Select-Object -First 4)
    $show += @(Get-Content "$file.err" -ErrorAction SilentlyContinue | Where-Object { $_.Trim() } | Select-Object -First 4)
    if (-not $show) { $show = @($lines | Select-Object -Last 6) }
    Stop-Setup ("This step failed. Run setup.bat again to retry; it goes on from here.`n`n" + ($show -join "`n") + "`n`nFull log: $file")
  }
}

function Invoke-Script([string]$Name, [string]$Log, [string]$Script, [string]$Arguments = '') {
  $ps = (Get-Process -Id $PID).Path
  Invoke-Step $Name $Log $ps "-NoProfile -ExecutionPolicy Bypass -File `"$PSScriptRoot\$Script`" $Arguments"
}

# Files unzipped over an older version keep the date of their commit, often before the last build, which the build tools
# take for "not changed". Compares contents with the last run's and gives changed files today's date.
function Update-ChangedFiles([string]$List) {
  $known = @{}
  if (Test-Path $List) { foreach ($l in [IO.File]::ReadAllLines($List)) { $h, $p = $l -split ' ', 2; $known[$p] = $h } }
  $sha = [Security.Cryptography.SHA256]::Create()
  $new = foreach ($d in 'zm', 'mp', 'common', 'cmake', 'sdk\src', 'sdk\include', 'sdk\cmake', 'sdk\CMakeLists.txt',
      'sdk\thirdparty\CMakeLists.txt', 'tools\xexdump') {
    foreach ($i in Get-ChildItem "$Root\$d" -Recurse -File | Where-Object { $_.FullName -notmatch '\\(generated|\.git)\\|_local\.toml$|\.log$' }) {
      $h = [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($i.FullName))) -replace '-', ''
      $p = $i.FullName.Substring($Root.Length)
      if ($known.Count -and $known[$p] -ne $h) { $i.LastWriteTime = Get-Date }
      "$h $p"
    }
  }
  [IO.File]::WriteAllLines($List, [string[]]$new)
}

Write-Host ''
Write-Host 'Call of Duty: Black Ops - PC port setup' -ForegroundColor Green
Write-Host ''

# --- Can it work here?
if (-not [Environment]::Is64BitOperatingSystem) { Stop-Setup 'This needs 64-bit Windows 10 or 11.' }
if ($Root.Length -gt 80) { Stop-Setup "The project's folder path is too long for the build tools:`n$Root`nMove the folder somewhere shorter, for example C:\BlackOpsPort, and run setup.bat again." }
if ($Root -match '[^\x20-\x7E]|[%!&^;,#$=''\[\]]|^\\') { Stop-Setup "The project's folder path has characters the build tools cannot handle:`n$Root`nMove the folder, for example to C:\BlackOpsPort, and run setup.bat again." }

# --- The game files, checked before anything big is downloaded
Invoke-Script 'Preparing' 'python' 'get_tools.ps1' '-Only python'
$python = Get-Python
$import = "-I `"$Root\tools\import_game.py`" `"$Files`" `"$Game`" --unpack `"$Dev\work\unpacked`""
if (-not $WithoutGame) {
Write-Host 'Checking your game files' -ForegroundColor Cyan
$old = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
$report = & $python -I "$Root\tools\import_game.py" $Files $Game --unpack "$Dev\work\unpacked" --check 2>&1 | ForEach-Object { "  $_" }
$code = $LASTEXITCODE; $ErrorActionPreference = $old
$report | Write-Host
if ($code) {
  if (-not $CheckOnly) { Start-Process explorer.exe "`"$Files`"" }
  Stop-Setup "Put the missing files in this folder and run setup.bat again:`n$Files"
}
}

$need = 12
if (-not $WithoutGame -and -not (Test-Path "$Game\game\default.xex")) { $need += 12 }
if (Test-Path "$Tools\xwin-sdk\sdk\include\um\windows.h") { $need -= 8 }
$free = [Math]::Floor(([IO.DriveInfo]::new([IO.Path]::GetPathRoot($Root))).AvailableFreeSpace / 1GB)
if ($free -lt $need) { Stop-Setup "Not enough free disk space: about $need GB needed, $free GB free." }
if ($CheckOnly) { Write-Host ''; Write-Host 'Everything needed is there.' -ForegroundColor Green; exit 0 }

# --- The only question
if (-not (Test-Path "$Tools\xwin-sdk\sdk\include\um\windows.h") -and -not $AcceptMicrosoftLicense) {
  Write-Host ''
  Write-Host 'To build the game, this downloads free tools (about 1.5 GB) into this folder.'
  Write-Host 'Some of them are Microsoft C++ and Windows SDK files, under this license:'
  Write-Host '  https://go.microsoft.com/fwlink/?LinkId=2086102'
  $answer = Read-Host 'Do you accept Microsoft''s license? (Y/N)'
  if ($answer -notmatch '^\s*y') { Stop-Setup 'The game cannot be built without these files. Nothing was changed.' }
  Write-Host ''
  Write-Host 'That was the only question. The rest takes about 30 to 60 minutes; you can leave it alone.' -ForegroundColor Green
  Write-Host ''
}

# --- Microsoft's C++ runtime, needed by the code generator and the game; on most PCs it is there already
$vc = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64' -ErrorAction SilentlyContinue
if (-not $vc -or $vc.Installed -ne 1 -or $vc.Minor -lt 40) {
  Write-Host 'Installing the Microsoft Visual C++ runtime (Windows asks for permission)' -ForegroundColor Cyan
  New-Item -ItemType Directory -Force "$Dev\work" | Out-Null
  $exe = "$Dev\work\vc_redist.x64.exe"
  try { Get-File 'https://aka.ms/vs/17/release/vc_redist.x64.exe' $exe } catch { Stop-Setup "$_`nCheck the internet connection and run setup.bat again." }
  $sig = Get-AuthenticodeSignature $exe
  if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch 'O=Microsoft Corporation') { Stop-Setup "The downloaded runtime is not signed by Microsoft: $exe" }
  $code = 1
  try { $code = (Start-Process $exe '/install /passive /norestart' -Wait -PassThru).ExitCode } catch { }
  if ($code -notin 0, 1638, 3010) { Stop-Setup "The Microsoft Visual C++ runtime was not installed, and the game needs it. Run setup.bat again and allow it, or install it yourself:`n$exe" }
}

# --- Everything else
if (-not $WithoutGame) { Invoke-Step 'Copying the game files' 'import' $python $import }
Invoke-Script 'Getting the build tools' 'tools' 'get_tools.ps1' '-AcceptMicrosoftLicense'
if ($WithoutGame) {
  Invoke-Script 'Building the code generator and the engine' 'codegen' 'codegen.ps1' '-WithoutGame'
  Write-Host 'Everything that works without game files is fine.' -ForegroundColor Green
  exit 0
}
New-Item -ItemType Directory -Force "$Dev\work" | Out-Null
Update-ChangedFiles "$Dev\work\sources.txt"
$stamp = "$Dev\work\codegen.stamp"  # what the generated code was made from
$inputs = @(Get-ChildItem "$Root\zm\*.toml", "$Root\mp\*.toml", "$Root\tools\*.py", "$Root\tools\party_sites.txt",
      "$Root\sdk\src\codegen\*", "$Root\sdk\src\rexglue\*" -Recurse -File |
    Where-Object { $_.Name -notlike '*_local.toml' } | Sort-Object FullName | ForEach-Object { (Get-FileHash $_.FullName).Hash }) -join ''
$made = (Test-Path "$Root\zm\generated\default\sources.cmake") -and (Test-Path "$Root\mp\generated\default_mp\sources.cmake")
if (-not $made -or -not (Test-Path $stamp) -or [IO.File]::ReadAllText($stamp) -ne $inputs) {
  Invoke-Script 'Converting the game code (1 of 3)' 'codegen' 'codegen.ps1' '-Rebuild'
  [IO.File]::WriteAllText($stamp, $inputs)
}
Add-Type -Namespace Bo1 -Name Cpu -MemberDefinition '[DllImport("kernel32.dll")] public static extern bool IsProcessorFeaturePresent(uint f);'
$march = if ([Bo1.Cpu]::IsProcessorFeaturePresent(40)) { 'x86-64-v3' } else { 'x86-64-v2' }  # 40: AVX2
Invoke-Script 'Building Zombies (2 of 3)' 'build-zm' 'build.ps1' "zm -Deploy -March $march"
Invoke-Script 'Building Multiplayer (3 of 3)' 'build-mp' 'build.ps1' "mp -Deploy -March $march"
foreach ($n in 'bo1zm', 'bo1mp') {
  if (-not (Test-Path "$Game\$n.toml")) { Copy-Item "$Root\tools\pc\$n.toml" "$Game\$n.toml" }
}

if (-not $NoShortcuts) {
  $shell = New-Object -ComObject WScript.Shell
  foreach ($s in @('Play Zombies', 'bo1zm'), @('Play Multiplayer', 'bo1mp')) {
    $l = $shell.CreateShortcut("$Root\$($s[0]).lnk"); $l.TargetPath = "$Game\$($s[1]).exe"; $l.WorkingDirectory = $Game; $l.Save()
  }
}
Write-Host ''
Write-Host ("Finished in {0:hh\:mm\:ss}. Start the game with ""Play Zombies"" or ""Play Multiplayer"" in`n{1}" -f ((Get-Date) - $started), $Root) -ForegroundColor Green
Write-Host 'The first start builds shaders: short hitches at the beginning are normal and go away.'
exit 0
