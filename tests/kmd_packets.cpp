// SPDX-License-Identifier: MIT
// From an x64 VS developer prompt in the repo root:
// cl /nologo /W4 /WX /EHsc tests\kmd_packets.cpp /Fo:x64\packets.obj /Fe:x64\packets.exe
// x64\packets.exe
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <cassert>
#include <climits>
#include <cstdio>
#include "../src/kmd/bc250_kmd_shared.h"

#ifdef NDEBUG
#error These tests require assertions.
#endif

// Minimal stand-ins for the kernel objects, using the BC-250 memory map.
#define KMD_MAX_COPY 0x200000u
struct KMD_ALLOCATION { BC250_KMD_ALLOC_DESC Desc; };
struct DXGK_ALLOCATIONLIST
{
    HANDLE hDeviceSpecificAllocation;
    UINT WriteOperation;
    UINT SegmentId;
    LARGE_INTEGER PhysicalAddress;
};
struct BC250_GPU
{
    ULONGLONG VramSegmentMc() const { return 0xF408000000ull; }
    ULONGLONG VramSegmentSize() const { return 128ull << 20; }
    ULONGLONG ApertureBase() const { return 1ull << 20; }
    ULONGLONG ApertureSize() const { return 255ull << 20; }
};
#include "../src/kmd/bc250_kmd_packets.h"

static D3DDDI_PATCHLOCATIONLIST Patch(UINT Index, UINT Where, UINT Offset = 0)
{
    D3DDDI_PATCHLOCATIONLIST P = {};
    P.AllocationIndex = Index;
    P.PatchOffset = Where;
    P.AllocationOffset = Offset;
    return P;
}

int main()
{
    using namespace KmdPackets;
    const BC250_GPU Gpu = {};
    KMD_ALLOCATION A = {}, B = {};
    A.Desc.Magic = B.Desc.Magic = BC250_KMD_ALLOC_MAGIC;
    A.Desc.Size = B.Desc.Size = 65536;
    DXGK_ALLOCATIONLIST List[2] = {};
    List[0].hDeviceSpecificAllocation = &A;
    List[1].hDeviceSpecificAllocation = &B;
    List[0].WriteOperation = List[1].WriteOperation = 1;
    List[0].SegmentId = BC250_KMD_SEGMENT_VRAM;
    List[0].PhysicalAddress.QuadPart = Gpu.VramSegmentMc();

    // One resident fill followed by a copy to a nonresident allocation.
    UINT Stream[] = { 0x8000000B, 0, 0, 0x250250AA, 65535, 1, 65535, 0, 0, 0, 0, 0 };
    D3DDDI_PATCHLOCATIONLIST Fixups[] = { Patch(0, 4), Patch(0, 32), Patch(1, 40) };
    assert(Translate(Gpu, 0, Stream, 12, Fixups, 3, List, 2));
    assert(Stream[1] == 0x08000000 && Stream[2] == 0xF4 && Stream[3] == 0x250250AA);
    assert(Stream[8] == Stream[1] && Stream[9] == Stream[2] && !Stream[10] && !Stream[11]);
    assert(Fixups[2].SlotId == 1 && Fixups[2].DriverId == 65536);
    assert(!Repatch(Gpu, Stream, 0, 48, Fixups, 3, 2, 1, List, 2));
    List[1].SegmentId = BC250_KMD_SEGMENT_APERTURE;
    List[1].PhysicalAddress.QuadPart = Gpu.ApertureBase();
    List[0].PhysicalAddress.QuadPart += 4096;
    assert(Repatch(Gpu, Stream, 0, 48, Fixups, 3, 0, 3, List, 2));
    assert(Stream[1] == 0x08001000 && Stream[8] == Stream[1] && Stream[10] == 0x100000);
    assert(!Repatch(Gpu, Stream, 0, 44, Fixups, 3, 2, 1, List, 2));
    assert(!Repatch(Gpu, Stream, 8, 48, Fixups, 3, 0, 1, List, 2));
    assert(!Repatch(Gpu, Stream, 0, 48, Fixups, 3, 1, UINT_MAX, List, 2));
    Fixups[0].PatchOffset = UINT_MAX - 3;
    assert(!Repatch(Gpu, Stream, 0, 48, Fixups, 3, 0, 1, List, 2));

    UINT Gfx[] = { 0xC0063700, 0x00100500, 0, 0, 1, 2, 3, 4 };
    auto P = Patch(1, 8, 65520);
    assert(!Translate(Gpu, 0, Gfx, 8, &P, 1, List, 2));
    assert(!Translate(Gpu, 1, Gfx, 7, &P, 1, List, 2));
    Gfx[1] = 0;
    assert(!Translate(Gpu, 1, Gfx, 8, &P, 1, List, 2));
    Gfx[1] = 0x00100500;
    assert(Translate(Gpu, 1, Gfx, 8, &P, 1, List, 2));
    assert(Gfx[2] == 0x10FFF0 && Gfx[3] == 0 && Gfx[7] == 4);

    auto Fill = [&](D3DDDI_PATCHLOCATIONLIST Location, UINT Op = 0x8000000B, UINT Size = 3,
                    UINT Address = 0, UINT Count = 1) {
        UINT Cmd[] = { Op, Address, 0, 0, Size };
        D3DDDI_PATCHLOCATIONLIST Input[] = { Location, Location };
        return Translate(Gpu, 0, Cmd, 5, Input, Count, List, 2);
    };
    P = Patch(0, 4);
    assert(Fill(P));
    assert(!Fill(P, 4)); // indirect buffer
    assert(!Fill(P, 0x8000000B, UINT_MAX));
    assert(!Fill(P, 0x8000000B, 2));
    assert(!Fill(P, 0x8000000B, 3, 0x1234));
    assert(!Fill(P, 0x8000000B, 3, 0, 0));
    assert(!Fill(P, 0x8000000B, 3, 0, 2));
    assert(!Fill(Patch(2, 4)) && !Fill(Patch(0, 8)));
    assert(!Fill(Patch(0, 4, 2)) && !Fill(Patch(0, 4, UINT_MAX - 3)));
    assert(!Fill(Patch(0, 4, 4), 0x8000000B, 65535));
    P.SplitOffset = 4;
    assert(!Fill(P));
    P = Patch(0, 4);
    List[0].WriteOperation = 0;
    assert(!Fill(P));
    List[0].WriteOperation = 1;
    List[0].PhysicalAddress.QuadPart = Gpu.VramSegmentMc() - 4096;
    assert(!Fill(P));
    List[0].PhysicalAddress.QuadPart = Gpu.VramSegmentMc() + Gpu.VramSegmentSize() - 4096;
    assert(!Fill(P));
    List[0].SegmentId = 0;
    List[0].hDeviceSpecificAllocation = nullptr;
    assert(!Fill(P));
    std::puts("BC250Kmd packet tests passed");
}
