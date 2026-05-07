#include "app.h"

#include <sstream>
#include <system_error>
#include <vector>

#include <mfapi.h>

namespace stillcapture
{
namespace
{
std::wstring Trim(std::wstring text)
{
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' '))
    {
        text.pop_back();
    }
    return text;
}

std::wstring FormatMessageFromSystemOrModule(DWORD error, HMODULE module, DWORD flags)
{
    wchar_t* raw = nullptr;
    const DWORD formatFlags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_IGNORE_INSERTS | flags;
    const DWORD length = FormatMessageW(formatFlags, module, error, 0, reinterpret_cast<LPWSTR>(&raw), 0, nullptr);
    std::wstring message = (length > 0 && raw != nullptr) ? Trim(raw) : L"Unknown error";
    if (raw != nullptr)
    {
        LocalFree(raw);
    }
    return message;
}

std::wstring FormatErrorMessage(HRESULT hr)
{
    std::wstring message = FormatMessageFromSystemOrModule(static_cast<DWORD>(hr), nullptr, FORMAT_MESSAGE_FROM_SYSTEM);
    if (message != L"Unknown error")
    {
        return message;
    }

    HMODULE mfError = LoadLibraryExW(L"mferror.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (mfError != nullptr)
    {
        message = FormatMessageFromSystemOrModule(static_cast<DWORD>(hr), mfError, FORMAT_MESSAGE_FROM_HMODULE);
        FreeLibrary(mfError);
        if (message != L"Unknown error")
        {
            return message;
        }
    }

    if (HRESULT_FACILITY(hr) == FACILITY_WIN32)
    {
        message = FormatMessageFromSystemOrModule(HRESULT_CODE(hr), nullptr, FORMAT_MESSAGE_FROM_SYSTEM);
        if (message != L"Unknown error")
        {
            return message;
        }
    }

    return L"Unknown error";
}

std::filesystem::path CaptureDirectory()
{
    wchar_t modulePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, modulePath, static_cast<DWORD>(std::size(modulePath)));
    std::filesystem::path exePath(modulePath);
    return exePath.parent_path() / L"captures";
}

bool IsJpegLikeSubtype(REFGUID subtype)
{
    return subtype == MFVideoFormat_MJPG || subtype == MFImageFormat_JPEG;
}

HRESULT SaveBufferToFile(const std::filesystem::path& path, const BYTE* data, DWORD dataSize)
{
    HANDLE file = CreateFileW(path.c_str(),
                              GENERIC_WRITE,
                              FILE_SHARE_READ,
                              nullptr,
                              CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    DWORD bytesWritten = 0;
    const BOOL ok = WriteFile(file, data, dataSize, &bytesWritten, nullptr);
    const DWORD closeError = (CloseHandle(file) ? ERROR_SUCCESS : GetLastError());

    if (!ok)
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    if (closeError != ERROR_SUCCESS)
    {
        return HRESULT_FROM_WIN32(closeError);
    }
    if (bytesWritten != dataSize)
    {
        return E_FAIL;
    }

    return S_OK;
}

HRESULT SaveRgb32SampleAsBmp(const std::filesystem::path& path,
                             const BYTE* data,
                             DWORD dataSize,
                             UINT32 width,
                             UINT32 height)
{
    if (width == 0 || height == 0)
    {
        return E_INVALIDARG;
    }

    BITMAPFILEHEADER fileHeader = {};
    BITMAPINFOHEADER infoHeader = {};

    const DWORD imageSize = width * height * 4;
    if (dataSize < imageSize)
    {
        return E_FAIL;
    }

    fileHeader.bfType = 0x4D42;
    fileHeader.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    fileHeader.bfSize = fileHeader.bfOffBits + imageSize;

    infoHeader.biSize = sizeof(BITMAPINFOHEADER);
    infoHeader.biWidth = static_cast<LONG>(width);
    infoHeader.biHeight = -static_cast<LONG>(height);
    infoHeader.biPlanes = 1;
    infoHeader.biBitCount = 32;
    infoHeader.biCompression = BI_RGB;
    infoHeader.biSizeImage = imageSize;

    HANDLE file = CreateFileW(path.c_str(),
                              GENERIC_WRITE,
                              FILE_SHARE_READ,
                              nullptr,
                              CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    DWORD bytesWritten = 0;
    BOOL ok = WriteFile(file, &fileHeader, sizeof(fileHeader), &bytesWritten, nullptr);
    if (!ok || bytesWritten != sizeof(fileHeader))
    {
        const HRESULT hr = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(file);
        return hr;
    }

    ok = WriteFile(file, &infoHeader, sizeof(infoHeader), &bytesWritten, nullptr);
    if (!ok || bytesWritten != sizeof(infoHeader))
    {
        const HRESULT hr = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(file);
        return hr;
    }

    ok = WriteFile(file, data, imageSize, &bytesWritten, nullptr);
    const DWORD closeError = (CloseHandle(file) ? ERROR_SUCCESS : GetLastError());
    if (!ok || bytesWritten != imageSize)
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    if (closeError != ERROR_SUCCESS)
    {
        return HRESULT_FROM_WIN32(closeError);
    }
    return S_OK;
}

HRESULT SaveNv12SampleAsBmp(const std::filesystem::path& path,
                            const BYTE* data,
                            DWORD dataSize,
                            UINT32 width,
                            UINT32 height)
{
    if (width == 0 || height == 0 || data == nullptr)
    {
        return E_INVALIDARG;
    }

    const DWORD yPlaneSize = width * height;
    const DWORD uvPlaneSize = yPlaneSize / 2;
    if (dataSize < yPlaneSize + uvPlaneSize)
    {
        return E_FAIL;
    }

    std::vector<BYTE> rgb(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    const BYTE* yPlane = data;
    const BYTE* uvPlane = data + yPlaneSize;

    auto clampToByte = [](int value) -> BYTE
    {
        if (value < 0) return 0;
        if (value > 255) return 255;
        return static_cast<BYTE>(value);
    };

    for (UINT32 y = 0; y < height; ++y)
    {
        for (UINT32 x = 0; x < width; ++x)
        {
            const int yValue = static_cast<int>(yPlane[y * width + x]);
            const size_t uvIndex = static_cast<size_t>(y / 2) * width + (x & ~1U);
            const int uValue = static_cast<int>(uvPlane[uvIndex]) - 128;
            const int vValue = static_cast<int>(uvPlane[uvIndex + 1]) - 128;

            const int c = yValue - 16;
            const int d = uValue;
            const int e = vValue;

            const int r = (298 * c + 409 * e + 128) >> 8;
            const int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
            const int b = (298 * c + 516 * d + 128) >> 8;

            const size_t pixelIndex = (static_cast<size_t>(y) * width + x) * 4;
            rgb[pixelIndex + 0] = clampToByte(b);
            rgb[pixelIndex + 1] = clampToByte(g);
            rgb[pixelIndex + 2] = clampToByte(r);
            rgb[pixelIndex + 3] = 0xFF;
        }
    }

    return SaveRgb32SampleAsBmp(path, rgb.data(), static_cast<DWORD>(rgb.size()), width, height);
}
} // namespace

std::wstring GuidToString(REFGUID guid)
{
    wchar_t buffer[64] = {};
    if (StringFromGUID2(guid, buffer, static_cast<int>(std::size(buffer))) > 0)
    {
        return buffer;
    }
    return L"{unknown-guid}";
}

std::wstring HrToString(HRESULT hr)
{
    std::wstringstream stream;
    stream << L"0x" << std::hex << std::uppercase << static_cast<unsigned long>(hr);
    stream << L" (" << FormatErrorMessage(hr) << L")";
    return stream.str();
}

std::wstring FormatResolution(UINT32 width, UINT32 height)
{
    if (width == 0 || height == 0)
    {
        return L"-";
    }

    std::wstringstream stream;
    stream << width << L"x" << height;
    return stream.str();
}

std::wstring FormatFrameRate(UINT32 numerator, UINT32 denominator)
{
    if (numerator == 0 || denominator == 0)
    {
        return L"-";
    }

    std::wstringstream stream;
    stream.setf(std::ios::fixed);
    stream.precision(2);
    stream << (static_cast<double>(numerator) / static_cast<double>(denominator));
    return stream.str();
}

std::wstring TimestampForLog()
{
    SYSTEMTIME localTime = {};
    GetLocalTime(&localTime);

    wchar_t buffer[32] = {};
    swprintf_s(buffer, L"%02u:%02u:%02u", localTime.wHour, localTime.wMinute, localTime.wSecond);
    return buffer;
}

HRESULT EnsureCaptureDirectoryExists()
{
    std::error_code error;
    std::filesystem::create_directories(CaptureDirectory(), error);
    return error ? HRESULT_FROM_WIN32(static_cast<DWORD>(error.value())) : S_OK;
}

GUID InferCapturedSubtype(REFGUID hintedSubtype, size_t dataSize, UINT32 width, UINT32 height)
{
    if (width != 0 && height != 0)
    {
        const size_t nv12Size = static_cast<size_t>(width) * static_cast<size_t>(height) * 3 / 2;
        const size_t rgb32Size = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
        if (dataSize == nv12Size)
        {
            return MFVideoFormat_NV12;
        }
        if (dataSize == rgb32Size)
        {
            return MFVideoFormat_RGB32;
        }
    }

    return hintedSubtype;
}

HRESULT SaveCapturedSample(REFGUID subtype,
                           const BYTE* data,
                           DWORD dataSize,
                           UINT32 width,
                           UINT32 height,
                           std::filesystem::path* outputPath)
{
    if (outputPath == nullptr)
    {
        return E_POINTER;
    }

    SYSTEMTIME localTime = {};
    GetLocalTime(&localTime);

    wchar_t timestamp[64] = {};
    swprintf_s(timestamp,
               L"%04u%02u%02u_%02u%02u%02u",
               localTime.wYear,
               localTime.wMonth,
               localTime.wDay,
               localTime.wHour,
               localTime.wMinute,
               localTime.wSecond);

    const std::filesystem::path basePath = CaptureDirectory() / (L"capture_" + std::wstring(timestamp));

    if (IsJpegLikeSubtype(subtype) || subtype == MFImageFormat_JPEG)
    {
        *outputPath = basePath;
        outputPath->replace_extension(L".jpg");
        return SaveBufferToFile(*outputPath, data, dataSize);
    }

    if (subtype == MFImageFormat_RGB32 || subtype == MFVideoFormat_RGB32)
    {
        *outputPath = basePath;
        outputPath->replace_extension(L".bmp");
        return SaveRgb32SampleAsBmp(*outputPath, data, dataSize, width, height);
    }

    if (subtype == MFVideoFormat_NV12)
    {
        *outputPath = basePath;
        outputPath->replace_extension(L".bmp");
        return SaveNv12SampleAsBmp(*outputPath, data, dataSize, width, height);
    }

    *outputPath = basePath;
    outputPath->replace_extension(L".bin");
    return SaveBufferToFile(*outputPath, data, dataSize);
}
} // namespace stillcapture
