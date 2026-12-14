// SPDX-License-Identifier: MIT
// Exercise actual callbacks in a user process using the board's recorded memory map.
#include "../src/bdd.hxx"

static int outstanding;
static void* Allocate(SIZE_T bytes) { ++outstanding; return calloc(1, bytes); }
static void Release(void* p) { --outstanding; free(p); }
#define ExAllocatePool2(flags, size, tag) Allocate(size)
#define ExFreePoolWithTag(p, tag) Release(p)
// DriverEntry builds its table on the stack. Copy it while it is still valid.
static DRIVER_INITIALIZATION_DATA registered;
static NTSTATUS CaptureRegistration(DRIVER_OBJECT*, UNICODE_STRING*, DRIVER_INITIALIZATION_DATA* table)
{
    registered = *table;
    return STATUS_SUCCESS;
}
#define DxgkInitialize CaptureRegistration
// Replace kernel-only mappings with two test pages.
#define ProbeForRead(address, size, alignment) ((void)0)
static UCHAR testVram[2 * PAGE_SIZE], systemPages[2 * PAGE_SIZE];
#undef MmGetSystemAddressForMdlSafe
#define MmGetSystemAddressForMdlSafe(mdl, flags) systemPages
#define MmMapIoSpaceEx(pa, size, flags) (testVram + ((pa).QuadPart - 0xC8000000ll))
#define MmUnmapIoSpace(ptr, size) ((void)0)
static PEXT_CALLBACK tick;
static PVOID tickContext;
static ULONG64 now = 100000;
static LONGLONG period;
static UINT timers, interrupts, queued;
static DXGKARGCB_NOTIFY_INTERRUPT_DATA notification;
static PEX_TIMER AllocateTimer(PEXT_CALLBACK callback, PVOID context, ULONG)
{
    tick = callback;
    tickContext = context;
    ++timers;
    return (PEX_TIMER)&timers;
}
static ULONG64 QueryTime(ULONG64* counter) { *counter = 0; return now; }
#define KeQueryInterruptTimePrecise QueryTime
#define ExAllocateTimer AllocateTimer
#define ExSetTimer(timer, due, interval, args) (period = (interval))
static void DeleteTimer(PEX_TIMER, BOOLEAN cancel, BOOLEAN wait, PEXT_DELETE_PARAMETERS)
{
    if (cancel && wait) --timers;
}
#define ExDeleteTimer DeleteTimer
#include "../src/kmd/bc250_kmd.cxx"
#pragma code_seg()

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

void Bc250Trace(DEVICE_OBJECT*, PCWSTR, ULONG) {}
// Link the real KMD DriverEntry without loading the separate display implementation.
NTSTATUS BddDdiAddDevice(DEVICE_OBJECT*, PVOID*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS BddDdiStartDevice(VOID*, DXGK_START_INFO*, DXGKRNL_INTERFACE*, ULONG*, ULONG*) { return STATUS_SUCCESS; }
NTSTATUS BddDdiStopDevice(VOID*) { return STATUS_SUCCESS; }
NTSTATUS BddDdiRemoveDevice(VOID*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS BddDdiDispatchIoRequest(VOID*, ULONG, VIDEO_REQUEST_PACKET*) { return STATUS_NOT_SUPPORTED; }
BOOLEAN BddDdiInterruptRoutine(VOID*, ULONG) { return FALSE; }
VOID BddDdiDpcRoutine(VOID*) {}
NTSTATUS BddDdiQueryChildRelations(VOID*, DXGK_CHILD_DESCRIPTOR*, ULONG) { return STATUS_NOT_SUPPORTED; }
NTSTATUS BddDdiQueryChildStatus(VOID*, DXGK_CHILD_STATUS*, BOOLEAN) { return STATUS_NOT_SUPPORTED; }
NTSTATUS BddDdiQueryDeviceDescriptor(VOID*, ULONG, DXGK_DEVICE_DESCRIPTOR*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS BddDdiSetPowerState(VOID*, ULONG, DEVICE_POWER_STATE, POWER_ACTION) { return STATUS_NOT_SUPPORTED; }
VOID BddDdiResetDevice(VOID*) {}
VOID BddDdiUnload() {}
NTSTATUS APIENTRY BddDdiSetPointerPosition(HANDLE, const DXGKARG_SETPOINTERPOSITION*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS APIENTRY BddDdiSetPointerShape(HANDLE, const DXGKARG_SETPOINTERSHAPE*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS APIENTRY BddDdiEscape(HANDLE, const DXGKARG_ESCAPE*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS APIENTRY BddDdiIsSupportedVidPn(HANDLE, DXGKARG_ISSUPPORTEDVIDPN*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS APIENTRY BddDdiRecommendFunctionalVidPn(HANDLE, const DXGKARG_RECOMMENDFUNCTIONALVIDPN*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS APIENTRY BddDdiEnumVidPnCofuncModality(HANDLE, const DXGKARG_ENUMVIDPNCOFUNCMODALITY*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS APIENTRY BddDdiSetVidPnSourceVisibility(HANDLE, const DXGKARG_SETVIDPNSOURCEVISIBILITY*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS APIENTRY BddDdiCommitVidPn(HANDLE, const DXGKARG_COMMITVIDPN*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS APIENTRY BddDdiUpdateActiveVidPnPresentPath(HANDLE, const DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS APIENTRY BddDdiRecommendMonitorModes(HANDLE, const DXGKARG_RECOMMENDMONITORMODES*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS APIENTRY BddDdiQueryVidPnHWCapability(HANDLE, DXGKARG_QUERYVIDPNHWCAPABILITY*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS APIENTRY BddDdiStopDeviceAndReleasePostDisplayOwnership(VOID*, D3DDDI_VIDEO_PRESENT_TARGET_ID,
    DXGK_DISPLAY_INFORMATION*) { return STATUS_NOT_SUPPORTED; }
NTSTATUS APIENTRY BddDdiSystemDisplayEnable(VOID*, D3DDDI_VIDEO_PRESENT_TARGET_ID, PDXGKARG_SYSTEM_DISPLAY_ENABLE_FLAGS,
    UINT*, UINT*, D3DDDIFORMAT*) { return STATUS_NOT_SUPPORTED; }
VOID APIENTRY BddDdiSystemDisplayWrite(VOID*, VOID*, UINT, UINT, UINT, UINT, UINT) {}
static UINT prepareCalls, bringUpCalls;
static NTSTATUS startResult;
NTSTATUS BC250_GPU::KmdPrepare()
{
    ++prepareCalls;
    m_KmdMode = FALSE;
    m_KmdHasCp = TRUE;
    return STATUS_SUCCESS;
}
NTSTATUS BC250_GPU::KmdBringUp()
{
    ++bringUpCalls;
    m_KmdMode = NT_SUCCESS(startResult);
    return startResult;
}
void BC250_GPU::KmdHalt() {}
NTSTATUS BC250_GPU::KmdRestart() { return STATUS_SUCCESS; }
BOOLEAN BC250_GPU::KmdWaitIdle(ULONG) { return TRUE; }
void BC250_GPU::GartMapPages(ULONGLONG, const PFN_NUMBER*, SIZE_T) {}
void BC250_GPU::GartUnmapPages(ULONGLONG, SIZE_T) {}
NTSTATUS APIENTRY BddDdiQueryAdapterInfo(HANDLE, const DXGKARG_QUERYADAPTERINFO*) { return STATUS_NOT_SUPPORTED; }
BDD_HWBLT::BDD_HWBLT() {}
BDD_HWBLT::~BDD_HWBLT() {}
BASIC_DISPLAY_DRIVER::BASIC_DISPLAY_DRIVER(DEVICE_OBJECT*) : m_pPhysicalDevice(), m_CurrentModes()
{
    m_CurrentModes[0].Flags.FrameBufferIsActive = TRUE;
}
BASIC_DISPLAY_DRIVER::~BASIC_DISPLAY_DRIVER() {}
BC250_GPU::BC250_GPU()
{
    RtlZeroMemory(this, sizeof(*this));
    m_DeviceId = 0x13FE;
    m_BarVram.PhysAddr = 0xC0000000;
    m_FbStart = 0xF400000000ull;
    m_FbWidth = 1920;
    m_FbHeight = 1080;
    m_FbPitch = 7680;
    m_Dxgk.DxgkCbSynchronizeExecution = [](HANDLE, PKSYNCHRONIZE_ROUTINE routine, PVOID context, ULONG, PBOOLEAN result) {
        *result = routine(context);
        return STATUS_SUCCESS;
    };
    m_Dxgk.DxgkCbNotifyInterrupt = [](HANDLE, DXGKARGCB_NOTIFY_INTERRUPT_DATA* data) {
        notification = *data;
        ++interrupts;
    };
    m_Dxgk.DxgkCbQueueDpc = [](HANDLE) -> BOOLEAN { ++queued; return TRUE; };
}
ULONGLONG BC250_GPU::VramSegmentSize() const { return 128ull << 20; }
ULONGLONG BC250_GPU::ScanoutMc() const { return m_FbStart; }
static UINT lastNode, lastSize, lastFence;
void BC250_GPU::KmdSubmit(ULONGLONG, ULONG size, ULONG fence) { lastNode = 0; lastSize = size; lastFence = fence; }
void BC250_GPU::KmdSubmitCp(ULONGLONG, ULONG size, ULONG fence) { lastNode = 1; lastSize = size; lastFence = fence; }

static int TestRegistration()
{
    DRIVER_OBJECT driver = {};
    UNICODE_STRING path = {};
    CHECK(DriverEntry(&driver, &path) == STATUS_SUCCESS);
    const auto& d = registered;
    CHECK(d.Version == DXGKDDI_INTERFACE_VERSION_WIN8);
    CHECK(d.DxgkDdiAddDevice && d.DxgkDdiStartDevice == KmdStartDevice && d.DxgkDdiStopDevice && d.DxgkDdiRemoveDevice);
    CHECK(d.DxgkDdiDispatchIoRequest && d.DxgkDdiInterruptRoutine && d.DxgkDdiDpcRoutine);
    CHECK(d.DxgkDdiQueryChildRelations && d.DxgkDdiQueryChildStatus && d.DxgkDdiQueryDeviceDescriptor);
    CHECK(d.DxgkDdiSetPowerState && d.DxgkDdiResetDevice && d.DxgkDdiUnload);
    CHECK(d.DxgkDdiQueryAdapterInfo == KmdQueryAdapterInfo && d.DxgkDdiEscape);
    CHECK(d.DxgkDdiCreateDevice && d.DxgkDdiDestroyDevice && d.DxgkDdiCreateContext && d.DxgkDdiDestroyContext);
    CHECK(d.DxgkDdiCreateAllocation && d.DxgkDdiDestroyAllocation && d.DxgkDdiDescribeAllocation);
    CHECK(d.DxgkDdiGetStandardAllocationDriverData && d.DxgkDdiOpenAllocation && d.DxgkDdiCloseAllocation);
    CHECK(d.DxgkDdiPatch && d.DxgkDdiSubmitCommand && d.DxgkDdiPreemptCommand && d.DxgkDdiBuildPagingBuffer);
    CHECK(d.DxgkDdiResetFromTimeout && d.DxgkDdiRestartFromTimeout && d.DxgkDdiCollectDbgInfo && d.DxgkDdiQueryCurrentFence);
    CHECK(d.DxgkDdiSetPalette && d.DxgkDdiSetPointerPosition && d.DxgkDdiSetPointerShape);
    CHECK(d.DxgkDdiIsSupportedVidPn && d.DxgkDdiRecommendFunctionalVidPn && d.DxgkDdiEnumVidPnCofuncModality);
    CHECK(d.DxgkDdiSetVidPnSourceAddress && d.DxgkDdiSetVidPnSourceVisibility && d.DxgkDdiCommitVidPn);
    CHECK(d.DxgkDdiUpdateActiveVidPnPresentPath && d.DxgkDdiRecommendMonitorModes && d.DxgkDdiRecommendVidPnTopology);
    CHECK(d.DxgkDdiQueryVidPnHWCapability && d.DxgkDdiGetScanLine && d.DxgkDdiControlInterrupt && d.DxgkDdiStopCapture);
    CHECK(d.DxgkDdiStopDeviceAndReleasePostDisplayOwnership && d.DxgkDdiSystemDisplayEnable && d.DxgkDdiSystemDisplayWrite);
    CHECK(d.DxgkDdiPresent == KmdPresent && d.DxgkDdiRender == KmdRender && d.DxgkDdiRenderKm == KmdRenderKm);
    return 0;
}

static int TestGdiSurfaces(BASIC_DISPLAY_DRIVER& adapter)
{
    D3DKMDT_GDISURFACEDATA s = {};
    s.Width = 65;
    s.Height = 129;
    s.Pitch = MAXULONG;
    BC250_KMD_ALLOC_DESC desc = {};
    DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA q = {};
    q.StandardAllocationType = D3DKMDT_STANDARDALLOCATION_GDISURFACE;
    q.pCreateGdiSurfaceData = &s;
    const auto describe = registered.DxgkDdiGetStandardAllocationDriverData;
    CHECK(describe(&adapter, &q) == STATUS_SUCCESS && q.AllocationPrivateDriverDataSize == sizeof(desc));
    CHECK(s.Pitch == MAXULONG && !q.ResourcePrivateDriverDataSize);
    q.pAllocationPrivateDriverData = &desc;
    const D3DKMDT_GDISURFACETYPE types[] = {
        D3DKMDT_GDISURFACE_STAGING_CPUVISIBLE, D3DKMDT_GDISURFACE_TEXTURE, D3DKMDT_GDISURFACE_STAGING
    };
    const D3DDDIFORMAT formats[] = { D3DDDIFMT_X8R8G8B8, D3DDDIFMT_A8R8G8B8 };
    for (auto format : formats)
    {
        s.Format = format;
        for (auto type : types)
        {
            s.Type = type;
            CHECK(describe(&adapter, &q) == STATUS_SUCCESS && s.Pitch == 512 && desc.Size == 131072);
            DXGK_ALLOCATIONINFO info = {};
            info.pPrivateDriverData = &desc;
            info.PrivateDriverDataSize = sizeof(desc);
            DXGKARG_CREATEALLOCATION create = {};
            create.NumAllocations = 1;
            create.pAllocationInfo = &info;
            CHECK(KmdCreateAllocation(&adapter, &create) == STATUS_SUCCESS);
            const bool cpu = type == D3DKMDT_GDISURFACE_STAGING_CPUVISIBLE;
            CHECK((info.Flags.CpuVisible != 0) == cpu && info.SupportedReadSegmentSet == (cpu ? 2u : 3u));
            CHECK(info.SupportedWriteSegmentSet == info.SupportedReadSegmentSet);
            DXGKARG_DESCRIBEALLOCATION details = {};
            details.hAllocation = info.hAllocation;
            CHECK(KmdDescribeAllocation(&adapter, &details) == STATUS_SUCCESS && details.Format == format);
            CHECK(details.Width == s.Width && details.Height == s.Height);
            DXGKARG_DESTROYALLOCATION destroy = {};
            destroy.NumAllocations = 1;
            destroy.pAllocationList = &info.hAllocation;
            CHECK(KmdDestroyAllocation(&adapter, &destroy) == STATUS_SUCCESS && !outstanding);
        }
    }
    s.Type = D3DKMDT_GDISURFACE_EXISTINGSYSMEM;
    CHECK(describe(&adapter, &q) == STATUS_NOT_SUPPORTED);
    s.Type = D3DKMDT_GDISURFACE_TEXTURE;
    s.Flags.Value = 1;
    CHECK(describe(&adapter, &q) == STATUS_INVALID_PARAMETER);
    s.Flags.Value = 0;
    s.Format = D3DDDIFMT_A8;
    CHECK(describe(&adapter, &q) == STATUS_NOT_SUPPORTED);
    return 0;
}

static int TestRenderKm(BASIC_DISPLAY_DRIVER& adapter)
{
    KMD_DEVICE device = { &adapter, NULL };
    KMD_CONTEXT context = { &device, 0 };
    const auto render = registered.DxgkDdiRenderKm;
    // Non-Present indices and different padded pitches expose swapped source
    // and destination references even when both rectangles have the same size.
    KMD_ALLOCATION src = {}, dst = {};
    CHECK(DescribeSurface(&src.Desc, 63, 24, D3DDDIFMT_X8R8G8B8, BC250_KMD_ALLOC_STAGING | BC250_KMD_ALLOC_CPUVISIBLE));
    CHECK(DescribeSurface(&dst.Desc, 96, 18, D3DDDIFMT_X8R8G8B8, BC250_KMD_ALLOC_CPUVISIBLE));
    CHECK(src.Desc.Pitch == 256 && dst.Desc.Pitch == 512);
    DXGK_ALLOCATIONLIST list[6] = {};
    list[3].hDeviceSpecificAllocation = &src;
    list[3].SegmentId = BC250_KMD_SEGMENT_APERTURE;
    list[3].PhysicalAddress.QuadPart = 0x100000;
    list[5].hDeviceSpecificAllocation = &dst;
    list[5].SegmentId = BC250_KMD_SEGMENT_VRAM;
    list[5].PhysicalAddress.QuadPart = 0xF408000000ll;
    list[5].WriteOperation = 1;

    DXGK_RENDERKM_COMMAND commands[4] = {};
    commands[0].OpCode = DXGK_GDIOP_COLORFILL;
    commands[0].CommandSize = sizeof(commands[0]);
    auto& fill = commands[0].Command.ColorFill;
    fill.DstAllocationIndex = 5;
    fill.DstRect = { 7, 2, 12, 4 };
    fill.Color = 0xFF224466;
    fill.Rop = DXGK_GDIROPCF_PATCOPY;
    commands[1].OpCode = DXGK_GDIOP_ESCAPE;
    commands[1].CommandSize = 2 * sizeof(commands[0]); // third record is opaque payload
    commands[3].OpCode = DXGK_GDIOP_BITBLT;
    commands[3].CommandSize = sizeof(commands[0]);
    auto& blt = commands[3].Command.BitBlt;
    blt.SrcAllocationIndex = 3;
    blt.DstAllocationIndex = 5;
    blt.SrcPitch = src.Desc.Pitch;
    blt.DstPitch = dst.Desc.Pitch;
    blt.SrcRect = { 2, 3, 18, 8 };
    blt.DstRect = { 9, 4, 25, 9 };
    RECT clips[] = { { 12, 5, 15, 7 }, { 17, 8, 23, 9 } };
    blt.pSubRects = clips;
    blt.NumSubRects = ARRAYSIZE(clips);
    blt.Rop = DXGK_GDIROP_SRCCOPY;

    ULONG dma[40] = {};
    D3DDDI_PATCHLOCATIONLIST patches[12] = {};
    DXGKARG_RENDER batch = {};
    batch.pAllocationList = list;
    batch.AllocationListSize = ARRAYSIZE(list);
    batch.pCommand = commands;
    batch.CommandLength = sizeof(commands);
    batch.pDmaBuffer = dma;
    batch.DmaSize = sizeof(dma);
    batch.pPatchLocationListOut = patches;
    batch.PatchLocationListOutSize = ARRAYSIZE(patches);

    // Exhaust the DMA buffer after two fills and the first clipped copy.
    auto args = batch;
    args.DmaSize = 17 * sizeof(ULONG);
    dma[17] = 0xAABBCCDD;
    patches[4].DriverId = 0x1234;
    CHECK(render(&context, &args) == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);
    CHECK(args.MultipassOffset == 3 && args.pDmaBuffer == dma + 17 && args.pPatchLocationListOut == patches + 4);
    CHECK(dma[17] == 0xAABBCCDD && patches[4].DriverId == 0x1234);
    CHECK(dma[0] == 0x8000000B && dma[1] == 0x08000000 + 2 * 512 + 28 && dma[2] == 0xF4);
    CHECK(dma[3] == fill.Color && dma[4] == 19 && dma[6] == dma[1] + 512);
    CHECK(patches[0].AllocationIndex == 5 && patches[0].PatchOffset == 4 && patches[0].DriverId == 20);
    CHECK(patches[1].AllocationOffset == 3 * 512 + 28 && patches[1].PatchOffset == 24);
    CHECK(dma[10] == 1 && dma[11] == 11 && !dma[12]);
    CHECK(dma[13] == 0x100000 + 4 * 256 + 20 && dma[14] == 0);
    CHECK(dma[15] == 0x08000000 + 5 * 512 + 48 && dma[16] == 0xF4);
    CHECK(patches[2].AllocationIndex == 3 && patches[2].PatchOffset == 52 && patches[2].DriverId == 12);
    CHECK(patches[3].AllocationIndex == 5 && patches[3].PatchOffset == 60 && patches[3].DriverId == 12);

    // A row must stay intact if only one of its two patch slots remains.
    args.pDmaBuffer = dma;
    args.DmaSize = sizeof(dma);
    args.pPatchLocationListOut = patches;
    args.PatchLocationListOutSize = 3;
    patches[2].DriverId = 0x1234;
    dma[7] = 0xAABBCCDD;
    CHECK(render(&context, &args) == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);
    CHECK(args.MultipassOffset == 4 && args.pDmaBuffer == dma + 7 && args.pPatchLocationListOut == patches + 2);
    CHECK(dma[7] == 0xAABBCCDD && patches[2].DriverId == 0x1234);
    CHECK(patches[0].AllocationOffset == 5 * 256 + 20 && patches[0].PatchOffset == 12);
    CHECK(patches[1].AllocationOffset == 6 * 512 + 48 && patches[1].PatchOffset == 20);
    args.pDmaBuffer = dma;
    args.pPatchLocationListOut = patches;
    CHECK(render(&context, &args) == STATUS_SUCCESS && !args.MultipassOffset);
    CHECK(args.pDmaBuffer == dma + 7 && args.pPatchLocationListOut == patches + 2 && dma[1] == 23);
    CHECK(patches[0].AllocationOffset == 7 * 256 + 40 && patches[0].DriverId == 24);
    CHECK(patches[1].AllocationOffset == 8 * 512 + 68 && patches[1].DriverId == 24);

    args = batch;
    args.pCommand = commands + 1;
    args.CommandLength = commands[1].CommandSize;
    args.pAllocationList = NULL;
    args.AllocationListSize = 0;
    CHECK(render(&context, &args) == STATUS_SUCCESS && args.pDmaBuffer == dma && args.pPatchLocationListOut == patches);

    // Standalone, unclipped ARGB copy at the right/bottom edge.
    src.Desc.Format = dst.Desc.Format = D3DDDIFMT_A8R8G8B8;
    auto copy = commands[3];
    copy.Command.BitBlt.NumSubRects = 0;
    copy.Command.BitBlt.pSubRects = NULL;
    copy.Command.BitBlt.SrcRect = { 47, 23, 63, 24 };
    copy.Command.BitBlt.DstRect = { 80, 17, 96, 18 };
    args = batch;
    args.pCommand = &copy;
    args.CommandLength = sizeof(copy);
    CHECK(render(&context, &args) == STATUS_SUCCESS && args.pDmaBuffer == dma + 7 && dma[1] == 63);
    CHECK(patches[0].AllocationOffset == 23 * 256 + 47 * 4 && patches[1].AllocationOffset == 17 * 512 + 80 * 4);

    auto rejected = [&](const DXGK_RENDERKM_COMMAND& cmd) {
        auto bad = batch;
        bad.pCommand = &cmd;
        bad.CommandLength = sizeof(cmd);
        return !NT_SUCCESS(render(&context, &bad));
    };
    auto invalid = commands[0];
    invalid.CommandSize = 0;
    CHECK(rejected(invalid));
    invalid.CommandSize = offsetof(DXGK_RENDERKM_COMMAND, Command) + sizeof(DXGK_GDIARG_COLORFILL) - 1;
    CHECK(rejected(invalid));
    invalid.CommandSize = sizeof(invalid) + 1;
    CHECK(rejected(invalid));
    invalid = commands[0];
    invalid.OpCode = DXGK_GDIOP_ALPHABLEND;
    CHECK(rejected(invalid));
    args = batch;
    args.CommandLength = offsetof(DXGK_RENDERKM_COMMAND, Command) - 1;
    CHECK(!NT_SUCCESS(render(&context, &args)));
    // Invalid tails and resume positions must fail before publishing even
    // the valid PATCOPY prefix into the DMA and relocation buffers.
    dma[0] = 0xAABBCCDD;
    patches[0].DriverId = 0x1234;
    args = batch;
    --args.CommandLength;
    CHECK(!NT_SUCCESS(render(&context, &args)));
    CHECK(args.pDmaBuffer == dma && args.pPatchLocationListOut == patches);
    args = batch;
    args.MultipassOffset = 6;
    CHECK(!NT_SUCCESS(render(&context, &args)));
    CHECK(dma[0] == 0xAABBCCDD && patches[0].DriverId == 0x1234);
    fill.Rop = DXGK_GDIROPCF_PATINVERT;
    CHECK(rejected(commands[0]));
    fill.Rop = DXGK_GDIROPCF_PATCOPY;
    dst.Desc.Flags |= BC250_KMD_ALLOC_PRIMARY;
    CHECK(rejected(commands[0]));
    dst.Desc.Flags &= ~BC250_KMD_ALLOC_PRIMARY;
    fill.DstAllocationIndex = ARRAYSIZE(list);
    CHECK(rejected(commands[0]));
    blt.Rop = DXGK_GDIROP_SRCINVERT;
    CHECK(rejected(commands[3]));
    blt.Rop = DXGK_GDIROP_SRCCOPY;
    blt.NumSubRects = 65536;
    CHECK(rejected(commands[3]));
    blt.NumSubRects = 1;
    blt.pSubRects = NULL;
    CHECK(rejected(commands[3]));
    blt.pSubRects = clips;
    clips[0].left = 8;
    CHECK(rejected(commands[3]));
    auto& edge = copy.Command.BitBlt;
    ++edge.SrcRect.right;
    ++edge.DstRect.right;
    CHECK(rejected(copy));
    --edge.SrcRect.right;
    --edge.DstRect.right;
    edge.SrcPitch += 4;
    CHECK(rejected(copy));
    src.Desc.Flags = BC250_KMD_ALLOC_CPUVISIBLE;
    args = batch;
    args.pCommand = &copy;
    args.CommandLength = sizeof(copy);
    CHECK(render(&context, &args) == STATUS_SUCCESS && patches[0].AllocationOffset == 23 * 256 + 47 * 4);
    edge.SrcAllocationIndex = 5;
    edge.SrcPitch = edge.DstPitch;
    edge.SrcRect = edge.DstRect;
    CHECK(rejected(copy));
    clips[0].left = 12;
    list[5].WriteOperation = 0;
    CHECK(rejected(commands[3]));
    list[5].WriteOperation = 1;
    src.Desc.Format = D3DDDIFMT_X8R8G8B8;
    CHECK(rejected(commands[3]));
    src.Desc.Format = dst.Desc.Format;
    context.NodeOrdinal = 1;
    CHECK(rejected(commands[3]) && !outstanding);
    return 0;
}

template<class T, class D> static int TestSegments(BASIC_DISPLAY_DRIVER& adapter, DXGK_QUERYADAPTERINFOTYPE type)
{
    const auto calls = bringUpCalls;
    DXGKARG_QUERYADAPTERINFO q = {};
    T out = {};
    q.Type = type;
    q.pOutputData = &out;
    q.OutputDataSize = sizeof(out);
    CHECK(KmdQueryAdapterInfo(&adapter, &q) == STATUS_SUCCESS && out.NbSegment == 2);
    D descriptors[2] = {};
    out.pSegmentDescriptor = descriptors;
    out.NbSegment = 1;
    CHECK(KmdQueryAdapterInfo(&adapter, &q) == STATUS_BUFFER_TOO_SMALL && !descriptors[0].Size);
    CHECK(bringUpCalls == calls);
    out.NbSegment = 2;
    CHECK(KmdQueryAdapterInfo(&adapter, &q) == STATUS_SUCCESS);
    CHECK(bringUpCalls == calls + 1 && adapter.Gpu()->KmdRunning());
    CHECK(descriptors[0].Flags.CpuVisible && descriptors[0].BaseAddress.QuadPart == 0xF408000000ll);
    CHECK(descriptors[0].CpuTranslatedAddress.QuadPart == 0xC8000000ll && descriptors[0].Size == 128u << 20);
    CHECK(descriptors[1].Flags.Aperture && descriptors[1].BaseAddress.QuadPart == 1 << 20);
    CHECK(descriptors[1].Size == 255u << 20 && out.PagingBufferSegmentId == 2);
    return 0;
}

int main()
{
    BASIC_DISPLAY_DRIVER adapter(NULL);
    int line = TestRegistration();
    if (line) return line;
    DXGK_START_INFO start = {};
    DXGKRNL_INTERFACE interfaceData = {};
    ULONG views = 0, children = 0;
    CHECK(registered.DxgkDdiStartDevice(&adapter, &start, &interfaceData, &views, &children) == STATUS_SUCCESS);
    CHECK(prepareCalls == 1 && !bringUpCalls && !adapter.Gpu()->KmdRunning());
    MDL mdl = {};
    mdl.ByteCount = PAGE_SIZE;
    testVram[PAGE_SIZE] = 0xBB;
    auto* gpu = adapter.Gpu();
    CHECK(CpuTransferMdl(gpu, gpu->VramSegmentMc(), &mdl, 0, PAGE_SIZE, PAGE_SIZE, TRUE) == STATUS_SUCCESS);
    CHECK(systemPages[0] == 0xBB && systemPages[PAGE_SIZE] == 0);
    CHECK(CpuTransferMdl(gpu, gpu->VramSegmentMc(), &mdl, 1, 0, PAGE_SIZE, FALSE) == STATUS_INVALID_PARAMETER);
    CHECK(CpuTransferMdl(gpu, gpu->VramSegmentMc() - PAGE_SIZE, &mdl, 0, 0, PAGE_SIZE, FALSE) == STATUS_INVALID_PARAMETER);
    DXGKARG_QUERYADAPTERINFO q = {};
    q.Type = DXGKQAITYPE_64BITONLYCAPS;
    UINT reply[] = { 0xFFFFFFFF, 0xAA55AA55 };
    q.pOutputData = reply;
    q.OutputDataSize = 3;
    CHECK(registered.DxgkDdiQueryAdapterInfo(&adapter, &q) == STATUS_BUFFER_TOO_SMALL && reply[0] == 0xFFFFFFFF);
    q.OutputDataSize = 4;
    CHECK(registered.DxgkDdiQueryAdapterInfo(&adapter, &q) == STATUS_SUCCESS && reply[0] == 1 && reply[1] == 0xAA55AA55);
    // The current WDK must preserve the WIN8 x64 prefix of DXGK_DRIVERCAPS.
    static_assert(offsetof(DXGK_DRIVERCAPS, WDDMVersion) == 336, "Unexpected WDDM version offset");
    static_assert(offsetof(DXGK_DRIVERCAPS, SupportSurpriseRemovalInHibernation) == 542, "Unexpected WIN8 caps layout");
    DXGK_DRIVERCAPS caps;
    memset(&caps, 0xCC, sizeof(caps));
    q.Type = DXGKQAITYPE_DRIVERCAPS;
    q.pOutputData = &caps;
    q.OutputDataSize = 544; // observed on Windows 11 build 26100
    CHECK(registered.DxgkDdiQueryAdapterInfo(&adapter, &q) == STATUS_SUCCESS && caps.SchedulingCaps.MultiEngineAware);
    CHECK(caps.GpuEngineTopology.NbAsymetricProcessingNodes == 2 && caps.WDDMVersion == 0);
    CHECK(caps.PresentationCaps.AlignmentShift == 2 && caps.PresentationCaps.NoOverlapScreenBlt);
    CHECK(!caps.PresentationCaps.SupportKernelModeCommandBuffer && !caps.SupportNonVGA);
    CHECK(((UCHAR*)&caps)[544] == 0xCC);
    CHECK(adapter.KmdQueryMask[0] == 2 && adapter.KmdQueryMask[1] == 0x8000);
    DXGK_WDDMDEVICECAPS deviceCaps = { DXGKDDI_WDDMv1_2 };
    q.Type = DXGKQAITYPE_WDDMDEVICECAPS;
    q.pOutputData = &deviceCaps;
    q.OutputDataSize = sizeof(deviceCaps);
    CHECK(KmdQueryAdapterInfo(&adapter, &q) == STATUS_SUCCESS && deviceCaps.WDDMVersion == caps.WDDMVersion);
    // A post-start failure after just queries 1 and 47 must never leave
    // the hardware running or accept a premature paging/submission request.
    DXGKARG_SUBMITCOMMAND early = {};
    DXGKARG_BUILDPAGINGBUFFER paging = {};
    CHECK(KmdSubmitCommand(&adapter, &early) == STATUS_DEVICE_NOT_READY);
    CHECK(KmdBuildPagingBuffer(&adapter, &paging) == STATUS_DEVICE_NOT_READY);
    CHECK(!bringUpCalls && !gpu->KmdRunning());
    {
        BASIC_DISPLAY_DRIVER failed(NULL);
        DXGK_QUERYSEGMENTOUT3 out = {};
        DXGK_SEGMENTDESCRIPTOR3 descriptors[2] = {};
        out.NbSegment = 2;
        out.pSegmentDescriptor = descriptors;
        q.Type = DXGKQAITYPE_QUERYSEGMENT3;
        q.pOutputData = &out;
        q.OutputDataSize = sizeof(out);
        startResult = STATUS_DEVICE_NOT_READY;
        CHECK(KmdQueryAdapterInfo(&failed, &q) == startResult && !descriptors[0].Size && !failed.Gpu()->KmdRunning());
        startResult = STATUS_SUCCESS;
    }
    line = TestSegments<DXGK_QUERYSEGMENTOUT, DXGK_SEGMENTDESCRIPTOR>(adapter, DXGKQAITYPE_QUERYSEGMENT);
    if (line) return line;
    line = TestSegments<DXGK_QUERYSEGMENTOUT3, DXGK_SEGMENTDESCRIPTOR3>(adapter, DXGKQAITYPE_QUERYSEGMENT3);
    if (line) return line;
    line = TestGdiSurfaces(adapter);
    if (line) return line;
    line = TestRenderKm(adapter);
    if (line) return line;

    KMD_DEVICE device = { &adapter, NULL };
    DXGKARG_CREATECONTEXT create = {};
    create.NodeOrdinal = 2;
    CHECK(KmdCreateContext(&device, &create) == STATUS_INVALID_PARAMETER);
    create.NodeOrdinal = 1;
    create.ContextInfo.PagingCompanionNodeId = 0x1234;
    CHECK(KmdCreateContext(&device, &create) == STATUS_SUCCESS && create.ContextInfo.PagingCompanionNodeId == 0x1234);
    DXGKARG_SUBMITCOMMAND submit = {};
    submit.hContext = create.hContext;
    submit.DmaBufferSegmentId = 2;
    submit.DmaBufferPhysicalAddress.QuadPart = 0x100000;
    submit.DmaBufferSize = submit.DmaBufferSubmissionEndOffset = 32;
    submit.SubmissionFenceId = 8;
    CHECK(KmdSubmitCommand(&adapter, &submit) == STATUS_SUCCESS && lastNode == 1 && lastSize == 8 && lastFence == 8);
    DXGKARG_PREEMPTCOMMAND preempt = {};
    preempt.NodeOrdinal = 1;
    preempt.PreemptionFenceId = 23;
    CHECK(KmdPreemptCommand(&adapter, &preempt) == STATUS_SUCCESS && !interrupts);
    gpu->KmdComplete(1, 7);
    CHECK(interrupts == 1 && notification.InterruptType == DXGK_INTERRUPT_DMA_COMPLETED);
    gpu->KmdComplete(1, 8);
    CHECK(interrupts == 2 && notification.InterruptType == DXGK_INTERRUPT_DMA_PREEMPTED);
    CHECK(notification.DmaPreempted.PreemptionFenceId == 23 && notification.DmaPreempted.LastCompletedFenceId == 8);
    gpu->KmdComplete(1, 8);
    CHECK(interrupts == 2);
    preempt.NodeOrdinal = 0;
    preempt.PreemptionFenceId = 24;
    CHECK(KmdPreemptCommand(&adapter, &preempt) == STATUS_SUCCESS && interrupts == 3 && queued == 1);
    CHECK(notification.DmaPreempted.PreemptionFenceId == 24 && notification.DmaPreempted.LastCompletedFenceId == 0);
    DXGKARG_SETVIDPNSOURCEADDRESS primary = {};
    primary.PrimaryAddress.QuadPart = 0xF409000000ll;
    CHECK(KmdSetVidPnSourceAddress(&adapter, &primary) == STATUS_SUCCESS);
    CHECK(KmdControlInterrupt(&adapter, DXGK_INTERRUPT_DMA_FAULTED, TRUE) == STATUS_NOT_IMPLEMENTED && !timers);
    CHECK(KmdControlInterrupt(&adapter, DXGK_INTERRUPT_CRTC_VSYNC, TRUE) == STATUS_SUCCESS && period == 166667);
    CHECK(KmdControlInterrupt(&adapter, DXGK_INTERRUPT_CRTC_VSYNC, TRUE) == STATUS_SUCCESS && timers == 1);
    now += period;
    tick(NULL, tickContext);
    CHECK(interrupts == 4 && queued == 2 && notification.InterruptType == DXGK_INTERRUPT_CRTC_VSYNC);
    CHECK(notification.CrtcVsync.PhysicalAddress.QuadPart == primary.PrimaryAddress.QuadPart);
    DXGKARG_GETSCANLINE scan = {};
    CHECK(KmdGetScanLine(&adapter, &scan) == STATUS_SUCCESS && scan.InVerticalBlank);
    now += period - 1;
    CHECK(KmdGetScanLine(&adapter, &scan) == STATUS_SUCCESS && !scan.InVerticalBlank && scan.ScanLine == 1079);
    CHECK(KmdControlInterrupt(&adapter, DXGK_INTERRUPT_CRTC_VSYNC, FALSE) == STATUS_SUCCESS && !timers);
    submit.Flags.NullRendering = 1;
    CHECK(KmdSubmitCommand(&adapter, &submit) == STATUS_SUCCESS && lastSize == 0);
    KmdDestroyContext(create.hContext);

    BC250_KMD_ALLOC_DESC desc[2] = {};
    CHECK(!DescribeSurface(desc, MAXULONG, 1, D3DDDIFMT_X8R8G8B8, 0));
    CHECK(DescribeSurface(desc, 1920, 1080, D3DDDIFMT_X8R8G8B8, BC250_KMD_ALLOC_SHADOW));
    DXGK_ALLOCATIONINFO info[2] = {};
    for (int i = 0; i < 2; ++i)
    {
        info[i].pPrivateDriverData = desc + i;
        info[i].PrivateDriverDataSize = sizeof(*desc);
    }
    DXGKARG_CREATEALLOCATION batch = {};
    batch.NumAllocations = 2;
    batch.pAllocationInfo = info;
    CHECK(KmdCreateAllocation(&adapter, &batch) == STATUS_INVALID_PARAMETER && !info[0].hAllocation && !outstanding);
    CHECK(DescribeSurface(desc + 1, 1920, 1080, D3DDDIFMT_X8R8G8B8, BC250_KMD_ALLOC_PRIMARY));
    CHECK(KmdCreateAllocation(&adapter, &batch) == STATUS_SUCCESS && outstanding == 2);

    KMD_CONTEXT context = { &device, 0 };
    DXGK_ALLOCATIONLIST list[DXGK_PRESENT_MAX_INDEX + 1] = {};
    auto& src = list[DXGK_PRESENT_SOURCE_INDEX];
    auto& dst = list[DXGK_PRESENT_DESTINATION_INDEX];
    src.hDeviceSpecificAllocation = info[0].hAllocation;
    src.SegmentId = 2;
    src.PhysicalAddress.QuadPart = 0x100000;
    dst.hDeviceSpecificAllocation = info[1].hAllocation;
    dst.SegmentId = 1;
    dst.PhysicalAddress.QuadPart = 0xF408000000ll;
    ULONG dma[KMD_DMA_BUFFER_SIZE / 4] = {};
    D3DDDI_PATCHLOCATIONLIST patches[KMD_PATCHLIST_SIZE] = {};
    DXGKARG_PRESENT present = {};
    present.Flags.Blt = 1;
    present.pAllocationList = list;
    present.SrcRect = present.DstRect = {0, 0, 1920, 1080};
    present.pDmaBuffer = dma;
    present.DmaSize = sizeof(dma);
    present.pPatchLocationListOut = patches;
    present.PatchLocationListOutSize = 3;
    CHECK(KmdPresent(&context, &present) == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);
    CHECK(present.MultipassOffset == 1 && present.pDmaBuffer == dma + 14 && present.pPatchLocationListOut == patches + 3);
    CHECK(dma[3] == 0x100000 && dma[5] == 0x08000000 && dma[6] == 0xF4);
    CHECK(dma[10] == dma[3] && dma[12] == 0 && dma[13] == 0xF4);
    present.pDmaBuffer = dma;
    present.pPatchLocationListOut = patches;
    present.PatchLocationListOutSize = KMD_PATCHLIST_SIZE;
    CHECK(KmdPresent(&context, &present) == STATUS_SUCCESS && !present.MultipassOffset);
    CHECK(dma[3] == 0x100000 + 7680 && dma[12] == 7680 && patches[0].DriverId == 7680);
    present.pDmaBuffer = dma;
    present.pPatchLocationListOut = patches;
    present.DstRect.left = -1;
    CHECK(!NT_SUCCESS(KmdPresent(&context, &present)));
    present.Flags.Value = 0;
    present.Flags.Flip = 1;
    dst.hDeviceSpecificAllocation = NULL;
    CHECK(KmdPresent(&context, &present) == STATUS_SUCCESS && present.pDmaBuffer == dma + 7 * 1080);
    CHECK(dma[3] == 0x100000 && dma[5] == 0 && dma[6] == 0xF4);
    present.Flags.Value = 0;
    present.Flags.ColorFill = 1;
    present.Color = 0xFF224466;
    present.DstRect = { 3, 0, 17, 1 };
    present.pDmaBuffer = dma;
    present.pPatchLocationListOut = patches;
    src.hDeviceSpecificAllocation = NULL;
    dst.hDeviceSpecificAllocation = info[1].hAllocation;
    CHECK(KmdPresent(&context, &present) == STATUS_SUCCESS && dma[3] == present.Color && dma[6] == 12 && dma[9] == 55);
    HANDLE handles[] = { info[0].hAllocation, info[1].hAllocation };
    DXGKARG_DESTROYALLOCATION destroy = {};
    destroy.NumAllocations = 2;
    destroy.pAllocationList = handles;
    CHECK(KmdDestroyAllocation(&adapter, &destroy) == STATUS_SUCCESS && !outstanding);
    return 0;
}
