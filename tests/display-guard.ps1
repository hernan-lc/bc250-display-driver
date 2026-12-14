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
function Get-Content { $signal }
function Add-Content {}
function Restore-MockDisplay { $result.Restored = $true }
function Unregister-ScheduledTask { $result.Disarmed = $true }
function Get-Bc250Adapter { $adapter }
function Get-Bc250Fallback { @{ Inf = 'oem32.inf' } }
function Get-Bc250InfHash { $hash }
function Get-CimInstance([string]$class) {
    if ($class -eq 'Win32_OperatingSystem') { return @{ LastBootUpTime = $boot } }
    if ($mode) {
        [pscustomobject]@{ PNPDeviceID = 'GPU'; ConfigManagerErrorCode = 0; CurrentHorizontalResolution = 1920; CurrentVerticalResolution = 1080 }
    }
}
function Get-WinEvent {
    if ($eventXml) {
        $item = [pscustomobject]@{}
        Add-Member -InputObject $item -MemberType ScriptMethod -Name ToXml -Value { $eventXml }
        $item
    }
}

# Fail closed if a new call or redirection bypasses these mocks.
$mocks = 'Start-Sleep', 'Get-Content', 'Add-Content', 'Restore-MockDisplay', 'Unregister-ScheduledTask',
         'Get-Bc250Adapter', 'Get-Bc250Fallback', 'Get-Bc250InfHash', 'Get-CimInstance', 'Get-WinEvent'
$unsafe = $guard.Ast.Find({
    param($node)
    $node -is [Management.Automation.Language.RedirectionAst] -or
    ($node -is [Management.Automation.Language.InvokeMemberExpressionAst] -and $node.Extent.Text -ne '$_.ToXml()')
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

$state = @{ InstanceId = 'GPU'; FallbackInf = 'oem32.inf'; Armed = Get-Date; KmdHash = 'match'; TrialId = 'trial' }
$cases = @(
    # Scenario, boot day relative to installation, problem, active mode, event, INF hash, restore, disarm
    @('live OK',          -1,  0, $true,  '', 'match', $false, $false),
    @('restart pending',  -1, 14, $false, '', 'match', $false, $false),
    @('live failure',     -1, 43, $false, '', 'match', $true,  $true),
    @('boot OK',           1,  0, $true,  '', 'match', $false, $true),
    @('package replaced',  1, 43, $false, '', 'other', $false, $true),
    @('missing mode',      1,  0, $false, '', 'match', $true,  $true),
    @('disabled service',  1, 32, $false, '', 'match', $true,  $true),
    @('BC-250 event',      1,  0, $true, 'VEN_1002&amp;DEV_13FE', 'match', $true,  $true),
    @('unrelated event',   1,  0, $true, 'VEN_1002&amp;DEV_15D8', 'match', $false, $true),
    @('post-start error', -1, 43, $false, '', 'match', $true,  $true, 'trial'),
    @('unstable mode',    -1,  0, $true,  '', 'match', $true,  $true, 'trial'),
    @('old signal',       -1,  0, $true,  '', 'match', $false, $false, 'old'),
    @('signal at boot',    1,  0, $true,  '', 'match', $false, $true, 'trial'),
    @('different driver', -1, 43, $false, '', 'other', $false, $false, 'trial')
)
foreach ($case in $cases) {
    $scenario, $days, $problem, $mode, $eventXml, $hash, $wantRestore, $wantDisarm, $signal = $case
    $boot = $state.Armed.AddDays($days)
    $adapter = @{ InstanceId = 'GPU'; Service = 'BC250Kmd'; Inf = 'oem33.inf'; Problem = $problem; Started = ($problem -eq 0) }
    $result = @{ Restored = $false; Disarmed = $false; Seconds = 0 }
    & $guard
    $seconds = if ($days -lt 0 -and $signal -eq 'trial') { 1 } else { 90 }
    if ($result.Restored -ne $wantRestore -or $result.Disarmed -ne $wantDisarm -or $result.Seconds -ne $seconds) {
        throw "Guard failed for '$scenario': restored=$($result.Restored), disarmed=$($result.Disarmed)."
    }
}
Write-Host "PASS display-guard ($($cases.Count) offline cases)"
