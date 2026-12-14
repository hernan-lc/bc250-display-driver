<#
.SYNOPSIS
  Build and run the BC-250 host tests without a driver install or GPU access.
  Requires the Visual Studio x64 tools and the NuGet packages from build.ps1.
#>
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
if (-not $vs) { throw 'MSVC x64 build tools are required.' }
$version = (Get-Content "$vs\VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt" -Raw).Trim()
$vc = "$vs\VC\Tools\MSVC\$version"
$cl = "$vc\bin\Hostx64\x64\cl.exe"
$wdk = "$root\packages\Microsoft.Windows.WDK.x64.10.0.26100.6584\c\Include\10.0.26100.0"
$sdk = "$root\packages\Microsoft.Windows.SDK.CPP.10.0.26100.6584\c\Include\10.0.26100.0"
$lib = "$root\packages\Microsoft.Windows.SDK.CPP.x64.10.0.26100.6584\c"
$out = "$root\x64\tests"
New-Item -ItemType Directory -Force $out | Out-Null

function Invoke-DriverTest([string]$Source, [string]$Name, [switch]$KernelHeaders, [switch]$Kmd, [switch]$C17) {
    $extension = 'cpp'
    $options = @('/nologo', '/W4', '/WX', '/O1', '/MT', '/Gy', "/I$root\src")
    $env:INCLUDE = "$vc\include;$sdk\ucrt;$sdk\shared;$sdk\um"
    if ($KernelHeaders) {
        $env:INCLUDE = "$wdk\km;$wdk\km\crt;$wdk\shared;$env:INCLUDE"
        $options += @('/Gz', '/GR-', '/Zp8', '/Zc:wchar_t-', '/wd4603', '/wd4627', '/wd4986', '/wd4987',
                      '/D_WIN64', '/D_AMD64_', '/DAMD64', '/D_WIN32_WINNT=0x0A00', '/DWINVER=0x0A00',
                      '/DWINNT=1', '/DNTDDI_VERSION=0xA000010', "/FI$sdk\shared\warning.h")
    } elseif ($C17) {
        $extension = 'c'
        $options += '/std:c17'
    } else {
        $options += '/EHsc'
    }
    if ($Kmd) { $options += '/DBC250_KMD' }
    & $cl @options "$root\tests\$Source.$extension" "/Fo$out\$Name.obj" "/Fe$out\$Name.exe" /link /OPT:REF
    if ($LASTEXITCODE) { throw "Compilation failed for $Name" }
    & "$out\$Name.exe"
    if ($LASTEXITCODE) { throw "$Name failed at line or exit code $LASTEXITCODE" }
    Write-Host "PASS $Name"
}

$oldLib, $oldInclude = $env:LIB, $env:INCLUDE
try {
    $env:LIB = "$vc\lib\x64;$lib\um\x64;$lib\ucrt\x64"
    Invoke-DriverTest vidpn display-vidpn -KernelHeaders
    Invoke-DriverTest vidpn kmd-vidpn -KernelHeaders -Kmd
    Invoke-DriverTest kmd_packets kmd-packets
    Invoke-DriverTest kmd_client kmd-client
    Invoke-DriverTest smoke smoke -C17
    Invoke-DriverTest kmd kmd -KernelHeaders -Kmd
    & "$root\tests\display-guard.ps1"
    & "$root\tests\display-mode.ps1"
} finally {
    $env:LIB, $env:INCLUDE = $oldLib, $oldInclude
}
