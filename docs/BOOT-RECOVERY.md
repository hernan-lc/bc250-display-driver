# BC-250 display recovery

## If Windows is accessible

Run the read-only check in 64-bit PowerShell.

```powershell
.\scripts\restore-display.ps1 -WhatIf
```

If it finds one BC-250 and verifies its staged BC250Display package, use an
administrator PowerShell session for the repair. The screen may blink.

```powershell
.\scripts\restore-display.ps1
pnputil.exe /enum-devices /class Display /connected
.\out\Release\bc250ctl.exe info
```

The script switches the exact hardware ID to the signed display-only package
already in the DriverStore and disables developer mode on the recovered adapter.
It leaves boot settings, trusted certificates and power options alone. It never
forces a reboot. If Windows requests a restart, the new binding remains unverified
until after that restart. If no staged fallback exists, see the [display-only
installation instructions](../README.md#install-on-the-bc-250).

On 2026-12-14 the connected `DEV_13FE` adapter reported Code 32. The selected
`oem33.inf` pointed to a disabled BC250Kmd service whose driver image was missing.
The previous `oem32.inf` package was intact. Rebinding it restored the display at
1920×1080, 32 bpp, with PnP problem 0 and developer mode off, without a reboot.
OEM numbers vary across installations. The recovery tool discovers them.

### Live trials on Windows build 26100

BC250Kmd `5.7.9.391` initially reported `Started`. Windows then recorded
Kernel-PnP event 411 with status `0xC00000E5` and reported Code 43 without
an active resolution. The desktop froze. The guard selected BC250Display
again, but its live devnode still reported Code 43. Only after the user
powered the machine off and on did Windows confirm 1920×1080 and code 0.
The failed package and its trial certificate were subsequently removed.
Keep BC250Display active on this board.

The DxgKrnl admin log recorded event 549 at the same startup attempt.
Its XML identified AMD by `GraphicsVendorId=4098` and recorded
`FailureReason=3` with `Status=3221225561`. This is
[`0xC0000059 STATUS_REVISION_MISMATCH`](https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-erref/596a1078-e883-4972-9bbc-49e60bebca55).
The event does not identify the mismatched field. The guard now considers this
numeric form only when a single connected AMD display matches the guarded
device and the attempted INF. It retains the diagnostic alongside any PnP error.

In a second live trial, `5.44.33.754` failed with the same Code 43 and
event 549. The guard picked up the installer's failure signal, rebound the
same adapter to BC250Display and verified 1920×1080 before disarming.
Windows reported 32 bpp, problem 0 and developer mode off without a reboot.
After verification, the test operator removed the failed package and its
certificate from both machine stores. The guard itself leaves package and
certificate management to the operator.

## If the display stays black

Try Safe Mode and the staged recovery above. If you cannot reach Windows, the
repository also includes [a Linux offline repair tool](../tools/repair-windows-boot.py)
and [a WinRE script](../scripts/recover-boot.ps1). These modify offline system
settings and assume specific paths. Verify the Windows volume and backup before
using either one. The Linux tool defaults to a dry run. After an offline service
repair, check the actual display binding again. A disabled KMD can remain selected
and cause Code 32.

## Before a future experimental trial

`scripts\install-kmd-safe.ps1 -WhatIf` checks the current display binding,
fallback package, required files, test-signing mode and package signer. The
installer requires a running BC250Display fallback. A real installation backs up
SYSTEM, attempts a restore point, imports the supplied test certificate, stages
the KMD and starts a guard before switching drivers. Only use a package you trust.

The installer waits for the SYSTEM task to acknowledge the trial before
switching drivers. After a live switch, it requires five consecutive samples
with the expected driver, no device error and a stable resolution. A failed
check signals the guard to check early. Otherwise the guard checks the same
adapter and attempted package after about 90 seconds and again on the first
boot. It checks PnP status, the active resolution and
recent matching DxgKrnl failures. When a failure is detected it attempts to
rebind the verified display-only package. If NewDev is still switching drivers
at the end of the grace period, the live guard waits up to two more minutes
for that trial's completion marker. A timeout keeps the startup check armed.
The guard also verifies the fallback mode after recovery or a deferred
restore at startup. Check
`%SystemRoot%\System32\BC250Guard\guard.log` for rollback attempts. The guard
does not edit boot options, force a restart, or guarantee recovery from a hang,
a failed boot or a black image with a valid mode.

## Diagnosis cheat sheet

| Evidence | Where | Meaning |
|---|---|---|
| `0x193` live dump, param 1 `0x801` | `C:\Windows\LiveKernelReports\WATCHDOG\` | dxgkrnl live dump, device not ready |
| `0x1A8` live dump, param 1 `0xA` | same | monitor connected, no mode set succeeded |
| Event 549, `FailureReason=3` | `Microsoft-Windows-DxgKrnl-Admin.evtx` | adapter/DDI start failure |
| `Start=4` on `BC250Display` | SYSTEM hive | fallback driver disabled |
| `NOVGA` in `SystemStartOptions` | SYSTEM hive | Recorded on the working GOP desktop too. Check the live adapter binding separately. |
| `KmdQueryFailType=47` and `0xC00000BB` | display class key | older KMD rejected a four-byte 64-bit capabilities query |
| `KmdPrepare` | display class key | resource and firmware file checks before engine startup |
| `KmdBringUp=0x103` | display class key | engine startup pending, check `KmdPrepare` and the segment queries |
| `KmdBringUp=0` and `KmdBringUpStep=9` | display class key | both required and configured optional engines initialized in the revised KMD |
| `KmdVidPnPaths` and `KmdVidPnStatus` | display class key | path count and result of the latest recorded KMD mode commit |
| `KmdStopPath` | display class key | 0 for no recorded stop, 1 for ordinary stop, 2 for POST ownership release |
| `KmdPostWidth` and `KmdReleaseWidth` | display class key | KMD framebuffer widths at acquisition and handoff. Interpret the release value only for stop path 2. |

## Caveat

These steps require a machine that can complete firmware startup. If there
is no power or no POST, check the hardware before attempting Windows recovery.
