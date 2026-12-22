# Multiplayer split screen on Array (TDM): .\measure_mp.ps1 -Pads 4 [-WaitS 60] [-Extra ...] [-Tag name]
# Menus need ~55 s after launch; the match start waits 75 s, then every player picks a team and a class (A twice).
# Prints the last 3 [frames] lines; screen: <dev>\out\mp_<Tag>.png.
param([int]$Pads = 1, [int]$WaitS = 60, [string[]]$Extra = @(), [string]$Tag = 'x')
$Win = Split-Path -Parent $PSScriptRoot                     # tools\win
$Dev = (Resolve-Path (Join-Path $Win '..\..\..')).Path   # holds bo1-360-nx, tools, out
$Game = Split-Path -Parent $Dev                          # game\, update\, user\, logs\
$c = "$Win\bo1ctl.py"
& "$Win\run.ps1" mp -Pads $Pads -Extra $Extra | Out-Null
$s = @('wait 55000', 'press 0 DOWN', 'wait 1000', 'press 0 A', 'wait 4000', 'press 0 A', 'wait 5000')
for ($i = 1; $i -lt $Pads; ++$i) { $s += @("press $i A", 'wait 1500') }
$s += @('wait 2000', 'press 0 A', 'wait 75000')
foreach ($r in 1..2) { for ($i = 0; $i -lt $Pads; ++$i) { $s += @("press $i A", 'wait 500') }; $s += 'wait 2000' }
$s | Set-Content "$env:TEMP\mp.txt"
py -I $c run "$env:TEMP\mp.txt" | Out-Null
Start-Sleep $WaitS
py -I $c raw shot (Join-Path $Dev "out\mp_${Tag}.png") | Out-Null
$log = (Get-ChildItem $Game\logs\bo1mp*.log | Sort-Object LastWriteTime | Select-Object -Last 1).FullName
Select-String $log -Pattern '\[frames\]' | Select-Object -Last 3 | ForEach-Object { (($_.Line -split '\[frames\] ')[1]) -replace 'average [\d.]+ ms, ', '' }
"errors=$((Select-String $log -Pattern 'Com_Error').Count) log=$log"

