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

# A successful Start-ScheduledTask only queues the action. Acknowledge this
# installation after the SYSTEM process has loaded its helpers and state.
if ($state.TrialId) {
    Set-Content -LiteralPath "$PSScriptRoot\ready.txt" -Value $state.TrialId -Encoding ASCII
}

try {
    # Only a failure reported by this installation may shorten the grace
    # period. Avoid requiring WMI to be available early during startup.
    $failed = $false
    $pending = $state.TrialId
    for ($second = 0; $second -lt 90; $second++) {
        Start-Sleep -Seconds 1
        if ($pending -and
            (Get-Content -LiteralPath "$PSScriptRoot\failed.txt" -ErrorAction SilentlyContinue) -eq $state.TrialId) {
            $pending = $false
            $boot = (Get-CimInstance Win32_OperatingSystem -ErrorAction SilentlyContinue).LastBootUpTime
            if ($boot -and $boot -le $state.Armed) {
                $failed = $true
                break
            }
        }
    }
    $boot = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime
    $live = $boot -le $state.Armed
    if ($live -and $state.WaitForBind -and -not $failed) {
        # Never race a second NewDev call against an outstanding installation.
        # A new boot has no live installer and must ignore the previous marker.
        for ($retry = 0; $retry -le 120; $retry++) {
            if ((Get-Content -LiteralPath "$PSScriptRoot\bound.txt" -ErrorAction SilentlyContinue) -eq $state.TrialId) { break }
            if ($retry -eq 120) { throw 'Display installation is still pending. Keeping the startup guard armed.' }
            Start-Sleep -Seconds 1
        }
    }
    $since = if ($live) { $state.Armed } else { $boot }
    $adapter = Get-Bc250Adapter
    if ($adapter.InstanceId -ne $state.InstanceId) {
        throw 'The guarded adapter is no longer present.'
    }

    $verifyFallback = -not $live -and $adapter.Service -eq 'BC250Display' -and $adapter.Inf -eq $state.FallbackInf
    if ($adapter.Service -eq 'BC250Kmd' -and $adapter.Inf -match '^oem\d+\.inf$' -and
        (Get-Bc250InfHash "$env:SystemRoot\INF\$($adapter.Inf)") -eq $state.KmdHash) {
        # CM_PROB_NEED_RESTART is expected for a deferred live switch.
        if ($live -and $adapter.Problem -eq 14) { return }
        $reason = $null
        if (-not $adapter.Started -or $adapter.Problem -ne 0) {
            $reason = "BC250Kmd did not start (PnP problem $($adapter.Problem))"
        } elseif ($failed) {
            $reason = 'The installer could not confirm a stable BC250Kmd display'
        } else {
            # A started devnode alone does not mean that a mode set succeeded.
            $video = Get-CimInstance Win32_VideoController | Where-Object PNPDeviceID -EQ $state.InstanceId
            if ($video.ConfigManagerErrorCode -ne 0 -or -not $video.CurrentHorizontalResolution -or -not $video.CurrentVerticalResolution) {
                $reason = 'No active display mode on the BC-250'
            }
        }

        # Read the diagnostic even when PnP already reported Code 43. On build
        # 26100 the event has a numeric vendor, status and reason but no name.
        $events = Get-WinEvent -FilterHashtable @{
            LogName = 'Microsoft-Windows-DxgKrnl-Admin'
            Id = 549
            StartTime = $since
        } -ErrorAction SilentlyContinue
        $amd = $null
        foreach ($record in $events) {
            if ($record.Id -ne 549 -or $record.TimeCreated -lt $since) { continue }
            $xml = $record.ToXml() -as [xml]
            if (-not $xml.Event.EventData) { continue }
            $fields = @{}
            foreach ($data in $xml.Event.EventData.ChildNodes) {
                if ($data.Name) { $fields[$data.Name] = $data.InnerText }
            }
            $status = $fields.Status -as [uint32]
            $failure = $fields.FailureReason -as [uint32]
            if ($fields.GraphicsVendorId -and ($fields.GraphicsVendorId -as [uint32]) -ne 4098) { continue }
            $payload = $xml.Event.EventData.ChildNodes.InnerText -join ' '
            if ($payload -match '(PCI\\VEN_[0-9A-F]{4}&DEV_[0-9A-F]{4}[^\s\\]*\\[A-Z0-9&]+)') {
                if ($Matches[1] -ne $state.InstanceId) { continue }
            } elseif ($payload -match '(VEN_[0-9A-F]{4}&DEV_[0-9A-F]{4})') {
                if ($state.InstanceId -notlike "*$($Matches[1])&*") { continue }
            } elseif ($payload -notmatch '\bBC250Kmd\b') {
                # A vendor-only startup failure is ambiguous with two AMD
                # displays. Include failed devnodes in the inventory.
                if (($fields.GraphicsVendorId -as [uint32]) -ne 4098 -or $failure -ne 3 -or
                    $status -lt 2147483648 -or $fields.GraphicsDeviceId -or $fields.DeviceId) { continue }
                if ($null -eq $amd) {
                    $amd = @(Get-CimInstance Win32_PnPEntity -Filter "PNPClass='Display' AND Present=TRUE" -OperationTimeoutSec 3 -ErrorAction SilentlyContinue |
                        Where-Object DeviceID -Like 'PCI\VEN_1002&*')
                }
                if ($amd.Count -ne 1 -or $amd[0].DeviceID -ne $state.InstanceId) { continue }
            }
            if ($reason) { $reason += '. ' }
            $reason += 'DxgKrnl event 549 on the BC-250'
            if ($fields.Status -and $null -ne $status) { $reason += ' Status=0x{0:X8}' -f $status }
            if ($fields.FailureReason -and $null -ne $failure) { $reason += " FailureReason=$failure" }
            break
        }
        if ($reason) {
            if ((Get-Bc250Fallback).Inf -ne $state.FallbackInf) {
                throw 'The staged display-only driver has changed since the guard was armed.'
            }
            Add-Content -LiteralPath $log -Value "$(Get-Date -Format o) $reason. Rebinding $($state.FallbackInf)."
            & "$PSScriptRoot\restore-display.ps1" *>&1 | Out-File -FilePath $log -Append -Encoding Default
            $verifyFallback = $true
            $live = $false
        }
    }

    # A deferred restore can return normally with a restart warning.
    if ($verifyFallback) {
        $current = Get-Bc250Adapter
        if ($current.InstanceId -ne $state.InstanceId -or $current.Service -ne 'BC250Display' -or
            $current.Inf -ne $state.FallbackInf -or (Get-Bc250Fallback).Inf -ne $state.FallbackInf) {
            throw 'BC250Display restore has not taken effect. Keeping the startup guard armed.'
        }
        $fallbackHash = Get-Bc250InfHash "$env:SystemRoot\INF\$($state.FallbackInf)"
        $null = Wait-Bc250DisplayMode $state.InstanceId 'BC250Display' $fallbackHash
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
