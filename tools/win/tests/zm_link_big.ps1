# Two copies of Zombies on this PC over System Link with several local players each (8-player experiment):
# A (127.0.0.3, pipe bo1a) hosts with -PadsA local players, B (127.0.0.2, pipe bo1b, user2) joins with -PadsB.
# Both get --bo1zm_max_clients=<MaxClients>. Screens: <dev>\out\big_*.png.
# -HoldS N: stay in the lobby N seconds (screens every 30 s) instead of starting the match.
# Not 127.0.0.1: the SDK maps the loopback address to "this console" (XNetInAddrToXnAddr), so a joiner sent its
# lobby keep-alives to itself and the host dropped it after party_clientTimeout (12 s).
param([int]$PadsA = 4, [int]$PadsB = 1, [int]$MaxClients = 8, [string[]]$Extra = @(), [string[]]$HostCmd = @(), [int]$HoldS = 0)
$Win = Split-Path -Parent $PSScriptRoot                     # tools\win
$Dev = (Resolve-Path (Join-Path $Win '..\..\..')).Path   # holds bo1-360-nx, tools, out
$Game = Split-Path -Parent $Dev                          # game\, update\, user\, logs\
$Out = Join-Path $Dev 'out'
$c = (Join-Path $Win 'bo1ctl.py')
$net = @('--net_system_link_peers=127.0.0.2,127.0.0.3') + $Extra
if ($MaxClients -ne 4) { $net += "--bo1zm_max_clients=$MaxClients" }
& (Join-Path $Win 'run.ps1') zm -Pads $PadsA -Pipe bo1a -Extra (@('--net_lan_address=127.0.0.3') + $net)
& (Join-Path $Win 'run.ps1') zm -Pads $PadsB -Pipe bo1b -Keep -Extra (@('--net_lan_address=127.0.0.2', "--user_data_root=$Game/user2") + $net)
$logs = Get-ChildItem (Join-Path $Game 'logs\bo1zm_*.log') | Sort-Object LastWriteTime | Select-Object -Last 2
# (a fault without native frames in the log is one the game survives)
function Failed { [bool](Select-String -Path $logs.FullName -Pattern 'Com_Error\]|\[CRASH\] native frame' -Quiet) }
function Up($pipe) { [bool]([IO.Directory]::GetFiles("\\.\pipe\") -like "*\$pipe") }   # a dead copy would cost a 60 s wait
function Step($pipe, $line) { if (Up $pipe) { py -I $c --pipe $pipe $line.Split(' ') | Out-Null } }
function Until($pipe, $what) { if ((Up $pipe) -and -not (Failed)) { py -I $c --pipe $pipe until $what.Split(' ') 2>&1 | Select-Object -Last 1 | Write-Host } }
function Shot($name) {
  if (Up bo1a) { py -I $c --pipe bo1a raw shot "$Out\big_${name}_a.png" | Out-Null }
  if (Up bo1b) { py -I $c --pipe bo1b raw shot "$Out\big_${name}_b.png" | Out-Null }
}
$ja = Start-Job { py -I $using:c --pipe bo1a run (Join-Path $using:PSScriptRoot 'zm_systemlink.txt') }
$jb = Start-Job { py -I $using:c --pipe bo1b run (Join-Path $using:PSScriptRoot 'zm_systemlink.txt') }
for ($k = 0; $k -lt 75 -and ($ja, $jb | Where-Object State -eq 'Running') -and -not (Failed); ++$k) { Start-Sleep 1 }
if (Failed) { $ja, $jb | Remove-Job -Force; Write-Host 'a copy failed before the lobby, see its log'; return }
foreach ($p in 'bo1a', 'bo1b') { Step $p 'press 0 A'; Start-Sleep 1; Step $p 'press 0 A' }   # notice OK, System Link
Start-Sleep 3
foreach ($hc in $HostCmd) { py -I $c --pipe bo1a raw cmd $hc | Out-Null }
Step bo1a 'press 0 DOWN'; Step bo1a 'press 0 A'                                            # A: Create Game
Until bo1a 'party_iamhost 1 15000'; Start-Sleep 1
for ($i = 1; $i -lt $PadsA; ++$i) { Step bo1a "press $i A"; Until bo1a "party_playerCount $($i + 1) 8000" }                # A's other players join
Step bo1b 'press 0 A'                                                                       # B: Join Game (list)
Start-Sleep 5
Shot list
Step bo1b 'press 0 A'                                                                       # B: join the host
Until bo1a "party_playerCount $($PadsA + 1) 15000"
for ($i = 1; $i -lt $PadsB; ++$i) { Step bo1b "press $i A"; Until bo1a "party_playerCount $($PadsA + $i + 1) 8000" }                # B's other players join
if ($HoldS -gt 0) { for ($k = 30; $k -le $HoldS; $k += 30) { Start-Sleep 30; Shot "hold$k" }; return }
Start-Sleep 1
Shot lobby
Step bo1a 'press 0 UP'; Step bo1a 'press 0 A'                                               # A: Start Match
Until bo1a 'cl_ingame 1 120000'
Until bo1b 'cl_ingame 1 60000'
Start-Sleep 12                                                                              # opening flash, first zombies
Shot match
