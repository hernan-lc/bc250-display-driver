<#
.SYNOPSIS
  Rebind the connected BC-250 to its previously staged BC250Display driver.
  Use -WhatIf for a read-only check. Run the repair as Administrator.
  This never imports certificates, changes boot or power settings, or restarts Windows.
#>
[CmdletBinding(SupportsShouldProcess)]
param()
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'display-driver.ps1')

$adapter = Get-Bc250Adapter
$fallback = Get-Bc250Fallback
Write-Host "$($adapter.InstanceId): $($adapter.Service) / $($adapter.Inf), PnP problem $($adapter.Problem)"
Write-Host "Fallback: $($fallback.Inf) in $($fallback.Directory)"
if ($adapter.Service -notin 'BC250Kmd', 'BC250Display', 'BasicDisplay') {
    throw "Refusing to replace unrelated service '$($adapter.Service)'."
}
if ($adapter.Service -eq 'BC250Display' -and $adapter.Started -and $adapter.Inf -eq $fallback.Inf) {
    Write-Host 'The staged BC250Display driver is already running.'
    return
}
if (-not $PSCmdlet.ShouldProcess($adapter.InstanceId, "Turn off BC-250 DeveloperMode and bind BC250Display ($($fallback.Inf))")) {
    return
}
$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { throw 'Run this script as Administrator.' }

# NewDev expects a distribution directory outside Windows. Copy just the
# verified package into a fresh admin-owned directory, then remove our copies.
$source = Join-Path $env:ProgramFiles ("BC250-Restore-" + [guid]::NewGuid())
$files = 'BC250Display.inf', 'BC250Display.cat', 'BC250Display.sys'
New-Item -ItemType Directory -Path $source | Out-Null
try {
    foreach ($file in $files) {
        Copy-Item -LiteralPath (Join-Path $fallback.Directory $file) -Destination $source
    }
    if ($adapter.DeveloperMode) {
        Set-ItemProperty -LiteralPath $adapter.DriverKey -Name DeveloperMode -Value 0 -Type DWord
    }
    $reboot = [BC250.DeviceSetup]::Bind($adapter.HardwareId, "$source\BC250Display.inf")
} finally {
    foreach ($file in $files) {
        Remove-Item -LiteralPath (Join-Path $source $file) -Force -ErrorAction SilentlyContinue
    }
    [IO.Directory]::Delete($source)
}

if ($reboot) {
    Write-Warning 'Windows requested a restart. The display driver is pending verification. No restart was initiated.'
    return
}
$bound = Get-Bc250Adapter
if ($bound.InstanceId -ne $adapter.InstanceId -or $bound.Service -ne 'BC250Display' -or
    $bound.Inf -ne $fallback.Inf -or -not $bound.Started) {
    throw "Display recovery not confirmed: $($bound.Service) / $($bound.Inf), PnP problem $($bound.Problem)."
}
Write-Host "BC250Display is running on the BC-250 using $($bound.Inf)."
