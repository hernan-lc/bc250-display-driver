// SPDX-License-Identifier: MIT
// Build twice with scripts/test.ps1. The VidPn code runs against WDK interfaces
// in a normal process. No kernel entry points, device access or physical mappings.
#include "../src/bdd_dmm.cxx"
#pragma code_seg()

// Return the first failing line to the test runner, including in release builds.
#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)

static DXGK_VIDPN_INTERFACE VidPn;
static DXGK_VIDPNTOPOLOGY_INTERFACE Topology;
static DXGK_VIDPNSOURCEMODESET_INTERFACE Src;
static DXGK_VIDPNTARGETMODESET_INTERFACE Dst;
static DXGK_MONITORSOURCEMODESET_INTERFACE MonitorSet;
static D3DKMDT_VIDPN_SOURCE_MODE Source, Sources[2];
static D3DKMDT_VIDPN_TARGET_MODE Target;
static D3DKMDT_MONITOR_SOURCE_MODE MonitorMode;
static D3DKMDT_VIDPN_PRESENT_PATH Path;
static SIZE_T Paths = 1;
static bool Pinned;
static int Maps, Unmaps, Blanks, References, SourceCount;

BC250_GPU::BC250_GPU() {}
BDD_HWBLT::BDD_HWBLT() {}
BDD_HWBLT::~BDD_HWBLT() {}
BASIC_DISPLAY_DRIVER::~BASIC_DISPLAY_DRIVER() {}
BASIC_DISPLAY_DRIVER::BASIC_DISPLAY_DRIVER(DEVICE_OBJECT* Pdo)
    : m_pPhysicalDevice(Pdo), m_DxgkInterface(), m_CurrentModes()
{
    m_CurrentModes[0].DispInfo.Width = 1920;
    m_CurrentModes[0].DispInfo.Height = 1080;
    m_CurrentModes[0].DispInfo.Pitch = 7680;
    m_DxgkInterface.DxgkCbQueryVidPnInterface = [](auto, auto, auto Out) { *Out = &VidPn; return STATUS_SUCCESS; };
}
void Bc250Trace(DEVICE_OBJECT*, PCWSTR, ULONG) {}
void BASIC_DISPLAY_DRIVER::BlackOutScreen(UINT) { ++Blanks; }
UINT BASIC_DISPLAY_DRIVER::FindSourceForTarget(UINT, BOOLEAN) { return 0; }

NTSTATUS MapFrameBuffer(PHYSICAL_ADDRESS, ULONG Size, VOID** Out)
{
    if (Size != 7680 * 1080) return STATUS_INVALID_PARAMETER;
    *Out = &Maps;
    ++Maps;
    return STATUS_SUCCESS;
}
NTSTATUS UnmapFrameBuffer(VOID* Ptr, ULONG)
{
    ++Unmaps;
    return Ptr == &Maps ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static void InitMock()
{
    VidPn.pfnGetTopology = [](auto, auto Handle, auto Out) {
        *Handle = (D3DKMDT_HVIDPNTOPOLOGY)&Topology;
        *Out = &Topology;
        return STATUS_SUCCESS;
    };
    Topology.pfnGetNumPaths = [](auto, auto Count) { *Count = Paths; return STATUS_SUCCESS; };
    Topology.pfnAcquireFirstPathInfo = [](auto, auto Out) {
        if (!Paths) return STATUS_GRAPHICS_DATASET_IS_EMPTY;
        *Out = &Path;
        ++References;
        return STATUS_SUCCESS;
    };
    Topology.pfnAcquireNextPathInfo = [](auto, auto, auto) { return STATUS_GRAPHICS_NO_MORE_ELEMENTS_IN_DATASET; };
    Topology.pfnUpdatePathSupportInfo = [](auto, auto Info) { Path = *Info; return STATUS_SUCCESS; };
    Topology.pfnAcquirePathInfo = [](auto Handle, auto SourceId, auto TargetId, auto Out) {
        if (SourceId || TargetId) return STATUS_INVALID_PARAMETER;
        return Topology.pfnAcquireFirstPathInfo(Handle, Out);
    };
    Topology.pfnGetNumPathsFromSource = [](auto Handle, auto Id, auto Count) {
        if (Id) return STATUS_INVALID_PARAMETER;
        return Topology.pfnGetNumPaths(Handle, Count);
    };
    Topology.pfnEnumPathTargetsFromSource = [](auto, auto Id, auto Index, auto Out) {
        *Out = 0;
        return Id || Index ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
    };

    const auto Release = [](auto, auto) { --References; return STATUS_SUCCESS; };
    Topology.pfnReleasePathInfo = Release;
    VidPn.pfnReleaseSourceModeSet = Release;
    VidPn.pfnReleaseTargetModeSet = Release;
    Src.pfnReleaseModeInfo = Release;
    Dst.pfnReleaseModeInfo = Release;
    VidPn.pfnAcquireSourceModeSet = [](auto, auto Id, auto Handle, auto Out) {
        if (Id) return STATUS_INVALID_PARAMETER;
        *Handle = (D3DKMDT_HVIDPNSOURCEMODESET)&Src;
        *Out = &Src;
        ++References;
        return STATUS_SUCCESS;
    };
    VidPn.pfnAcquireTargetModeSet = [](auto, auto Id, auto Handle, auto Out) {
        if (Id) return STATUS_INVALID_PARAMETER;
        *Handle = (D3DKMDT_HVIDPNTARGETMODESET)&Dst;
        *Out = &Dst;
        ++References;
        return STATUS_SUCCESS;
    };
    VidPn.pfnCreateNewSourceModeSet = VidPn.pfnAcquireSourceModeSet;
    VidPn.pfnCreateNewTargetModeSet = VidPn.pfnAcquireTargetModeSet;
    const auto Assign = [](auto, auto, auto) { --References; return STATUS_SUCCESS; };
    VidPn.pfnAssignSourceModeSet = Assign;
    VidPn.pfnAssignTargetModeSet = Assign;
    Src.pfnAcquirePinnedModeInfo = [](auto, auto Out) {
        if (!Pinned) return STATUS_GRAPHICS_MODE_NOT_PINNED;
        *Out = &Sources[0];
        ++References;
        return STATUS_SUCCESS;
    };
    Dst.pfnAcquirePinnedModeInfo = [](auto, auto Out) {
        if (!Pinned) return STATUS_GRAPHICS_MODE_NOT_PINNED;
        *Out = &Target;
        ++References;
        return STATUS_SUCCESS;
    };
    Src.pfnCreateNewModeInfo = [](auto, auto Out) { *Out = &Source; return STATUS_SUCCESS; };
    Dst.pfnCreateNewModeInfo = [](auto, auto Out) { *Out = &Target; return STATUS_SUCCESS; };
    MonitorSet.pfnCreateNewModeInfo = [](auto, auto Out) { *Out = &MonitorMode; return STATUS_SUCCESS; };
    Src.pfnAddMode = [](auto, auto Mode) {
        if (SourceCount < 2) Sources[SourceCount] = *Mode;
        ++SourceCount;
        return STATUS_SUCCESS;
    };
    Dst.pfnAddMode = [](auto, auto) { return STATUS_SUCCESS; };
    MonitorSet.pfnAddMode = [](auto, auto) { return STATUS_SUCCESS; };
}

int main()
{
    InitMock();
    BASIC_DISPLAY_DRIVER Driver(nullptr);
    const auto& Mode = *Driver.GetCurrentMode(0);
    auto& Transform = Path.ContentTransformation;
    Transform.Scaling = D3DKMDT_VPPS_UNPINNED;
    Transform.Rotation = D3DKMDT_VPPR_UNPINNED;
    Path.GammaRamp.Type = D3DDDI_GAMMARAMP_DEFAULT;

    DXGKARG_RECOMMENDMONITORMODES Recommendation = {};
    Recommendation.pMonitorSourceModeSetInterface = &MonitorSet;
    CHECK(Driver.RecommendMonitorModes(&Recommendation) == STATUS_SUCCESS);
    DXGKARG_ENUMVIDPNCOFUNCMODALITY Enum = {};
    Enum.hConstrainingVidPn = (D3DKMDT_HVIDPN)&VidPn;
    CHECK(Driver.EnumVidPnCofuncModality(&Enum) == STATUS_SUCCESS && References == 0);
    const auto& Signal = Target.VideoSignalInfo;
    CHECK(!memcmp(&MonitorMode.VideoSignalInfo, &Signal, sizeof(Signal)));
    CHECK(Signal.ActiveSize.cx == 1920 && Signal.ActiveSize.cy == 1080);
    CHECK(Sources[0].Format.Graphics.Stride == 7680);
    CHECK(Transform.ScalingSupport.Identity && Transform.RotationSupport.Identity);
#ifdef BC250_KMD
    CHECK(SourceCount == 2 && Sources[0].Format.Graphics.PixelFormat == D3DDDIFMT_X8R8G8B8);
    CHECK(Sources[1].Format.Graphics.PixelFormat == D3DDDIFMT_A8R8G8B8);
    CHECK(Signal.VSyncFreq.Numerator == 60 && Signal.HSyncFreq.Numerator == 64800 && Signal.PixelRate == 124416000);
    CHECK(!Transform.ScalingSupport.Centered && !Transform.RotationSupport.Rotate90);
#else
    CHECK(SourceCount > 2 && Sources[0].Format.Graphics.PixelFormat == D3DDDIFMT_A8R8G8B8);
    CHECK(Signal.PixelRate == D3DKMDT_FREQUENCY_NOTSPECIFIED);
    CHECK(Transform.ScalingSupport.Centered && Transform.RotationSupport.Rotate90);
#endif

    DXGKARG_COMMITVIDPN Commit = {};
    Commit.AffectedVidPnSourceId = D3DDDI_ID_ALL;
    Commit.hFunctionalVidPn = Enum.hConstrainingVidPn;
    DXGKARG_ISSUPPORTEDVIDPN Query = {};
    Query.hDesiredVidPn = Commit.hFunctionalVidPn;
    auto Supported = [&](bool Expected) {
        return Driver.IsSupportedVidPn(&Query) == STATUS_SUCCESS &&
               (Query.IsVidPnSupported != FALSE) == Expected && References == 0;
    };
    CHECK(Supported(true));
    Pinned = true;
    Transform.Scaling = D3DKMDT_VPPS_IDENTITY;
    Transform.Rotation = D3DKMDT_VPPR_IDENTITY;
    CHECK(Supported(true));
    CHECK(Driver.CommitVidPn(&Commit) == STATUS_SUCCESS && Mode.FrameBuffer.Ptr == &Maps && !References);
#ifdef BC250_KMD
    // Invalid or incomplete commits must leave the active mapping intact.
    auto Rejected = [&](NTSTATUS Expected) {
        return Driver.CommitVidPn(&Commit) == Expected && Mode.FrameBuffer.Ptr == &Maps && !References;
    };
    CHECK(Driver.CommitVidPn(&Commit) == STATUS_SUCCESS && Maps == 1 && !Unmaps && Blanks == 1 && !References);
    Transform.Rotation = D3DKMDT_VPPR_ROTATE90;
    CHECK(Supported(false) && Rejected(STATUS_GRAPHICS_VIDPN_MODALITY_NOT_SUPPORTED));
    Transform.Rotation = D3DKMDT_VPPR_IDENTITY;
    Sources[0].Format.Graphics.PrimSurfSize.cx = 1280;
    CHECK(Supported(false) && Rejected(STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE_MODE));
    Sources[0].Format.Graphics.PrimSurfSize.cx = 1920;
    Target.VideoSignalInfo.VSyncFreq.Numerator = 30;
    CHECK(Supported(false) && Rejected(STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_TARGET_MODE));
    Target.VideoSignalInfo.VSyncFreq.Numerator = 60;
    Pinned = false;
    CHECK(Supported(true) && Rejected(STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_TARGET_MODE));
#endif
    Paths = 0;
    CHECK(Supported(true));
    CHECK(Driver.EnumVidPnCofuncModality(&Enum) == STATUS_SUCCESS && !References);
    CHECK(Driver.CommitVidPn(&Commit) == STATUS_SUCCESS && Maps == 1 && Unmaps == 1 && !Mode.FrameBuffer.Ptr);
    Commit.AffectedVidPnSourceId = 1;
    CHECK(Driver.CommitVidPn(&Commit) == STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE && !References);
    return 0;
}
