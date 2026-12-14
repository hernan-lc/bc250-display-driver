<#
.SYNOPSIS
  Check the experimental driver after a live switch and at the next startup.
  Only the original adapter and attempted package may be rolled back. Recovery
  never changes boot options or forces a restart. Errors leave the guard armed.
#>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'display-driver.ps1')
$state = Import-Clixml -LiteralPath "$PSScriptRoot\guard.xml"
$log = Join-Path $PSScriptRoot 'guard.log'

try {
    Start-Sleep -Seconds 90
    $boot = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime
    $live = $boot -le $state.Armed
    $since = if ($live) { $state.Armed } else { $boot }
    $adapter = Get-Bc250Adapter
    if ($adapter.InstanceId -ne $state.InstanceId) {
        throw 'The guarded adapter is no longer present.'
    }

    if ($adapter.Service -eq 'BC250Kmd' -and $adapter.Inf -match '^oem\d+\.inf$' -and
        (Get-Bc250InfHash "$env:SystemRoot\INF\$($adapter.Inf)") -eq $state.KmdHash) {
        # CM_PROB_NEED_RESTART is expected for a deferred live switch.
        if ($live -and $adapter.Problem -eq 14) { return }
        $reason = $null
        if (-not $adapter.Started) {
            $reason = "BC250Kmd did not start (PnP problem $($adapter.Problem))"
        } else {
            # A started devnode alone does not mean that a mode set succeeded.
            $video = Get-CimInstance Win32_VideoController | Where-Object PNPDeviceID -EQ $state.InstanceId
            if (-not $video.CurrentHorizontalResolution -or -not $video.CurrentVerticalResolution) {
                $reason = 'No active display mode on the BC-250'
            }
            $events = Get-WinEvent -FilterHashtable @{
                LogName = 'Microsoft-Windows-DxgKrnl-Admin'
                Id = 549
                StartTime = $since
            } -ErrorAction SilentlyContinue
            if ($events | Where-Object { $_.ToXml() -match 'BC250Kmd|VEN_1002&amp;DEV_(13FE|143F)' }) {
                $reason = 'DxgKrnl event 549 on the BC-250'
            }
        }
        if ($reason) {
            if ((Get-Bc250Fallback).Inf -ne $state.FallbackInf) {
                throw 'The staged display-only driver has changed since the guard was armed.'
            }
            Add-Content -LiteralPath $log -Value "$(Get-Date -Format o) $reason. Rebinding $($state.FallbackInf)."
            & "$PSScriptRoot\restore-display.ps1" *>&1 | Out-File -FilePath $log -Append -Encoding Default
            $live = $false
        }
    }

    # A successful live switch still needs a first-boot check. If the hardware
    # was subsequently rebound to a different package, leave that choice alone.
    if (-not $live) {
        Unregister-ScheduledTask -TaskName 'BC250-DisplayGuard' -Confirm:$false
    }
} catch {
    Add-Content -LiteralPath $log -Value "$(Get-Date -Format o) $_"
    throw
}
