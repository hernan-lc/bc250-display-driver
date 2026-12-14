# BC250Display — Windows driver for the AMD BC-250

A community **WDDM** driver for the AMD BC-250 board
(APU *Cyan Skillfish*, gfx1013, `PCI\VEN_1002&DEV_13FE`, and the `DEV_143F` variant).

It started from Microsoft's **KMDOD** sample
([Windows-driver-samples/video/KMDOD](https://github.com/microsoft/Windows-driver-samples/tree/main/video/KMDOD), MS-PL),
a complete, proven display-only WDDM driver, and grows toward GPU access milestone by milestone.
Register offsets and init sequences are taken from the Linux `amdgpu` driver (MIT-licensed files only).

## Status

| Milestone | Code | Tested on hardware |
|---|---|---|
| Display-only on the UEFI GOP framebuffer | ✅ | ✅ 1920×1080 |
| M1 registers, SMU, memory layout (`bc250ctl info`) | ✅ | ✅ |
| M2 interrupts (IH ring + MSI) | ✅ | ✅ SDMA trap → IH → ISR |
| M3 GPU memory (GCVM + GART) | ✅ | ✅ |
| M4 SDMA engine (firmware via PSP, ring, fences) | ✅ | ✅ |
| M4b RLC + CP graphics ring, PM4 | ✅ | ✅ |
| M4d MEC compute queue + MEC firmware | ✅ | ✅ |
| M5a command submission + GPU fill into the screen | ✅ | ✅ |
| M5b `BC250Kmd.sys` experimental render driver | Builds, passes offline tests | ⚠️ Code 43 and a frozen desktop on Windows build 26100. Use BC250Display. |
| M6a `libbc250` (escapes) + demo | ✅ | ✅ |
| M6b `libbc250wddm` (D3DKMT winsys) + `bc250kmdtest` | ✅ | ❌ blocked by M5b display |
| M6c Mesa RADV (Vulkan), M7 Direct3D | not started | — |

Details, test sequence and risks: [docs/ROADMAP.md](docs/ROADMAP.md).

### Test the installed display-only driver

On a `1002:13FE` with BC250Display running, use [Probar-BC250.cmd](Probar-BC250.cmd)
to check the GPU copy engine without installing anything. The launcher uses
the Release tools and the local `firmware\cyan_skillfish2_sdma.bin`. For a
read-only check run `.\scripts\test-gpu.ps1 -WhatIf` in 64-bit PowerShell.

Save your work and close other GPU tools before the live test. Firmware
initialization can hang the board. The test needs administrator rights and
temporarily enables raw driver commands for all local clients. It initializes
GART and the PSP, starts SDMA and verifies two 256-byte blocks outside the
framebuffer. It stops SDMA and turns developer mode off afterwards. GART,
the scratch mapping and PSP resources remain initialized until driver stop.
The test does not install a driver, change boot settings or restart Windows.

The test succeeded on this board at 1920×1080. A pass verifies GPU memory
operations only. The Windows desktop still uses the display-only driver.

### Current state (2026-12-14)

**Use BC250Display for the desktop.** The BC-250 on Windows build 26100 was still bound
to a disabled BC250Kmd service with Code 32. Restoring the previously staged BC250Display
package brought the desktop back at 1920×1080, 32 bpp, with PnP problem code 0 and
developer mode off. No reboot was needed. See [recovery instructions](docs/BOOT-RECOVERY.md).

**BC250Kmd version 5.7.9.391 froze the desktop on this board.** Windows briefly
reported a started device and then stopped it with Code 43. The rollback task
reselected BC250Display, but the screen only recovered after a power cycle.
**BC250Kmd 5.44.33.754 also failed with Code 43.** Windows rejected the
adapter after querying its capabilities, before GPU engine startup. The
guard restored BC250Display at 1920×1080 without a reboot. We removed the
failed package and its certificate. The later off-screen GDI changes have
only passed host tests. The x64 user-mode DLL is a stub. Hardware Direct3D
and Vulkan rendering remain unavailable.

### Layout

| Path | What |
|---|---|
| `src/` | KMDOD-based WDDM driver (`BC250Display.sys`) |
| `src/gpu/` | BC-250 hardware layer (M1–M5a, CP in `bc250_gpu_cp.cxx`) and the escape protocol |
| `src/kmd/` | `BC250Kmd.sys`: full WDDM driver (experimental, `package/bc250kmd.inf`) |
| `tools/bc250ctl/` | control and test tool |
| `umd/libbc250/` | header-only API over private escapes |
| `umd/libbc250wddm/` | header-only winsys over D3DKMT for `BC250Kmd` |
| `umd/bc250demo/`, `umd/bc250kmdtest/` | clients that build and submit command buffers |
| `tools/genregs.py` | regenerates `src/gpu/bc250_regs.h` from Linux amdgpu headers |
| `tools/repair-windows-boot.py` | offline SYSTEM-hive repair from Linux (`--apply`) |
| `scripts/get-firmware.ps1` | downloads `cyan_skillfish2_*.bin` from linux-firmware |
| `scripts/restore-display.ps1`, `guard-display.ps1` | Staged display-only recovery and automatic live/first-boot checks |
| `scripts/install-kmd-safe.ps1` | KMD install with backup, fallback and auto-revert |

Things that are **not** supported: suspend S3/S4 (the installer disables sleep), hardware mode changes,
multiple monitors.

## Build

Requirements: Visual Studio 2022 with **Desktop development with C++**,
**MSVC v143 – Spectre-mitigated libs (x64/x86)** and the **Windows Driver Kit** component.
WDK/SDK headers and tools are restored from NuGet.

```powershell
.\scripts\build.ps1 -Configuration Release
```

The build runs the host tests and writes the display-only package and tools to
`out\Release\` and the experimental package to `out\Release\kmd\`. It keeps the
previous packages in a timestamped directory. Run `.\scripts\test.ps1` to repeat the
offline tests without generating certificates, installing a driver or touching the GPU.
The build script creates a temporary test certificate, signs the `.sys` and the `.cat`, exports the `.cer`
and deletes the private key.

> NuGet fails with "path too long" in deep folders: clone into a short path such as `C:\src\bc250`.

### CI (GitHub Actions)

Runs only when driver files change (not for docs). Builds Release only, caches the WDK and cancels
superseded runs. Debug builds: **Actions** → *Run workflow*. Artifact `BC250Display-Release` (kept 14 days).

## Install on the BC-250

1. Disable **Secure Boot** in the BC-250 firmware (required for test-signed drivers).
2. Keep your **BitLocker recovery key** at hand; the script suspends BitLocker for one reboot.
3. PowerShell as Administrator:

```powershell
.\scripts\install.ps1 -EnableTestSigning
```

Reboot, then:

```powershell
.\scripts\install.ps1
```

4. Device Manager should show **"AMD BC-250 Display-Only Adapter"**.

To go back to the Microsoft Basic Display Adapter:

```powershell
.\scripts\uninstall.ps1
```

## Troubleshooting

- Event Viewer → System, source `BC250Display`.
- **Code 32 after a KMD trial** with a previously installed display-only package.
  Check `.\scripts\restore-display.ps1 -WhatIf` first. Run the same script without
  `-WhatIf` as Administrator to restore that package without forcing a reboot.
- **Code 43**. Check POST width, the adapter query trace and DxgKrnl event 549.
  On this board the KMD acquired the framebuffer and still failed with a
  revision mismatch. See the [diagnostic notes](docs/BOOT-RECOVERY.md).
- **Black screen after a KMD trial**. In Safe Mode try `scripts\restore-display.ps1`
  if the staged display-only package is intact. See [the recovery guide](docs/BOOT-RECOVERY.md)
  if Windows cannot start.
- **After installing `BC250Kmd` the machine seems not to boot**: see
  [`docs/BOOT-RECOVERY.md`](docs/BOOT-RECOVERY.md). Fastest path from Linux:
  `python3 tools/repair-windows-boot.py --apply`; from WinRE:
  `scripts\recover-boot.ps1`. Check the paths and service names before using offline
  repair tools. The automatic fallback cannot guarantee a working screen.

## License

Derived from Microsoft Windows-driver-samples under MS-PL (`LICENSE-MS-PL.txt`).
Code ported from Linux `amdgpu` comes from MIT-licensed files; their notices are kept in the files.
