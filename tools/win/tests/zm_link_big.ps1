# Two copies of Zombies on this PC over System Link with several local players each (8-player experiment):
# A (127.0.0.3, pipe bo1a) hosts with -PadsA local players, B (127.0.0.2, pipe bo1b, user2) joins with -PadsB.
# Both get --bo1zm_max_clients=<MaxClients>. Screens: D:\Temp2\dev\out\big_*.png.
# Not 127.0.0.1: the SDK maps the loopback address to "this console" (XNetInAddrToXnAddr), so a joiner sent its
# lobby keep-alives to itself and the host dropped it after party_clientTimeout (12 s).
param([int]$PadsA = 4, [int]$PadsB = 1, [int]$MaxClients = 8, [string[]]$Extra = @(), [string[]]$HostCmd = @())
$c = 'D:\Temp2\dev\tools\bo1ctl.py'
$net = @('--net_system_link_peers=127.0.0.2,127.0.0.3') + $Extra
if ($MaxClients -ne 4) { $net += "--bo1zm_max_clients=$MaxClients" }
D:\Temp2\dev\run.ps1 zm -Pads $PadsA -Pipe bo1a -Extra (@('--net_lan_address=127.0.0.3') + $net)
D:\Temp2\dev\run.ps1 zm -Pads $PadsB -Pipe bo1b -Keep -Extra (@('--net_lan_address=127.0.0.2', '--user_data_root=D:/Temp2/user2') + $net)
function Step($pipe, $line) { py -I $c --pipe $pipe $line.Split(' ') | Out-Null }
function Shot($name) {
  py -I $c --pipe bo1a raw shot "D:\Temp2\dev\out\big_${name}_a.png" | Out-Null
  py -I $c --pipe bo1b raw shot "D:\Temp2\dev\out\big_${name}_b.png" | Out-Null
}
$ja = Start-Job { py -I $using:c --pipe bo1a run D:\Temp2\dev\tests\zm_systemlink.txt }
$jb = Start-Job { py -I $using:c --pipe bo1b run D:\Temp2\dev\tests\zm_systemlink.txt }
$ja, $jb | Wait-Job -Timeout 150 | Out-Null
foreach ($p in 'bo1a', 'bo1b') { Step $p 'press 0 A'; Start-Sleep 2; Step $p 'press 0 A' }   # notice OK, System Link
Start-Sleep 5
foreach ($hc in $HostCmd) { py -I $c --pipe bo1a raw cmd $hc | Out-Null }
Step bo1a 'press 0 DOWN'; Step bo1a 'press 0 A'                                            # A: Create Game
Start-Sleep 6
for ($i = 1; $i -lt $PadsA; ++$i) { Step bo1a "press $i A"; Start-Sleep 2 }                # A's other players join
Step bo1b 'press 0 A'                                                                       # B: Join Game (list)
Start-Sleep 8
Shot list
Step bo1b 'press 0 A'                                                                       # B: join the host
Start-Sleep 5; Shot lobby5; Start-Sleep 5; Shot lobby10; Start-Sleep 10; Shot lobby20
for ($i = 1; $i -lt $PadsB; ++$i) { Step bo1b "press $i A"; Start-Sleep 2 }                # B's other players join
Start-Sleep 4
Shot lobby
Step bo1a 'press 0 UP'; Step bo1a 'press 0 A'                                               # A: Start Match
Start-Sleep 75
Shot match
