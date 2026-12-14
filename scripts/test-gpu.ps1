<#
.SYNOPSIS
  Verify an off-screen SDMA fill and copy using the running BC250Display.
  No driver installation, trust changes, drawing, system-memory DMA or reboot.
  -WhatIf checks the adapter, firmware and tools without enabling device access.
.DESCRIPTION
  Run as Administrator. Firmware startup can hang the GPU. The v2 driver
  temporarily allows raw escapes from other local processes during the test.
  Close other GPU tools first. GART, scratch and PSP stay initialized afterwards.
#>
[CmdletBinding(SupportsShouldProcess)]
param([switch]$Interactive)
$ErrorActionPreference = 'Stop'
if ($Interactive) {
    # The double-click launcher provides its own console so results remain
    # visible without leaving an elevated interactive shell open afterwards.
    $result = 0
    try {
        & $PSCommandPath -WhatIf:$WhatIfPreference | Out-Host
        if (-not $WhatIfPreference) {
            Write-Host 'La GPU completo la copia. Se verificaron los datos y el escritorio sigue activo.' -ForegroundColor Green
        }
    } catch {
        Write-Host $_ -ForegroundColor Red
        $result = 1
    }
    [void](Read-Host 'Presiona Enter para cerrar')
    exit $result
}
. (Join-Path $PSScriptRoot 'display-driver.ps1')
$root = Split-Path -Parent $PSScriptRoot
$ctl = Join-Path $root 'out\Release\bc250ctl.exe'
$demo = Join-Path $root 'out\Release\bc250demo.exe'
$fw = Join-Path $root 'firmware\cyan_skillfish2_sdma.bin'
$adapter = Get-Bc250Adapter
if ($adapter.Service -ne 'BC250Display' -or $adapter.Problem -or -not $adapter.Started -or
    $adapter.HardwareId -notlike 'PCI\VEN_1002&DEV_13FE&*' -or $adapter.DeveloperMode -or
    $adapter.Inf -ne (Get-Bc250Fallback).Inf) {
    throw 'Requires the running, signed BC250Display on 1002:13FE with developer mode off.'
}

function Invoke-ProbeTool([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Exe $Arguments failed ($LASTEXITCODE)." }
}

# Hold these files open for reading throughout the test. In particular an
# older bc250demo treats unrecognized commands as requests to draw on screen.
$locks = @()
try {
    foreach ($path in $ctl, $demo, $fw) { $locks += [IO.File]::OpenRead($path) }
    if (-not [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($demo)).Contains('BC250_SMOKE_V1')) {
        throw 'bc250demo lacks the off-screen smoke command. Rebuild the user tools.'
    }
    if ((Get-FileHash -InputStream $locks[2]).Hash -ne '15D0D3626DA7F2513F03B13BB7E02EEEECCAB276276AE27D0B6067B5F25E9E95') {
        throw 'The SDMA image differs from the tested Cyan Skillfish firmware.'
    }
    Invoke-ProbeTool $ctl 'probe-check'
    if (-not $PSCmdlet.ShouldProcess($adapter.InstanceId, 'Temporarily enable BC-250 developer mode and run an off-screen GPU copy')) {
        return
    }
    $principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Run test-gpu.ps1 from an administrator PowerShell.'
    }
    $key = $adapter.DriverKey
    if ($key -notmatch '^HKLM:\\SYSTEM\\CurrentControlSet\\Control\\Class\\\{4d36e968-e325-11ce-bfc1-08002be10318\}\\\d{4}$') {
        throw 'Unexpected driver key.'
    }

    # A crash must not permanently leave the raw developer API enabled.
    # The recovery action uses only Windows reg.exe with this exact class key.
    $taskName = 'BC250-EndGpuTest'
    $action = New-ScheduledTaskAction -Execute (Join-Path ([Environment]::SystemDirectory) 'reg.exe') `
        -Argument "add $($key.Replace('HKLM:', 'HKLM')) /v DeveloperMode /t REG_DWORD /d 0 /f"
    $triggers = @(
        New-ScheduledTaskTrigger -Once -At (Get-Date).AddMinutes(1)
        New-ScheduledTaskTrigger -AtStartup
    )
    $settings = New-ScheduledTaskSettingsSet -StartWhenAvailable -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
    Register-ScheduledTask -TaskName $taskName -Action $action -Trigger $triggers -Settings $settings `
        -User 'SYSTEM' -RunLevel Highest -Description 'Turn off temporary BC250Display developer access after an interrupted GPU test' | Out-Null
    try {
        $current = Get-Bc250Adapter
        if ($current.InstanceId -ne $adapter.InstanceId -or $current.DriverKey -ne $key -or
            $current.Service -ne 'BC250Display' -or $current.Inf -ne $adapter.Inf -or
            $current.DeveloperMode -or -not $current.Started) { throw 'Adapter state changed before the test.' }
        Set-ItemProperty -LiteralPath $key -Name DeveloperMode -Type DWord -Value 1
        try {
            Invoke-ProbeTool $ctl @('probe-start', $fw)
            Invoke-ProbeTool $demo 'smoke'
        } finally {
            try { Invoke-ProbeTool $ctl 'stop' }
            finally { Set-ItemProperty -LiteralPath $key -Name DeveloperMode -Type DWord -Value 0 }
        }
    } finally {
        if ((Get-ItemPropertyValue -LiteralPath $key -Name DeveloperMode) -eq 0) {
            Unregister-ScheduledTask -TaskName $taskName -Confirm:$false
        }
    }
    Invoke-ProbeTool $ctl 'probe-check'
    $mode = Wait-Bc250DisplayMode $adapter.InstanceId 'BC250Display' (Get-Bc250InfHash "$env:SystemRoot\INF\$($adapter.Inf)")
    Write-Host "PASS  BC250Display $mode, SDMA halted, DeveloperMode off." -ForegroundColor Green
} finally {
    foreach ($file in $locks) { $file.Dispose() }
}
