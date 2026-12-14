# Run only the post-bind polling helper with simulated PnP and WMI samples.
$ErrorActionPreference = 'Stop'
$source = Get-Content -LiteralPath "$PSScriptRoot\..\scripts\display-driver.ps1" -Raw
$wait = [scriptblock]::Create($source).Ast.Find({
    param($node)
    $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Wait-Bc250DisplayMode'
}, $true)
if (-not $wait) { throw 'Wait-Bc250DisplayMode is missing' }
. ([scriptblock]::Create($wait.Extent.Text))

function Start-Sleep { $clock.Ticks++ }
function Get-Bc250Adapter {
    $problem = switch ($scenario) {
        'delayed 43' { if ($clock.Ticks -gt 2) { 43 } else { 0 } }
        'fallback settles' { if ($clock.Ticks -le 3) { 43 } else { 0 } }
        default { 0 }
    }
    [pscustomobject]@{
        InstanceId = 'GPU'; Service = $expected; Inf = 'oem34.inf'
        Problem = $problem; Started = ($problem -eq 0)
    }
}
function Get-Bc250InfHash { if ($scenario -eq 'wrong package') { 'other' } else { 'match' } }
function Get-CimInstance {
    $width = 1920
    if ($scenario -eq 'mode changed' -and $clock.Ticks -lt 4) { $width = 1024 }
    if ($scenario -eq 'no mode') { $width = 0 }
    $problem = if ($scenario -eq 'WMI error') { 43 } else { 0 }
    $id = if ($scenario -eq 'other GPU') { 'other' } else { 'GPU' }
    [pscustomobject]@{
        PNPDeviceID = $id; ConfigManagerErrorCode = $problem
        CurrentHorizontalResolution = $width; CurrentVerticalResolution = 1080
    }
}

$cases = @(
    @('stable',            'BC250Kmd',     5, '1920x1080'),
    @('delayed 43',        'BC250Kmd',     3, 'PnP problem 43'),
    @('wrong package',     'BC250Kmd',     1, 'Expected BC250Kmd'),
    @('no mode',           'BC250Kmd',    20, 'no confirmed stable display'),
    @('WMI error',         'BC250Kmd',    20, 'no confirmed stable display'),
    @('other GPU',         'BC250Kmd',    20, 'no confirmed stable display'),
    @('mode changed',      'BC250Kmd',     8, '1920x1080'),
    @('fallback settles',  'BC250Display', 8, '1920x1080')
)
foreach ($case in $cases) {
    $scenario, $expected, $count, $want = $case
    $clock = @{ Ticks = 0 }
    try { $actual = Wait-Bc250DisplayMode 'GPU' $expected 'match' }
    catch { $actual = $_.Exception.Message }
    if ($actual -notlike "*$want*" -or $clock.Ticks -ne $count) {
        throw "Failed '$scenario' after $($clock.Ticks) samples with '$actual'"
    }
}
Write-Host "PASS display-mode ($($cases.Count) offline cases)"
