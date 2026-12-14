// SPDX-License-Identifier: MIT
// bc250demo - user-mode client of libbc250, the same way a UMD would use the winsys:
// builds SDMA command buffers on the CPU, submits them, waits for fences, checks results.
//
//   bc250demo            run the memory tests, then draw a test pattern on the screen
//   bc250demo nodraw     memory tests only
//   bc250demo smoke      verify one SDMA fill+copy in two 256-byte scratch blocks
#ifndef BC250_SMOKE_TEST
#define BC250_IMPLEMENTATION
#endif
#include "..\libbc250\bc250.h"
#include <stdio.h>
#include <string.h>

#define SCR_TEST 0x100000u   // BC250_SCR_TEST inside the driver's VRAM scratch window

static int check(const char* what, int r)
{
    printf("%-28s %s\n", what, bc250_strerror(r));
    return r;
}

// Escape v2 places the 8 MiB scratch window 64 MiB into BAR0. Check the
// reported GPU and CPU mappings independently before issuing any packet.
static int smoke_layout_ok(const BC250_INFO* info)
{
    const bc_u64 start = 64ull << 20, size = 8ull << 20;
    if (!info->ScratchMc || info->ScratchSize != size || info->ScratchMc < info->GcFbStart ||
        info->ScratchMc - info->GcFbStart != start || info->GcFbEnd < info->ScratchMc ||
        info->GcFbEnd - info->ScratchMc < size - 1 || info->Vram.Length < start + size ||
        !info->FramebufferSize || info->FramebufferPhys < info->Vram.PhysAddr) return 0;
    const bc_u64 fb = info->FramebufferPhys - info->Vram.PhysAddr;
    return fb < info->Vram.Length && info->FramebufferSize <= info->Vram.Length - fb &&
           (fb >= start + size || fb + info->FramebufferSize <= start);
}

static int smoke(bc250_device* dev, const BC250_INFO* info)
{
    if (info->VendorId != 0x1002 || (info->DeviceId != 0x13FE && info->DeviceId != 0x143F) ||
        !info->MmioMapped)
    {
        puts("smoke FAILED: no supported BC-250 with a mapped register BAR.");
        return 1;
    }
    if (!info->DeveloperMode)
    {
        puts("smoke unavailable: BC250Display DeveloperMode is off. No commands submitted.");
        return 1;
    }
    if (!info->GartReady || !info->SdmaReady)
    {
        puts("smoke unavailable: GART and SDMA must already be running. No commands submitted.");
        return 1;
    }
    if (!smoke_layout_ok(info))
    {
        puts("smoke FAILED: cannot verify the scratch window is separate from the framebuffer.");
        return 1;
    }

    // Read both blocks before choosing a pattern absent from every old word.
    // A previous run or a skipped write must never make this run pass.
    enum { Words = 64, Bytes = Words * 4 };
    bc_u32 data[2 * Words];
    if (check("read original source", bc250_vram_read(dev, SCR_TEST, Words, data)) ||
        check("read original destination", bc250_vram_read(dev, SCR_TEST + Bytes, Words, data + Words))) return 1;
    bc_u32 pattern = 0x250F00D0u;
    for (unsigned i = 0; i < 2u * Words; )
    {
        if (data[i] == pattern) { ++pattern; i = 0; }
        else ++i;
    }

    const bc_u64 src = info->ScratchMc + SCR_TEST, dst = src + Bytes;
    bc_u32 ib[17], n = 0, fence = 0, us = 0;
    n += bc250_emit_fill(ib + n, src, pattern, Bytes);
    n += bc250_emit_fill(ib + n, dst, ~pattern, Bytes);
    n += bc250_emit_copy(ib + n, src, dst, Bytes);
    if (check("SDMA scratch fill+copy", bc250_submit_ib(dev, ib, n, &fence, &us, NULL))) return 1;
    if (!fence)
    {
        puts("smoke FAILED: SDMA returned no completion fence.");
        return 1;
    }
    if (check("read source", bc250_vram_read(dev, SCR_TEST, Words, data)) ||
        check("read destination", bc250_vram_read(dev, SCR_TEST + Bytes, Words, data + Words))) return 1;
    for (unsigned i = 0; i < 2u * Words; ++i)
    {
        if (data[i] != pattern)
        {
            printf("smoke FAILED: %s scratch+0x%X expected %08X, read %08X (fence %u).\n",
                   i < (unsigned)Words ? "source" : "destination", SCR_TEST + i * 4, pattern, data[i], fence);
            return 2;
        }
    }
    printf("smoke PASSED: verified %u bytes (%u per block), pattern %08X, fence %u in %u us.\n",
           2u * Bytes, (unsigned)Bytes, pattern, fence, us);
    return 0;
}

static int demo(bc250_device* dev, int draw)
{
    // learn the scratch window GPU address with a NOP submission
    bc_u32 nop = 0, fence = 0, us = 0;
    bc_u64 scratch = 0;
    if (check("submit NOP", bc250_submit_ib(dev, &nop, 1, &fence, &us, &scratch))) return 1;
    const bc_u64 A = scratch + SCR_TEST;          // 64 KiB source
    const bc_u64 B = scratch + SCR_TEST + 0x10000; // 64 KiB destination

    // 1) fill A with a pattern, 2) copy A -> B, 3) read back B
    bc_u32 ib[64];
    bc_u32 n = 0;
    n += bc250_emit_fill(ib + n, A, 0xA5A5F00D, 0x10000);
    n += bc250_emit_fill(ib + n, B, 0, 0x10000);
    n += bc250_emit_copy(ib + n, A, B, 0x10000);
    if (check("fill+copy 64 KiB", bc250_submit_ib(dev, ib, n, &fence, &us, NULL))) return 1;
    printf("  fence %u in %u us\n", fence, us);

    bc_u32 back[4];
    if (check("read back", bc250_vram_read(dev, SCR_TEST + 0x10000 + 0xFFF0, 4, back))) return 1;
    int ok = back[0] == 0xA5A5F00D && back[3] == 0xA5A5F00D;
    printf("  last dwords of B: %08X %08X %08X %08X -> %s\n", back[0], back[1], back[2], back[3], ok ? "PASSED" : "FAILED");
    if (!ok) return 2;

    if (!draw) return 0;

    // 4) test pattern on the scanout buffer, drawn by the GPU (8 vertical color bars)
    static const bc_u32 bars[8] = { 0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0x0000FF, 0x000000 };
    const bc_u32 W = 800, H = 200, X0 = 40, Y0 = 40;
    for (bc_u32 i = 0; i < 8; ++i)
    {
        int r = bc250_fill_rect(dev, X0 + i * (W / 8), Y0, W / 8, H, bars[i]);
        if (r) return check("fill-rect", r);
    }
    puts("draw                         OK (color bars at 40,40; the desktop repaints over them)");
    return 0;
}

int main(int argc, char** argv)
{
    const int run_smoke = argc == 2 && !_stricmp(argv[1], "smoke");
    if (argc != 1 && !run_smoke && !(argc == 2 && !_stricmp(argv[1], "nodraw")))
    {
        puts("Usage: bc250demo [smoke|nodraw] (no arguments also draws color bars)");
        return 1;
    }

    if (run_smoke) puts("BC250_SMOKE_V1");
    bc250_device dev;
    if (check("open", bc250_open(&dev))) return 1;

    BC250_INFO info;
    int result = 1;
    if (!check("get-info", bc250_get_info(&dev, &info)))
    {
        printf("  %04X:%04X  SDMA %s  IH %s  GART %s\n", info.VendorId, info.DeviceId,
               info.SdmaReady ? "running" : "off", info.IhReady ? "on" : "off", info.GartReady ? "on" : "off");
        if (run_smoke) result = smoke(&dev, &info);
        else if (info.SdmaReady) result = demo(&dev, argc == 1);
        else puts("SDMA is not running. Initialize GART and load the SDMA firmware through the PSP first.");
    }
    bc250_close(&dev);
    return result;
}
