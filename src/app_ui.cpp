#include "app.h"

#include <mfapi.h>
#include <ks.h>
#include <ksmedia.h>

#include <algorithm>
#include <array>
#include <cwchar>
#include <limits>
#include <sstream>

namespace stillcapture
{
namespace
{
inline constexpr wchar_t kPreviewWindowClassName[] = L"StillCapturePreviewWindow";
inline constexpr wchar_t kControlsWindowClassName[] = L"StillCaptureControlsWindow";

struct VendorSliderSpec
{
    const wchar_t* label;
    int32_t minimum;
    int32_t maximum;
};

constexpr std::array<VendorSliderSpec, kVendorControlCount> kVendorSliderSpecs = {{
    {L"Max ISO", 50, 6000},
    {L"LED brightness (%)", 0, 100},
    {L"LED temperature (K)", 1000, 9000},
    {L"LED ramp", 0, 10},
}};

constexpr std::array<int, kVendorControlCount> kVendorLabelIds = {
    IDC_VENDOR1_LABEL,
    IDC_VENDOR2_LABEL,
    IDC_VENDOR3_LABEL,
    IDC_VENDOR4_LABEL,
};

constexpr std::array<int, kVendorControlCount> kVendorSliderIds = {
    IDC_VENDOR1_SLIDER,
    IDC_VENDOR2_SLIDER,
    IDC_VENDOR3_SLIDER,
    IDC_VENDOR4_SLIDER,
};

constexpr std::array<int, kVendorControlCount> kVendorValueIds = {
    IDC_VENDOR1_VALUE,
    IDC_VENDOR2_VALUE,
    IDC_VENDOR3_VALUE,
    IDC_VENDOR4_VALUE,
};

constexpr std::array<int, kVendorControlCount> kVendorInfoIds = {
    IDC_VENDOR1_INFO,
    IDC_VENDOR2_INFO,
    IDC_VENDOR3_INFO,
    IDC_VENDOR4_INFO,
};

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

int32_t ClampVendorControlValue(size_t vendorIndex, int32_t value)
{
    const VendorSliderSpec& spec = kVendorSliderSpecs[vendorIndex];
    return std::clamp(value, spec.minimum, spec.maximum);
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
    stream << control.minimum << L" to " << control.maximum
           << L", step " << control.step
           << L", def " << control.defaultValue;

    if (control.supportsAuto)
    {
        stream << (control.isAuto ? L", auto" : L", manual");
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
    if (!control.nodeName.empty())
    {
        stream << control.nodeName << L", sel " << control.propertyId;
    }
    else if (!control.nodeTypeText.empty())
    {
        stream << control.nodeTypeText << L", sel " << control.propertyId;
    }
    else
    {
        stream << L"sel " << control.propertyId;
    }

    return stream.str();
}

std::wstring FormatVendorValueLabel(size_t vendorIndex, int32_t value)
{
    (void)vendorIndex;
    std::wstringstream stream;
    stream << value;
    return stream.str();
}

void ConfigureSliderRange(HWND slider, long minimum, long maximum)
{
    if (slider == nullptr)
    {
        return;
    }

    SendMessageW(slider, TBM_SETRANGEMIN, FALSE, minimum);
    SendMessageW(slider, TBM_SETRANGEMAX, TRUE, maximum);
}

bool IsScrollFromSlider(HWND slider, HWND expectedSlider)
{
    return slider != nullptr && slider == expectedSlider;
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

bool App::RegisterControlsWindowClass(HINSTANCE instance)
{
    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = ControlsWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kControlsWindowClassName;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_3DFACE + 1);
    return RegisterClassExW(&windowClass) != 0;
}

bool App::Create(HINSTANCE instance)
{
    if (!RegisterWindowClass(instance) ||
        !RegisterPreviewWindowClass(instance) ||
        !RegisterControlsWindowClass(instance))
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
        820,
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

    m_cameraControlsButton = CreateWindowExW(0,
                                             WC_BUTTONW,
                                             L"Camera Controls",
                                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                             0,
                                             0,
                                             0,
                                             0,
                                             m_window,
                                             ControlIdMenu(IDC_CAMERA_CONTROLS_BUTTON),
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
    const int controlsButtonWidth = 140;
    const int liveButtonWidth = 110;
    const int comboWidth = std::max(240,
                                    width - ((kMargin * 6) +
                                             (kButtonWidth * 3) +
                                             liveButtonWidth +
                                             controlsButtonWidth));
    const int buttonX1 = kMargin + comboWidth + kMargin;
    const int buttonX2 = buttonX1 + kButtonWidth + kMargin;
    const int buttonX3 = buttonX2 + kButtonWidth + kMargin;
    const int buttonX4 = buttonX3 + kButtonWidth + kMargin;
    const int buttonX5 = buttonX4 + liveButtonWidth + kMargin;

    MoveWindow(m_deviceCombo, kMargin, topRowY, comboWidth, 220, TRUE);
    MoveWindow(m_refreshButton, buttonX1, topRowY, kButtonWidth, kControlHeight, TRUE);
    MoveWindow(m_inspectButton, buttonX2, topRowY, kButtonWidth, kControlHeight, TRUE);
    MoveWindow(m_captureButton, buttonX3, topRowY, kButtonWidth, kControlHeight, TRUE);
    MoveWindow(m_liveStreamButton, buttonX4, topRowY, liveButtonWidth, kControlHeight, TRUE);
    MoveWindow(m_cameraControlsButton, buttonX5, topRowY, controlsButtonWidth, kControlHeight, TRUE);

    const int listTop = topRowY + kControlHeight + kMargin;
    const int listHeight = std::max(200, height - listTop - kLogHeight - (kMargin * 3));
    MoveWindow(m_capabilityList, kMargin, listTop, width - (kMargin * 2), listHeight, TRUE);
    MoveWindow(m_logEdit,
               kMargin,
               listTop + listHeight + kMargin,
               width - (kMargin * 2),
               std::max(120, height - (listTop + listHeight + (kMargin * 2))),
               TRUE);
}

void App::CreateControlsWindow()
{
    if (m_controlsWindow != nullptr)
    {
        ShowWindow(m_controlsWindow, SW_SHOWNORMAL);
        SetForegroundWindow(m_controlsWindow);
        UpdateControlsWindow();
        return;
    }

    RECT mainRect = {};
    GetWindowRect(m_window, &mainRect);

    const HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(m_window, GWLP_HINSTANCE));
    m_controlsWindow = CreateWindowExW(WS_EX_TOOLWINDOW,
                                       kControlsWindowClassName,
                                       L"Camera Controls",
                                       WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                       mainRect.right + 24,
                                       mainRect.top + 48,
                                       760,
                                       500,
                                       m_window,
                                       nullptr,
                                       instance,
                                       this);
    if (m_controlsWindow == nullptr)
    {
        AppendLog(L"Failed to create the camera-controls window.");
        return;
    }

    ShowWindow(m_controlsWindow, SW_SHOWNORMAL);
    UpdateWindow(m_controlsWindow);
}

void App::CreateControlsWindowChildren(HWND hwnd)
{
    auto subclassEdit = [this](HWND edit, UINT_PTR subclassId)
    {
        if (edit != nullptr)
        {
            SetWindowSubclass(edit, ControlsEditSubclassProc, subclassId, reinterpret_cast<DWORD_PTR>(this));
        }
    };

    m_controlsDeviceLabel = CreateWindowExW(0,
                                            WC_STATICW,
                                            L"No camera selected",
                                            WS_CHILD | WS_VISIBLE,
                                            0,
                                            0,
                                            0,
                                            0,
                                            hwnd,
                                            ControlIdMenu(IDC_CONTROLS_DEVICE_LABEL),
                                            nullptr,
                                            nullptr);

    m_controlsRefreshButton = CreateWindowExW(0,
                                              WC_BUTTONW,
                                              L"Read From Device",
                                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                              0,
                                              0,
                                              0,
                                              0,
                                              hwnd,
                                              ControlIdMenu(IDC_CONTROLS_REFRESH_BUTTON),
                                              nullptr,
                                              nullptr);

    m_brightnessLabel = CreateWindowExW(0,
                                        WC_STATICW,
                                        L"Camera Brightness",
                                        WS_CHILD | WS_VISIBLE,
                                        0,
                                        0,
                                        0,
                                        0,
                                        hwnd,
                                        ControlIdMenu(IDC_BRIGHTNESS_LABEL),
                                        nullptr,
                                        nullptr);

    m_brightnessSlider = CreateWindowExW(0,
                                         TRACKBAR_CLASSW,
                                         L"",
                                         WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ,
                                         0,
                                         0,
                                         0,
                                         0,
                                         hwnd,
                                         ControlIdMenu(IDC_BRIGHTNESS_SLIDER),
                                         nullptr,
                                         nullptr);

    m_brightnessValue = CreateWindowExW(WS_EX_CLIENTEDGE,
                                        WC_EDITW,
                                        L"",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_RIGHT,
                                        0,
                                        0,
                                        0,
                                        0,
                                        hwnd,
                                        ControlIdMenu(IDC_BRIGHTNESS_VALUE),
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
                                       hwnd,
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
                                      hwnd,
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
                                     hwnd,
                                     ControlIdMenu(IDC_EXPOSURE_EDIT),
                                     nullptr,
                                     nullptr);
    subclassEdit(m_exposureEdit, IDC_EXPOSURE_EDIT);

    m_exposureAuto = CreateWindowExW(0,
                                     WC_BUTTONW,
                                     L"Auto",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                     0,
                                     0,
                                     0,
                                     0,
                                     hwnd,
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
                                     hwnd,
                                     ControlIdMenu(IDC_EXPOSURE_INFO),
                                     nullptr,
                                     nullptr);

    for (size_t i = 0; i < kVendorControlCount; ++i)
    {
        m_vendorLabels[i] = CreateWindowExW(0,
                                            WC_STATICW,
                                            kVendorSliderSpecs[i].label,
                                            WS_CHILD | WS_VISIBLE,
                                            0,
                                            0,
                                            0,
                                            0,
                                            hwnd,
                                            ControlIdMenu(kVendorLabelIds[i]),
                                            nullptr,
                                            nullptr);

        m_vendorSliders[i] = CreateWindowExW(0,
                                             TRACKBAR_CLASSW,
                                             L"",
                                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ,
                                             0,
                                             0,
                                             0,
                                             0,
                                             hwnd,
                                             ControlIdMenu(kVendorSliderIds[i]),
                                             nullptr,
                                             nullptr);

        m_vendorValues[i] = CreateWindowExW(WS_EX_CLIENTEDGE,
                                            WC_EDITW,
                                            L"",
                                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_RIGHT,
                                            0,
                                            0,
                                            0,
                                            0,
                                            hwnd,
                                            ControlIdMenu(kVendorValueIds[i]),
                                            nullptr,
                                            nullptr);

        m_vendorInfos[i] = CreateWindowExW(0,
                                           WC_STATICW,
                                           L"Vendor control unavailable",
                                           WS_CHILD | WS_VISIBLE,
                                           0,
                                           0,
                                           0,
                                           0,
                                           hwnd,
                                           ControlIdMenu(kVendorInfoIds[i]),
                                           nullptr,
                                           nullptr);

        subclassEdit(m_vendorValues[i], kVendorValueIds[i]);
    }

    subclassEdit(m_brightnessValue, IDC_BRIGHTNESS_VALUE);

    UpdateControlsWindow();
}

void App::LayoutControlsWindow(HWND hwnd, int width, int height)
{
    if (hwnd == nullptr)
    {
        return;
    }

    const int topLabelWidth = std::max(200, width - (kMargin * 3) - 150);
    MoveWindow(m_controlsDeviceLabel, kMargin, kMargin + 4, topLabelWidth, kControlHeight, TRUE);
    MoveWindow(m_controlsRefreshButton, width - kMargin - 150, kMargin, 150, kControlHeight, TRUE);

    const int labelWidth = 130;
    const int valueWidth = 84;
    const int sliderX = kMargin + labelWidth + kMargin;
    const int sliderWidth = std::max(200, width - sliderX - valueWidth - (kMargin * 2));
    const int infoHeight = 18;
    const int rowGap = 8;

    int y = kMargin + kControlHeight + 12;

    MoveWindow(m_brightnessLabel, kMargin, y + 5, labelWidth, kControlHeight, TRUE);
    MoveWindow(m_brightnessSlider, sliderX, y, sliderWidth, kControlHeight, TRUE);
    MoveWindow(m_brightnessValue, sliderX + sliderWidth + kMargin, y, valueWidth, kControlHeight, TRUE);
    y += kControlHeight;
    MoveWindow(m_brightnessInfo, sliderX, y, width - sliderX - kMargin, infoHeight, TRUE);
    y += infoHeight + rowGap;

    const int exposureEditWidth = 100;
    const int autoWidth = 70;
    MoveWindow(m_exposureLabel, kMargin, y + 5, labelWidth, kControlHeight, TRUE);
    MoveWindow(m_exposureEdit, sliderX, y, exposureEditWidth, kControlHeight, TRUE);
    MoveWindow(m_exposureAuto, sliderX + exposureEditWidth + kMargin, y, autoWidth, kControlHeight, TRUE);
    y += kControlHeight;
    MoveWindow(m_exposureInfo, sliderX, y, width - sliderX - kMargin, infoHeight, TRUE);
    y += infoHeight + rowGap;

    for (size_t i = 0; i < kVendorControlCount; ++i)
    {
        MoveWindow(m_vendorLabels[i], kMargin, y + 5, labelWidth, kControlHeight, TRUE);
        MoveWindow(m_vendorSliders[i], sliderX, y, sliderWidth, kControlHeight, TRUE);
        MoveWindow(m_vendorValues[i], sliderX + sliderWidth + kMargin, y, valueWidth, kControlHeight, TRUE);
        y += kControlHeight;
        MoveWindow(m_vendorInfos[i], sliderX, y, width - sliderX - kMargin, infoHeight, TRUE);
        y += infoHeight + rowGap;
    }

    (void)hwnd;
    (void)height;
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

    EnableWindow(m_cameraControlsButton, hasDevice);
    EnableWindow(m_liveStreamButton, hasDevice);
    UpdateControlsWindow();
}

void App::UpdateControlsWindow()
{
    if (m_controlsWindow == nullptr)
    {
        return;
    }

    const DeviceInfo* device = SelectedDevice();
    const bool hasDevice = device != nullptr;

    m_updatingControlsWindow = true;

    const std::wstring deviceName = hasDevice ? device->friendlyName : L"No camera selected";
    SetControlText(m_controlsDeviceLabel, deviceName);
    SetWindowTextW(m_controlsWindow, (L"Camera Controls - " + deviceName).c_str());

    ConfigureSliderRange(m_brightnessSlider,
                         m_controls.brightness.available ? m_controls.brightness.minimum : 0,
                         m_controls.brightness.available ? m_controls.brightness.maximum : 100);
    SendMessageW(m_brightnessSlider,
                 TBM_SETPOS,
                 TRUE,
                 m_controls.brightness.available ? ClampNumericControlValue(m_controls.brightness, m_controls.brightness.currentValue) : 0);
    SetControlText(m_brightnessValue,
                   m_controls.brightness.available ? std::to_wstring(m_controls.brightness.currentValue) : L"");
    SetControlText(m_brightnessInfo, FormatNumericControlInfo(m_controls.brightness));

    SetControlText(m_exposureEdit, m_controls.exposure.available ? std::to_wstring(m_controls.exposure.currentValue) : L"");
    SendMessageW(m_exposureAuto,
                 BM_SETCHECK,
                 (m_controls.exposure.available && m_controls.exposure.supportsAuto && m_controls.exposure.isAuto)
                     ? BST_CHECKED
                     : BST_UNCHECKED,
                 0);
    SetControlText(m_exposureInfo, FormatNumericControlInfo(m_controls.exposure));

    for (size_t i = 0; i < kVendorControlCount; ++i)
    {
        const VendorControlInfo& vendor = m_controls.vendorControls[i];
        ConfigureSliderRange(m_vendorSliders[i], kVendorSliderSpecs[i].minimum, kVendorSliderSpecs[i].maximum);
        SendMessageW(m_vendorSliders[i],
                     TBM_SETPOS,
                     TRUE,
                     vendor.available ? ClampVendorControlValue(i, vendor.currentValue) : kVendorSliderSpecs[i].minimum);
        SetControlText(m_vendorValues[i],
                       vendor.available ? FormatVendorValueLabel(i, vendor.currentValue) : L"");
        SetControlText(m_vendorInfos[i], FormatVendorControlInfo(vendor));
    }

    EnableWindow(m_controlsRefreshButton, hasDevice);
    EnableWindow(m_brightnessSlider, m_controls.brightness.available);
    EnableWindow(m_brightnessValue, m_controls.brightness.available);
    EnableWindow(m_exposureEdit, m_controls.exposure.available);
    EnableWindow(m_exposureAuto, m_controls.exposure.available && m_controls.exposure.supportsAuto);
    for (size_t i = 0; i < kVendorControlCount; ++i)
    {
        EnableWindow(m_vendorSliders[i], m_controls.vendorControls[i].available);
        EnableWindow(m_vendorValues[i], m_controls.vendorControls[i].available);
    }

    m_updatingControlsWindow = false;
}

void App::OpenControlsWindow()
{
    CreateControlsWindow();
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
            << L", exposure=" << (m_controls.exposure.available ? L"yes" : L"no");
    for (size_t i = 0; i < kVendorControlCount; ++i)
    {
        summary << L", vendor" << (i + 1) << L"=" << (m_controls.vendorControls[i].available ? L"yes" : L"no");
    }
    AppendLog(summary.str());
}

bool App::ApplyControlChanges(const DeviceControlInfo& desired,
                              bool setBrightness,
                              bool setExposure,
                              const std::array<bool, kVendorControlCount>& setVendorControls,
                              const wchar_t* successLogLine)
{
    const DeviceInfo* device = SelectedDevice();
    if (device == nullptr)
    {
        AppendLog(L"No camera is selected.");
        return false;
    }

    const bool setAnyVendor = std::any_of(setVendorControls.begin(), setVendorControls.end(), [](bool value)
    {
        return value;
    });
    if (!setBrightness && !setExposure && !setAnyVendor)
    {
        return true;
    }

    const HRESULT hr = ApplyDeviceControls(*device, desired, setBrightness, setExposure, setVendorControls);
    if (FAILED(hr))
    {
        AppendLog(L"Applying camera controls failed: " + HrToString(hr));
        UpdateControlsWindow();
        return false;
    }

    m_controls = desired;
    UpdateControlPanel();

    if (successLogLine != nullptr && successLogLine[0] != L'\0')
    {
        AppendLog(successLogLine);
    }
    return true;
}

bool App::ApplyBrightnessSliderChange()
{
    if (!m_controls.brightness.available || m_brightnessSlider == nullptr)
    {
        return false;
    }

    DeviceControlInfo desired = m_controls;
    desired.brightness.currentValue = ClampNumericControlValue(m_controls.brightness,
                                                               static_cast<long>(SendMessageW(m_brightnessSlider, TBM_GETPOS, 0, 0)));
    desired.brightness.isAuto = false;
    if (desired.brightness.currentValue == m_controls.brightness.currentValue)
    {
        return true;
    }

    const std::array<bool, kVendorControlCount> setVendorControls = {};
    return ApplyControlChanges(desired, true, false, setVendorControls, nullptr);
}

bool App::ApplyBrightnessEditChange()
{
    if (!m_controls.brightness.available)
    {
        return false;
    }

    DeviceControlInfo desired = m_controls;
    if (!TryReadEditLong(m_brightnessValue, &desired.brightness.currentValue))
    {
        AppendLog(L"Brightness expects an integer value.");
        UpdateControlsWindow();
        return false;
    }

    desired.brightness.currentValue = ClampNumericControlValue(m_controls.brightness, desired.brightness.currentValue);
    desired.brightness.isAuto = false;
    if (desired.brightness.currentValue == m_controls.brightness.currentValue)
    {
        UpdateControlsWindow();
        return true;
    }

    const std::array<bool, kVendorControlCount> setVendorControls = {};
    return ApplyControlChanges(desired, true, false, setVendorControls, L"Brightness updated.");
}

bool App::ApplyExposureControlChange()
{
    if (!m_controls.exposure.available)
    {
        return false;
    }

    DeviceControlInfo desired = m_controls;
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
            UpdateControlsWindow();
            return false;
        }

        desired.exposure.isAuto = false;
        if (m_controls.exposure.supportsAuto &&
            m_controls.exposure.isAuto &&
            desired.exposure.currentValue == m_controls.exposure.currentValue)
        {
            desired.exposure.currentValue = ClampNumericControlValue(m_controls.exposure,
                                                                     m_controls.exposure.defaultValue);
        }
        else
        {
            desired.exposure.currentValue = ClampNumericControlValue(m_controls.exposure,
                                                                     desired.exposure.currentValue);
        }
    }

    const bool setExposure =
        desired.exposure.currentValue != m_controls.exposure.currentValue ||
        desired.exposure.isAuto != m_controls.exposure.isAuto;
    if (!setExposure)
    {
        return true;
    }

    const std::array<bool, kVendorControlCount> setVendorControls = {};
    return ApplyControlChanges(desired, false, true, setVendorControls, L"Exposure updated.");
}

bool App::ApplyVendorSliderChange(size_t vendorIndex)
{
    if (vendorIndex >= kVendorControlCount || !m_controls.vendorControls[vendorIndex].available || m_vendorSliders[vendorIndex] == nullptr)
    {
        return false;
    }

    DeviceControlInfo desired = m_controls;
    desired.vendorControls[vendorIndex].currentValue = ClampVendorControlValue(
        vendorIndex,
        static_cast<int32_t>(SendMessageW(m_vendorSliders[vendorIndex], TBM_GETPOS, 0, 0)));
    if (desired.vendorControls[vendorIndex].currentValue == m_controls.vendorControls[vendorIndex].currentValue)
    {
        return true;
    }

    std::array<bool, kVendorControlCount> setVendorControls = {};
    setVendorControls[vendorIndex] = true;
    return ApplyControlChanges(desired, false, false, setVendorControls, nullptr);
}

bool App::ApplyVendorEditChange(size_t vendorIndex)
{
    if (vendorIndex >= kVendorControlCount || !m_controls.vendorControls[vendorIndex].available)
    {
        return false;
    }

    DeviceControlInfo desired = m_controls;
    if (!TryParseInt32Text(m_vendorValues[vendorIndex], &desired.vendorControls[vendorIndex].currentValue))
    {
        AppendLog(std::wstring(kVendorSliderSpecs[vendorIndex].label) + L" expects an integer value.");
        UpdateControlsWindow();
        return false;
    }

    desired.vendorControls[vendorIndex].currentValue = ClampVendorControlValue(
        vendorIndex,
        desired.vendorControls[vendorIndex].currentValue);
    if (desired.vendorControls[vendorIndex].currentValue == m_controls.vendorControls[vendorIndex].currentValue)
    {
        UpdateControlsWindow();
        return true;
    }

    std::array<bool, kVendorControlCount> setVendorControls = {};
    setVendorControls[vendorIndex] = true;
    return ApplyControlChanges(desired, false, false, setVendorControls, L"Vendor control updated.");
}

bool App::ApplyControlsEditCommit(int controlId)
{
    switch (controlId)
    {
    case IDC_BRIGHTNESS_VALUE:
        return ApplyBrightnessEditChange();

    case IDC_EXPOSURE_EDIT:
        return ApplyExposureControlChange();
    }

    for (size_t i = 0; i < kVendorControlCount; ++i)
    {
        if (controlId == kVendorValueIds[i])
        {
            return ApplyVendorEditChange(i);
        }
    }

    return false;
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
        app->m_previewWindow = hwnd;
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

LRESULT CALLBACK App::ControlsWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        const auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* app = reinterpret_cast<App*>(createStruct->lpCreateParams);
        app->m_controlsWindow = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        return TRUE;
    }

    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (app != nullptr)
    {
        return app->HandleControlsWindowMessage(message, wParam, lParam);
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK App::ControlsEditSubclassProc(HWND hwnd,
                                               UINT message,
                                               WPARAM wParam,
                                               LPARAM lParam,
                                               UINT_PTR subclassId,
                                               DWORD_PTR refData)
{
    auto* app = reinterpret_cast<App*>(refData);
    if (app != nullptr && message == WM_KEYDOWN && wParam == VK_RETURN)
    {
        app->ApplyControlsEditCommit(static_cast<int>(subclassId));
        return 0;
    }

    if (message == WM_CHAR && wParam == VK_RETURN)
    {
        return 0;
    }

    return DefSubclassProc(hwnd, message, wParam, lParam);
}

LRESULT App::HandleControlsWindowMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_CREATE:
        CreateControlsWindowChildren(m_controlsWindow);
        return 0;

    case WM_SIZE:
        LayoutControlsWindow(m_controlsWindow, LOWORD(lParam), HIWORD(lParam));
        return 0;

    case WM_HSCROLL:
        if (m_updatingControlsWindow)
        {
            return 0;
        }

        if (IsScrollFromSlider(reinterpret_cast<HWND>(lParam), m_brightnessSlider))
        {
            ApplyBrightnessSliderChange();
            return 0;
        }

        for (size_t i = 0; i < kVendorControlCount; ++i)
        {
            if (IsScrollFromSlider(reinterpret_cast<HWND>(lParam), m_vendorSliders[i]))
            {
                ApplyVendorSliderChange(i);
                return 0;
            }
        }
        break;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_CONTROLS_REFRESH_BUTTON:
            RefreshSelectedDeviceControls();
            return 0;

        case IDC_EXPOSURE_AUTO:
            if (HIWORD(wParam) == BN_CLICKED && !m_updatingControlsWindow)
            {
                ApplyExposureControlChange();
            }
            return 0;

        case IDC_EXPOSURE_EDIT:
            if (HIWORD(wParam) == EN_KILLFOCUS && !m_updatingControlsWindow)
            {
                ApplyExposureControlChange();
            }
            return 0;
        }

        if (message == WM_COMMAND && HIWORD(wParam) == EN_KILLFOCUS && !m_updatingControlsWindow)
        {
            if (ApplyControlsEditCommit(LOWORD(wParam)))
            {
                return 0;
            }
        }

        break;

    case WM_CTLCOLORSTATIC:
    {
        const HWND control = reinterpret_cast<HWND>(lParam);
        HDC dc = reinterpret_cast<HDC>(wParam);

        const bool isEditControl =
            control == m_brightnessValue ||
            control == m_exposureEdit ||
            std::any_of(m_vendorValues.begin(), m_vendorValues.end(), [control](HWND valueEdit)
            {
                return control == valueEdit;
            });

        if (isEditControl)
        {
            SetBkColor(dc, GetSysColor(COLOR_WINDOW));
            SetTextColor(dc, IsWindowEnabled(control) ? GetSysColor(COLOR_WINDOWTEXT) : GetSysColor(COLOR_GRAYTEXT));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        }

        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_3DFACE));
    }

    case WM_CTLCOLOREDIT:
    {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkColor(dc, GetSysColor(COLOR_WINDOW));
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }

    case WM_CLOSE:
        ShowWindow(m_controlsWindow, SW_HIDE);
        return 0;

    case WM_NCDESTROY:
    {
        const HWND controlsWindow = m_controlsWindow;
        m_controlsWindow = nullptr;
        m_controlsDeviceLabel = nullptr;
        m_controlsRefreshButton = nullptr;
        m_brightnessLabel = nullptr;
        m_brightnessSlider = nullptr;
        m_brightnessValue = nullptr;
        m_brightnessInfo = nullptr;
        m_exposureLabel = nullptr;
        m_exposureEdit = nullptr;
        m_exposureAuto = nullptr;
        m_exposureInfo = nullptr;
        m_vendorLabels = {};
        m_vendorSliders = {};
        m_vendorValues = {};
        m_vendorInfos = {};
        return DefWindowProcW(controlsWindow, message, wParam, lParam);
    }
    }

    return DefWindowProcW(m_controlsWindow, message, wParam, lParam);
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

        case IDC_CAMERA_CONTROLS_BUTTON:
            OpenControlsWindow();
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
        if (m_controlsWindow != nullptr)
        {
            DestroyWindow(m_controlsWindow);
            m_controlsWindow = nullptr;
        }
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
    commonControls.dwICC = ICC_WIN95_CLASSES | ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES;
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
