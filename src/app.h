#pragma once

#include <windows.h>
#include <commctrl.h>
#include <mfcaptureengine.h>
#include <mfidl.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include <wrl/client.h>

namespace stillcapture
{
using Microsoft::WRL::ComPtr;

inline constexpr wchar_t kWindowClassName[] = L"StillCaptureAppWindow";
inline constexpr wchar_t kWindowTitle[] = L"Media Foundation Still Capture Tester";

inline constexpr int kMargin = 10;
inline constexpr int kControlHeight = 28;
inline constexpr int kButtonWidth = 92;
inline constexpr int kWideButtonWidth = 120;
inline constexpr int kLogHeight = 180;
inline constexpr int kControlPanelRows = 3;
inline constexpr int kControlPanelRowGap = 6;

inline constexpr int IDC_DEVICE_COMBO = 1001;
inline constexpr int IDC_REFRESH_BUTTON = 1002;
inline constexpr int IDC_INSPECT_BUTTON = 1003;
inline constexpr int IDC_CAPTURE_BUTTON = 1004;
inline constexpr int IDC_CAPABILITY_LIST = 1005;
inline constexpr int IDC_LOG_EDIT = 1006;
inline constexpr int IDC_CONTROLS_REFRESH_BUTTON = 1007;
inline constexpr int IDC_CONTROLS_APPLY_BUTTON = 1008;
inline constexpr int IDC_BRIGHTNESS_LABEL = 1009;
inline constexpr int IDC_BRIGHTNESS_EDIT = 1010;
inline constexpr int IDC_BRIGHTNESS_INFO = 1011;
inline constexpr int IDC_EXPOSURE_LABEL = 1012;
inline constexpr int IDC_EXPOSURE_EDIT = 1013;
inline constexpr int IDC_EXPOSURE_AUTO = 1014;
inline constexpr int IDC_EXPOSURE_INFO = 1015;
inline constexpr int IDC_VENDOR_LABEL = 1016;
inline constexpr int IDC_VENDOR_EDIT = 1017;
inline constexpr int IDC_VENDOR_INFO = 1018;
inline constexpr int IDC_LIVE_STREAM_BUTTON = 1019;

struct DeviceInfo
{
    std::wstring friendlyName;
    ComPtr<IMFActivate> activate;
};

struct CapabilityInfo
{
    DWORD streamIndex = 0;
    DWORD streamId = 0;
    DWORD mediaTypeIndex = 0;
    bool isStillImageStream = false;
    bool isIndependentStillImageStream = false;
    GUID majorType = GUID_NULL;
    GUID subtype = GUID_NULL;
    GUID streamCategory = GUID_NULL;
    UINT32 width = 0;
    UINT32 height = 0;
    UINT32 frameRateNumerator = 0;
    UINT32 frameRateDenominator = 1;
    std::wstring streamName;
};

struct NumericControlInfo
{
    bool available = false;
    bool supportsAuto = false;
    bool isAuto = false;
    long minimum = 0;
    long maximum = 0;
    long step = 0;
    long defaultValue = 0;
    long currentValue = 0;
    HRESULT status = E_NOTIMPL;
};

struct VendorControlInfo
{
    bool available = false;
    DWORD nodeId = 0;
    GUID propertySet = GUID_NULL;
    ULONG propertyId = 0;
    int32_t currentValue = 0;
    ULONG valueSize = sizeof(int32_t);
    HRESULT status = E_NOTIMPL;
    std::wstring nodeName;
    std::wstring nodeTypeText;
};

struct DeviceControlInfo
{
    NumericControlInfo brightness;
    NumericControlInfo exposure;
    VendorControlInfo vendor;
};

std::wstring HrToString(HRESULT hr);
std::wstring GuidToString(REFGUID guid);
std::wstring GetAllocatedMfString(IMFAttributes* attributes, REFGUID key);
std::wstring MajorTypeToString(REFGUID majorType);
std::wstring SubtypeToString(REFGUID subtype);
std::wstring StreamCategoryToString(REFGUID category, bool isStillImageStream);
std::wstring FormatResolution(UINT32 width, UINT32 height);
std::wstring FormatFrameRate(UINT32 numerator, UINT32 denominator);
std::wstring TimestampForLog();

HRESULT EnsureCaptureDirectoryExists();
GUID InferCapturedSubtype(REFGUID hintedSubtype, size_t dataSize, UINT32 width, UINT32 height);
HRESULT SaveCapturedSample(REFGUID subtype,
                           const BYTE* data,
                           DWORD dataSize,
                           UINT32 width,
                           UINT32 height,
                           std::filesystem::path* outputPath);

class App
{
public:
    bool Create(HINSTANCE instance);
    int Run();
    HWND WindowHandle() const { return m_window; }

private:
    bool RegisterWindowClass(HINSTANCE instance);
    bool RegisterPreviewWindowClass(HINSTANCE instance);
    void CreateChildControls();
    void LayoutControls(int width, int height);
    void InitializeListViewColumns();
    void RefreshDevices();
    void InspectSelectedDevice();
    void PopulateCapabilities();
    void CaptureStill();
    void ToggleLiveStream();
    void CloseLiveStream();
    void RefreshSelectedDeviceControls();
    void ApplySelectedDeviceControls();
    void AppendLog(const std::wstring& line);
    void ResetControlInfo();
    void UpdateControlPanel();

    const DeviceInfo* SelectedDevice() const;
    const CapabilityInfo* SelectedCapability() const;
    const CapabilityInfo* PreferredCapability() const;
    const CapabilityInfo* PreferredPreviewCapability() const;
    bool TryReadEditLong(HWND edit, long* value) const;
    bool TryReadEditInt32(HWND edit, int32_t* value) const;

    HRESULT EnumerateCapabilities(const DeviceInfo& device, std::vector<CapabilityInfo>* capabilities);
    HRESULT CaptureToFile(const DeviceInfo& device, const CapabilityInfo& capability, std::filesystem::path* outputPath);
    HRESULT StartLivePreview(const DeviceInfo& device, const CapabilityInfo& capability);
    HRESULT TryCaptureSample(IMFMediaSource* source,
                             const CapabilityInfo& capability,
                             std::filesystem::path* outputPath);
    HRESULT CaptureStillWithCaptureEngine(const DeviceInfo& device,
                                          const CapabilityInfo& capability,
                                          std::filesystem::path* outputPath);
    HRESULT ReadDeviceControls(const DeviceInfo& device, DeviceControlInfo* controls);
    HRESULT ApplyDeviceControls(const DeviceInfo& device,
                                const DeviceControlInfo& controls,
                                bool setBrightness,
                                bool setExposure,
                                bool setVendor);

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK PreviewWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandlePreviewWindowMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    HWND m_window = nullptr;
    HWND m_deviceCombo = nullptr;
    HWND m_refreshButton = nullptr;
    HWND m_inspectButton = nullptr;
    HWND m_captureButton = nullptr;
    HWND m_liveStreamButton = nullptr;
    HWND m_controlsRefreshButton = nullptr;
    HWND m_controlsApplyButton = nullptr;
    HWND m_brightnessLabel = nullptr;
    HWND m_brightnessEdit = nullptr;
    HWND m_brightnessInfo = nullptr;
    HWND m_exposureLabel = nullptr;
    HWND m_exposureEdit = nullptr;
    HWND m_exposureAuto = nullptr;
    HWND m_exposureInfo = nullptr;
    HWND m_vendorLabel = nullptr;
    HWND m_vendorEdit = nullptr;
    HWND m_vendorInfo = nullptr;
    HWND m_capabilityList = nullptr;
    HWND m_logEdit = nullptr;
    HWND m_previewWindow = nullptr;

    std::vector<DeviceInfo> m_devices;
    std::vector<CapabilityInfo> m_capabilities;
    DeviceControlInfo m_controls;
    ComPtr<IMFCaptureEngine> m_previewEngine;
    ComPtr<IMFCaptureEngineOnEventCallback> m_previewCallback;
};
} // namespace stillcapture
