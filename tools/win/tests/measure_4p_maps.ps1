# 4-player split screen + god mode on Zombies maps (mission index, 0 = Kino): .\measure_4p_maps.ps1 -Maps 3,8 [-WaitS 60] [-Extra ...]
# Picks the map before players join (changing it later drops them), presses A to skip intro movies, prints the last 3 [frames] lines.
param([int[]]$Maps, [int]$WaitS = 90, [string[]]$Extra = @())
$Win = Split-Path -Parent $PSScriptRoot
$Dev = (Resolve-Path (Join-Path $Win '..\..\..')).Path
$Game = Split-Path -Parent $Dev
$Out = Join-Path $Dev 'out\map4p'
$c = "$Win\bo1ctl.py"
$names = 'kino', 'five', 'deadops', 'nacht', 'verruckt', 'shinonuma', 'derriese', 'ascension', 'cotd', 'shangrila', 'moon'
New-Item -ItemType Directory -Force $Out | Out-Null
foreach ($m in $Maps) {
  $n = $names[$m]
  & "$Win\run.ps1" zm -Pads 4 -Extra (@('--bo1zm_god=true') + $Extra) | Out-Null
  $s = @('until com_introPlayed 1 60000 0 START', 'wait 2000', 'press 0 START', 'wait 3000', 'press 0 DOWN', 'press 0 DOWN', 'press 0 A', 'wait 3000',
         'press 0 DOWN', 'press 0 A', 'wait 4000',
         'press 0 DOWN', 'press 0 A', 'wait 2500')
  $s += @('press 0 DOWN') * $m
  $s += @("shot $Out\${n}_list.png", 'press 0 A', 'wait 3000', 'press 1 A', 'wait 1500', 'press 2 A', 'wait 1500', 'press 3 A', 'wait 2500', "shot $Out\${n}_lobby.png", 'press 0 UP', 'press 0 A', 'wait 20000')
  foreach ($k in 1..10) { $s += @('press 0 A', 'wait 1500', "shot $Out\${n}_skip$k.png", 'wait 1500') }
  $s | Set-Content "$env:TEMP\map4p.txt"
  py -I $c run "$env:TEMP\map4p.txt" | Out-Null
  Start-Sleep $WaitS
  py -I $c raw shot "$Out\${n}_game.png" | Out-Null
  $log = (Get-ChildItem $Game\logs\bo1zm*.log | Sort-Object LastWriteTime | Select-Object -Last 1).FullName
  $f = Select-String $log -Pattern '\[frames\]' | Select-Object -Last 3 | ForEach-Object { ($_.Line -split '\[frames\] ')[1] }
  $e = (Select-String $log -Pattern 'Com_Error|Sys_Error|OutOfMemory|crash').Count
  $alive = [bool](Get-Process bo1zm -ErrorAction SilentlyContinue)
  "== $n alive=$alive errors=$e"; $f
  Get-Process bo1zm -ErrorAction SilentlyContinue | Stop-Process -Force
  Start-Sleep 3
}



