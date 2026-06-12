#include "app.h"

#include <mfapi.h>
#include <ks.h>
#include <ksmedia.h>

#include <algorithm>
#include <limits>
#include <cwchar>
#include <sstream>

namespace stillcapture
{
namespace
{
inline constexpr wchar_t kPreviewWindowClassName[] = L"StillCapturePreviewWindow";

HMENU ControlIdMenu(int id)
{
    return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
}

void SetControlText(HWND control, const std::wstring& text)
{
    if (control != nullptr)
    {
        SetWindowTextW(control, text.c_str());
    }
}

long ClampNumericControlValue(const NumericControlInfo& control, long value)
{
    value = std::clamp(value, control.minimum, control.maximum);
    if (control.step > 1)
    {
        const long offset = value - control.minimum;
        value = control.minimum + ((offset / control.step) * control.step);
    }
    return value;
}

bool TryParseInt32Text(HWND edit, int32_t* value)
{
    if (edit == nullptr || value == nullptr)
    {
        return false;
    }

    const int length = GetWindowTextLengthW(edit);
    if (length <= 0)
    {
        return false;
    }

    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(edit, text.data(), length + 1);

    wchar_t* end = nullptr;
    const long long parsed = _wcstoi64(text.c_str(), &end, 0);
    if (end == text.c_str() || (end != nullptr && *end != L'\0'))
    {
        return false;
    }

    if (parsed < static_cast<long long>(std::numeric_limits<int32_t>::min()) ||
        parsed > static_cast<long long>(std::numeric_limits<int32_t>::max()))
    {
        return false;
    }

    *value = static_cast<int32_t>(parsed);
    return true;
}

std::wstring FormatNumericControlInfo(const NumericControlInfo& control)
{
    if (!control.available)
    {
        return FAILED(control.status) ? (L"Unavailable: " + HrToString(control.status)) : L"Unavailable";
    }

    std::wstringstream stream;
    stream << L"current=" << control.currentValue
           << L", range=[" << control.minimum << L", " << control.maximum << L"]"
           << L", step=" << control.step
           << L", default=" << control.defaultValue;

    if (control.supportsAuto)
    {
        stream << L", mode=" << (control.isAuto ? L"auto" : L"manual");
    }

    return stream.str();
}

std::wstring FormatVendorControlInfo(const VendorControlInfo& control)
{
    if (!control.available)
    {
        return FAILED(control.status) ? (L"Unavailable: " + HrToString(control.status)) : L"Unavailable";
    }

    std::wstringstream stream;
    stream << L"raw i" << (control.valueSize * 8) << L"=" << control.currentValue
           << L", node=" << control.nodeId
           << L", selector=" << control.propertyId;

    if (!control.nodeName.empty())
    {
        stream << L", name=" << control.nodeName;
    }

    if (!control.nodeTypeText.empty())
    {
        stream << L", type=" << control.nodeTypeText;
    }

    return stream.str();
}
} // namespace

bool App::RegisterWindowClass(HINSTANCE instance)
{
    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kWindowClassName;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    return RegisterClassExW(&windowClass) != 0;
}

bool App::RegisterPreviewWindowClass(HINSTANCE instance)
{
    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = PreviewWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kPreviewWindowClassName;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    return RegisterClassExW(&windowClass) != 0;
}

bool App::Create(HINSTANCE instance)
{
    if (!RegisterWindowClass(instance) || !RegisterPreviewWindowClass(instance))
    {
        return false;
    }

    m_window = CreateWindowExW(
        0,
        kWindowClassName,
        kWindowTitle,
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        1240,
        860,
        nullptr,
        nullptr,
        instance,
        this);

    return m_window != nullptr;
}

int App::Run()
{
    MSG message = {};
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

void App::CreateChildControls()
{
    m_deviceCombo = CreateWindowExW(0,
                                    WC_COMBOBOXW,
                                    L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                    0,
                                    0,
                                    100,
                                    100,
                                    m_window,
                                    ControlIdMenu(IDC_DEVICE_COMBO),
                                    nullptr,
                                    nullptr);

    m_refreshButton = CreateWindowExW(0,
                                      WC_BUTTONW,
                                      L"Refresh",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                      0,
                                      0,
                                      0,
                                      0,
                                      m_window,
                                      ControlIdMenu(IDC_REFRESH_BUTTON),
                                      nullptr,
                                      nullptr);

    m_inspectButton = CreateWindowExW(0,
                                      WC_BUTTONW,
                                      L"Inspect",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                      0,
                                      0,
                                      0,
                                      0,
                                      m_window,
                                      ControlIdMenu(IDC_INSPECT_BUTTON),
                                      nullptr,
                                      nullptr);

    m_captureButton = CreateWindowExW(0,
                                      WC_BUTTONW,
                                      L"Capture",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                      0,
                                      0,
                                      0,
                                      0,
                                      m_window,
                                      ControlIdMenu(IDC_CAPTURE_BUTTON),
                                      nullptr,
                                      nullptr);

    m_liveStreamButton = CreateWindowExW(0,
                                         WC_BUTTONW,
                                         L"Live Stream",
                                         WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                         0,
                                         0,
                                         0,
                                         0,
                                         m_window,
                                         ControlIdMenu(IDC_LIVE_STREAM_BUTTON),
                                         nullptr,
                                         nullptr);

    m_controlsRefreshButton = CreateWindowExW(0,
                                              WC_BUTTONW,
                                              L"Load Controls",
                                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                              0,
                                              0,
                                              0,
                                              0,
                                              m_window,
                                              ControlIdMenu(IDC_CONTROLS_REFRESH_BUTTON),
                                              nullptr,
                                              nullptr);

    m_controlsApplyButton = CreateWindowExW(0,
                                            WC_BUTTONW,
                                            L"Apply Controls",
                                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                            0,
                                            0,
                                            0,
                                            0,
                                            m_window,
                                            ControlIdMenu(IDC_CONTROLS_APPLY_BUTTON),
                                            nullptr,
                                            nullptr);

    m_brightnessLabel = CreateWindowExW(0,
                                        WC_STATICW,
                                        L"Brightness",
                                        WS_CHILD | WS_VISIBLE,
                                        0,
                                        0,
                                        0,
                                        0,
                                        m_window,
                                        ControlIdMenu(IDC_BRIGHTNESS_LABEL),
                                        nullptr,
                                        nullptr);

    m_brightnessEdit = CreateWindowExW(WS_EX_CLIENTEDGE,
                                       WC_EDITW,
                                       L"",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                       0,
                                       0,
                                       0,
                                       0,
                                       m_window,
                                       ControlIdMenu(IDC_BRIGHTNESS_EDIT),
                                       nullptr,
                                       nullptr);

    m_brightnessInfo = CreateWindowExW(0,
                                       WC_STATICW,
                                       L"Brightness unavailable",
                                       WS_CHILD | WS_VISIBLE,
                                       0,
                                       0,
                                       0,
                                       0,
                                       m_window,
                                       ControlIdMenu(IDC_BRIGHTNESS_INFO),
                                       nullptr,
                                       nullptr);

    m_exposureLabel = CreateWindowExW(0,
                                      WC_STATICW,
                                      L"Exposure",
                                      WS_CHILD | WS_VISIBLE,
                                      0,
                                      0,
                                      0,
                                      0,
                                      m_window,
                                      ControlIdMenu(IDC_EXPOSURE_LABEL),
                                      nullptr,
                                      nullptr);

    m_exposureEdit = CreateWindowExW(WS_EX_CLIENTEDGE,
                                     WC_EDITW,
                                     L"",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                     0,
                                     0,
                                     0,
                                     0,
                                     m_window,
                                     ControlIdMenu(IDC_EXPOSURE_EDIT),
                                     nullptr,
                                     nullptr);

    m_exposureAuto = CreateWindowExW(0,
                                     WC_BUTTONW,
                                     L"Auto",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                     0,
                                     0,
                                     0,
                                     0,
                                     m_window,
                                     ControlIdMenu(IDC_EXPOSURE_AUTO),
                                     nullptr,
                                     nullptr);

    m_exposureInfo = CreateWindowExW(0,
                                     WC_STATICW,
                                     L"Exposure unavailable",
                                     WS_CHILD | WS_VISIBLE,
                                     0,
                                     0,
                                     0,
                                     0,
                                     m_window,
                                     ControlIdMenu(IDC_EXPOSURE_INFO),
                                     nullptr,
                                     nullptr);

    m_vendorLabel = CreateWindowExW(0,
                                    WC_STATICW,
                                    L"Vendor #1",
                                    WS_CHILD | WS_VISIBLE,
                                    0,
                                    0,
                                    0,
                                    0,
                                    m_window,
                                    ControlIdMenu(IDC_VENDOR_LABEL),
                                    nullptr,
                                    nullptr);

    m_vendorEdit = CreateWindowExW(WS_EX_CLIENTEDGE,
                                   WC_EDITW,
                                   L"",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                   0,
                                   0,
                                   0,
                                   0,
                                   m_window,
                                   ControlIdMenu(IDC_VENDOR_EDIT),
                                   nullptr,
                                   nullptr);

    m_vendorInfo = CreateWindowExW(0,
                                   WC_STATICW,
                                   L"Vendor control unavailable",
                                   WS_CHILD | WS_VISIBLE,
                                   0,
                                   0,
                                   0,
                                   0,
                                   m_window,
                                   ControlIdMenu(IDC_VENDOR_INFO),
                                   nullptr,
                                   nullptr);

    m_capabilityList = CreateWindowExW(WS_EX_CLIENTEDGE,
                                       WC_LISTVIEWW,
                                       L"",
                                       WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                       0,
                                       0,
                                       0,
                                       0,
                                       m_window,
                                       ControlIdMenu(IDC_CAPABILITY_LIST),
                                       nullptr,
                                       nullptr);

    m_logEdit = CreateWindowExW(WS_EX_CLIENTEDGE,
                                WC_EDITW,
                                L"",
                                WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                                0,
                                0,
                                0,
                                0,
                                m_window,
                                ControlIdMenu(IDC_LOG_EDIT),
                                nullptr,
                                nullptr);

    ListView_SetExtendedListViewStyle(m_capabilityList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    InitializeListViewColumns();
    ResetControlInfo();
}

void App::LayoutControls(int width, int height)
{
    const int topRowY = kMargin;
    const int comboWidth = std::max(240, width - ((kMargin * 2) + (kButtonWidth * 4) + (kMargin * 4)));
    const int buttonX1 = kMargin + comboWidth + kMargin;
    const int buttonX2 = buttonX1 + kButtonWidth + kMargin;
    const int buttonX3 = buttonX2 + kButtonWidth + kMargin;
    const int buttonX4 = buttonX3 + kButtonWidth + kMargin;

    MoveWindow(m_deviceCombo, kMargin, topRowY, comboWidth, 220, TRUE);
    MoveWindow(m_refreshButton, buttonX1, topRowY, kButtonWidth, kControlHeight, TRUE);
    MoveWindow(m_inspectButton, buttonX2, topRowY, kButtonWidth, kControlHeight, TRUE);
    MoveWindow(m_captureButton, buttonX3, topRowY, kButtonWidth, kControlHeight, TRUE);
    MoveWindow(m_liveStreamButton, buttonX4, topRowY, kButtonWidth, kControlHeight, TRUE);

    const int controlsTop = topRowY + kControlHeight + kMargin;
    const int labelWidth = 82;
    const int editWidth = 96;
    const int autoWidth = 64;
    const int panelButtonWidth = kWideButtonWidth;
    const int panelButtonX2 = width - kMargin - panelButtonWidth;
    const int panelButtonX1 = panelButtonX2 - kMargin - panelButtonWidth;
    const int infoX = kMargin + labelWidth + kMargin + editWidth + kMargin + autoWidth + kMargin;
    const int infoWidth = std::max(220, panelButtonX1 - kMargin - infoX);
    const int row2Y = controlsTop + kControlHeight + kControlPanelRowGap;
    const int row3Y = row2Y + kControlHeight + kControlPanelRowGap;

    MoveWindow(m_brightnessLabel, kMargin, controlsTop + 4, labelWidth, kControlHeight, TRUE);
    MoveWindow(m_brightnessEdit, kMargin + labelWidth + kMargin, controlsTop, editWidth, kControlHeight, TRUE);
    MoveWindow(m_brightnessInfo, infoX, controlsTop + 4, infoWidth, kControlHeight, TRUE);

    MoveWindow(m_exposureLabel, kMargin, row2Y + 4, labelWidth, kControlHeight, TRUE);
    MoveWindow(m_exposureEdit, kMargin + labelWidth + kMargin, row2Y, editWidth, kControlHeight, TRUE);
    MoveWindow(m_exposureAuto, kMargin + labelWidth + kMargin + editWidth + kMargin, row2Y, autoWidth, kControlHeight, TRUE);
    MoveWindow(m_exposureInfo, infoX, row2Y + 4, infoWidth, kControlHeight, TRUE);

    MoveWindow(m_vendorLabel, kMargin, row3Y + 4, labelWidth, kControlHeight, TRUE);
    MoveWindow(m_vendorEdit, kMargin + labelWidth + kMargin, row3Y, editWidth, kControlHeight, TRUE);
    MoveWindow(m_vendorInfo, infoX, row3Y + 4, infoWidth, kControlHeight, TRUE);

    MoveWindow(m_controlsRefreshButton, panelButtonX1, controlsTop, panelButtonWidth, kControlHeight, TRUE);
    MoveWindow(m_controlsApplyButton, panelButtonX2, controlsTop, panelButtonWidth, kControlHeight, TRUE);

    const int listTop = row3Y + kControlHeight + kMargin;
    const int listHeight = std::max(180, height - listTop - kLogHeight - (kMargin * 3));
    MoveWindow(m_capabilityList, kMargin, listTop, width - (kMargin * 2), listHeight, TRUE);
    MoveWindow(m_logEdit,
               kMargin,
               listTop + listHeight + kMargin,
               width - (kMargin * 2),
               std::max(120, height - (listTop + listHeight + (kMargin * 2))),
               TRUE);
}

void App::InitializeListViewColumns()
{
    struct Column
    {
        const wchar_t* title;
        int width;
    };

    const Column columns[] = {
        {L"Stream", 60},
        {L"Type #", 60},
        {L"Kind", 120},
        {L"Major", 90},
        {L"Subtype", 120},
        {L"Resolution", 110},
        {L"FPS", 80},
        {L"Details", 420},
    };

    for (int i = 0; i < static_cast<int>(std::size(columns)); ++i)
    {
        LVCOLUMNW column = {};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<LPWSTR>(columns[i].title);
        column.cx = columns[i].width;
        column.iSubItem = i;
        ListView_InsertColumn(m_capabilityList, i, &column);
    }
}

void App::AppendLog(const std::wstring& line)
{
    const std::wstring entry = L"[" + TimestampForLog() + L"] " + line + L"\r\n";
    SendMessageW(m_logEdit, EM_SETSEL, static_cast<WPARAM>(-1), static_cast<LPARAM>(-1));
    SendMessageW(m_logEdit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(entry.c_str()));
}

void App::ResetControlInfo()
{
    m_controls = {};
    UpdateControlPanel();
}

void App::UpdateControlPanel()
{
    const bool hasDevice = SelectedDevice() != nullptr;

    SetControlText(m_brightnessEdit, m_controls.brightness.available ? std::to_wstring(m_controls.brightness.currentValue) : L"");
    SetControlText(m_exposureEdit, m_controls.exposure.available ? std::to_wstring(m_controls.exposure.currentValue) : L"");
    SetControlText(m_vendorEdit, m_controls.vendor.available ? std::to_wstring(m_controls.vendor.currentValue) : L"");
    SetControlText(m_brightnessInfo, FormatNumericControlInfo(m_controls.brightness));
    SetControlText(m_exposureInfo, FormatNumericControlInfo(m_controls.exposure));
    SetControlText(m_vendorInfo, FormatVendorControlInfo(m_controls.vendor));

    SendMessageW(m_exposureAuto,
                 BM_SETCHECK,
                 (m_controls.exposure.available && m_controls.exposure.supportsAuto && m_controls.exposure.isAuto)
                     ? BST_CHECKED
                     : BST_UNCHECKED,
                 0);

    EnableWindow(m_controlsRefreshButton, hasDevice);
    EnableWindow(m_controlsApplyButton, hasDevice);
    EnableWindow(m_liveStreamButton, hasDevice);
    EnableWindow(m_brightnessEdit, m_controls.brightness.available);
    EnableWindow(m_exposureEdit, m_controls.exposure.available);
    EnableWindow(m_exposureAuto, m_controls.exposure.available && m_controls.exposure.supportsAuto);
    EnableWindow(m_vendorEdit, m_controls.vendor.available);
}

const DeviceInfo* App::SelectedDevice() const
{
    const LRESULT selection = SendMessageW(m_deviceCombo, CB_GETCURSEL, 0, 0);
    if (selection == CB_ERR || selection < 0 || static_cast<size_t>(selection) >= m_devices.size())
    {
        return nullptr;
    }
    return &m_devices[static_cast<size_t>(selection)];
}

const CapabilityInfo* App::SelectedCapability() const
{
    const int item = ListView_GetNextItem(m_capabilityList, -1, LVNI_SELECTED);
    if (item < 0 || static_cast<size_t>(item) >= m_capabilities.size())
    {
        return nullptr;
    }
    return &m_capabilities[static_cast<size_t>(item)];
}

const CapabilityInfo* App::PreferredCapability() const
{
    if (const CapabilityInfo* selected = SelectedCapability())
    {
        return selected;
    }

    const auto stillIt = std::find_if(m_capabilities.begin(), m_capabilities.end(), [](const CapabilityInfo& capability)
    {
        return capability.isStillImageStream;
    });
    if (stillIt != m_capabilities.end())
    {
        return &(*stillIt);
    }

    return m_capabilities.empty() ? nullptr : &m_capabilities.front();
}

const CapabilityInfo* App::PreferredPreviewCapability() const
{
    auto isPreviewable = [](const CapabilityInfo& capability)
    {
        return capability.majorType == MFMediaType_Video && !capability.isStillImageStream;
    };

    if (const CapabilityInfo* selected = SelectedCapability(); selected != nullptr && isPreviewable(*selected))
    {
        return selected;
    }

    const auto previewIt = std::find_if(m_capabilities.begin(), m_capabilities.end(), [](const CapabilityInfo& capability)
    {
        return capability.majorType == MFMediaType_Video &&
               !capability.isStillImageStream &&
               capability.streamCategory == PINNAME_VIDEO_PREVIEW;
    });
    if (previewIt != m_capabilities.end())
    {
        return &(*previewIt);
    }

    const auto captureIt = std::find_if(m_capabilities.begin(), m_capabilities.end(), [](const CapabilityInfo& capability)
    {
        return capability.majorType == MFMediaType_Video &&
               !capability.isStillImageStream &&
               capability.streamCategory == PINNAME_VIDEO_CAPTURE;
    });
    if (captureIt != m_capabilities.end())
    {
        return &(*captureIt);
    }

    const auto videoIt = std::find_if(m_capabilities.begin(), m_capabilities.end(), isPreviewable);
    return videoIt == m_capabilities.end() ? nullptr : &(*videoIt);
}

bool App::TryReadEditLong(HWND edit, long* value) const
{
    if (edit == nullptr || value == nullptr)
    {
        return false;
    }

    int32_t parsed = 0;
    if (!TryParseInt32Text(edit, &parsed))
    {
        return false;
    }

    if (parsed < static_cast<int32_t>(std::numeric_limits<long>::min()) ||
        parsed > static_cast<int32_t>(std::numeric_limits<long>::max()))
    {
        return false;
    }

    *value = parsed;
    return true;
}

bool App::TryReadEditInt32(HWND edit, int32_t* value) const
{
    return TryParseInt32Text(edit, value);
}

void App::RefreshDevices()
{
    CloseLiveStream();
    m_devices.clear();
    m_capabilities.clear();
    SendMessageW(m_deviceCombo, CB_RESETCONTENT, 0, 0);
    ListView_DeleteAllItems(m_capabilityList);
    ResetControlInfo();

    ComPtr<IMFAttributes> attributes;
    HRESULT hr = MFCreateAttributes(&attributes, 1);
    if (FAILED(hr))
    {
        AppendLog(L"Failed to create device enumeration attributes: " + HrToString(hr));
        return;
    }

    hr = attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (FAILED(hr))
    {
        AppendLog(L"Failed to configure video-capture enumeration: " + HrToString(hr));
        return;
    }

    IMFActivate** rawDevices = nullptr;
    UINT32 deviceCount = 0;
    hr = MFEnumDeviceSources(attributes.Get(), &rawDevices, &deviceCount);
    if (FAILED(hr))
    {
        AppendLog(L"MFEnumDeviceSources failed: " + HrToString(hr));
        return;
    }

    for (UINT32 i = 0; i < deviceCount; ++i)
    {
        ComPtr<IMFActivate> activate;
        activate.Attach(rawDevices[i]);

        DeviceInfo device;
        device.friendlyName = GetAllocatedMfString(activate.Get(), MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME);
        device.activate = activate;

        if (device.friendlyName.empty())
        {
            std::wstringstream fallback;
            fallback << L"Camera " << i;
            device.friendlyName = fallback.str();
        }

        SendMessageW(m_deviceCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(device.friendlyName.c_str()));
        m_devices.push_back(std::move(device));
    }

    CoTaskMemFree(rawDevices);

    if (m_devices.empty())
    {
        AppendLog(L"No video capture devices were found.");
        return;
    }

    SendMessageW(m_deviceCombo, CB_SETCURSEL, 0, 0);
    AppendLog(L"Found " + std::to_wstring(m_devices.size()) + L" video capture device(s).");
    InspectSelectedDevice();
}

void App::PopulateCapabilities()
{
    ListView_DeleteAllItems(m_capabilityList);

    for (int index = 0; index < static_cast<int>(m_capabilities.size()); ++index)
    {
        const CapabilityInfo& capability = m_capabilities[static_cast<size_t>(index)];

        std::wstring details = L"streamId=" + std::to_wstring(capability.streamId);
        if (!capability.streamName.empty())
        {
            details += L", name=" + capability.streamName;
        }
        if (capability.isIndependentStillImageStream)
        {
            details += L", independent-photo=yes";
        }

        const std::wstring streamText = std::to_wstring(capability.streamIndex);
        const std::wstring typeIndexText = std::to_wstring(capability.mediaTypeIndex);
        const std::wstring kindText = StreamCategoryToString(capability.streamCategory, capability.isStillImageStream);
        const std::wstring majorText = MajorTypeToString(capability.majorType);
        const std::wstring subtypeText = SubtypeToString(capability.subtype);
        const std::wstring resolutionText = FormatResolution(capability.width, capability.height);
        const std::wstring fpsText = FormatFrameRate(capability.frameRateNumerator, capability.frameRateDenominator);

        LVITEMW item = {};
        item.mask = LVIF_TEXT;
        item.iItem = index;
        item.pszText = const_cast<LPWSTR>(streamText.c_str());
        ListView_InsertItem(m_capabilityList, &item);

        ListView_SetItemText(m_capabilityList, index, 1, const_cast<LPWSTR>(typeIndexText.c_str()));
        ListView_SetItemText(m_capabilityList, index, 2, const_cast<LPWSTR>(kindText.c_str()));
        ListView_SetItemText(m_capabilityList, index, 3, const_cast<LPWSTR>(majorText.c_str()));
        ListView_SetItemText(m_capabilityList, index, 4, const_cast<LPWSTR>(subtypeText.c_str()));
        ListView_SetItemText(m_capabilityList, index, 5, const_cast<LPWSTR>(resolutionText.c_str()));
        ListView_SetItemText(m_capabilityList, index, 6, const_cast<LPWSTR>(fpsText.c_str()));
        ListView_SetItemText(m_capabilityList, index, 7, const_cast<LPWSTR>(details.c_str()));
    }

    if (!m_capabilities.empty())
    {
        ListView_SetItemState(m_capabilityList, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
}

void App::InspectSelectedDevice()
{
    m_capabilities.clear();
    ListView_DeleteAllItems(m_capabilityList);
    ResetControlInfo();

    const DeviceInfo* device = SelectedDevice();
    if (device == nullptr)
    {
        AppendLog(L"No camera is selected.");
        return;
    }

    AppendLog(L"Inspecting \"" + device->friendlyName + L"\"...");

    const HRESULT hr = EnumerateCapabilities(*device, &m_capabilities);
    if (FAILED(hr))
    {
        AppendLog(L"Failed to inspect camera capabilities: " + HrToString(hr));
        return;
    }

    PopulateCapabilities();
    RefreshSelectedDeviceControls();

    const size_t stillCount = static_cast<size_t>(std::count_if(m_capabilities.begin(), m_capabilities.end(), [](const CapabilityInfo& capability)
    {
        return capability.isStillImageStream;
    }));

    std::wstringstream summary;
    summary << L"Loaded " << m_capabilities.size() << L" media type(s)";
    if (stillCount > 0)
    {
        summary << L"; still-image entries: " << stillCount;
    }
    AppendLog(summary.str());
}

void App::RefreshSelectedDeviceControls()
{
    const DeviceInfo* device = SelectedDevice();
    if (device == nullptr)
    {
        ResetControlInfo();
        return;
    }

    DeviceControlInfo controls;
    const HRESULT hr = ReadDeviceControls(*device, &controls);
    if (FAILED(hr))
    {
        ResetControlInfo();
        AppendLog(L"Failed to load camera controls: " + HrToString(hr));
        return;
    }

    m_controls = std::move(controls);
    UpdateControlPanel();

    std::wstringstream summary;
    summary << L"Controls loaded:"
            << L" brightness=" << (m_controls.brightness.available ? L"yes" : L"no")
            << L", exposure=" << (m_controls.exposure.available ? L"yes" : L"no")
            << L", vendor-raw=" << (m_controls.vendor.available ? L"yes" : L"no");
    AppendLog(summary.str());
}

void App::ApplySelectedDeviceControls()
{
    const DeviceInfo* device = SelectedDevice();
    if (device == nullptr)
    {
        AppendLog(L"No camera is selected.");
        return;
    }

    if (!m_controls.brightness.available && !m_controls.exposure.available && !m_controls.vendor.available)
    {
        AppendLog(L"No writable controls were detected for this camera.");
        return;
    }

    DeviceControlInfo desired = m_controls;

    if (m_controls.brightness.available)
    {
        if (!TryReadEditLong(m_brightnessEdit, &desired.brightness.currentValue))
        {
            AppendLog(L"Brightness expects an integer value.");
            return;
        }
        desired.brightness.isAuto = false;
    }

    if (m_controls.exposure.available)
    {
        if (desired.exposure.supportsAuto && SendMessageW(m_exposureAuto, BM_GETCHECK, 0, 0) == BST_CHECKED)
        {
            desired.exposure.isAuto = true;

            long value = desired.exposure.currentValue;
            if (TryReadEditLong(m_exposureEdit, &value))
            {
                desired.exposure.currentValue = value;
            }
        }
        else
        {
            if (!TryReadEditLong(m_exposureEdit, &desired.exposure.currentValue))
            {
                AppendLog(L"Exposure expects an integer value.");
                return;
            }
            desired.exposure.isAuto = false;

            if (m_controls.exposure.supportsAuto &&
                m_controls.exposure.isAuto &&
                desired.exposure.currentValue == m_controls.exposure.currentValue)
            {
                // When leaving auto mode, reuse a stable manual value instead of the
                // camera's transient auto-selected reading.
                desired.exposure.currentValue = ClampNumericControlValue(m_controls.exposure,
                                                                         m_controls.exposure.defaultValue);
            }
            else
            {
                desired.exposure.currentValue = ClampNumericControlValue(m_controls.exposure,
                                                                         desired.exposure.currentValue);
            }
        }
    }

    if (m_controls.vendor.available)
    {
        if (!TryReadEditInt32(m_vendorEdit, &desired.vendor.currentValue))
        {
            AppendLog(L"Vendor control expects an integer value.");
            return;
        }
    }

    const bool setBrightness =
        m_controls.brightness.available &&
        desired.brightness.currentValue != m_controls.brightness.currentValue;
    const bool setExposure =
        m_controls.exposure.available &&
        (!desired.exposure.isAuto ||
         desired.exposure.currentValue != m_controls.exposure.currentValue ||
         desired.exposure.isAuto != m_controls.exposure.isAuto);
    const bool setVendor =
        m_controls.vendor.available &&
        desired.vendor.currentValue != m_controls.vendor.currentValue;

    if (!setBrightness && !setExposure && !setVendor)
    {
        AppendLog(L"No control changes to apply.");
        return;
    }

    const HRESULT hr = ApplyDeviceControls(*device, desired, setBrightness, setExposure, setVendor);
    if (FAILED(hr))
    {
        AppendLog(L"Applying camera controls failed: " + HrToString(hr));
        return;
    }

    AppendLog(L"Camera controls updated.");
    RefreshSelectedDeviceControls();
}

void App::CaptureStill()
{
    const DeviceInfo* device = SelectedDevice();
    if (device == nullptr)
    {
        AppendLog(L"No camera is selected.");
        return;
    }

    const CapabilityInfo* capability = PreferredCapability();
    if (capability == nullptr)
    {
        AppendLog(L"No media types are available to capture from. Try Inspect first.");
        return;
    }

    const std::wstring kind = StreamCategoryToString(capability->streamCategory, capability->isStillImageStream);
    const std::wstring description = kind + L" / " + SubtypeToString(capability->subtype) + L" / " + FormatResolution(capability->width, capability->height);
    AppendLog(L"Capturing from stream " + std::to_wstring(capability->streamIndex) + L", media type " +
              std::to_wstring(capability->mediaTypeIndex) + L" (" + description + L")...");

    std::filesystem::path outputPath;
    const HRESULT hr = CaptureToFile(*device, *capability, &outputPath);
    if (FAILED(hr))
    {
        AppendLog(L"Capture failed: " + HrToString(hr));
        return;
    }

    AppendLog(L"Capture saved to: " + outputPath.wstring());
}

LRESULT CALLBACK App::PreviewWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        const auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* app = reinterpret_cast<App*>(createStruct->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        return TRUE;
    }

    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (app != nullptr)
    {
        return app->HandlePreviewWindowMessage(hwnd, message, wParam, lParam);
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT App::HandlePreviewWindowMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_CLOSE:
        CloseLiveStream();
        return 0;

    case WM_ERASEBKGND:
        return 1;
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK App::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        const auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* app = reinterpret_cast<App*>(createStruct->lpCreateParams);
        app->m_window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        return TRUE;
    }

    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (app != nullptr)
    {
        return app->HandleMessage(message, wParam, lParam);
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT App::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_CREATE:
        CreateChildControls();
        AppendLog(L"Media Foundation initialized. Enumerating cameras...");
        RefreshDevices();
        return 0;

    case WM_SIZE:
        LayoutControls(LOWORD(lParam), HIWORD(lParam));
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_REFRESH_BUTTON:
            RefreshDevices();
            return 0;

        case IDC_INSPECT_BUTTON:
            InspectSelectedDevice();
            return 0;

        case IDC_CAPTURE_BUTTON:
            CaptureStill();
            return 0;

        case IDC_LIVE_STREAM_BUTTON:
            ToggleLiveStream();
            return 0;

        case IDC_CONTROLS_REFRESH_BUTTON:
            RefreshSelectedDeviceControls();
            return 0;

        case IDC_CONTROLS_APPLY_BUTTON:
            ApplySelectedDeviceControls();
            return 0;

        case IDC_DEVICE_COMBO:
            if (HIWORD(wParam) == CBN_SELCHANGE)
            {
                CloseLiveStream();
                InspectSelectedDevice();
            }
            return 0;
        }
        break;

    case WM_DESTROY:
        CloseLiveStream();
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(m_window, message, wParam, lParam);
}
} // namespace stillcapture

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int commandShow)
{
    using namespace stillcapture;

    INITCOMMONCONTROLSEX commonControls = {};
    commonControls.dwSize = sizeof(commonControls);
    commonControls.dwICC = ICC_WIN95_CLASSES | ICC_LISTVIEW_CLASSES;
    InitCommonControlsEx(&commonControls);

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr))
    {
        MessageBoxW(nullptr, (L"CoInitializeEx failed: " + HrToString(hr)).c_str(), kWindowTitle, MB_ICONERROR | MB_OK);
        return 1;
    }

    hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr))
    {
        MessageBoxW(nullptr, (L"MFStartup failed: " + HrToString(hr)).c_str(), kWindowTitle, MB_ICONERROR | MB_OK);
        CoUninitialize();
        return 1;
    }

    App app;
    if (!app.Create(instance))
    {
        MessageBoxW(nullptr, L"Failed to create the main window.", kWindowTitle, MB_ICONERROR | MB_OK);
        MFShutdown();
        CoUninitialize();
        return 1;
    }

    ShowWindow(app.WindowHandle(), commandShow);
    UpdateWindow(app.WindowHandle());

    const int exitCode = app.Run();

    MFShutdown();
    CoUninitialize();
    return exitCode;
}
