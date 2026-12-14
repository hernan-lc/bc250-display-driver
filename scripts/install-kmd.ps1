<#
.SYNOPSIS
  EXPERIMENTAL BC250Kmd install. Kept for compatibility: it now delegates to install-kmd-safe.ps1.
.DESCRIPTION
  The original version of this script deleted the BC250Display package before installing BC250Kmd.
  On hardware that left the machine with a black screen (BC250Kmd could not start, NOVGA blocked the
  Basic Display Adapter, and there was no fallback). See docs/BOOT-RECOVERY.md.
  The installer checks the staged BC250Display fallback, backs up the SYSTEM hive and arms a
  live and first-boot guard. Use -WhatIf to check prerequisites without changing the system.
#>
[CmdletBinding(SupportsShouldProcess)]
param([string]$PackageDir, [string]$Firmware)
& (Join-Path $PSScriptRoot 'install-kmd-safe.ps1') @PSBoundParameters
