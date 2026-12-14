# Shared by the display recovery tool and the experimental installer.
if (-not [Environment]::Is64BitProcess) { throw 'Use 64-bit PowerShell.' }
if (-not ('BC250.DeviceSetup' -as [type])) {
    Add-Type -Namespace BC250 -Name DeviceSetup -MemberDefinition @'
[DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
public static extern uint CM_Locate_DevNodeW(out uint devInst, string deviceId, uint flags);
[DllImport("cfgmgr32.dll", ExactSpelling = true)]
public static extern uint CM_Get_DevNode_Status(out uint status, out uint problem, uint devInst, uint flags);
[DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true, ExactSpelling = true)]
private static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr hwnd, string hardwareId, string infPath, uint flags, out bool reboot);
public static bool Bind(string hardwareId, string infPath) {
    bool reboot;
    // INSTALLFLAG_FORCE selects this package even if a different one ranks higher.
    // INSTALLFLAG_NONINTERACTIVE prevents a hidden prompt when running as SYSTEM.
    if (!UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, hardwareId, infPath, 1 | 4, out reboot))
        throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
    return reboot;
}
'@
}

function Get-Bc250Adapter {
    # Locate only live devnodes. Old AMD adapters and disconnected instances may
    # have problem codes unrelated to the BC-250.
    $base = 'HKLM:\SYSTEM\CurrentControlSet'
    $devices = foreach ($key in Get-ChildItem "$base\Enum\PCI" | Where-Object PSChildName -Match '^VEN_1002&DEV_(13FE|143F)&') {
        foreach ($node in Get-ChildItem -LiteralPath $key.PSPath) {
            $id = "PCI\$($key.PSChildName)\$($node.PSChildName)"
            [uint32]$dev = 0
            $result = [BC250.DeviceSetup]::CM_Locate_DevNodeW([ref]$dev, $id, 0)
            if ($result -eq 0x0d) { continue } # CR_NO_SUCH_DEVNODE
            if ($result -ne 0) { throw "Cannot locate $id (CONFIGRET $result)." }
            [uint32]$status = 0
            [uint32]$problem = 0
            if ([BC250.DeviceSetup]::CM_Get_DevNode_Status([ref]$status, [ref]$problem, $dev, 0)) {
                throw "Cannot read the PnP status of $id."
            }
            $pnp = Get-ItemProperty -LiteralPath $node.PSPath
            $hwid = "PCI\$($key.PSChildName)"
            if ($pnp.Driver -notmatch '^\{4d36e968-e325-11ce-bfc1-08002be10318\}\\\d{4}$' -or $pnp.HardwareID -notcontains $hwid) {
                throw "Unexpected display class or hardware ID for $id."
            }
            $driverKey = "$base\Control\Class\$($pnp.Driver)"
            $driver = Get-ItemProperty -LiteralPath $driverKey
            [pscustomobject]@{
                InstanceId = $id
                HardwareId = $hwid
                Service = $pnp.Service
                Inf = $driver.InfPath
                DriverKey = $driverKey
                DeveloperMode = $driver.DeveloperMode
                Problem = $problem
                Started = (($status -band 8) -ne 0 -and ($status -band 0x400) -eq 0) # DN_STARTED, !DN_HAS_PROBLEM
            }
        }
    }
    if (@($devices).Count -ne 1) { throw 'Expected exactly one connected BC-250 display adapter.' }
    return $devices
}

function Get-Bc250InfHash([string]$Path) {
    # Windows PowerShell 5.1 skips Get-FileHash's path resolution under -WhatIf.
    $stream = [IO.File]::OpenRead($Path)
    try { (Get-FileHash -InputStream $stream).Hash } finally { $stream.Dispose() }
}

# NewDev can return success while dxgkrnl is still starting the adapter. On
# build 26100 the devnode briefly reported Started, followed by problem 43.
# Require consecutive samples of both the exact binding and its desktop mode.
function Wait-Bc250DisplayMode([string]$InstanceId, [string]$Service, [string]$InfHash) {
    $stable = 0
    $lastMode = ''
    for ($sample = 0; $sample -lt 20; $sample++) {
        Start-Sleep -Seconds 1
        $current = Get-Bc250Adapter
        if ($current.InstanceId -ne $InstanceId -or $current.Service -ne $Service -or
            $current.Inf -notmatch '^oem\d+\.inf$' -or
            (Get-Bc250InfHash "$env:SystemRoot\INF\$($current.Inf)") -ne $InfHash) {
            throw "Expected $Service on $InstanceId, found $($current.Service) / $($current.Inf)."
        }
        $stableNow = $false
        if ($current.Started -and $current.Problem -eq 0) {
            $video = Get-CimInstance Win32_VideoController -OperationTimeoutSec 3 |
                Where-Object PNPDeviceID -EQ $InstanceId
            if ($null -ne $video -and $video.ConfigManagerErrorCode -eq 0 -and
                $video.CurrentHorizontalResolution -gt 0 -and $video.CurrentVerticalResolution -gt 0) {
                $mode = "$($video.CurrentHorizontalResolution)x$($video.CurrentVerticalResolution)"
                $stableNow = $true
                if ($mode -ne $lastMode) { $stable = 0 }
                $lastMode = $mode
            }
        }
        if ($stableNow) {
            $stable++
            if ($stable -ge 5) { return $lastMode }
        } else {
            $stable = 0
        }
        if ($Service -eq 'BC250Kmd' -and $current.Problem -in 32, 43) { break }
    }
    throw "$Service / $($current.Inf) has no confirmed stable display mode (PnP problem $($current.Problem))."
}

function Get-Bc250Fallback {
    # Follow the installed service to its exact package, never the latest build
    # in the working tree or an arbitrary BC250Display.inf in the driver store.
    $service = Get-ItemProperty -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Services\BC250Display'
    if ($service.Type -ne 1 -or $service.Start -ne 3 -or
        $service.ImagePath -notmatch '^\\SystemRoot\\System32\\DriverStore\\FileRepository\\(bc250display\.inf_amd64_[0-9a-f]+)\\BC250Display\.sys$') {
        throw 'A demand-start BC250Display service with a DriverStore image is required.'
    }
    $dir = Join-Path ([Environment]::SystemDirectory) "DriverStore\FileRepository\$($Matches[1])"
    $hash = Get-Bc250InfHash "$dir\BC250Display.inf"
    $published = @($service.Owners | Where-Object {
        $_ -match '^oem\d+\.inf$' -and (Test-Path -LiteralPath "$env:SystemRoot\INF\$_") -and
        (Get-Bc250InfHash "$env:SystemRoot\INF\$_") -eq $hash
    })
    if ($published.Count -ne 1) { throw 'Could not identify a unique staged BC250Display package.' }
    foreach ($file in 'BC250Display.cat', 'BC250Display.sys') {
        $signature = Get-AuthenticodeSignature -LiteralPath "$dir\$file"
        if ($signature.Status -ne 'Valid') { throw "Invalid signature on $dir\$file ($($signature.Status))." }
    }
    [pscustomobject]@{ Directory = $dir; Inf = $published[0] }
}
