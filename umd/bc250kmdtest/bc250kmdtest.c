// SPDX-License-Identifier: MIT
// bc250kmdtest - exercises BC250Kmd.sys through the regular WDDM path (libbc250wddm):
//   allocations, contexts on both nodes, D3DKMTRender with patch lists, D3DKMTLock sync.
//
//   1) SDMA node: CONSTANT_FILL a 64 KiB buffer, verify from the CPU
//   2) SDMA node: COPY_LINEAR buffer A -> buffer B, verify
//   3) CP graphics node (if present): PM4 WRITE_DATA into a buffer, verify
#define BC250WDDM_IMPLEMENTATION
#include "..\libbc250wddm\bc250wddm.h"
#include <stdio.h>

static int fail(const char* what, NTSTATUS st)
{
    printf("%-34s FAILED (0x%08lX)\n", what, (unsigned long)st);
    return 1;
}

static int verify(bc250w_device* dev, bc250w_bo* bo, bckmd_u32 count, bckmd_u32 expect, const char* what)
{
    void* p = NULL;
    NTSTATUS st = bc250w_bo_map(dev, bo, &p);
    if (st) return fail(what, st);
    const bckmd_u32* d = (const bckmd_u32*)p;
    bckmd_u32 bad = 0;
    for (bckmd_u32 i = 0; i < count; ++i) if (d[i] != expect) { ++bad; }
    const bckmd_u32 first = d[0], last = d[count - 1];
    st = bc250w_bo_unmap(dev, bo);
    if (st) return fail("unlock allocation", st);
    printf("%-34s %s (first %08X last %08X, %u mismatches)\n", what, bad ? "FAILED" : "PASSED", first, last, bad);
    return bad ? 2 : 0;
}

static NTSTATUS fill(bc250w_ctx* ctx, bc250w_bo* dst, UINT bytes, UINT value)
{
    if (!bc250w_emit(ctx, 11u | (2u << 30)) || !bc250w_emit_addr(ctx, dst, 0, TRUE) ||
        !bc250w_emit(ctx, value) || !bc250w_emit(ctx, bytes - 1))
        return BC250W_BUFFER_TOO_SMALL;
    return bc250w_submit(ctx);
}

static NTSTATUS copy_linear(bc250w_ctx* ctx, bc250w_bo* src, bc250w_bo* dst, UINT bytes)
{
    if (!bc250w_emit(ctx, 1u) || !bc250w_emit(ctx, bytes - 1) || !bc250w_emit(ctx, 0) ||
        !bc250w_emit_addr(ctx, src, 0, FALSE) || !bc250w_emit_addr(ctx, dst, 0, TRUE))
        return BC250W_BUFFER_TOO_SMALL;
    return bc250w_submit(ctx);
}

static NTSTATUS write_data(bc250w_ctx* ctx, bc250w_bo* dst, UINT value)
{
    if (!bc250w_emit(ctx, (3u << 30) | (0x37u << 8) | (6u << 16)) ||
        !bc250w_emit(ctx, (5u << 8) | (1u << 20)) || // DST_SEL memory, WR_CONFIRM
        !bc250w_emit_addr(ctx, dst, 0, TRUE)) return BC250W_BUFFER_TOO_SMALL;
    for (UINT i = 0; i < 4; ++i)
        if (!bc250w_emit(ctx, value)) return BC250W_BUFFER_TOO_SMALL;
    return bc250w_submit(ctx);
}

int main(void)
{
    bc250w_device dev;
    bc250w_bo A = {0}, B = {0}, C = {0};
    bc250w_ctx sdma = {0}, gfx = {0};
    const bckmd_u32 Size = 64 * 1024;
    const char* stage = "open BC250Kmd device";
    int result = 0;
    NTSTATUS st = bc250w_open(&dev);
    if (st == BC250W_NO_SUCH_DEVICE)
        puts("BC250Kmd is not active. This test requires the experimental render driver.");
    if (st) return fail(stage, st);
    printf("BC250Kmd  VRAM segment %llu MiB  aperture %llu MiB  engines %s%s\n",
           dev.info.VramSegmentSize >> 20, dev.info.ApertureSize >> 20,
           (dev.info.Engines & 1) ? "SDMA " : "", (dev.info.Engines & 2) ? "CP-graphics" : "");

    stage = "create SDMA allocations";
    if ((st = bc250w_bo_create(&dev, Size, 0, &A)) ||
        (st = bc250w_bo_create(&dev, Size, 0, &B))) goto done;
    stage = "create SDMA context";
    if ((st = bc250w_ctx_create(&dev, BC250W_NODE_SDMA, &sdma))) goto done;

    stage = "submit fill";
    if ((st = fill(&sdma, &A, Size, 0x250250AA))) goto done;
    result = verify(&dev, &A, Size / 4, 0x250250AA, "SDMA fill (node 0)");
    if (result) goto done;

    stage = "submit copy";
    if ((st = copy_linear(&sdma, &A, &B, Size))) goto done;
    result = verify(&dev, &B, Size / 4, 0x250250AA, "SDMA copy (node 0)");
    if (result) goto done;

    if (dev.info.Engines & 2)
    {
        stage = "create CP allocation";
        if ((st = bc250w_bo_create(&dev, 4096, 0, &C))) goto done;
        stage = "create CP context";
        if ((st = bc250w_ctx_create(&dev, BC250W_NODE_GFX, &gfx))) goto done;
        stage = "submit PM4";
        if ((st = write_data(&gfx, &C, 0xC0FFEE01))) goto done;
        result = verify(&dev, &C, 4, 0xC0FFEE01, "PM4 WRITE_DATA (node 1)");
    }
    else
        puts("PM4 WRITE_DATA (node 1)            SKIPPED (CP node unavailable)");

done:
    if (st) result = fail(stage, st);
    bc250w_ctx_destroy(&gfx);
    bc250w_ctx_destroy(&sdma);
    bc250w_bo_destroy(&dev, &A); bc250w_bo_destroy(&dev, &B); bc250w_bo_destroy(&dev, &C);
    bc250w_close(&dev);
    return result;
}
