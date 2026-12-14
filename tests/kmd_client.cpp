// SPDX-License-Identifier: MIT
// Exercise libbc250wddm against fake D3DKMT results. No adapter is opened.
// cl /nologo /W4 /WX /EHsc tests\kmd_client.cpp /Fo:x64\client.obj /Fe:x64\client.exe
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <cassert>
#include <cstdio>
#include "../src/kmd/bc250_kmd_shared.h"

#ifdef NDEBUG
#error These tests require assertions.
#endif

static UINT Version = 1, Closed = 0;
static bool EnumerationFails = false;
static UINT Dwords[8];
static D3DDDI_ALLOCATIONLIST Allocations[2];
static D3DDDI_PATCHLOCATIONLIST Patches[2];

static NTSTATUS EnumAdapters(D3DKMT_ENUMADAPTERS2* en)
{
    if (!en->pAdapters) { en->NumAdapters = 2; return 0; }
    if (EnumerationFails) { en->NumAdapters = 0; return -1; }
    assert(en->NumAdapters == 2);
    en->pAdapters[0].hAdapter = 1;
    en->pAdapters[1].hAdapter = 2;
    return 0;
}

static NTSTATUS QueryAdapter(const D3DKMT_QUERYADAPTERINFO* q)
{
    assert(q->Type == KMTQAITYPE_UMDRIVERPRIVATE);
    if (q->hAdapter == 1) return -1;
    auto* info = static_cast<BC250_KMD_ADAPTER_INFO*>(q->pPrivateDriverData);
    assert(q->PrivateDriverDataSize == sizeof(*info));
    info->Version = Version;
    info->Magic = BC250_KMD_ALLOC_MAGIC;
    info->Engines = 1;
    info->ApertureSize = info->VramSegmentSize = 65536;
    return 0;
}

static NTSTATUS CloseAdapter(const D3DKMT_CLOSEADAPTER* c)
{
    assert(c->hAdapter == 1 || c->hAdapter == 2);
    assert(!(Closed & c->hAdapter));
    Closed |= c->hAdapter;
    return 0;
}

static NTSTATUS CreateDevice(const D3DKMT_CREATEDEVICE* d)
{
    assert(d->hAdapter == 2);
    return -2;
}

static NTSTATUS Render(const D3DKMT_RENDER* r)
{
    assert(r->AllocationCount == 1 && r->PatchLocationCount == 1 && r->CommandLength == 20);
    return -3; // no replacement buffers
}

static NTSTATUS Lock(D3DKMT_LOCK* l)
{
    assert(l->Flags.LockEntire && !l->Flags.IgnoreSync && !l->Flags.DonotWait && !l->NumPages);
    l->pData = Dwords;
    return 0;
}

static NTSTATUS Unlock(const D3DKMT_UNLOCK* u)
{
    assert(u->NumAllocations == 1 && u->phAllocations[0] == 9);
    return -4;
}

#define D3DKMTEnumAdapters2 EnumAdapters
#define D3DKMTQueryAdapterInfo QueryAdapter
#define D3DKMTCloseAdapter CloseAdapter
#define D3DKMTCreateDevice CreateDevice
#define D3DKMTRender Render
#define D3DKMTLock Lock
#define D3DKMTUnlock Unlock
#define BC250WDDM_IMPLEMENTATION
#include "../umd/libbc250wddm/bc250wddm.h"

int main()
{
    bc250w_device dev = {};
    EnumerationFails = true;
    assert(bc250w_open(&dev) == -1 && !Closed);
    EnumerationFails = false;
    Version = 2;
    assert(bc250w_open(&dev) == BC250W_DRIVER_MISMATCH && Closed == 3);
    Closed = 0;
    Version = 1;
    assert(bc250w_open(&dev) == -2 && Closed == 3 && !dev.adapter);

    dev.device = 7;
    bc250w_bo bo = {};
    bo.handle = 9;
    bo.size = 4096;
    void* ptr = nullptr;
    assert(!bc250w_bo_map(&dev, &bo, &ptr) && ptr == Dwords);
    assert(bc250w_bo_unmap(&dev, &bo) == -4);

    bc250w_ctx ctx = {};
    ctx.handle = 8;
    ctx.cmd = Dwords;
    ctx.cmd_size = 8;
    ctx.alloc_list = Allocations;
    ctx.patch_list = Patches;
    ctx.alloc_list_size = ctx.patch_list_size = 2;
    assert(bc250w_emit(&ctx, 0x8000000B));
    assert(!bc250w_emit_addr(&ctx, &bo, 0, TRUE));
    assert(ctx.cmd_used == 4 && !ctx.alloc_used && !ctx.patch_used);
    ctx.cmd_size = sizeof(Dwords);
    assert(!bc250w_emit_addr(&ctx, &bo, 4096, TRUE));
    assert(bc250w_emit_addr(&ctx, &bo, 0, TRUE) && Patches[0].PatchOffset == 4);
    assert(bc250w_emit(&ctx, 0x250250AA) && bc250w_emit(&ctx, 4095));
    assert(bc250w_submit(&ctx) == -3);
    assert(!ctx.cmd && !ctx.alloc_list && !ctx.patch_list && !bc250w_emit(&ctx, 0));
    std::puts("BC250Kmd client tests passed");
}
