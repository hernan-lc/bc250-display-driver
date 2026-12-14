<#
.SYNOPSIS
  Experimental BC250Kmd installation with a verified display-only fallback.

.DESCRIPTION
  Requires BC250Display to be running. Backs up SYSTEM, attempts a restore
  point and registers a live and first-boot check before switching drivers.
  Neither this script nor its guard changes boot settings or restarts Windows.
  The guard cannot recover from a kernel hang or a failed boot.
#>
[CmdletBinding(SupportsShouldProcess)]
param([string]$PackageDir, [string]$Firmware)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'display-driver.ps1')
$root = Split-Path -Parent $PSScriptRoot
if (-not $PackageDir) { $PackageDir = Join-Path $root 'out\Release\kmd' }
if (-not $Firmware) { $Firmware = Join-Path $root 'firmware\cyan_skillfish2_sdma.bin' }

# Check the actual binding and signed package before modifying anything.
$adapter = Get-Bc250Adapter
$fallback = Get-Bc250Fallback
if ($adapter.Service -ne 'BC250Display' -or -not $adapter.Started -or $adapter.Inf -ne $fallback.Inf) {
    throw 'BC250Display must be running first. Use scripts\restore-display.ps1 to rebind the staged fallback.'
}

$inf = Join-Path $PackageDir 'BC250Kmd.inf'
foreach ($file in 'BC250Kmd.inf', 'BC250Kmd.sys', 'BC250Kmd.cat', 'bc250umd.dll') {
    if (-not (Test-Path -LiteralPath (Join-Path $PackageDir $file) -PathType Leaf)) {
        throw "$file not found. Build first with scripts\build.ps1"
    }
}
$inf = (Resolve-Path -LiteralPath $inf).Path
Write-Warning 'BC250Kmd 5.7.9.391 froze the desktop on Windows build 26100. Even with automatic rollback, display recovery required a power cycle.'
if (Select-String -LiteralPath $inf -Pattern '^\s*DriverVer\s*=\s*[^,]+,\s*5\.44\.33\.754\s*$' -Quiet) {
    Write-Warning 'This package (5.44.33.754) failed with Code 43 on build 26100. The guard restored BC250Display in that trial.'
}
if (-not (Test-Path $Firmware)) { throw "$Firmware not found. Run scripts\get-firmware.ps1 first." }
if ((Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control').SystemStartOptions -notmatch 'TESTSIGNING') {
    throw 'TESTSIGNING is off. Run scripts\install.ps1 -EnableTestSigning first.'
}
$cer = Join-Path $PackageDir 'BC250Display.cer'
$hasCertificate = Test-Path -LiteralPath $cer
if ($hasCertificate) {
    $cert = [Security.Cryptography.X509Certificates.X509Certificate2]::new((Resolve-Path -LiteralPath $cer).Path)
}
foreach ($file in 'BC250Kmd.sys', 'BC250Kmd.cat') {
    $signature = Get-AuthenticodeSignature -LiteralPath (Join-Path $PackageDir $file)
    if ($hasCertificate) {
        if ($signature.SignerCertificate.Thumbprint -ne $cert.Thumbprint) { throw "$file signer does not match $cer." }
    } elseif ($signature.Status -ne 'Valid') { throw "$file is not trusted and no test certificate was supplied." }
}
if (-not $PSCmdlet.ShouldProcess($adapter.InstanceId, "Install experimental BC250Kmd using $inf with fallback $($fallback.Inf)")) {
    return
}
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { throw 'Run this script as Administrator.' }
if ((Get-ScheduledTask -TaskName 'BC250-DisplayGuard' -ErrorAction SilentlyContinue).State -eq 'Running') {
    throw 'The previous display guard is still running.'
}

# 1. Backup + restore point
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$hive = "$env:SystemRoot\System32\config\SYSTEM"
# the live hive file is locked: export it with reg save
reg.exe save HKLM\SYSTEM "$hive.bc250-$stamp.bak" /y | Out-Null
if ($LASTEXITCODE -ne 0) { throw "reg save HKLM\SYSTEM failed ($LASTEXITCODE)" }
Write-Host "SYSTEM hive backed up to $hive.bc250-$stamp.bak"
try {
    Checkpoint-Computer -Description "Before BC250Kmd ($stamp)" -RestorePointType 'MODIFY_SETTINGS' -ErrorAction Stop -WarningVariable restoreWarnings | Out-Null
    if (-not $restoreWarnings) { Write-Host 'Restore point created.' }
}
catch { Write-Warning "Could not create restore point: $_" }

# 2. Firmware and package-specific test certificate
$fwDir = Join-Path $env:SystemRoot 'System32\drivers\bc250'
New-Item -ItemType Directory -Force $fwDir | Out-Null
Copy-Item -LiteralPath $Firmware -Destination "$fwDir\cyan_skillfish2_sdma.bin" -Force
foreach ($n in 'rlc', 'pfp', 'me', 'ce', 'mec') {
    $cp = Join-Path (Split-Path $Firmware) "cyan_skillfish2_$n.bin"
    if (Test-Path $cp) { Copy-Item $cp $fwDir -Force }
}
if ($hasCertificate) {
    foreach ($store in 'Root', 'TrustedPublisher') {
        certutil.exe -addstore -f $store $cer | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "Failed to import $cer into $store." }
    }
    foreach ($file in 'BC250Kmd.sys', 'BC250Kmd.cat') {
        $signature = Get-AuthenticodeSignature -LiteralPath (Join-Path $PackageDir $file)
        if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Thumbprint -ne $cert.Thumbprint) {
            throw "Windows did not verify $file after certificate import. The display driver was not switched."
        }
    }
}

# 3. Add the package to the driver store (BC250Display stays there as the fallback)
pnputil.exe /add-driver $inf
if ($LASTEXITCODE -ne 0 -and $LASTEXITCODE -ne 3010 -and $LASTEXITCODE -ne 259) { throw "pnputil failed ($LASTEXITCODE)" }

# 4. SYSTEM must never run code from a user-writable source checkout.
$guardDir = Join-Path ([Environment]::SystemDirectory) 'BC250Guard'
New-Item -ItemType Directory -Path $guardDir -Force | Out-Null
foreach ($file in 'display-driver.ps1', 'restore-display.ps1', 'guard-display.ps1') {
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot $file) -Destination $guardDir -Force
}
$trialId = [guid]::NewGuid().ToString()
$kmdHash = Get-Bc250InfHash $inf
[pscustomobject]@{
    TrialId = $trialId
    WaitForBind = $true
    InstanceId = $adapter.InstanceId
    FallbackInf = $fallback.Inf
    KmdHash = $kmdHash
    Armed = Get-Date
} | Export-Clixml -LiteralPath "$guardDir\guard.xml"
$guard = Join-Path $guardDir 'guard-display.ps1'
$shell = Join-Path ([Environment]::SystemDirectory) 'WindowsPowerShell\v1.0\powershell.exe'
$action = New-ScheduledTaskAction -Execute $shell `
    -Argument "-NoProfile -ExecutionPolicy Bypass -File `"$guard`""
$trigger = New-ScheduledTaskTrigger -AtStartup
$principal = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Minutes 20)
Register-ScheduledTask -TaskName 'BC250-DisplayGuard' -Force -Action $action -Trigger $trigger `
    -Principal $principal -Settings $settings -Description 'Auto-revert BC250Kmd if display fails after install' | Out-Null
Start-ScheduledTask -TaskName 'BC250-DisplayGuard'
$ready = $false
for ($attempt = 0; $attempt -lt 60; $attempt++) {
    Start-Sleep -Milliseconds 500
    if ((Get-Content -LiteralPath "$guardDir\ready.txt" -ErrorAction SilentlyContinue) -eq $trialId) {
        $ready = (Get-ScheduledTask -TaskName 'BC250-DisplayGuard').State -eq 'Running'
        if ($ready) { break }
    }
}
if (-not $ready) {
    throw 'The SYSTEM guard did not confirm startup. The display driver was not switched.'
}
Write-Host "Live and first-boot checks armed in $guardDir."

# 5. Bind the GPU to BC250Kmd explicitly. BC250Display ranks better (FeatureScore F8 vs FA), so a
#    plain "pnputil /install" keeps it; UpdateDriverForPlugAndPlayDevices(INSTALLFLAG_FORCE) installs
#    from this INF only, without deleting the fallback package.
#    The INF sets StartType=3. Never enable a stale KMD image before installing its replacement.
try {
    try {
        $reboot = [BC250.DeviceSetup]::Bind($adapter.HardwareId, $inf)
    } finally {
        # NewDev may still be switching the display after the guard's grace period.
        Set-Content -LiteralPath "$guardDir\bound.txt" -Value $trialId -Encoding ASCII
    }
    if ($reboot) {
        Write-Warning 'Windows requested a restart. The experimental driver is unverified. No restart was initiated.'
        return
    }
    $mode = Wait-Bc250DisplayMode $adapter.InstanceId 'BC250Kmd' $kmdHash
    Write-Host "Windows reports BC250Kmd at $mode. Check the physical screen before testing GPU commands."
} catch {
    # Only the guard performs recovery. Wake it early after a post-start
    # failure instead of racing a second bind against the scheduled task.
    Set-Content -LiteralPath "$guardDir\failed.txt" -Value $trialId -Encoding ASCII
    throw
}
