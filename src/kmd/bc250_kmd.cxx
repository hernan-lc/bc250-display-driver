// SPDX-License-Identifier: MIT
// BC250Kmd.sys - experimental WDDM kernel-mode driver for the AMD BC-250 (milestone M5b).
//
// Display side: reuses the KMDOD class (VidPn, monitors, pointer, POST framebuffer ownership).
// Render side (this file):
//   * two segments: CPU-visible VRAM (carve-out through BAR0) and a GART aperture segment
//   * allocations described by BC250_KMD_ALLOC_DESC (UMD) or standard allocations (dxgkrnl)
//   * paging (transfer/fill) built as SDMA packets, aperture map/unmap through the GART
//   * DMA buffers submitted to SDMA0 or the optional graphics ring, completion via IH
//   * Present blt/color-fill built as SDMA COPY/FILL; blts to the primary go to the scanout buffer
//   * frame pacing for the fixed GOP display and DMA-boundary preemption
//   * TDR: halt and restart both active rings
// Shaders are not available. See docs/ROADMAP.md.
//
// Built from the same sources as BC250Display.sys with BC250_KMD defined; installed with a
// separate INF (package/bc250kmd.inf) only when explicitly selected.

#include "..\bdd.hxx"
#include "bc250_kmd_shared.h"

#pragma code_seg("PAGE")

#define KMD_TAG                 'K052'
#define KMD_DMA_BUFFER_SIZE     (64 * 1024)
#define KMD_PAGING_BUFFER_SIZE  (64 * 1024)
#define KMD_ALLOCLIST_SIZE      1024
#define KMD_PATCHLIST_SIZE      4096
#define KMD_MAX_COPY            0x200000u     // bytes per SDMA COPY/FILL packet

struct KMD_ALLOCATION
{
    BC250_KMD_ALLOC_DESC Desc;
};

struct KMD_DEVICE
{
    BASIC_DISPLAY_DRIVER* pAdapter;
    HANDLE                hRuntime;
};

struct KMD_CONTEXT
{
    KMD_DEVICE* pDevice;
    UINT        NodeOrdinal;
};

#pragma code_seg(push)
#pragma code_seg()
static BASIC_DISPLAY_DRIVER* Adapter(HANDLE h) { return reinterpret_cast<BASIC_DISPLAY_DRIVER*>(h); }
#pragma code_seg(pop)

// ----------------------------------------------------------------------------------------------
// Adapter lifetime
// ----------------------------------------------------------------------------------------------

NTSTATUS KmdStartDevice(_In_ VOID* pCtx, _In_ DXGK_START_INFO* pStartInfo, _In_ DXGKRNL_INTERFACE* pDxgk,
                        _Out_ ULONG* pViews, _Out_ ULONG* pChildren)
{
    PAGED_CODE();
    BASIC_DISPLAY_DRIVER* adapter = Adapter(pCtx);
    Bc250Trace(adapter->Pdo(), L"KmdInterfaceSize", pDxgk->Size);
    Bc250Trace(adapter->Pdo(), L"KmdInterfaceVersion", pDxgk->Size >= 2 * sizeof(ULONG) ? pDxgk->Version : 0);
    Bc250Trace(adapter->Pdo(), L"KmdCapsSize", 0);
    Bc250Trace(adapter->Pdo(), L"KmdCapsReported", MAXULONG);
    Bc250Trace(adapter->Pdo(), L"KmdPreStartQueryMask", adapter->KmdQueryMask[0]);
    Bc250Trace(adapter->Pdo(), L"KmdPreStartQueryMaskHi", adapter->KmdQueryMask[1]);
    adapter->KmdQueryMask[0] = adapter->KmdQueryMask[1] = 0;
    Bc250Trace(adapter->Pdo(), L"KmdQueryFailStatus", STATUS_SUCCESS);
    Bc250Trace(adapter->Pdo(), L"KmdQueryFailType", 0);
    Bc250Trace(adapter->Pdo(), L"KmdQueryFailSize", 0);
    Bc250Trace(adapter->Pdo(), L"KmdStopPath", 0);
    Bc250Trace(adapter->Pdo(), L"KmdVidPnStatus", (ULONG)STATUS_PENDING);
    Bc250Trace(adapter->Pdo(), L"KmdVidPnPaths", 0);
    NTSTATUS St = BddDdiStartDevice(pCtx, pStartInfo, pDxgk, pViews, pChildren);
    if (!NT_SUCCESS(St)) return St;
    Bc250Trace(Adapter(pCtx)->Pdo(), L"KmdStartStep", 1);
    // A rejected interface on build 26100 never got beyond caps 1 and 47.
    // Do not reset the PSP, program VMID0 or start a ring on that path.
    St = adapter->Gpu()->KmdPrepare();
    Bc250Trace(adapter->Pdo(), L"KmdPrepare", (ULONG)St);
    Bc250Trace(adapter->Pdo(), L"KmdBringUp", (ULONG)STATUS_PENDING);
    Bc250Trace(adapter->Pdo(), L"KmdBringUpStep", adapter->Gpu()->KmdLastStep());
    if (!NT_SUCCESS(St))
    {
        BDD_LOG_ERROR1("BC250Kmd: GPU preparation failed 0x%I64x", St);
        BddDdiStopDevice(pCtx);
    }
    return St;
}

// ----------------------------------------------------------------------------------------------
// Adapter info: caps, segments, UMD private data
// ----------------------------------------------------------------------------------------------

// QUERYSEGMENT and QUERYSEGMENT3 have distinct descriptor layouts. In particular,
// Flags moved from the end to the beginning of the descriptor in WDDM 1.2.
template<class T>
static NTSTATUS QuerySegments(BASIC_DISPLAY_DRIVER* adapter, const DXGKARG_QUERYADAPTERINFO* p)
{
    if (p->OutputDataSize < sizeof(T)) return STATUS_BUFFER_TOO_SMALL;
    auto* gpu = adapter->Gpu();
    T* out = static_cast<T*>(p->pOutputData);
    if (out->pSegmentDescriptor)
    {
        if (out->NbSegment < 2) return STATUS_BUFFER_TOO_SMALL;
        const NTSTATUS status = gpu->KmdBringUp();
        Bc250Trace(adapter->Pdo(), L"KmdBringUp", (ULONG)status);
        Bc250Trace(adapter->Pdo(), L"KmdBringUpStep", gpu->KmdLastStep());
        if (!NT_SUCCESS(status)) return status;
        RtlZeroMemory(out->pSegmentDescriptor, 2 * sizeof(*out->pSegmentDescriptor));
        auto& vram = out->pSegmentDescriptor[BC250_KMD_SEGMENT_VRAM - 1];
        vram.BaseAddress.QuadPart = gpu->VramSegmentMc();
        vram.CpuTranslatedAddress.QuadPart = gpu->VramSegmentCpu();
        vram.Size = (SIZE_T)gpu->VramSegmentSize();
        vram.CommitLimit = vram.Size;
        vram.Flags.CpuVisible = 1;

        auto& aperture = out->pSegmentDescriptor[BC250_KMD_SEGMENT_APERTURE - 1];
        aperture.BaseAddress.QuadPart = gpu->ApertureBase();
        aperture.Size = (SIZE_T)gpu->ApertureSize();
        aperture.CommitLimit = aperture.Size;
        aperture.Flags.Aperture = 1;
        aperture.Flags.CacheCoherent = 1;
    }
    out->NbSegment = 2;
    out->PagingBufferSegmentId = BC250_KMD_SEGMENT_APERTURE;
    out->PagingBufferSize = KMD_PAGING_BUFFER_SIZE;
    out->PagingBufferPrivateDataSize = 0;
    return STATUS_SUCCESS;
}

// Use the reserved zero value for legacy rendering with a WIN7+ interface.
// DXGKDDI_WDDMv1 is the compatibility value for a pre-WIN7 DDI. Keep both
// queries consistent without claiming the full WDDM 1.2 feature set.
static constexpr DXGK_WDDMVERSION KmdVersion = static_cast<DXGK_WDDMVERSION>(0);

static NTSTATUS KmdQueryAdapterInfoImpl(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_QUERYADAPTERINFO* p)
{
    PAGED_CODE();
    BC250_GPU* Gpu = Adapter(hAdapter)->Gpu();
    Bc250Trace(Adapter(hAdapter)->Pdo(), L"KmdLastQueryType", (ULONG)p->Type);
    if (!p->pOutputData) return STATUS_INVALID_PARAMETER;

    switch (p->Type)
    {
    case DXGKQAITYPE_64BITONLYCAPS:
    {
        // Windows 11 build 26100 sends this four-byte query even to a WIN8 KMD.
        if (p->OutputDataSize < sizeof(DXGK_64_BIT_ONLY_CAPS)) return STATUS_BUFFER_TOO_SMALL;
        auto* caps = static_cast<DXGK_64_BIT_ONLY_CAPS*>(p->pOutputData);
        caps->Value = 0;
        caps->SupportsOnly64Bit = 1; // only the native x64 UMD is packaged
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_WDDMDEVICECAPS:
        if (p->OutputDataSize < sizeof(DXGK_WDDMDEVICECAPS)) return STATUS_BUFFER_TOO_SMALL;
        static_cast<DXGK_WDDMDEVICECAPS*>(p->pOutputData)->WDDMVersion = KmdVersion;
        return STATUS_SUCCESS;

    case DXGKQAITYPE_DRIVERCAPS:
    {
        Bc250Trace(Adapter(hAdapter)->Pdo(), L"KmdCapsSize", p->OutputDataSize);
        // WIN8-sized buffer (see BDD QueryAdapterInfo): fill only what the declared version has
        const SIZE_T Win8CapsSize = FIELD_OFFSET(DXGK_DRIVERCAPS, SupportSmoothRotation) + sizeof(BOOLEAN);
        if (p->OutputDataSize < Win8CapsSize) return STATUS_BUFFER_TOO_SMALL;
        DXGK_DRIVERCAPS* c = (DXGK_DRIVERCAPS*)p->pOutputData;
        RtlZeroMemory(c, min((SIZE_T)p->OutputDataSize, sizeof(*c)));
        c->HighestAcceptableAddress.QuadPart = 0x0000FFFFFFFFFFFFll;   // 48-bit GART PTEs
        c->MaxAllocationListSlotId = KMD_ALLOCLIST_SIZE;
        c->ApertureSegmentCommitLimit = (SIZE_T)Gpu->ApertureSize();
        c->PresentationCaps.AlignmentShift = 2; // four-byte pitch
        c->PresentationCaps.NoOverlapScreenBlt = 1; // SDMA copies are forward-only
        c->PresentationCaps.SupportKernelModeCommandBuffer = FALSE;
        // Without this flag dxgkrnl passes a device in place of our KMD_CONTEXT.
        c->SchedulingCaps.MultiEngineAware = 1;
        c->SchedulingCaps.VSyncPowerSaveAware = 1;
        c->MemoryManagementCaps.PagingNode = 0;
        c->GpuEngineTopology.NbAsymetricProcessingNodes = Gpu->KmdNodeCount();
        // WIN8 callback table for POST ownership, legacy render caps. A full
        // WDDM 1.2 declaration also requires DirectFlip, GDI and per-engine TDR.
        c->WDDMVersion = KmdVersion;
        Bc250Trace(Adapter(hAdapter)->Pdo(), L"KmdCapsReported", c->WDDMVersion);
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_QUERYSEGMENT:
        return QuerySegments<DXGK_QUERYSEGMENTOUT>(Adapter(hAdapter), p);
    case DXGKQAITYPE_QUERYSEGMENT3:
        return QuerySegments<DXGK_QUERYSEGMENTOUT3>(Adapter(hAdapter), p);

    case DXGKQAITYPE_UMDRIVERPRIVATE:
    {
        if (p->OutputDataSize < sizeof(BC250_KMD_ADAPTER_INFO)) return STATUS_BUFFER_TOO_SMALL;
        BC250_KMD_ADAPTER_INFO* i = (BC250_KMD_ADAPTER_INFO*)p->pOutputData;
        RtlZeroMemory(i, sizeof(*i));
        i->Magic = BC250_KMD_ALLOC_MAGIC;
        i->Version = 1;
        i->DeviceId = Gpu->DeviceId();
        i->VramSegmentMc = Gpu->VramSegmentMc();
        i->VramSegmentSize = Gpu->VramSegmentSize();
        i->ApertureBase = Gpu->ApertureBase();
        i->ApertureSize = Gpu->ApertureSize();
        i->ScanoutMc = Gpu->ScanoutMc();
        i->ScanoutPitch = Gpu->ScanoutPitch();
        i->Engines = (1u << Gpu->KmdNodeCount()) - 1;   // bit0 SDMA (node 0), bit1 CP graphics (node 1)
        return STATUS_SUCCESS;
    }

    default:
        return BddDdiQueryAdapterInfo(hAdapter, p);   // display caps extension etc.
    }
}

NTSTATUS APIENTRY KmdQueryAdapterInfo(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_QUERYADAPTERINFO* p)
{
    PAGED_CODE();
    NTSTATUS St = KmdQueryAdapterInfoImpl(hAdapter, p);
    DEVICE_OBJECT* Pdo = Adapter(hAdapter)->Pdo();
    ULONG Type = (ULONG)p->Type;
    auto& mask = Adapter(hAdapter)->KmdQueryMask;
    if (Type < 64) InterlockedOr(&mask[Type / 32], (LONG)(1u << (Type % 32)));
    Bc250Trace(Pdo, L"KmdQueryMask", mask[0]);
    Bc250Trace(Pdo, L"KmdQueryMaskHi", mask[1]);
    if (!NT_SUCCESS(St))
    {
        Bc250Trace(Pdo, L"KmdQueryFailType", Type);
        Bc250Trace(Pdo, L"KmdQueryFailStatus", (ULONG)St);
        Bc250Trace(Pdo, L"KmdQueryFailSize", p->OutputDataSize);
    }
    return St;
}

// ----------------------------------------------------------------------------------------------
// Devices, contexts
// ----------------------------------------------------------------------------------------------

NTSTATUS APIENTRY KmdCreateDevice(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_CREATEDEVICE* p)
{
    PAGED_CODE();
    KMD_DEVICE* d = (KMD_DEVICE*)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KMD_DEVICE), KMD_TAG);
    if (!d) return STATUS_NO_MEMORY;
    d->pAdapter = Adapter(hAdapter);
    d->hRuntime = p->hDevice;
    p->hDevice = d;
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdDestroyDevice(_In_ CONST HANDLE hDevice)
{
    PAGED_CODE();
    ExFreePoolWithTag(hDevice, KMD_TAG);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdCreateContext(_In_ CONST HANDLE hDevice, _Inout_ DXGKARG_CREATECONTEXT* p)
{
    PAGED_CODE();
    const KMD_DEVICE* device = static_cast<KMD_DEVICE*>(hDevice);
    if (p->NodeOrdinal >= device->pAdapter->Gpu()->KmdNodeCount())
        return STATUS_INVALID_PARAMETER;
    KMD_CONTEXT* c = (KMD_CONTEXT*)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KMD_CONTEXT), KMD_TAG);
    if (!c) return STATUS_NO_MEMORY;
    c->pDevice = (KMD_DEVICE*)hDevice;
    c->NodeOrdinal = p->NodeOrdinal;
    p->hContext = c;
    // Caps and PagingCompanionNodeId are absent from the WIN8 caller's buffer.
    p->ContextInfo.Reserved = 0;
    p->ContextInfo.DmaBufferSize = KMD_DMA_BUFFER_SIZE;
    p->ContextInfo.DmaBufferSegmentSet = 1u << (BC250_KMD_SEGMENT_APERTURE - 1);   // DMA buffers live in the GART
    p->ContextInfo.DmaBufferPrivateDataSize = 0;
    p->ContextInfo.AllocationListSize = KMD_ALLOCLIST_SIZE;
    p->ContextInfo.PatchLocationListSize = KMD_PATCHLIST_SIZE;
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdDestroyContext(_In_ CONST HANDLE hContext)
{
    PAGED_CODE();
    ExFreePoolWithTag(hContext, KMD_TAG);
    return STATUS_SUCCESS;
}

// ----------------------------------------------------------------------------------------------
// Allocations
// ----------------------------------------------------------------------------------------------

static bool ValidAllocation(const BC250_KMD_ALLOC_DESC& d)
{
    const UINT flags = BC250_KMD_ALLOC_PRIMARY | BC250_KMD_ALLOC_SHADOW |
                       BC250_KMD_ALLOC_STAGING | BC250_KMD_ALLOC_CPUVISIBLE;
    return d.Magic == BC250_KMD_ALLOC_MAGIC && !(d.Flags & ~flags) && d.Size && d.Size <= 0x40000000ull &&
           d.Width && d.Height && !(d.Pitch & 3) && d.Width <= d.Pitch / 4 &&
           (ULONGLONG)d.Pitch * d.Height <= d.Size &&
           (d.Format == D3DDDIFMT_UNKNOWN || d.Format == D3DDDIFMT_X8R8G8B8 || d.Format == D3DDDIFMT_A8R8G8B8);
}

static bool DescribeSurface(BC250_KMD_ALLOC_DESC* d, UINT Width, UINT Height, D3DDDIFORMAT Format, UINT Flags)
{
    if (!Width || Width > (MAXULONG - 255u) / 4 || !Height || Height > 0xFFFFu ||
        (Format != D3DDDIFMT_X8R8G8B8 && Format != D3DDDIFMT_A8R8G8B8)) return false;
    RtlZeroMemory(d, sizeof(*d));
    d->Magic = BC250_KMD_ALLOC_MAGIC;
    d->Flags = Flags;
    d->Width = Width;
    d->Height = Height;
    d->Format = (bckmd_u32)Format;
    d->Pitch = (Width * 4 + 255) & ~255u;   // 32-bpp formats only
    d->Size = ((bckmd_u64)d->Pitch * Height + 0xFFFF) & ~0xFFFFull;
    return ValidAllocation(*d);
}

NTSTATUS APIENTRY KmdCreateAllocation(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_CREATEALLOCATION* p)
{
    PAGED_CODE();
    if (!p->NumAllocations || !p->pAllocationInfo) return STATUS_INVALID_PARAMETER;
    const BC250_GPU* gpu = Adapter(hAdapter)->Gpu();
    UINT i = 0;
    NTSTATUS failure = STATUS_INVALID_PARAMETER;
    for (; i < p->NumAllocations; ++i)
    {
        DXGK_ALLOCATIONINFO* ai = &p->pAllocationInfo[i];
        if (!ai->pPrivateDriverData || ai->PrivateDriverDataSize < sizeof(BC250_KMD_ALLOC_DESC)) break;
        BC250_KMD_ALLOC_DESC desc;
        RtlCopyMemory(&desc, ai->pPrivateDriverData, sizeof(desc));
        if (!ValidAllocation(desc)) break;
        if ((desc.Flags & BC250_KMD_ALLOC_PRIMARY) &&
            (desc.VidPnSourceId || desc.Width != gpu->ScanoutWidth() || desc.Height != gpu->ScanoutHeight() ||
             desc.Format == D3DDDIFMT_UNKNOWN || (desc.Flags & (BC250_KMD_ALLOC_STAGING | BC250_KMD_ALLOC_SHADOW)))) break;

        KMD_ALLOCATION* a = (KMD_ALLOCATION*)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KMD_ALLOCATION), KMD_TAG);
        if (!a) { failure = STATUS_NO_MEMORY; break; }
        a->Desc = desc;

        ai->hAllocation = a;
        ai->Size = (SIZE_T)((desc.Size + 0xFFF) & ~0xFFFull);
        ai->Alignment = 0x1000;
        ai->PitchAlignedSize = 0;
        ai->HintedBank.Value = 0;
        ai->PreferredSegment.Value = 0;
        ai->Flags.Value = 0;
        if (desc.Flags & BC250_KMD_ALLOC_STAGING)
        {
            ai->SupportedReadSegmentSet = 1u << (BC250_KMD_SEGMENT_APERTURE - 1);
            ai->SupportedWriteSegmentSet = 1u << (BC250_KMD_SEGMENT_APERTURE - 1);
            ai->Flags.CpuVisible = 1;
        }
        else
        {
            // VRAM preferred, the aperture works too (SDMA reaches both)
            ai->SupportedReadSegmentSet = 0x3;
            ai->SupportedWriteSegmentSet = 0x3;
            ai->PreferredSegment.SegmentId0 = BC250_KMD_SEGMENT_VRAM;
            ai->PreferredSegment.Direction0 = 0;
            if (desc.Flags & (BC250_KMD_ALLOC_PRIMARY | BC250_KMD_ALLOC_CPUVISIBLE)) ai->Flags.CpuVisible = 1;
        }
        ai->EvictionSegmentSet = 0;   // evict to system memory
        ai->MaximumRenamingListLength = 0;
        ai->pAllocationUsageHint = NULL;
        ai->AllocationPriority = D3DDDI_ALLOCATIONPRIORITY_NORMAL;
    }
    if (i == p->NumAllocations) return STATUS_SUCCESS;
    // The runtime does not call DestroyAllocation for a failed batch.
    while (i)
    {
        auto& entry = p->pAllocationInfo[--i];
        ExFreePoolWithTag(entry.hAllocation, KMD_TAG);
        entry.hAllocation = NULL;
    }
    return failure;
}

NTSTATUS APIENTRY KmdDestroyAllocation(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_DESTROYALLOCATION* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    for (UINT i = 0; i < p->NumAllocations; ++i)
        if (p->pAllocationList[i]) ExFreePoolWithTag(p->pAllocationList[i], KMD_TAG);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdDescribeAllocation(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_DESCRIBEALLOCATION* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    const KMD_ALLOCATION* a = (const KMD_ALLOCATION*)p->hAllocation;
    p->Width = a->Desc.Width;
    p->Height = a->Desc.Height;
    p->Format = (D3DDDIFORMAT)a->Desc.Format;
    p->MultisampleMethod.NumSamples = 0;
    p->MultisampleMethod.NumQualityLevels = 0;
    p->RefreshRate.Numerator = a->Desc.RefreshNum;
    p->RefreshRate.Denominator = a->Desc.RefreshDen;
    p->PrivateDriverFormatAttribute = 0;
    p->Flags.Value = 0;
    p->Rotation = D3DDDI_ROTATION_IDENTITY;
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdGetStandardAllocationDriverData(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    p->ResourcePrivateDriverDataSize = 0;
    if (!p->pAllocationPrivateDriverData)
    {
        p->AllocationPrivateDriverDataSize = sizeof(BC250_KMD_ALLOC_DESC);
        return STATUS_SUCCESS;
    }
    if (p->AllocationPrivateDriverDataSize < sizeof(BC250_KMD_ALLOC_DESC)) return STATUS_BUFFER_TOO_SMALL;
    BC250_KMD_ALLOC_DESC* d = (BC250_KMD_ALLOC_DESC*)p->pAllocationPrivateDriverData;
    switch (p->StandardAllocationType)
    {
    case D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE:
    {
        D3DKMDT_SHAREDPRIMARYSURFACEDATA* s = p->pCreateSharedPrimarySurfaceData;
        if (!s || !DescribeSurface(d, s->Width, s->Height, s->Format, BC250_KMD_ALLOC_PRIMARY)) return STATUS_NOT_SUPPORTED;
        d->VidPnSourceId = s->VidPnSourceId;
        d->RefreshNum = s->RefreshRate.Numerator;
        d->RefreshDen = s->RefreshRate.Denominator;
        break;
    }
    case D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE:
    {
        D3DKMDT_SHADOWSURFACEDATA* s = p->pCreateShadowSurfaceData;
        if (!s || !DescribeSurface(d, s->Width, s->Height, s->Format, BC250_KMD_ALLOC_SHADOW | BC250_KMD_ALLOC_CPUVISIBLE))
            return STATUS_NOT_SUPPORTED;
        s->Pitch = d->Pitch;
        break;
    }
    case D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE:
    {
        D3DKMDT_STAGINGSURFACEDATA* s = p->pCreateStagingSurfaceData;
        if (!s || !DescribeSurface(d, s->Width, s->Height, D3DDDIFMT_X8R8G8B8, BC250_KMD_ALLOC_STAGING))
            return STATUS_NOT_SUPPORTED;
        s->Pitch = d->Pitch;
        break;
    }
    case D3DKMDT_STANDARDALLOCATION_GDISURFACE:
    {
        D3DKMDT_GDISURFACEDATA* s = p->pCreateGdiSurfaceData;
        if (!s || s->Flags.Value) return STATUS_INVALID_PARAMETER;
        UINT flags = 0;
        switch (s->Type)
        {
        case D3DKMDT_GDISURFACE_STAGING_CPUVISIBLE:
            // A linear CPU staging surface must stay in the coherent aperture.
            flags = BC250_KMD_ALLOC_STAGING | BC250_KMD_ALLOC_CPUVISIBLE;
            break;
        case D3DKMDT_GDISURFACE_TEXTURE:
        case D3DKMDT_GDISURFACE_STAGING:
            break;
        default:
            return STATUS_NOT_SUPPORTED;
        }
        if (!DescribeSurface(d, s->Width, s->Height, s->Format, flags)) return STATUS_NOT_SUPPORTED;
        s->Pitch = d->Pitch;
        break;
    }
    default:
        return STATUS_NOT_SUPPORTED;
    }
    p->AllocationPrivateDriverDataSize = sizeof(BC250_KMD_ALLOC_DESC);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdOpenAllocation(_In_ CONST HANDLE hDevice, _In_ CONST DXGKARG_OPENALLOCATION* p)
{
    PAGED_CODE();
    KMD_DEVICE* d = (KMD_DEVICE*)hDevice;
    const DXGKRNL_INTERFACE* Dxgk = d->pAdapter->GetDxgkInterface();
    for (UINT i = 0; i < p->NumAllocations; ++i)
    {
        DXGKARGCB_GETHANDLEDATA g = {};
        g.hObject = p->pOpenAllocation[i].hAllocation;
        g.Type = DXGK_HANDLE_ALLOCATION;
        p->pOpenAllocation[i].hDeviceSpecificAllocation = Dxgk->DxgkCbGetHandleData(&g);
        if (!p->pOpenAllocation[i].hDeviceSpecificAllocation) return STATUS_INVALID_HANDLE;
    }
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdCloseAllocation(_In_ CONST HANDLE hDevice, _In_ CONST DXGKARG_CLOSEALLOCATION* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hDevice);
    UNREFERENCED_PARAMETER(p);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdAcquireSwizzlingRange(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_ACQUIRESWIZZLINGRANGE* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
    return STATUS_SUCCESS;   // linear surfaces only
}

NTSTATUS APIENTRY KmdReleaseSwizzlingRange(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_RELEASESWIZZLINGRANGE* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
    return STATUS_SUCCESS;
}

// ----------------------------------------------------------------------------------------------
// Command building helpers (SDMA v5 packets)
// ----------------------------------------------------------------------------------------------

#pragma code_seg(push)
#pragma code_seg()

static UINT EmitCopy(ULONG* p, ULONGLONG Src, ULONGLONG Dst, ULONG Bytes)
{
    p[0] = 1u;                       // SDMA_OP_COPY, COPY_LINEAR
    p[1] = Bytes - 1; p[2] = 0;
    p[3] = (ULONG)Src; p[4] = (ULONG)(Src >> 32);
    p[5] = (ULONG)Dst; p[6] = (ULONG)(Dst >> 32);
    return 7;
}

static UINT EmitFill(ULONG* p, ULONGLONG Dst, ULONG Value, ULONG Bytes)
{
    p[0] = 11u | (2u << 30);         // SDMA_OP_CONST_FILL, dword
    p[1] = (ULONG)Dst; p[2] = (ULONG)(Dst >> 32);
    p[3] = Value; p[4] = Bytes - 1;
    return 5;
}

// ----------------------------------------------------------------------------------------------
// Submission path. Patch runs at PASSIVE_LEVEL, SubmitCommand must be non-paged.
// ----------------------------------------------------------------------------------------------

#include "bc250_kmd_packets.h"

NTSTATUS APIENTRY KmdPatch(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_PATCH* p)
{
    PAGED_CODE();
    if (!p->PatchLocationListSubmissionLength) return STATUS_SUCCESS;
    const UINT Start = p->DmaBufferSubmissionStartOffset;
    const UINT End = p->DmaBufferSubmissionEndOffset;
    auto* Dma = static_cast<UINT*>(p->pDmaBuffer);
    if (!Dma || ((Start | End) & 3) || Start >= End || End > p->DmaBufferSize)
        return STATUS_SUCCESS;

    // A failure status here causes VIDEO_SCHEDULER_INTERNAL_ERROR. User input
    // was already checked in Render. If VidMm cannot supply a valid relocation,
    // neutralize the submission, including any later attempts to repatch it.
    const auto* Context = static_cast<const KMD_CONTEXT*>(p->hContext);
    const UINT Nop = Context && Context->NodeOrdinal == 1 ? 0xFFFF1000u : 0u;
    if (Dma[Start / 4] == Nop) return STATUS_SUCCESS;
    if (!KmdPackets::Repatch(*Adapter(hAdapter)->Gpu(), Dma, Start, End, p->pPatchLocationList,
                             p->PatchLocationListSize, p->PatchLocationListSubmissionStart,
                             p->PatchLocationListSubmissionLength, p->pAllocationList, p->AllocationListSize))
    {
        for (UINT i = Start / 4; i < End / 4; ++i) Dma[i] = Nop;
        BDD_LOG_ERROR0("BC250Kmd: invalid DMA relocation");
    }
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdSubmitCommand(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_SUBMITCOMMAND* p)
{
    BC250_GPU* Gpu = Adapter(hAdapter)->Gpu();
    const auto* context = static_cast<const KMD_CONTEXT*>(p->hContext);
    const UINT node = context ? context->NodeOrdinal : p->NodeOrdinal;
    if (!Gpu->KmdRunning()) return STATUS_DEVICE_NOT_READY;
    if (node >= Gpu->KmdNodeCount()) return STATUS_INVALID_PARAMETER;
    const UINT start = p->DmaBufferSubmissionStartOffset, end = p->DmaBufferSubmissionEndOffset;
    const ULONGLONG Ib = (ULONGLONG)p->DmaBufferPhysicalAddress.QuadPart + start;
    ULONG Dwords = 0;
    // Never let the SDMA IB address mask round a split down into another packet.
    // Null-render and context-switch requests still require a completion fence.
    if (!p->Flags.NullRendering && !p->Flags.ContextSwitch &&
        (p->DmaBufferSegmentId == BC250_KMD_SEGMENT_APERTURE || p->DmaBufferSegmentId == BC250_KMD_SEGMENT_VRAM) &&
        start < end && end <= p->DmaBufferSize && !((end - start) & 3) && !(Ib & (node ? 3u : 31u)))
        Dwords = (end - start) / 4;
    InterlockedExchange(&Gpu->Fences[node].Submitted, (LONG)p->SubmissionFenceId);
    if (node == 1) Gpu->KmdSubmitCp(Ib, Dwords, p->SubmissionFenceId);
    else Gpu->KmdSubmit(Ib, Dwords, p->SubmissionFenceId);
    return STATUS_SUCCESS;
}

// The GPU finishes queued IBs in order. Notify at the last DMA boundary rather
// than acknowledging preemption while the hardware can still access allocations.
VOID BC250_GPU::KmdComplete(UINT node, UINT fence)
{
    auto& state = Fences[node];
    DXGKARGCB_NOTIFY_INTERRUPT_DATA data = {};
    if (state.PreemptPending && fence == (UINT)state.Submitted)
    {
        state.PreemptPending = FALSE;
        data.InterruptType = DXGK_INTERRUPT_DMA_PREEMPTED;
        data.DmaPreempted.NodeOrdinal = node;
        data.DmaPreempted.PreemptionFenceId = state.PreemptId;
        data.DmaPreempted.LastCompletedFenceId = fence;
    }
    else
    {
        if (fence == state.Completed) return; // coalesced traps can carry the same fence
        data.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
        data.DmaCompleted.NodeOrdinal = node;
        data.DmaCompleted.SubmissionFenceId = fence;
    }
    state.Completed = fence;
    m_Dxgk.DxgkCbNotifyInterrupt(m_Dxgk.DeviceHandle, &data);
}

struct PreemptRequest
{
    BC250_GPU* Gpu;
    UINT Node;
    UINT Id;
};

BOOLEAN BC250_GPU::RequestPreemption(PVOID context)
{
    const auto& request = *static_cast<PreemptRequest*>(context);
    auto& state = request.Gpu->Fences[request.Node];
    state.PreemptId = request.Id;
    state.PreemptPending = TRUE;
    if (state.Completed == (UINT)state.Submitted)
    {
        // Idle engine: no further hardware trap will arrive.
        request.Gpu->KmdComplete(request.Node, state.Completed);
        const auto& dxgk = request.Gpu->m_Dxgk;
        dxgk.DxgkCbQueueDpc(dxgk.DeviceHandle);
    }
    return TRUE;
}

VOID BC250_GPU::KmdPreempt(const DXGKARG_PREEMPTCOMMAND* request)
{
    if (request->NodeOrdinal >= ARRAYSIZE(Fences)) return;
    PreemptRequest sync = { this, request->NodeOrdinal, request->PreemptionFenceId };
    BOOLEAN result;
    m_Dxgk.DxgkCbSynchronizeExecution(m_Dxgk.DeviceHandle, RequestPreemption, &sync, 0, &result);
}

NTSTATUS APIENTRY KmdPreemptCommand(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_PREEMPTCOMMAND* p)
{
    Adapter(hAdapter)->Gpu()->KmdPreempt(p);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdQueryCurrentFence(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_QUERYCURRENTFENCE* p)
{
    BC250_GPU* Gpu = Adapter(hAdapter)->Gpu();
    p->CurrentFence = (p->NodeOrdinal == 1) ? Gpu->KmdCompletedFenceCp() : Gpu->KmdCompletedFence();
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdSetVidPnSourceAddress(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_SETVIDPNSOURCEADDRESS* p)
{
    if (p->VidPnSourceId != 0) return STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE;
    // Track the logical primary for VidSch. KmdPresent mirrors it to the fixed GOP surface.
    InterlockedExchange64(&Adapter(hAdapter)->Gpu()->PrimaryAddress, p->PrimaryAddress.QuadPart);
    return STATUS_SUCCESS;
}

// GOP exposes no DCN vblank interrupt. Pace this single virtual target at the
// same nominal 60 Hz as PostSignal. This does not change the monitor timing.
static constexpr LONGLONG FramePeriod = (10000000ll + 30) / 60; // 100 ns units

BOOLEAN BC250_GPU::NotifyFrame(PVOID context)
{
    auto* gpu = static_cast<BC250_GPU*>(context);
    if (!gpu->m_KmdMode) return FALSE;
    const auto& dxgk = gpu->m_Dxgk;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA data = {};
    data.InterruptType = DXGK_INTERRUPT_CRTC_VSYNC;
    data.CrtcVsync.VidPnTargetId = 0;
    data.CrtcVsync.PhysicalAddress.QuadPart = gpu->PrimaryAddress;
    dxgk.DxgkCbNotifyInterrupt(dxgk.DeviceHandle, &data);
    dxgk.DxgkCbQueueDpc(dxgk.DeviceHandle);
    return TRUE;
}

VOID BC250_GPU::FrameTick(PEX_TIMER, PVOID context)
{
    auto* gpu = static_cast<BC250_GPU*>(context);
    const auto& dxgk = gpu->m_Dxgk;
    BOOLEAN result;
    dxgk.DxgkCbSynchronizeExecution(dxgk.DeviceHandle, NotifyFrame, gpu, 0, &result);
}

NTSTATUS BC250_GPU::KmdControlVsync(BOOLEAN enable)
{
    PAGED_CODE();
    // ControlInterrupt and StopDevice run at PASSIVE_LEVEL. Deleting with
    // Wait=TRUE drains any in-flight callback before the adapter is released.
    if (enable && !m_FrameTimer)
    {
        if (!m_KmdMode) return STATUS_DEVICE_NOT_READY;
        m_FrameTimer = ExAllocateTimer(FrameTick, this, EX_TIMER_HIGH_RESOLUTION);
        if (!m_FrameTimer) return STATUS_INSUFFICIENT_RESOURCES;
        ULONG64 qpc;
        m_FrameOrigin = KeQueryInterruptTimePrecise(&qpc);
        ExSetTimer(m_FrameTimer, -FramePeriod, FramePeriod, NULL);
    }
    else if (!enable && m_FrameTimer)
    {
        ExDeleteTimer(m_FrameTimer, TRUE, TRUE, NULL);
        m_FrameTimer = NULL;
    }
    return STATUS_SUCCESS;
}

VOID BC250_GPU::KmdScanLine(DXGKARG_GETSCANLINE* line) const
{
    ULONG64 qpc;
    const ULONG64 elapsed = KeQueryInterruptTimePrecise(&qpc) - m_FrameOrigin;
    const ULONG64 phase = elapsed % FramePeriod;
    // The first 1/24 of a virtual frame is the blanking interval.
    const ULONG64 blank = FramePeriod / 24;
    line->InVerticalBlank = phase < blank;
    line->ScanLine = line->InVerticalBlank ? 0 : (UINT)((phase - blank) * m_FbHeight / (FramePeriod - blank));
}

NTSTATUS APIENTRY KmdControlInterrupt(_In_ CONST HANDLE hAdapter, _In_ CONST DXGK_INTERRUPT_TYPE Type, _In_ BOOLEAN Enable)
{
    if (Type != DXGK_INTERRUPT_CRTC_VSYNC) return STATUS_NOT_IMPLEMENTED;
    return Adapter(hAdapter)->Gpu()->KmdControlVsync(Enable);
}

NTSTATUS APIENTRY KmdGetScanLine(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_GETSCANLINE* p)
{
    if (p->VidPnTargetId != 0) return STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_TARGET;
    Adapter(hAdapter)->Gpu()->KmdScanLine(p);
    return STATUS_SUCCESS;
}

#pragma code_seg(pop)

// ----------------------------------------------------------------------------------------------
// Paging
// ----------------------------------------------------------------------------------------------

static NTSTATUS CpuTransferMdl(BC250_GPU* Gpu, ULONGLONG SegAddr, MDL* pMdl, UINT MdlPageOffset, SIZE_T Offset, SIZE_T Size, BOOLEAN ToMdl)
{
    // TransferOffset is relative to segment memory only. MdlOffset already
    // selects the first system page for the current transfer.
    const SIZE_T mdlStart = (SIZE_T)MdlPageOffset * PAGE_SIZE;
    const ULONGLONG vramStart = SegAddr - Gpu->VramSegmentMc();
    const ULONGLONG limit = Gpu->VramSegmentSize();
    if (!Size || vramStart > limit || Offset > limit - vramStart || Size > limit - vramStart - Offset ||
        mdlStart > MmGetMdlByteCount(pMdl) || Size > MmGetMdlByteCount(pMdl) - mdlStart)
        return STATUS_INVALID_PARAMETER;
    // VRAM <-> system memory without a GART window: wait for SDMA, then copy with the CPU through BAR0.
    if (!Gpu->KmdWaitIdle(2000000)) return STATUS_GRAPHICS_GPU_EXCEPTION_ON_DEVICE;
    UCHAR* Sys = (UCHAR*)MmGetSystemAddressForMdlSafe(pMdl, NormalPagePriority | MdlMappingNoExecute);
    if (!Sys) return STATUS_INSUFFICIENT_RESOURCES;
    Sys += mdlStart;
    PHYSICAL_ADDRESS Pa;
    Pa.QuadPart = (LONGLONG)(Gpu->VramSegmentCpu() + vramStart + Offset);
    PVOID Io = MmMapIoSpaceEx(Pa, Size, PAGE_READWRITE | PAGE_WRITECOMBINE);
    if (!Io) return STATUS_INSUFFICIENT_RESOURCES;
    if (ToMdl) RtlCopyMemory(Sys, Io, Size);
    else       RtlCopyMemory(Io, Sys, Size);
    MmUnmapIoSpace(Io, Size);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdBuildPagingBuffer(_In_ CONST HANDLE hAdapter, _In_ DXGKARG_BUILDPAGINGBUFFER* p)
{
    PAGED_CODE();
    BC250_GPU* Gpu = Adapter(hAdapter)->Gpu();
    if (!Gpu->KmdRunning()) return STATUS_DEVICE_NOT_READY;
    ULONG* Out = (ULONG*)p->pDmaBuffer;
    UINT Room = p->DmaSize / 4;
    UINT Used = 0;

    switch (p->Operation)
    {
    case DXGK_OPERATION_TRANSFER:
    {
        auto& t = p->Transfer;
        const BOOLEAN SrcSeg = t.Source.SegmentId != 0, DstSeg = t.Destination.SegmentId != 0;
        if (SrcSeg && DstSeg)
        {
            SIZE_T Done = p->MultipassOffset;
            while (Done < t.TransferSize)
            {
                if (Used + 7 > Room) { p->MultipassOffset = (UINT)Done; p->pDmaBuffer = Out + Used; return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER; }
                ULONG Chunk = (ULONG)min((SIZE_T)KMD_MAX_COPY, t.TransferSize - Done);
                Used += EmitCopy(Out + Used,
                                 (ULONGLONG)t.Source.SegmentAddress.QuadPart + t.TransferOffset + Done,
                                 (ULONGLONG)t.Destination.SegmentAddress.QuadPart + t.TransferOffset + Done, Chunk);
                Done += Chunk;
            }
        }
        else if (SrcSeg && t.Source.SegmentId == BC250_KMD_SEGMENT_VRAM && t.Destination.pMdl)
        {
            NTSTATUS St = CpuTransferMdl(Gpu, (ULONGLONG)t.Source.SegmentAddress.QuadPart, t.Destination.pMdl, t.MdlOffset,
                                         t.TransferOffset, t.TransferSize, TRUE);
            if (!NT_SUCCESS(St)) return St;
        }
        else if (DstSeg && t.Destination.SegmentId == BC250_KMD_SEGMENT_VRAM && t.Source.pMdl)
        {
            NTSTATUS St = CpuTransferMdl(Gpu, (ULONGLONG)t.Destination.SegmentAddress.QuadPart, t.Source.pMdl, t.MdlOffset,
                                         t.TransferOffset, t.TransferSize, FALSE);
            if (!NT_SUCCESS(St)) return St;
        }
        // aperture <-> system memory: same physical pages, nothing to move
        break;
    }

    case DXGK_OPERATION_FILL:
    {
        auto& f = p->Fill;
        SIZE_T Done = p->MultipassOffset;
        while (Done < f.FillSize)
        {
            if (Used + 5 > Room) { p->MultipassOffset = (UINT)Done; p->pDmaBuffer = Out + Used; return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER; }
            ULONG Chunk = (ULONG)min((SIZE_T)KMD_MAX_COPY, f.FillSize - Done) & ~3u;
            if (!Chunk) break;
            Used += EmitFill(Out + Used, (ULONGLONG)f.Destination.SegmentAddress.QuadPart + Done, f.FillPattern, Chunk);
            Done += Chunk;
        }
        break;
    }

    case DXGK_OPERATION_MAP_APERTURE_SEGMENT:
    {
        auto& m = p->MapApertureSegment;
        const SIZE_T pages = (SIZE_T)(Gpu->ApertureSize() / PAGE_SIZE);
        if (m.SegmentId != BC250_KMD_SEGMENT_APERTURE || !m.pMdl ||
            m.OffsetInPages > pages || m.NumberOfPages > pages - m.OffsetInPages ||
            (ULONGLONG)m.MdlOffset + m.NumberOfPages >
                ADDRESS_AND_SIZE_TO_SPAN_PAGES(MmGetMdlVirtualAddress(m.pMdl), MmGetMdlByteCount(m.pMdl)))
            return STATUS_INVALID_PARAMETER;
        PFN_NUMBER* Pfns = MmGetMdlPfnArray(m.pMdl) + m.MdlOffset;
        Gpu->GartMapPages(Gpu->ApertureBase() + (ULONGLONG)m.OffsetInPages * PAGE_SIZE, Pfns, m.NumberOfPages);
        break;
    }

    case DXGK_OPERATION_UNMAP_APERTURE_SEGMENT:
    {
        auto& u = p->UnmapApertureSegment;
        const SIZE_T pages = (SIZE_T)(Gpu->ApertureSize() / PAGE_SIZE);
        if (u.SegmentId != BC250_KMD_SEGMENT_APERTURE ||
            u.OffsetInPages > pages || u.NumberOfPages > pages - u.OffsetInPages)
            return STATUS_INVALID_PARAMETER;
        Gpu->GartUnmapPages(Gpu->ApertureBase() + (ULONGLONG)u.OffsetInPages * PAGE_SIZE, u.NumberOfPages);
        break;
    }

    default:
        break;   // discard content, special lock transfers, etc.: nothing to do
    }
    p->pDmaBuffer = Out + Used;
    p->MultipassOffset = 0;
    return STATUS_SUCCESS;
}

// ----------------------------------------------------------------------------------------------
// Render / Present
// ----------------------------------------------------------------------------------------------

NTSTATUS APIENTRY KmdRender(_In_ CONST HANDLE hContext, _Inout_ DXGKARG_RENDER* p)
{
    PAGED_CODE();
    const auto* Context = static_cast<const KMD_CONTEXT*>(hContext);
    const UINT Length = p->CommandLength;
    const UINT Count = p->PatchLocationListInSize;
    if (!Context || !Length || (Length & 3) || Length > KMD_DMA_BUFFER_SIZE ||
        !Count || Count > KMD_PATCHLIST_SIZE || p->AllocationListSize > KMD_ALLOCLIST_SIZE ||
        !p->pCommand || !p->pPatchLocationListIn || !p->pDmaBuffer || !p->pPatchLocationListOut)
        return STATUS_INVALID_PARAMETER;
    if (Length > p->DmaSize || Count > p->PatchLocationListOutSize)
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;

    // Both input arrays live in user memory. Read each once under SEH, then
    // validate and prepatch the bounded snapshot before publishing any bytes.
    const SIZE_T PatchBytes = Count * sizeof(D3DDDI_PATCHLOCATIONLIST);
    auto* Words = static_cast<UINT*>(ExAllocatePool2(POOL_FLAG_PAGED, Length + PatchBytes, KMD_TAG));
    if (!Words) return STATUS_NO_MEMORY;
    auto* Patches = reinterpret_cast<D3DDDI_PATCHLOCATIONLIST*>(Words + Length / 4);
    __try
    {
        ProbeForRead(const_cast<VOID*>(p->pCommand), Length, 1);
        ProbeForRead(p->pPatchLocationListIn, PatchBytes, 1);
        RtlCopyMemory(Words, p->pCommand, Length);
        RtlCopyMemory(Patches, p->pPatchLocationListIn, PatchBytes);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ExFreePoolWithTag(Words, KMD_TAG);
        return STATUS_INVALID_USER_BUFFER;
    }

    const bool Valid = KmdPackets::Translate(*Context->pDevice->pAdapter->Gpu(), Context->NodeOrdinal,
                                            Words, Length / 4, Patches, Count,
                                            p->pAllocationList, p->AllocationListSize);
    if (Valid)
    {
        RtlCopyMemory(p->pDmaBuffer, Words, Length);
        RtlCopyMemory(p->pPatchLocationListOut, Patches, PatchBytes);
        p->pDmaBuffer = (UCHAR*)p->pDmaBuffer + Length;
        p->pPatchLocationListOut += Count;
    }
    ExFreePoolWithTag(Words, KMD_TAG);
    return Valid ? STATUS_SUCCESS : STATUS_ILLEGAL_INSTRUCTION;
}

template<class T>
static bool PatchSurfaceAddress(const BC250_GPU& gpu, const T& p, UINT index,
                                UINT offset, UINT bytes, ULONG* address, D3DDDI_PATCHLOCATIONLIST*& patch)
{
    UINT words[2];
    if (!KmdPackets::Resolve(gpu, p.pAllocationList[index], offset, bytes, true, words)) return false;
    // The runtime can skip Patch for resident allocations, or relocate them before submission.
    address[0] = words[0];
    address[1] = words[1];
    *patch = {};
    patch->AllocationIndex = index;
    patch->Value = index; // slot ID
    patch->AllocationOffset = offset;
    patch->PatchOffset = (UINT)((UCHAR*)address - (UCHAR*)p.pDmaBuffer);
    patch->DriverId = bytes;
    ++patch;
    return true;
}

// RenderKm receives CDD kernel records, never the private UMD packet stream.
// Restrict this first subset to linear, off-screen, 32-bit surfaces. Leave
// SupportKernelModeCommandBuffer clear until the other required ROPs work.
static const KMD_ALLOCATION* GdiSurface(const BC250_GPU& gpu, const DXGKARG_RENDER& p, UINT index, bool write)
{
    if (!p.pAllocationList || index >= p.AllocationListSize) return nullptr;
    const auto& entry = p.pAllocationList[index];
    const auto* a = static_cast<const KMD_ALLOCATION*>(entry.hDeviceSpecificAllocation);
    UINT address[2];
    if (!a || !ValidAllocation(a->Desc) || a->Desc.Format == D3DDDIFMT_UNKNOWN ||
        (a->Desc.Flags & BC250_KMD_ALLOC_PRIMARY) || (write && !entry.WriteOperation) ||
        !KmdPackets::Resolve(gpu, entry, 0, 4, true, address)) return nullptr;
    return a;
}

static NTSTATUS TranslateGdi(const BC250_GPU& gpu, DXGKARG_RENDER& p, bool validateOnly)
{
    const auto* stream = static_cast<const UCHAR*>(p.pCommand);
    auto* out = static_cast<ULONG*>(p.pDmaBuffer);
    auto* patch = p.pPatchLocationListOut;
    UINT words = p.DmaSize / 4, slots = p.PatchLocationListOutSize;
    UINT rows = 0, rectBudget = 0xFFFF;
    for (UINT pos = 0; pos < p.CommandLength; )
    {
        // Only the header and the selected payload need to fit. CDD can
        // include variable-length clip data in the record's CommandSize.
        const UINT header = FIELD_OFFSET(DXGK_RENDERKM_COMMAND, Command);
        DXGK_RENDERKM_COMMAND cmd = {};
        if (p.CommandLength - pos < header) return STATUS_INVALID_USER_BUFFER;
        RtlCopyMemory(&cmd, stream + pos, header);
        if (cmd.CommandSize < header || cmd.CommandSize > p.CommandLength - pos)
            return STATUS_INVALID_USER_BUFFER;
        const auto* payload = stream + pos + header;
        pos += cmd.CommandSize;
        if (cmd.OpCode == DXGK_GDIOP_ESCAPE) continue;
        const bool fill = cmd.OpCode == DXGK_GDIOP_COLORFILL;
        if (!fill && cmd.OpCode != DXGK_GDIOP_BITBLT) return STATUS_ILLEGAL_INSTRUCTION;
        const SIZE_T size = fill ? sizeof(DXGK_GDIARG_COLORFILL) : sizeof(DXGK_GDIARG_BITBLT);
        if (size > cmd.CommandSize - header) return STATUS_INVALID_USER_BUFFER;
        RtlCopyMemory(&cmd.Command, payload, size);
        const auto& cf = cmd.Command.ColorFill;
        const auto& blt = cmd.Command.BitBlt;
        if (fill ? cf.Rop != DXGK_GDIROPCF_PATCOPY : blt.Rop != DXGK_GDIROP_SRCCOPY)
            return STATUS_ILLEGAL_INSTRUCTION;
        const UINT dstIndex = fill ? cf.DstAllocationIndex : blt.DstAllocationIndex;
        const auto* dst = GdiSurface(gpu, p, dstIndex, true);
        const auto* src = fill ? nullptr : GdiSurface(gpu, p, blt.SrcAllocationIndex, false);
        if (!dst || (!fill && (!src || src == dst || src->Desc.Format != dst->Desc.Format)))
            return STATUS_INVALID_PARAMETER;
        // Of the supported types, only CPU staging supplies pitch through BitBlt.
        if (!fill && (((src->Desc.Flags & BC250_KMD_ALLOC_STAGING) && blt.SrcPitch != src->Desc.Pitch) ||
                      ((dst->Desc.Flags & BC250_KMD_ALLOC_STAGING) && blt.DstPitch != dst->Desc.Pitch)))
            return STATUS_INVALID_PARAMETER;

        const RECT target = fill ? cf.DstRect : blt.DstRect;
        if (!fill && ((LONGLONG)blt.SrcRect.right - blt.SrcRect.left != (LONGLONG)target.right - target.left ||
                      (LONGLONG)blt.SrcRect.bottom - blt.SrcRect.top != (LONGLONG)target.bottom - target.top))
            return STATUS_INVALID_PARAMETER;
        const UINT count = fill ? cf.NumSubRects : blt.NumSubRects;
        const RECT* clips = fill ? cf.pSubRects : blt.pSubRects;
        const UINT rects = count ? count : 1;
        if ((count && !clips) || rects > rectBudget) return STATUS_INVALID_PARAMETER;
        rectBudget -= rects;
        for (UINT i = 0; i < rects; ++i)
        {
            const RECT r = count ? clips[i] : target;
            if (r.left < 0 || r.top < 0 || r.right <= r.left || r.bottom <= r.top ||
                r.left < target.left || r.top < target.top || r.right > target.right || r.bottom > target.bottom ||
                (UINT)r.right > dst->Desc.Width || (UINT)r.bottom > dst->Desc.Height ||
                r.right - r.left > (LONG)(KMD_MAX_COPY / 4) || r.bottom - r.top > 0xFFFF)
                return STATUS_INVALID_PARAMETER;
            const UINT height = (UINT)(r.bottom - r.top);
            const UINT bytes = (UINT)(r.right - r.left) * 4;
            const LONGLONG x = fill ? 0 : (LONGLONG)blt.SrcRect.left + r.left - target.left;
            const LONGLONG y = fill ? 0 : (LONGLONG)blt.SrcRect.top + r.top - target.top;
            if (!fill && (x < 0 || y < 0 || x + bytes / 4 > src->Desc.Width || y + height > src->Desc.Height))
                return STATUS_INVALID_PARAMETER;
            // At most 65535 rectangles of 65535 rows. A single ordinal
            // resumes across both clips and commands without truncation.
            const UINT first = rows;
            rows += height;
            if (validateOnly || rows <= p.MultipassOffset) continue;
            const UINT start = p.MultipassOffset > first ? p.MultipassOffset - first : 0;
            for (UINT row = start; row < height; ++row)
            {
                if (words < (fill ? 5u : 7u) || slots < (fill ? 1u : 2u))
                {
                    p.pDmaBuffer = out;
                    p.pPatchLocationListOut = patch;
                    p.MultipassOffset = first + row;
                    return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
                }
                const UINT offset = ((UINT)r.top + row) * dst->Desc.Pitch + (UINT)r.left * 4;
                const UINT used = fill ? EmitFill(out, 0, cf.Color, bytes) : EmitCopy(out, 0, 0, bytes);
                if (!fill)
                {
                    const UINT from = ((UINT)y + row) * src->Desc.Pitch + (UINT)x * 4;
                    if (!PatchSurfaceAddress(gpu, p, blt.SrcAllocationIndex, from, bytes, out + 3, patch))
                        return STATUS_INVALID_PARAMETER;
                }
                if (!PatchSurfaceAddress(gpu, p, dstIndex, offset, bytes, out + (fill ? 1 : 5), patch))
                    return STATUS_INVALID_PARAMETER;
                out += used;
                words -= used;
                slots -= fill ? 1u : 2u;
            }
        }
    }
    if (p.MultipassOffset > rows) return STATUS_INVALID_PARAMETER;
    if (validateOnly) return rows && (!out || !patch) ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
    p.pDmaBuffer = out;
    p.pPatchLocationListOut = patch;
    p.MultipassOffset = 0;
    return STATUS_SUCCESS;
}

static DXGKDDI_RENDERKM KmdRenderKm;
_Use_decl_annotations_
static NTSTATUS APIENTRY KmdRenderKm(CONST HANDLE hContext, DXGKARG_RENDER* p)
{
    PAGED_CODE();
    const auto* ctx = static_cast<const KMD_CONTEXT*>(hContext);
    if (!ctx || ctx->NodeOrdinal || !p->pCommand || !p->CommandLength || p->CommandLength > KMD_DMA_BUFFER_SIZE ||
        p->AllocationListSize > KMD_ALLOCLIST_SIZE) return STATUS_INVALID_PARAMETER;
    const auto& gpu = *ctx->pDevice->pAdapter->Gpu();
    // Check the entire kernel batch before publishing even the first pass.
    const NTSTATUS status = TranslateGdi(gpu, *p, true);
    return NT_SUCCESS(status) ? TranslateGdi(gpu, *p, false) : status;
}

NTSTATUS APIENTRY KmdPresent(_In_ CONST HANDLE hContext, _Inout_ DXGKARG_PRESENT* p)
{
    PAGED_CODE();
    const auto* ctx = static_cast<const KMD_CONTEXT*>(hContext);
    if (!ctx || ctx->NodeOrdinal || !p->pAllocationList || !p->pDmaBuffer || !p->pPatchLocationListOut ||
        p->SubRectCnt > 0xFFFF || (p->SubRectCnt && !p->pDstSubRects)) return STATUS_INVALID_PARAMETER;

    const bool flip = p->Flags.Flip != 0, fill = p->Flags.ColorFill != 0;
    if (p->Flags.Blt + p->Flags.Flip + p->Flags.ColorFill != 1 ||
        p->Flags.Rotate || p->Flags.SrcColorKey || p->Flags.DstColorKey || p->Flags.LinearToSrgb ||
        p->Flags.FlipStereo || p->Flags.FlipWithMultiPlaneOverlay || p->Flags.BltStereoUseRight)
        return STATUS_NOT_SUPPORTED;

    const auto* src = static_cast<const KMD_ALLOCATION*>(p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation);
    const auto* dst = static_cast<const KMD_ALLOCATION*>(p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation);
    if ((!fill && (!src || !ValidAllocation(src->Desc))) || (!flip && (!dst || !ValidAllocation(dst->Desc))) ||
        (flip && dst)) return STATUS_INVALID_PARAMETER;

    const auto& gpu = *ctx->pDevice->pAdapter->Gpu();
    const auto& mode = *ctx->pDevice->pAdapter->GetCurrentMode(0);
    const bool primary = flip || (dst->Desc.Flags & BC250_KMD_ALLOC_PRIMARY);
    const bool visible = primary && mode.Flags.FrameBufferIsActive && !mode.Flags.SourceNotVisible;
    const ULONGLONG gop = visible ? gpu.ScanoutMc() : 0;
    if (visible && !gop) return STATUS_DEVICE_NOT_READY;
    if (flip && !visible) return STATUS_SUCCESS;

    // A source-only flip copies the full frame to the fixed POST surface. A blt
    // or fill also updates the actual primary allocation for later readback.
    const RECT native = { 0, 0, (LONG)gpu.ScanoutWidth(), (LONG)gpu.ScanoutHeight() };
    const RECT target = flip ? native : p->DstRect;
    const RECT source = flip ? native : p->SrcRect;
    const UINT width = primary ? gpu.ScanoutWidth() : dst->Desc.Width;
    const UINT height = primary ? gpu.ScanoutHeight() : dst->Desc.Height;
    if (!fill && ((LONGLONG)target.right - target.left != (LONGLONG)source.right - source.left ||
                  (LONGLONG)target.bottom - target.top != (LONGLONG)source.bottom - source.top))
        return STATUS_NOT_SUPPORTED; // no scaling
    if (flip && (src->Desc.Width != width || src->Desc.Height != height)) return STATUS_INVALID_PARAMETER;

    const UINT rects = !flip && p->SubRectCnt ? p->SubRectCnt : 1;
    const UINT wordsPerRow = (fill ? 5u : 7u) * ((!flip && visible) ? 2u : 1u);
    const UINT patchesPerRow = (flip ? 0u : 1u) + (fill ? 0u : (visible && !flip ? 2u : 1u));
    ULONG* out = static_cast<ULONG*>(p->pDmaBuffer);
    auto* patch = p->pPatchLocationListOut;
    UINT room = p->DmaSize / 4, patches = p->PatchLocationListOutSize;
    UINT row = p->MultipassOffset & 0xFFFF;
    for (UINT i = p->MultipassOffset >> 16; i < rects; ++i, row = 0)
    {
        const RECT d = !flip && p->SubRectCnt ? p->pDstSubRects[i] : target;
        if (d.right <= d.left || d.bottom <= d.top) continue;
        if (d.left < 0 || d.top < 0 || (UINT)d.right > width || (UINT)d.bottom > height ||
            d.left < target.left || d.top < target.top || d.right > target.right || d.bottom > target.bottom ||
            d.bottom - d.top > 0xFFFF || d.right - d.left > (LONG)(KMD_MAX_COPY / 4))
            return STATUS_INVALID_PARAMETER;

        const LONGLONG x = (LONGLONG)source.left + d.left - target.left;
        const LONGLONG y = (LONGLONG)source.top + d.top - target.top;
        if (!fill && (x < 0 || y < 0 || x + (d.right - d.left) > src->Desc.Width ||
                      y + (d.bottom - d.top) > src->Desc.Height)) return STATUS_INVALID_PARAMETER;
        if (!fill && src == dst && (x != d.left || y != d.top) &&
            x < d.right && y < d.bottom && x + (d.right - d.left) > d.left && y + (d.bottom - d.top) > d.top)
            return STATUS_NOT_SUPPORTED; // COPY_LINEAR is not memmove

        const UINT bytes = (UINT)(d.right - d.left) * 4;
        for (; row < (UINT)(d.bottom - d.top); ++row)
        {
            if (room < wordsPerRow || patches < patchesPerRow)
            {
                p->MultipassOffset = (i << 16) | row;
                p->pDmaBuffer = out;
                p->pPatchLocationListOut = patch;
                return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
            }
            const UINT srcOff = fill ? 0 : ((UINT)y + row) * src->Desc.Pitch + (UINT)x * 4;
            const UINT line = (UINT)d.top + row;
            for (UINT pass = flip ? 1u : 0u; pass <= (visible ? 1u : 0u); ++pass)
            {
                const UINT dstOff = line * (pass ? gpu.ScanoutPitch() : dst->Desc.Pitch) + (UINT)d.left * 4;
                const ULONGLONG address = pass ? gop + dstOff : 0;
                const UINT used = fill ? EmitFill(out, address, p->Color, bytes) : EmitCopy(out, 0, address, bytes);
                if (!fill && !PatchSurfaceAddress(gpu, *p, DXGK_PRESENT_SOURCE_INDEX, srcOff, bytes, out + 3, patch))
                    return STATUS_INVALID_PARAMETER;
                if (!pass && !PatchSurfaceAddress(gpu, *p, DXGK_PRESENT_DESTINATION_INDEX, dstOff, bytes,
                                                   out + (fill ? 1 : 5), patch)) return STATUS_INVALID_PARAMETER;
                out += used;
            }
            room -= wordsPerRow;
            patches -= patchesPerRow;
        }
    }
    p->pDmaBuffer = out;
    p->pPatchLocationListOut = patch;
    p->MultipassOffset = 0;
    return STATUS_SUCCESS;
}

// ----------------------------------------------------------------------------------------------
// TDR, misc
// ----------------------------------------------------------------------------------------------

NTSTATUS APIENTRY KmdResetFromTimeout(_In_ CONST HANDLE hAdapter)
{
    PAGED_CODE();
    Adapter(hAdapter)->Gpu()->KmdHalt();
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdRestartFromTimeout(_In_ CONST HANDLE hAdapter)
{
    PAGED_CODE();
    return Adapter(hAdapter)->Gpu()->KmdRestart();
}

NTSTATUS APIENTRY KmdCollectDbgInfo(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_COLLECTDBGINFO* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    if (p->pBuffer && p->BufferSize) RtlZeroMemory(p->pBuffer, p->BufferSize);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdSetPalette(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_SETPALETTE* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdRecommendVidPnTopology(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_RECOMMENDVIDPNTOPOLOGY* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
    return STATUS_GRAPHICS_NO_RECOMMENDED_VIDPN_TOPOLOGY;
}

NTSTATUS APIENTRY KmdStopCapture(_In_ CONST HANDLE hAdapter, _In_ CONST DXGKARG_STOPCAPTURE* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY KmdCreateOverlay(_In_ CONST HANDLE hAdapter, _Inout_ DXGKARG_CREATEOVERLAY* p)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
    return STATUS_NOT_SUPPORTED;
}

// ----------------------------------------------------------------------------------------------
// DriverEntry
// ----------------------------------------------------------------------------------------------

extern "C" DRIVER_INITIALIZE DriverEntry;

#pragma code_seg("INIT")
extern "C" NTSTATUS DriverEntry(_In_ DRIVER_OBJECT* pDriverObject, _In_ UNICODE_STRING* pRegistryPath)
{
    DRIVER_INITIALIZATION_DATA d;
    RtlZeroMemory(&d, sizeof(d));
    d.Version = DXGKDDI_INTERFACE_VERSION_WIN8;

    // display + lifetime: KMDOD implementation
    d.DxgkDdiAddDevice                    = BddDdiAddDevice;
    d.DxgkDdiStartDevice                  = KmdStartDevice;
    d.DxgkDdiStopDevice                   = BddDdiStopDevice;
    d.DxgkDdiRemoveDevice                 = BddDdiRemoveDevice;
    d.DxgkDdiDispatchIoRequest            = BddDdiDispatchIoRequest;
    d.DxgkDdiInterruptRoutine             = BddDdiInterruptRoutine;
    d.DxgkDdiDpcRoutine                   = BddDdiDpcRoutine;
    d.DxgkDdiQueryChildRelations          = BddDdiQueryChildRelations;
    d.DxgkDdiQueryChildStatus             = BddDdiQueryChildStatus;
    d.DxgkDdiQueryDeviceDescriptor        = BddDdiQueryDeviceDescriptor;
    d.DxgkDdiSetPowerState                = BddDdiSetPowerState;
    d.DxgkDdiResetDevice                  = BddDdiResetDevice;
    d.DxgkDdiUnload                       = BddDdiUnload;
    d.DxgkDdiSetPointerPosition           = BddDdiSetPointerPosition;
    d.DxgkDdiSetPointerShape              = BddDdiSetPointerShape;
    d.DxgkDdiEscape                       = BddDdiEscape;
    d.DxgkDdiIsSupportedVidPn             = BddDdiIsSupportedVidPn;
    d.DxgkDdiRecommendFunctionalVidPn     = BddDdiRecommendFunctionalVidPn;
    d.DxgkDdiEnumVidPnCofuncModality      = BddDdiEnumVidPnCofuncModality;
    d.DxgkDdiSetVidPnSourceVisibility     = BddDdiSetVidPnSourceVisibility;
    d.DxgkDdiCommitVidPn                  = BddDdiCommitVidPn;
    d.DxgkDdiUpdateActiveVidPnPresentPath = BddDdiUpdateActiveVidPnPresentPath;
    d.DxgkDdiRecommendMonitorModes        = BddDdiRecommendMonitorModes;
    d.DxgkDdiQueryVidPnHWCapability       = BddDdiQueryVidPnHWCapability;
    d.DxgkDdiStopDeviceAndReleasePostDisplayOwnership = BddDdiStopDeviceAndReleasePostDisplayOwnership;
    d.DxgkDdiSystemDisplayEnable          = BddDdiSystemDisplayEnable;
    d.DxgkDdiSystemDisplayWrite           = BddDdiSystemDisplayWrite;

    // render: this file
    d.DxgkDdiQueryAdapterInfo             = KmdQueryAdapterInfo;
    d.DxgkDdiCreateDevice                 = KmdCreateDevice;
    d.DxgkDdiDestroyDevice                = KmdDestroyDevice;
    d.DxgkDdiCreateContext                = KmdCreateContext;
    d.DxgkDdiDestroyContext               = KmdDestroyContext;
    d.DxgkDdiCreateAllocation             = KmdCreateAllocation;
    d.DxgkDdiDestroyAllocation            = KmdDestroyAllocation;
    d.DxgkDdiDescribeAllocation           = KmdDescribeAllocation;
    d.DxgkDdiGetStandardAllocationDriverData = KmdGetStandardAllocationDriverData;
    d.DxgkDdiOpenAllocation               = KmdOpenAllocation;
    d.DxgkDdiCloseAllocation              = KmdCloseAllocation;
    d.DxgkDdiAcquireSwizzlingRange        = KmdAcquireSwizzlingRange;
    d.DxgkDdiReleaseSwizzlingRange        = KmdReleaseSwizzlingRange;
    d.DxgkDdiPatch                        = KmdPatch;
    d.DxgkDdiSubmitCommand                = KmdSubmitCommand;
    d.DxgkDdiPreemptCommand               = KmdPreemptCommand;
    d.DxgkDdiBuildPagingBuffer            = KmdBuildPagingBuffer;
    d.DxgkDdiSetPalette                   = KmdSetPalette;
    d.DxgkDdiResetFromTimeout             = KmdResetFromTimeout;
    d.DxgkDdiRestartFromTimeout           = KmdRestartFromTimeout;
    d.DxgkDdiCollectDbgInfo               = KmdCollectDbgInfo;
    d.DxgkDdiQueryCurrentFence            = KmdQueryCurrentFence;
    d.DxgkDdiSetVidPnSourceAddress        = KmdSetVidPnSourceAddress;
    d.DxgkDdiRecommendVidPnTopology       = KmdRecommendVidPnTopology;
    d.DxgkDdiGetScanLine                  = KmdGetScanLine;
    d.DxgkDdiStopCapture                  = KmdStopCapture;
    d.DxgkDdiControlInterrupt             = KmdControlInterrupt;
    d.DxgkDdiCreateOverlay                = KmdCreateOverlay;
    d.DxgkDdiRender                       = KmdRender;
    d.DxgkDdiRenderKm                     = KmdRenderKm;
    d.DxgkDdiPresent                      = KmdPresent;

    return DxgkInitialize(pDriverObject, pRegistryPath, &d);
}
#pragma code_seg()
