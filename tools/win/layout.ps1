# Folders and helpers for the scripts beside this one (dot-sourced). Works in Windows PowerShell 5.1 and PowerShell 7.
#   Downloaded project (setup.bat):  <repo>\build = $Dev (tools\ work\ out\ logs\), <repo>\BlackOps = $Game
#   Development folder:              <game>\dev\bo1-360-nx = the repo, <game>\dev = $Dev (docs\building-windows.md)
$Root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$Parent = Split-Path -Parent $Root
if ((Split-Path -Leaf $Parent) -eq 'dev' -and (Test-Path "$Parent\tools\llvm")) {
  $Dev = $Parent
  if (-not $Game) { $Game = Split-Path -Parent $Dev }
} else {
  $Dev = Join-Path $Root 'build'
  if (-not $Game) { $Game = Join-Path $Root 'BlackOps' }
}
$Tools = Join-Path $Dev 'tools'
$env:PATH = "$Tools\cmake\bin;$Tools;$Tools\llvm\bin;$env:PATH"
$env:PYTHONDONTWRITEBYTECODE = '1'

function Get-Python {  # the portable one of get_tools.ps1, else an installed Python 3
  if (Test-Path "$Tools\python\python.exe") { return "$Tools\python\python.exe" }
  foreach ($c in 'py', 'python') {  # python.exe can also be the Microsoft Store's stand-in, which fails here
    try { $p = & $c -I -c 'import sys; print(sys.executable)' 2>$null; if ($LASTEXITCODE -eq 0 -and $p) { return "$p" } } catch { }
  }
  throw 'Python not found: run tools\win\get_tools.ps1'
}

function Invoke-Tool {  # runs a program; output and errors as plain text (5.1 turns error text into exceptions)
  param([string]$What, [string]$Exe, [string[]]$Arguments)
  $old = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
  try { & $Exe @Arguments 2>&1 | ForEach-Object { "$_" } } finally { $ErrorActionPreference = $old }
  if ($LASTEXITCODE) { throw "$What failed" }
}

function Get-File([string]$Url, [string]$File) {  # curl is part of Windows 10 and 11
  Invoke-Tool "Downloading $Url" "$env:SystemRoot\System32\curl.exe" @('-fsSL', '--retry', '5', '--retry-delay', '3', '-o', $File, $Url)
}

function ConvertTo-Slash([string]$Path) { $Path -replace '\\', '/' }

function Get-DefaultJobs {  # one per logical CPU but two, and 1.5 GB of memory for each
  $gb = (Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB
  [int][Math]::Max(1, [Math]::Min([Environment]::ProcessorCount - 2, [Math]::Floor($gb / 1.5)))
}
