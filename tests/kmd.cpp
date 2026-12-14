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

static int TestRegistration(BASIC_DISPLAY_DRIVER& adapter)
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

    KMD_DEVICE device = { &adapter, NULL };
    KMD_CONTEXT context = { &device, 0 };
    DXGK_RENDERKM_COMMAND command = {};
    command.OpCode = DXGK_GDIOP_COLORFILL;
    command.CommandSize = sizeof(command);
    UINT dma = 0xAABBCCDD;
    D3DDDI_PATCHLOCATIONLIST patch = {};
    patch.DriverId = 0x1234;
    DXGKARG_RENDER args = {};
    args.pCommand = &command;
    args.CommandLength = sizeof(command);
    args.pDmaBuffer = &dma;
    args.DmaSize = sizeof(dma);
    args.pPatchLocationListOut = &patch;
    args.PatchLocationListOutSize = 1;
    CHECK(d.DxgkDdiRenderKm(&context, &args) == STATUS_NOT_SUPPORTED);
    CHECK(args.pDmaBuffer == &dma && dma == 0xAABBCCDD && !args.MultipassOffset);
    CHECK(args.pPatchLocationListOut == &patch && patch.DriverId == 0x1234 && !outstanding);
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
    int line = TestRegistration(adapter);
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
