#pragma once

#include <windows.h>
#include <commctrl.h>
#include <mfidl.h>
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
inline constexpr int kLogHeight = 180;

inline constexpr int IDC_DEVICE_COMBO = 1001;
inline constexpr int IDC_REFRESH_BUTTON = 1002;
inline constexpr int IDC_INSPECT_BUTTON = 1003;
inline constexpr int IDC_CAPTURE_BUTTON = 1004;
inline constexpr int IDC_CAPABILITY_LIST = 1005;
inline constexpr int IDC_LOG_EDIT = 1006;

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
    void CreateChildControls();
    void LayoutControls(int width, int height);
    void InitializeListViewColumns();
    void RefreshDevices();
    void InspectSelectedDevice();
    void PopulateCapabilities();
    void CaptureStill();
    void AppendLog(const std::wstring& line);

    const DeviceInfo* SelectedDevice() const;
    const CapabilityInfo* SelectedCapability() const;
    const CapabilityInfo* PreferredCapability() const;

    HRESULT EnumerateCapabilities(const DeviceInfo& device, std::vector<CapabilityInfo>* capabilities);
    HRESULT CaptureToFile(const DeviceInfo& device, const CapabilityInfo& capability, std::filesystem::path* outputPath);
    HRESULT TryCaptureSample(IMFMediaSource* source,
                             const CapabilityInfo& capability,
                             std::filesystem::path* outputPath);
    HRESULT CaptureStillWithCaptureEngine(const DeviceInfo& device,
                                          const CapabilityInfo& capability,
                                          std::filesystem::path* outputPath);

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    HWND m_window = nullptr;
    HWND m_deviceCombo = nullptr;
    HWND m_refreshButton = nullptr;
    HWND m_inspectButton = nullptr;
    HWND m_captureButton = nullptr;
    HWND m_capabilityList = nullptr;
    HWND m_logEdit = nullptr;

    std::vector<DeviceInfo> m_devices;
    std::vector<CapabilityInfo> m_capabilities;
};
} // namespace stillcapture
