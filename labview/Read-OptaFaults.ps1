param(
    [string]$Address = (Get-Content -LiteralPath "$PSScriptRoot\Opta.address" -Raw).Trim(),
    [ValidateRange(100, 10000)][int]$TimeoutMs = 1500
)

$ErrorActionPreference = 'Stop'
$controller = [Net.IPAddress]::Parse($Address)
function Read-HistoryPacket([int]$Version, [string]$Nonce) {
    $request = [Text.Encoding]::ASCII.GetBytes("MAIZE$Version H $Nonce`n")
    $socket = [Net.Sockets.UdpClient]::new($controller.AddressFamily)
    $peer = [Net.IPEndPoint]::new($controller, 44820)
    try {
        $socket.Connect($peer)
        $socket.Client.ReceiveTimeout = $TimeoutMs
        [void]$socket.Send($request, $request.Length)
        return ,$socket.Receive([ref]$peer)
    }
    finally { $socket.Dispose() }
}

$version = 5
$nonce = [guid]::NewGuid().ToString('N').Substring(0, 8)
try { $packet = Read-HistoryPacket $version $nonce }
catch [Net.Sockets.SocketException] {
    if ($_.Exception.GetBaseException().SocketErrorCode -ne [Net.Sockets.SocketError]::TimedOut) { throw }
    $version = 4
    $nonce = [guid]::NewGuid().ToString('N').Substring(0, 8)
    $packet = Read-HistoryPacket $version $nonce
}
$fields = [Text.Encoding]::ASCII.GetString($packet).Split(',')
if ($packet.Length -gt 320 -or $fields.Length -lt 5 -or $fields[0] -cne "MAIZE${version}H" -or
    $fields[1] -cne $nonce -or $fields[2] -cnotin @('RAM', 'flash', 'flash error') -or
    $fields[3] -notmatch '^\d{1,10}$' -or [long]$fields[3] -gt 2147483647 -or
    $fields[4] -notmatch '^[0-5]$' -or $fields.Length -ne (5 + [int]$fields[4])) {
    throw 'The controller returned an invalid fault-history reply.'
}

$messages = @(
    'CLOSE / STOP input active or circuit unavailable.'
    'Actuator air permission missing.'
    'Lab opening enable missing.'
    'Independent coil-feed interlock unavailable.'
    'Panel input unavailable.'
    'Mode selector unavailable.'
    'Cryo gate reports conflicting end positions.'
    'Turbo gate reports conflicting end positions.'
    'Cryo gate position unknown outside permitted travel.'
    'Turbo gate position unknown outside permitted travel.'
    'Valve opening requests conflict with the sequence.'
    'Conflicting sequence requests.'
    'Installation unreleased. Opening outputs inhibited.'
    'Let-up and pump OPEN requested together.'
    'Pump opening blocked. Let-up closure required.'
    'Let-up blocked. Close Roughing, Turbo and Cryo first.'
    'Let-up blocked. Filament OFF unconfirmed.'
    'Roughing pump ready signal missing.'
    'Cryopump cold/ready permission missing.'
    'Turbo at-speed/ready signal missing.'
    'Turbo backing permission missing.'
    'Current qualified chamber pressure unavailable.'
    'Cryo pressure or entry dwell outside operating limit.'
    'Turbo pressure or entry dwell outside operating limit.'
    'Pump-path combination unavailable. Isolate Roughing from the Turbo and Cryo gates.'
    'Valve travel or isolation deadline expired.'
    'Sequence pressure unavailable or deadline expired.'
    'Gate position disagrees with the controller output.'
    'Vent gas / process-safe permission missing.'
    'Automatic sequence requires field qualification.'
    'Opening inhibited. Use Arm / Reset.'
    'Pumpdown blocked. Wait until all valves are closed.'
)
$requests = @('Roughing OPEN', 'Let-up OPEN', 'Turbo OPEN', 'Cryo OPEN', 'Pumpdown')
$hornetMessages = [ordered]@{
    '8' = 'Emission control failure'
    '16' = 'Broken filament'
    '32' = 'Degas failure'
    '64' = 'Overpressure'
    '128' = 'Ion current failure'
    '256' = 'Filament overvoltage'
    '512' = 'Filament overpower'
    '65536' = 'Filament start unconfirmed'
    '131072' = 'Safety feedback lost'
    '262144' = 'IG configuration outside permitted profile'
}

function Format-EstTime([long]$Seconds) {
    if ($Seconds -eq 0) { return 'Clock unavailable' }
    $est = [DateTimeOffset]::FromUnixTimeSeconds($Seconds).ToOffset([TimeSpan]::FromHours(-5))
    return $est.ToString('yyyy-MM-dd HH:mm:ss') + ' EST'
}

"Opta $Address | History storage $($fields[2]) | $(Format-EstTime $fields[3])"
if ($fields[4] -eq '0') { 'No recorded faults or refused commands.' }
for ($i = 5; $i -lt $fields.Length; ++$i) {
    $pattern = '^(\d{1,10}):([a-fA-F0-9]{1,8}):([a-fA-F0-9]{1,2}):([a-fA-F0-9]{1,8})'
    if ($version -eq 5) { $pattern += ':([a-fA-F0-9]{1,8})' }
    $entry = [regex]::Match($fields[$i], $pattern + '$')
    if (!$entry.Success -or [long]$entry.Groups[1].Value -gt 2147483647) {
        throw 'The controller returned an invalid fault-history entry.'
    }
    $cause = [Convert]::ToUInt32($entry.Groups[2].Value, 16)
    $command = [Convert]::ToUInt32($entry.Groups[3].Value, 16)
    $tripped = [Convert]::ToUInt32($entry.Groups[4].Value, 16)
    $hornet = if ($version -eq 5) { [Convert]::ToUInt32($entry.Groups[5].Value, 16) } else { 0 }
    $kind = if ($tripped) { 'TRIP' } elseif ($cause) { 'REFUSED' } else { 'HORNET' }
    $requested = for ($j = 0; $j -lt $requests.Count; ++$j) {
        if ($command -band (1 -shl $j)) { $requests[$j] }
    }
    "$(Format-EstTime $entry.Groups[1].Value)  $kind  $($requested -join ', ')".TrimEnd()
    for ($j = 0; $j -lt $messages.Count; ++$j) {
        if ($cause -band ([uint64]1 -shl $j)) { "  $($messages[$j])" }
    }
    foreach ($bit in $hornetMessages.Keys) {
        if ($hornet -band [uint32]$bit) { "  Hornet $($hornetMessages[$bit])" }
    }
}
