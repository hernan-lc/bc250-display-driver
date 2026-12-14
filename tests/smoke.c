// SPDX-License-Identifier: MIT
// cl /nologo /std:c17 /W4 /WX tests\smoke.c /Fo:x64\smoke.obj /Fe:x64\smoke.exe
// Run the real CLI and packet emitters against two blocks of ordinary host memory.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../umd/libbc250/bc250.h"

#ifdef NDEBUG
#error These tests require assertions.
#endif

static unsigned tokens;

// Suppress simulated hardware reports, including the expected failures.
static int report(const char* format, ...)
{
    if (!strcmp(format, "BC250_SMOKE_V1")) ++tokens;
    return 0;
}

#define BC250_SMOKE_TEST
#define main demo_main
#define printf report
#define puts report
#include "../umd/bc250demo/bc250demo.c"
#undef puts
#undef printf
#undef main

static unsigned opened, closed, reads, submits;
static BC250_INFO info;
static bc_u32 words[128];
static enum { NO_FAULT, NO_FENCE, SKIP_COPY, BAD_SOURCE, BAD_DEST, FAIL_READ, TIMEOUT } fault;

int bc250_open(bc250_device* dev)
{
    assert(tokens == 1 && !opened);
    ++opened;
    dev->adapter = 1;
    return BC250_OK;
}

void bc250_close(bc250_device* dev)
{
    assert(dev->adapter == 1 && !closed);
    ++closed;
    dev->adapter = 0;
}

int bc250_get_info(bc250_device* dev, BC250_INFO* out)
{
    assert(dev->adapter == 1);
    *out = info;
    return BC250_OK;
}

const char* bc250_strerror(int status) { return status ? "failure" : "success"; }

int bc250_fill_rect(bc250_device* dev, bc_u32 x, bc_u32 y, bc_u32 w, bc_u32 h, bc_u32 rgb)
{
    (void)dev; (void)x; (void)y; (void)w; (void)h; (void)rgb;
    assert(0 && "smoke must not draw");
    return BC250_E_DENIED;
}

int bc250_vram_read(bc250_device* dev, bc_u32 offset, bc_u32 count, bc_u32* out)
{
    assert(dev->adapter == 1 && reads < 4 && count == 64);
    assert(offset == 0x100000u + (reads % 2) * 256);
    assert(submits == reads / 2);
    ++reads;
    if (fault == FAIL_READ && reads == 4) return BC250_E_NOHW;
    memcpy(out, words + (offset - 0x100000u) / 4, 256);
    return BC250_OK;
}

static bc_u64 address(const bc_u32* p) { return p[0] | ((bc_u64)p[1] << 32); }

int bc250_submit_ib(bc250_device* dev, const bc_u32* ib, bc_u32 count,
                    bc_u32* fence, bc_u32* us, bc_u64* scratch)
{
    assert(dev->adapter == 1 && reads == 2 && !submits && count == 17);
    ++submits;
    const bc_u64 src = info.ScratchMc + 0x100000u, dst = src + 256;
    assert(ib[0] == 0x8000000Bu && address(ib + 1) == src && ib[4] == 255);
    assert(ib[5] == 0x8000000Bu && address(ib + 6) == dst && ib[9] == 255);
    assert(ib[8] == ~ib[3]);
    assert(ib[10] == 1 && ib[11] == 255 && ib[12] == 0);
    assert(address(ib + 13) == src && address(ib + 15) == dst);
    for (unsigned i = 0; i < 128; ++i) assert(ib[3] != words[i]);
    if (fault == TIMEOUT) return BC250_E_TIMEOUT;
    for (unsigned i = 0; i < 64; ++i)
    {
        words[i] = ib[3];
        words[64 + i] = ib[8];
    }
    if (fault != SKIP_COPY) memcpy(words + 64, words, 256);
    if (fault == BAD_SOURCE) words[23] ^= 1;
    if (fault == BAD_DEST) words[127] ^= 1;
    *fence = fault == NO_FENCE ? 0 : 1;
    *us = 20;
    if (scratch) *scratch = info.ScratchMc;
    return BC250_OK;
}

static void run(int expected, unsigned expected_reads, unsigned expected_submits)
{
    char* args[] = { "bc250demo", "smoke", NULL };
    tokens = opened = closed = reads = submits = 0;
    assert(demo_main(2, args) == expected);
    assert(tokens == 1 && opened == 1 && closed == 1);
    assert(reads == expected_reads && submits == expected_submits);
}

int main(void)
{
    info.VendorId = 0x1002;
    info.DeviceId = 0x13FE;
    info.MmioMapped = info.GartReady = info.SdmaReady = 1;
    info.Vram.PhysAddr = info.FramebufferPhys = 0xC0000000u;
    info.Vram.Length = 256ull << 20;
    info.FramebufferSize = 1920 * 1080 * 4;
    info.GcFbStart = 0xF400000000ull;
    info.GcFbEnd = 0xF41FFFFFFFull;
    info.ScratchMc = info.GcFbStart + (64ull << 20);
    info.ScratchSize = 8ull << 20;

    run(1, 0, 0); // DeveloperMode off
    info.DeveloperMode = 1;
    info.FramebufferPhys += (64ull << 20) - 4; // overlaps the start of scratch
    run(1, 0, 0);
    info.FramebufferPhys = info.Vram.PhysAddr;
    info.SdmaReady = 0;
    run(1, 0, 0);
    info.SdmaReady = 1;

    // Collisions in both blocks, including one before the first match.
    words[0] = 0x250F00D1u;
    words[127] = 0x250F00D0u;
    run(0, 4, 1);
    run(0, 4, 1); // the previous result must not count as a fresh copy
    fault = NO_FENCE;   run(1, 2, 1);
    fault = TIMEOUT;    run(1, 2, 1);
    fault = FAIL_READ;  run(1, 4, 1);
    fault = SKIP_COPY;  run(2, 4, 1);
    fault = BAD_SOURCE; run(2, 4, 1);
    fault = BAD_DEST;   run(2, 4, 1);
    puts("BC250Display offline smoke tests passed");
    return 0;
}
