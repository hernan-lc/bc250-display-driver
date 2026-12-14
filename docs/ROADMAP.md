# Roadmap and status

Legend: **code** = written and builds (locally and in CI); **HW-tested** = verified on a real BC-250;
⚠️ = partially working (the kernel side runs but the Windows/display integration fails).
Nothing past M1 runs unless you ask for it (`bc250ctl` with `DeveloperMode`, or by installing the
experimental `BC250Kmd` driver), so a fresh install of `BC250Display` behaves like a display-only driver.

| # | Milestone | Code | HW-tested on a BC-250 | How to test |
|---|---|---|---|---|
| 0 | Display-only on the GOP framebuffer (`BC250Display.sys`) | ✅ | ✅ 1920×1080 | `install.ps1` |
| M1 | BAR5 registers, memory layout, SMU (fw 88.6.0), GFX clock (1500 MHz) | ✅ | ✅ | `bc250ctl info` (see `docs/hw-info-m1.txt`) |
| M2 | IH ring 0 + ISR, **MSI** interrupts | ✅ | ✅ SDMA trap → IH → ISR | `bc250ctl fulltest` |
| M3 | GCVM VMID0: system aperture + flat 256 MiB GART | ✅ | ✅ SDMA writes a system page through the GART | `bc250ctl fulltest` |
| M4c | Firmware loading through the **PSP** (KM ring, TMR, LOAD_IP_FW) | ✅ | ✅ SDMA0, CE, PFP, ME, RLC loaded | `bc250ctl fulltest` |
| M4 | SDMA0 ring: WRITE_LINEAR / FENCE / TRAP | ✅ | ✅ 79 µs | `bc250ctl fulltest` |
| M4b | RLC + CP graphics ring, PM4 | ✅ | ✅ SET_UCONFIG_REG + WRITE_DATA (11 µs) | `bc250ctl fulltest` |
| M4d | MEC compute queue (HQD), MEC firmware via PSP | ✅ | ✅ WRITE_DATA + RELEASE_MEM (26 µs) | `bc250ctl fulltest` |
| M5a | Indirect buffers + fences; GPU fill into the scanout | ✅ | ✅ rectangle drawn on screen | `bc250ctl submit-test`, `fill-rect` |
| M5b | `BC250Kmd.sys` experimental render driver | Partial | ⚠️ Code 43 on 2026-11-22 and 2026-12-14, no desktop | Keep BC250Display active |
| M6a | `libbc250` (escape API) + `bc250demo` | ✅ | ✅ fill+copy 64 KiB, color bars | `bc250demo` |
| M6b | `libbc250wddm` (D3DKMT winsys) + `bc250kmdtest` | ✅ | ❌ blocked by the M5b display failure | `bc250kmdtest` |
| M6c | Mesa RADV on Windows (Vulkan) | ❌ | ❌ | — |
| M7 | Direct3D via DXVK | ❌ | ❌ | — |

### Current state (2026-12-14)

The original experimental driver reached `KmdBringUpStep=8` with status 0 but
failed to produce a desktop. The recorded adapter query masks showed types 1 and
47 only. Query 47 (`DXGKQAITYPE_64BITONLYCAPS`) returned `STATUS_NOT_SUPPORTED`
for a four-byte output. This identifies a missing response. The trace alone
cannot establish the cause of the original black screen.

The staged display-only package was restored on the BC-250 without rebooting.
Windows reported a 1920×1080 desktop and problem code 0. See
[BOOT-RECOVERY.md](BOOT-RECOVERY.md) for the verified recovery procedure.

The subsequent live trial of `5.7.9.391` reached GPU step 8 again. Queries
1 and 47 succeeded, with no recorded segment query or mode commit. The
kernel reported `0xC00000E5` and PnP Code 43. Fixing query 47 alone did
not resolve startup. The user reported a frozen desktop. The fallback
binding took effect but only worked after a power cycle.

After that trial the source changed to report the reserved legacy version
field consistently in both capability queries, declare the four-byte pitch
and exclude overlapping copies. See Microsoft's
[driver capabilities](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmddi/ns-d3dkmddi-_dxgk_drivercaps)
and [presentation capabilities](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmddi/ns-d3dkmddi-_dxgk_presentationcaps).
The KMD now records which stop callback ran to distinguish an ordinary stop
from a [POST handoff](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/dispmprt/nc-dispmprt-dxgkddi_stop_device_and_release_post_display_ownership).
The corresponding DxgKrnl event 549 reported `0xC0000059` (revision mismatch).
Windows [validates the mandatory features of a WDDM 1.2 driver](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/wddm-v1-2-driver-enforcement).

The KMD now reads the firmware files and fixes the node count during
`StartDevice`. It waits for VidMm's first valid segment descriptor array
before programming GART, interrupts, PSP and command rings. A failure after
the two recorded capability queries therefore skips those hardware writes.
This sequence is covered by a host test.

The `5.44.33.754` live trial on build 26100 acquired the 1920×1080 POST
surface. After `StartDevice` the only recorded query was `DRIVERCAPS`
(masks `2` and `0`, `KmdCapsReported=0`). The query returned success.
DxgKrnl logged event 549 with `0xC0000059` and reason 3 again. Windows
reported Code 43 before a segment query or mode commit. Preparation passed,
engine startup stayed pending at step 4 and the POST release path returned
1920×1080. The guard recovered BC250Display live. The event does not name
the rejected field. Neither zero nor `0x1000` produced a working KMD.

The next source changes cover part of [GDI buffer translation](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmddi/nc-d3dkmddi-dxgkddi_renderkm)
in host tests. `DxgkDdiRenderKm` handles solid PATCOPY fills and SRCCOPY
between separate off-screen RGB32 surfaces. It validates the batch before
emitting SDMA packets and relocations, and resumes across clipped rows.
[CPU-visible staging surfaces](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmdt/ne-d3dkmdt-_d3dkmdt_gdisurfacetype)
use the coherent aperture. Other required operations and formats are missing.
`SupportKernelModeCommandBuffer` stays clear. These changes run downstream
of the failed capability check and have not resolved Code 43.

The updated KMD handles the x64-only query and both segment descriptor layouts.
It uses WDDM contexts for the two engines, validates and relocates supported
commands, mirrors native 32-bit primary updates to the GOP surface and reports
software frame timing at a nominal 60 Hz. The build exercises these paths offline
using WDK structures and mock callbacks. Hardware acceptance still requires the
KMD itself to start, commit a mode, display a stable desktop and pass `bc250kmdtest`.
The working display-only driver remains the recommended desktop driver.

The driver follows Microsoft's
[context and device handle rules](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmddi/ns-d3dkmddi-_dxgk_vidschcaps)
and [presentation patching contract](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmddi/nc-d3dkmddi-dxgkddi_present).
It keeps the older render capabilities because a [full WDDM 1.2 declaration](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/wddm-driver-and-feature-caps)
requires additional features including DirectFlip and per-engine timeout recovery.

### Hardware findings (BC-250, cyan_skillfish2)

- With the latest DDI version and `DxgkDdiEscape`, dxgkrnl fails `AddDevice` (0xC0000182): the driver
  declares `DXGKDDI_INTERFACE_VERSION_WIN8`, and `DRIVERCAPS` must accept the WIN8-sized buffer.
- The microcode ports (`SDMA0_UCODE_*`, `CP_HYP_*`, RLC ucode) are **protected**: direct writes are
  dropped and read back as `FFFFFFFF`. Firmware must be loaded through the PSP (sOS is already running).
- SDMA `FENCE` needs `MTYPE=UC` (header bits 16–18) or the value stays in the GPU cache.
- The GPU does not raise the legacy INTx line: the INF requests **MSI**, and the IH uses `RPTR_REARM`.
- CP graphics: the earlier stall (`CP_STAT=80008000`, PFP busy, ring rptr 0) was resolved by
  halting RLC and soft-resetting CP/RLC before loading microcode, and by loading MEC firmware
  as well; M4b and M4d are now verified on hardware (see commits `953e165`, `40a2bae`, `eb6749b`).
- Earlier BC250Kmd trials logged event 549 and generated `0x193` and `0x1A8`
  live dumps during display startup. The display-only adapter has a separate
  initialization path and can work on this board independently of those failures.

## Test sequence on the BC-250

With the signed display-only driver already working, use the bounded test
first. The Release binaries and Cyan Skillfish SDMA firmware must be present.

```powershell
.\scripts\test-gpu.ps1 -WhatIf
.\scripts\test-gpu.ps1            # Administrator, may hang during firmware startup
```

On 2026-12-14, two live runs on the `13FE` board reported fences 1 and 2
in 6 µs each. The first used pattern `250F00D0` and the second used
`250F00D1` with the existing GART mapping. Both 256-byte blocks contained
the expected new pattern each time. The test did not
start IH, CP or MEC, map a system test page, or draw on the screen. After
the test SDMA was halted, developer mode was off and the desktop still
reported 1920×1080, PnP code 0. The measured interval covers submission
through fence completion, excluding setup and readback.

### Extended bring-up for driver development

```powershell
.\scripts\build.ps1
.\scripts\get-firmware.ps1                 # cyan_skillfish2_{sdma,rlc,pfp,me,ce,mec}.bin -> firmware\

# A) display-only driver + escape tests
.\scripts\install.ps1                      # as Administrator
.\out\Release\bc250ctl.exe info            # M1, read-only
.\out\Release\bc250ctl.exe devmode on      # as Administrator
.\out\Release\bc250ctl.exe fulltest firmware   # M3 + M2 + M4 + M4b
.\out\Release\bc250ctl.exe submit-test     # M5a
.\out\Release\bc250demo.exe                # M6a, color bars drawn by the GPU
.\out\Release\bc250ctl.exe devmode off     # as Administrator

# B) Read-only preflight for an experimental trial
.\scripts\install-kmd-safe.ps1 -WhatIf
```

For a planned hardware trial with recovery available, see [BOOT-RECOVERY.md](BOOT-RECOVERY.md).
A real installation can blank the display or hang the GPU. After a successful switch and a
verified active desktop, `out\Release\bc250kmdtest.exe` exercises SDMA fill and copy on
node 0 and PM4 writes on node 1 if available. `scripts\restore-display.ps1` restores
the staged display-only driver. Neither the installer nor the guard initiates a reboot.

## Known gaps and risks

- **Direct3D and Vulkan**. The x64 `bc250umd.dll` implements stub entry points
  that return `E_NOTIMPL`. Hardware D3D and Vulkan remain unavailable.
- **Display**. Only the native unrotated GOP mode is supported by BC250Kmd.
  The software frame timer cannot synchronize to physical DCN scanout. Tearing
  remains possible. Overlapping screen copies and scaling are unsupported.
- **GFXOFF**: M4b disables the RLC↔SMU handshake (`RLC_PG_CNTL[23]`) so GFX stays powered.
  Before M4b, GC registers may read as `0`/`FFFFFFFF` if the SMU power-gated GFX.
- **VRAM layout**: driver scratch at 64–72 MiB, `BC250Kmd` VRAM segment from 128 MiB to the end of
  BAR0/carve-out; BAR0 and the carve-out must be large enough (`bc250ctl info` shows both).
- **VMID0 only**. The KMD accepts a restricted command set with checked allocation
  references. Hardware address spaces remain shared. The separate display-only
  developer escapes can submit raw commands and should stay off on a regular desktop.
- **CP**. The MEC compute queue runs in the bring-up tests. Shader dispatch,
  SH_MEM programming and per-process virtual memory remain outstanding.
- **Paging and timeouts**. CPU transfers through BAR0 wait for SDMA. The wait
  yields after 50 short polls, with a two-second deadline. Other firmware/MMIO polls,
  interrupt delivery and timeout recovery still require hardware stress testing.

## What M6c (Mesa RADV on Windows) still needs

RADV already supports gfx1013. On top of `libbc250wddm`:

| `radeon_winsys` | `libbc250wddm` |
|---|---|
| `buffer_create` / `buffer_destroy` | `bc250w_bo_create` / `bc250w_bo_destroy` |
| `buffer_map` / `buffer_unmap` | `bc250w_bo_map` / `bc250w_bo_unmap` |
| `ctx_create` | `bc250w_ctx_create(node)` |
| `cs_add_buffer`, relocations | `bc250w_use_bo` / `bc250w_emit_addr` (patch list) |
| `cs_submit` | `bc250w_submit` (`D3DKMTRender`) |
| `ctx_wait_idle`, fences | `D3DKMTLock` today; WDDM monitored fences need a WDDM 2.x KMD |

Kernel work before RADV can run shaders: compute queue (MEC firmware, HQD/MQD), SH_MEM_CONFIG and
APE bases, per-process VMIDs with multi-level page tables (WDDM 2.0 GpuMmu), and a Windows build of
Mesa with the new winsys (`src/amd/vulkan/winsys/`), the RADV ICD JSON and loader registration.
