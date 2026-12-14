// SPDX-License-Identifier: MIT
// Packet validation shared by the miniport and the host-side test.
// The caller supplies the driver objects and WDDM allocation/patch list types.
#pragma once

namespace KmdPackets
{
// Resolve only the range of a referenced allocation, never a user-provided GPU
// address. Segment zero is permitted only during translation, before residency.
static bool Resolve(const BC250_GPU& Gpu, const DXGK_ALLOCATIONLIST& Entry,
                    UINT Offset, UINT Bytes, bool Prepatch, UINT* Address)
{
    const auto* Object = static_cast<const KMD_ALLOCATION*>(Entry.hDeviceSpecificAllocation);
    if (!Object || Object->Desc.Magic != BC250_KMD_ALLOC_MAGIC ||
        !Bytes || ((Offset | Bytes) & 3) ||
        (ULONGLONG)Offset + Bytes > Object->Desc.Size) return false;

    if (!Entry.SegmentId)
    {
        Address[0] = Address[1] = 0;
        return Prepatch;
    }
    if (Entry.SegmentId != BC250_KMD_SEGMENT_VRAM &&
        Entry.SegmentId != BC250_KMD_SEGMENT_APERTURE) return false;
    const bool Vram = Entry.SegmentId == BC250_KMD_SEGMENT_VRAM;
    const ULONGLONG Base = Vram ? Gpu.VramSegmentMc() : Gpu.ApertureBase();
    const ULONGLONG Size = Vram ? Gpu.VramSegmentSize() : Gpu.ApertureSize();
    const ULONGLONG Start = (ULONGLONG)Entry.PhysicalAddress.QuadPart;
    if ((Start & 3) || Start < Base || Object->Desc.Size > Size ||
        Start - Base > Size - Object->Desc.Size) return false;
    const ULONGLONG Value = Start + Offset;
    Address[0] = (UINT)Value;
    Address[1] = (UINT)(Value >> 32);
    return true;
}

// Work only on a private snapshot. Every address field must have one patch,
// in packet order, with zero placeholders. No other word can be patched.
static bool Translate(const BC250_GPU& Gpu, UINT Node, UINT* Words, UINT Count,
                      D3DDDI_PATCHLOCATIONLIST* Patches, UINT PatchCount,
                      const DXGK_ALLOCATIONLIST* Allocations, UINT AllocationCount)
{
    UINT Next = 0;
    if (!Count || !Words || !Patches || !Allocations) return false;
    for (UINT Pos = 0; Pos < Count; )
    {
        const UINT* Cmd = Words + Pos;
        const UINT Left = Count - Pos;
        UINT Length, Bytes, AddressWord, References;
        if (Node == 0 && Cmd[0] == (11u | (2u << 30))) // SDMA CONST_FILL, dword
        {
            if (Left < 5 || Cmd[4] >= KMD_MAX_COPY) return false;
            Length = 5;
            Bytes = Cmd[4] + 1;
            AddressWord = 1;
            References = 1;
        }
        else if (Node == 0 && Cmd[0] == 1u) // SDMA COPY_LINEAR
        {
            if (Left < 7 || Cmd[1] >= KMD_MAX_COPY || Cmd[2]) return false;
            Length = 7;
            Bytes = Cmd[1] + 1;
            AddressWord = 3;
            References = 2;
        }
        else if (Node == 1 && Cmd[0] == ((3u << 30) | (6u << 16) | (0x37u << 8)))
        {
            // PM4 WRITE_DATA: four dwords to memory with WR_CONFIRM only.
            if (Left < 8 || Cmd[1] != ((5u << 8) | (1u << 20))) return false;
            Length = 8;
            Bytes = 16;
            AddressWord = 2;
            References = 1;
        }
        else return false;

        if (References > PatchCount - Next) return false;
        for (UINT Ref = 0; Ref < References; ++Ref, AddressWord += 2)
        {
            auto& Patch = Patches[Next++];
            if (Patch.PatchOffset != (Pos + AddressWord) * 4 ||
                Cmd[AddressWord] || Cmd[AddressWord + 1] ||
                Patch.AllocationIndex >= AllocationCount ||
                Patch.Value || Patch.DriverId || Patch.SplitOffset) return false;
            const auto& Entry = Allocations[Patch.AllocationIndex];
            if (Ref == References - 1 && !Entry.WriteOperation) return false;
            if (!Resolve(Gpu, Entry, Patch.AllocationOffset, Bytes, true, Words + Pos + AddressWord))
                return false;

            // Distinct allocations must remain resident together. Keep SplitOffset
            // zero so VidMm cannot split at an unaligned SDMA IB address.
            Patch.Value = Patch.AllocationIndex;
            Patch.DriverId = Bytes;
        }
        Pos += Length;
    }
    return Next == PatchCount;
}

static bool Repatch(const BC250_GPU& Gpu, UINT* Dma, UINT Start, UINT End,
                    const D3DDDI_PATCHLOCATIONLIST* Patches, UINT PatchCount,
                    UINT First, UINT Length, const DXGK_ALLOCATIONLIST* Allocations, UINT AllocationCount)
{
    if (!Patches || !Allocations || First > PatchCount || Length > PatchCount - First) return false;
    for (UINT i = First; i < First + Length; ++i)
    {
        const auto& Patch = Patches[i];
        if (Patch.AllocationIndex >= AllocationCount || (Patch.PatchOffset & 3) ||
            Patch.PatchOffset < Start || Patch.PatchOffset > End || End - Patch.PatchOffset < 8)
            return false;
        if (!Resolve(Gpu, Allocations[Patch.AllocationIndex], Patch.AllocationOffset, Patch.DriverId,
                     false, Dma + Patch.PatchOffset / 4)) return false;
    }
    return true;
}
} // namespace KmdPackets
