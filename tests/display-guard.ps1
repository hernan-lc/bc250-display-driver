# Exercise only the guard's decision block. Never load display-driver.ps1 or
# run the scheduled task, read a live device, write a log, or switch drivers.
$ErrorActionPreference = 'Stop'
$source = Get-Content -LiteralPath "$PSScriptRoot\..\scripts\guard-display.ps1" -Raw
$blocks = @([scriptblock]::Create($source).Ast.FindAll({
    param($node) $node -is [Management.Automation.Language.TryStatementAst]
}, $true))
$restore = '& "$PSScriptRoot\restore-display.ps1" *>&1 | Out-File -FilePath $log -Append -Encoding Default'
if ($blocks.Count -ne 1 -or -not $blocks[0].Extent.Text.Contains($restore)) {
    throw 'Guard structure changed. Check the offline mocks before running this test.'
}
$guard = [scriptblock]::Create($blocks[0].Extent.Text.Replace($restore, 'Restore-MockDisplay'))

function Start-Sleep { $result.Seconds++ }
function Get-Content {
    param($LiteralPath)
    if ($LiteralPath -like '*\bound.txt') {
        if ($scenario -eq 'stalled bind' -or ($scenario -eq 'slow bind' -and $result.Seconds -lt 93)) { return 'old' }
        return 'trial'
    }
    $signal
}
function Add-Content { param($LiteralPath, $Value) $result.Log += $Value }
function Restore-MockDisplay {
    $result.Restored = $true
    if ($scenario -ne 'deferred restore') {
        $adapter.Service = 'BC250Display'
        $adapter.Inf = $state.FallbackInf
    }
}
function Wait-Bc250DisplayMode {
    if ($args[0] -ne $state.InstanceId -or $args[1] -ne 'BC250Display' -or $args[2] -ne 'match') { throw 'Unexpected mode check' }
    $result.Checked = $true
    if ($scenario -in 'failed restore', 'failed DOD boot') { throw 'Mock no stable mode' }
}
function Unregister-ScheduledTask { $result.Disarmed = $true }
function Get-Bc250Adapter { $adapter }
function Get-Bc250Fallback { @{ Inf = 'oem32.inf' } }
function Get-Bc250InfHash { $hash }
function Get-CimInstance([string]$class, [string]$Filter) {
    if ($class -eq 'Win32_OperatingSystem') { return @{ LastBootUpTime = $boot } }
    if ($class -eq 'Win32_PnPEntity') {
        if ($Filter -ne "PNPClass='Display' AND Present=TRUE") { throw 'Unexpected inventory filter' }
        if ($scenario -eq 'inventory unavailable') { return }
        if ($scenario -ne 'only another AMD') { [pscustomobject]@{ DeviceID = $state.InstanceId } }
        if ($scenario -in 'second AMD', 'only another AMD', 'other AMD plus Code 43') {
            [pscustomobject]@{ DeviceID = 'PCI\VEN_1002&DEV_15D8&REV_00\4&4321' }
        }
        [pscustomobject]@{ DeviceID = 'PCI\VEN_8086&DEV_1234&REV_00\4&5678' }
        return
    }
    if ($mode) {
        [pscustomobject]@{ PNPDeviceID = $state.InstanceId; ConfigManagerErrorCode = 0; CurrentHorizontalResolution = 1920; CurrentVerticalResolution = 1080 }
    }
}
function Get-WinEvent([hashtable]$FilterHashtable) {
    if ($eventXml) {
        $start = if ($days -gt 0) { $boot } else { $state.Armed }
        if ($FilterHashtable.StartTime -ne $start -or $FilterHashtable.Id -ne 549 -or
            $FilterHashtable.LogName -ne 'Microsoft-Windows-DxgKrnl-Admin') { throw 'Unexpected event filter' }
        $created = if ($scenario -like 'stale *') { $start.AddSeconds(-1) } else { $start.AddSeconds(1) }
        $item = [pscustomobject]@{ Id = 549; TimeCreated = $created }
        Add-Member -InputObject $item -MemberType ScriptMethod -Name ToXml -Value { $eventXml }
        $item
    }
}

# Fail closed if a new call or redirection bypasses these mocks.
$mocks = 'Start-Sleep', 'Get-Content', 'Add-Content', 'Restore-MockDisplay', 'Unregister-ScheduledTask',
         'Get-Bc250Adapter', 'Get-Bc250Fallback', 'Get-Bc250InfHash', 'Get-CimInstance', 'Get-WinEvent', 'Wait-Bc250DisplayMode'
$unsafe = $guard.Ast.Find({
    param($node)
    $node -is [Management.Automation.Language.RedirectionAst] -or
    ($node -is [Management.Automation.Language.InvokeMemberExpressionAst] -and $node.Extent.Text -ne '$record.ToXml()')
}, $true)
if ($unsafe) { throw "Unexpected guard operation: $unsafe" }
$commands = $guard.Ast.FindAll({ param($node) $node -is [Management.Automation.Language.CommandAst] }, $true)
foreach ($command in $commands) {
    $name = $command.GetCommandName()
    if ($name -in 'Where-Object', 'Get-Date') { continue }
    if ($name -notin $mocks -or (Get-Command $name).ScriptBlock.File -ne $PSCommandPath) {
        throw "Unexpected guard command: $command"
    }
}

$state = @{ InstanceId = 'PCI\VEN_1002&DEV_13FE&REV_00\4&1234'; FallbackInf = 'oem32.inf'; Armed = Get-Date; KmdHash = 'match'; TrialId = 'trial' }
$state.WaitForBind = $true
$event549 = "<Event xmlns='http://schemas.microsoft.com/win/2004/08/events/event'><System><EventID>549</EventID></System>" +
    "<EventData><Data Name='GraphicsVendorId'>4098</Data><Data Name='Status'>3221225561</Data>" +
    "<Data Name='FailureReason'>3</Data></EventData></Event>"
$otherDevice = $event549.Replace('</EventData>', "<Data Name='GraphicsDeviceId'>5592</Data></EventData>")
$otherInstance = $event549.Replace('</EventData>', "<Data Name='InstanceId'>PCI\VEN_1002&amp;DEV_13FE&amp;REV_00\4&amp;9999</Data></EventData>")
$legacy = '<Event><EventData><Data>VEN_1002&amp;DEV_13FE</Data></EventData></Event>'
$cases = @(
    # Scenario, boot day relative to installation, problem, active mode, event, INF hash, restore, disarm
    @('live OK',          -1,  0, $true,  '', 'match', $false, $false),
    @('slow bind',        -1,  0, $true,  '', 'match', $false, $false),
    @('stalled bind',     -1, 43, $false, '', 'match', $false, $false),
    @('deferred restore', -1, 43, $false, '', 'match', $true,  $false, 'trial'),
    @('failed restore',   -1, 43, $false, '', 'match', $true,  $false, 'trial'),
    @('failed DOD boot',   1, 43, $false, '', 'match', $false, $false),
    @('healthy DOD boot',  1,  0, $true,  '', 'match', $false, $true),
    @('restart pending',  -1, 14, $false, '', 'match', $false, $false),
    @('live failure',     -1, 43, $false, '', 'match', $true,  $true),
    @('boot OK',           1,  0, $true,  '', 'match', $false, $true),
    @('package replaced',  1, 43, $false, '', 'other', $false, $true),
    @('missing mode',      1,  0, $false, '', 'match', $true,  $true),
    @('disabled service',  1, 32, $false, '', 'match', $true,  $true),
    @('BC-250 event',      1,  0, $true, $legacy, 'match', $true,  $true),
    @('unrelated event',   1,  0, $true, $legacy.Replace('13FE','15D8'), 'match', $false, $true),
    @('post-start error', -1, 43, $false, '', 'match', $true,  $true, 'trial'),
    @('unstable mode',    -1,  0, $true,  '', 'match', $true,  $true, 'trial'),
    @('old signal',       -1,  0, $true,  '', 'match', $false, $false, 'old'),
    @('signal at boot',    1,  0, $true,  '', 'match', $false, $true, 'trial'),
    @('different driver', -1, 43, $false, $event549, 'other', $false, $false, 'trial'),
    @('numeric event',    -1,  0, $true, $event549, 'match', $true, $true),
    @('actual Code 43',   -1, 43, $false, $event549, 'match', $true, $true, 'trial'),
    @('numeric at boot',   1,  0, $true, $event549, 'match', $true, $true),
    @('stale live',       -1,  0, $true, $event549, 'match', $false, $false),
    @('stale boot',        1,  0, $true, $event549, 'match', $false, $true),
    @('second AMD',       -1,  0, $true, $event549, 'match', $false, $false),
    @('only another AMD', -1,  0, $true, $event549, 'match', $false, $false),
    @('other AMD plus Code 43', -1, 43, $false, $event549, 'match', $true, $true),
    @('inventory unavailable', -1, 0, $true, $event549, 'match', $false, $false),
    @('other vendor',     -1,  0, $true, $event549.Replace('4098','4318'), 'match', $false, $false),
    @('other device',     -1,  0, $true, $otherDevice, 'match', $false, $false),
    @('other instance',   -1,  0, $true, $otherInstance, 'match', $false, $false),
    @('status success',   -1,  0, $true, $event549.Replace('3221225561','0'), 'match', $false, $false),
    @('unknown reason',   -1,  0, $true, $event549.Replace('>3<','>5<'), 'match', $false, $false)
)
foreach ($case in $cases) {
    $scenario, $days, $problem, $mode, $eventXml, $hash, $wantRestore, $wantDisarm, $signal = $case
    $boot = $state.Armed.AddDays($days)
    $adapter = @{ InstanceId = $state.InstanceId; Service = 'BC250Kmd'; Inf = 'oem33.inf'; Problem = $problem; Started = ($problem -eq 0) }
    $result = @{ Restored = $false; Disarmed = $false; Seconds = 0; Log = '' }
    if ($scenario -like '* DOD boot') {
        $adapter.Service = 'BC250Display'
        $adapter.Inf = $state.FallbackInf
    }
    $expectedError = switch ($scenario) {
        'deferred restore' { 'BC250Display restore has not taken effect*' }
        'failed restore' { 'Mock no stable mode' }
        'failed DOD boot' { 'Mock no stable mode' }
        'stalled bind' { 'Display installation is still pending*' }
    }
    try {
        & $guard
        if ($expectedError) { throw "Expected guard error for $scenario" }
    } catch {
        if (-not $expectedError -or $_.Exception.Message -notlike $expectedError) { throw }
    }
    if (($scenario -like '* DOD boot' -or ($wantRestore -and $scenario -ne 'deferred restore')) -and -not $result.Checked) {
        throw "Missing fallback display check for $scenario"
    }
    $seconds = if ($days -lt 0 -and $signal -eq 'trial') { 1 } else { 90 }
    if ($scenario -eq 'slow bind') { $seconds = 93 }
    if ($scenario -eq 'stalled bind') { $seconds = 210 }
    if ($result.Restored -ne $wantRestore -or $result.Disarmed -ne $wantDisarm -or $result.Seconds -ne $seconds) {
        throw "Guard failed for '$scenario': restored=$($result.Restored), disarmed=$($result.Disarmed)."
    }
    $expectStatus = $scenario -in 'numeric event', 'actual Code 43', 'numeric at boot'
    if (($result.Log -match 'Status=0xC0000059 FailureReason=3') -ne $expectStatus -or
        ($problem -eq 43 -and $wantRestore -and $result.Log -notmatch 'PnP problem 43')) {
        throw "Wrong diagnostic for '$scenario' in '$($result.Log)'"
    }
}
Write-Host "PASS display-guard ($($cases.Count) offline cases)"
