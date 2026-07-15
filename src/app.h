#pragma once

#include <windows.h>
#include <commctrl.h>
#include <mfcaptureengine.h>
#include <mfidl.h>
#include <cstdint>
#include <array>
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
inline constexpr size_t kVendorControlCount = 4;

inline constexpr int IDC_DEVICE_COMBO = 1001;
inline constexpr int IDC_REFRESH_BUTTON = 1002;
inline constexpr int IDC_INSPECT_BUTTON = 1003;
inline constexpr int IDC_CAPTURE_BUTTON = 1004;
inline constexpr int IDC_CAPABILITY_LIST = 1005;
inline constexpr int IDC_LOG_EDIT = 1006;
inline constexpr int IDC_CAMERA_CONTROLS_BUTTON = 1007;
inline constexpr int IDC_LIVE_STREAM_BUTTON = 1008;

inline constexpr int IDC_CONTROLS_DEVICE_LABEL = 1101;
inline constexpr int IDC_CONTROLS_REFRESH_BUTTON = 1102;
inline constexpr int IDC_BRIGHTNESS_LABEL = 1103;
inline constexpr int IDC_BRIGHTNESS_SLIDER = 1104;
inline constexpr int IDC_BRIGHTNESS_VALUE = 1105;
inline constexpr int IDC_BRIGHTNESS_INFO = 1106;
inline constexpr int IDC_EXPOSURE_LABEL = 1107;
inline constexpr int IDC_EXPOSURE_EDIT = 1108;
inline constexpr int IDC_EXPOSURE_AUTO = 1109;
inline constexpr int IDC_EXPOSURE_INFO = 1110;
inline constexpr int IDC_VENDOR1_LABEL = 1111;
inline constexpr int IDC_VENDOR1_SLIDER = 1112;
inline constexpr int IDC_VENDOR1_VALUE = 1113;
inline constexpr int IDC_VENDOR1_INFO = 1114;
inline constexpr int IDC_VENDOR2_LABEL = 1115;
inline constexpr int IDC_VENDOR2_SLIDER = 1116;
inline constexpr int IDC_VENDOR2_VALUE = 1117;
inline constexpr int IDC_VENDOR2_INFO = 1118;
inline constexpr int IDC_VENDOR3_LABEL = 1119;
inline constexpr int IDC_VENDOR3_SLIDER = 1120;
inline constexpr int IDC_VENDOR3_VALUE = 1121;
inline constexpr int IDC_VENDOR3_INFO = 1122;
inline constexpr int IDC_VENDOR4_LABEL = 1123;
inline constexpr int IDC_VENDOR4_SLIDER = 1124;
inline constexpr int IDC_VENDOR4_VALUE = 1125;
inline constexpr int IDC_VENDOR4_INFO = 1126;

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
    std::array<VendorControlInfo, kVendorControlCount> vendorControls;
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
    bool RegisterControlsWindowClass(HINSTANCE instance);
    void CreateChildControls();
    void LayoutControls(int width, int height);
    void CreateControlsWindow();
    void CreateControlsWindowChildren(HWND hwnd);
    void LayoutControlsWindow(HWND hwnd, int width, int height);
    void InitializeListViewColumns();
    void RefreshDevices();
    void InspectSelectedDevice();
    void PopulateCapabilities();
    void CaptureStill();
    void ToggleLiveStream();
    void CloseLiveStream();
    void OpenControlsWindow();
    void RefreshSelectedDeviceControls();
    void AppendLog(const std::wstring& line);
    void ResetControlInfo();
    void UpdateControlPanel();
    void UpdateControlsWindow();
    bool ApplyControlChanges(const DeviceControlInfo& desired,
                             bool setBrightness,
                             bool setExposure,
                             const std::array<bool, kVendorControlCount>& setVendorControls,
                             const wchar_t* successLogLine);
    bool ApplyBrightnessSliderChange();
    bool ApplyBrightnessEditChange();
    bool ApplyExposureControlChange();
    bool ApplyVendorSliderChange(size_t vendorIndex);
    bool ApplyVendorEditChange(size_t vendorIndex);
    bool ApplyControlsEditCommit(int controlId);

    const DeviceInfo* SelectedDevice() const;
    const CapabilityInfo* SelectedCapability() const;
    const CapabilityInfo* PreferredCapability() const;
    const CapabilityInfo* PreferredPreviewCapability() const;
    bool TryReadEditLong(HWND edit, long* value) const;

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
                                const std::array<bool, kVendorControlCount>& setVendorControls);

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK PreviewWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK ControlsWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK ControlsEditSubclassProc(HWND hwnd,
                                                     UINT message,
                                                     WPARAM wParam,
                                                     LPARAM lParam,
                                                     UINT_PTR subclassId,
                                                     DWORD_PTR refData);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandlePreviewWindowMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleControlsWindowMessage(UINT message, WPARAM wParam, LPARAM lParam);

    HWND m_window = nullptr;
    HWND m_deviceCombo = nullptr;
    HWND m_refreshButton = nullptr;
    HWND m_inspectButton = nullptr;
    HWND m_captureButton = nullptr;
    HWND m_liveStreamButton = nullptr;
    HWND m_cameraControlsButton = nullptr;
    HWND m_controlsWindow = nullptr;
    HWND m_controlsDeviceLabel = nullptr;
    HWND m_controlsRefreshButton = nullptr;
    HWND m_brightnessLabel = nullptr;
    HWND m_brightnessSlider = nullptr;
    HWND m_brightnessValue = nullptr;
    HWND m_brightnessInfo = nullptr;
    HWND m_exposureLabel = nullptr;
    HWND m_exposureEdit = nullptr;
    HWND m_exposureAuto = nullptr;
    HWND m_exposureInfo = nullptr;
    std::array<HWND, kVendorControlCount> m_vendorLabels = {};
    std::array<HWND, kVendorControlCount> m_vendorSliders = {};
    std::array<HWND, kVendorControlCount> m_vendorValues = {};
    std::array<HWND, kVendorControlCount> m_vendorInfos = {};
    HWND m_capabilityList = nullptr;
    HWND m_logEdit = nullptr;
    HWND m_previewWindow = nullptr;
    bool m_updatingControlsWindow = false;

    std::vector<DeviceInfo> m_devices;
    std::vector<CapabilityInfo> m_capabilities;
    DeviceControlInfo m_controls;
    ComPtr<IMFCaptureEngine> m_previewEngine;
    ComPtr<IMFCaptureEngineOnEventCallback> m_previewCallback;
};
} // namespace stillcapture
