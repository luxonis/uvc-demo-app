#include "app.h"

#include <windows.h>
#include <mfapi.h>
#include <mfcaptureengine.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <ks.h>
#include <ksmedia.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace stillcapture
{
namespace
{
inline constexpr wchar_t kPreviewWindowClassName[] = L"StillCapturePreviewWindow";

std::wstring DescribeCapability(const CapabilityInfo& capability)
{
    return StreamCategoryToString(capability.streamCategory, capability.isStillImageStream) +
           L" / " + SubtypeToString(capability.subtype) +
           L" / " + FormatResolution(capability.width, capability.height);
}
} // namespace

std::wstring GetAllocatedMfString(IMFAttributes* attributes, REFGUID key)
{
    if (attributes == nullptr)
    {
        return L"";
    }

    wchar_t* raw = nullptr;
    UINT32 length = 0;
    if (FAILED(attributes->GetAllocatedString(key, &raw, &length)) || raw == nullptr)
    {
        return L"";
    }

    std::wstring value(raw, length);
    CoTaskMemFree(raw);
    return value;
}

std::wstring MajorTypeToString(REFGUID majorType)
{
    if (majorType == MFMediaType_Video)
    {
        return L"Video";
    }
    if (majorType == MFMediaType_Image)
    {
        return L"Image";
    }
    if (majorType == MFMediaType_Audio)
    {
        return L"Audio";
    }
    return GuidToString(majorType);
}

std::wstring SubtypeToString(REFGUID subtype)
{
    if (subtype == MFImageFormat_RGB32) return L"ImageRGB32";
    if (subtype == MFVideoFormat_RGB32) return L"RGB32";
    if (subtype == MFVideoFormat_RGB24) return L"RGB24";
    if (subtype == MFVideoFormat_YUY2) return L"YUY2";
    if (subtype == MFVideoFormat_NV12) return L"NV12";
    if (subtype == MFVideoFormat_MJPG) return L"MJPG";
    if (subtype == MFVideoFormat_UYVY) return L"UYVY";
    if (subtype == MFImageFormat_JPEG) return L"JPEG";
    return GuidToString(subtype);
}

std::wstring StreamCategoryToString(REFGUID category, bool isStillImageStream)
{
    if (category == PINNAME_IMAGE || category == PINNAME_VIDEO_STILL || isStillImageStream)
    {
        return L"Photo";
    }
    if (category == PINNAME_VIDEO_CAPTURE)
    {
        return L"Capture";
    }
    if (category == PINNAME_VIDEO_PREVIEW)
    {
        return L"Preview";
    }
    if (category == GUID_NULL)
    {
        return isStillImageStream ? L"Photo" : L"Unknown";
    }
    return GuidToString(category);
}

bool IsJpegLikeSubtype(REFGUID subtype)
{
    return subtype == MFVideoFormat_MJPG || subtype == MFImageFormat_JPEG;
}

bool IsRgb32Subtype(REFGUID subtype)
{
    return subtype == MFVideoFormat_RGB32;
}

bool IsNv12Subtype(REFGUID subtype)
{
    return subtype == MFVideoFormat_NV12;
}

bool MediaTypeMatchesCapability(IMFMediaType* mediaType, const CapabilityInfo& capability)
{
    if (mediaType == nullptr)
    {
        return false;
    }

    GUID subtype = GUID_NULL;
    UINT32 width = 0;
    UINT32 height = 0;

    if (FAILED(mediaType->GetGUID(MF_MT_SUBTYPE, &subtype)))
    {
        return false;
    }

    MFGetAttributeSize(mediaType, MF_MT_FRAME_SIZE, &width, &height);

    return subtype == capability.subtype &&
           width == capability.width &&
           height == capability.height;
}

HRESULT CreatePhotoSinkMediaType(IMFMediaType* sourceMediaType, IMFMediaType** sinkMediaType)
{
    if (sourceMediaType == nullptr || sinkMediaType == nullptr)
    {
        return E_POINTER;
    }

    *sinkMediaType = nullptr;

    GUID sourceSubtype = GUID_NULL;
    HRESULT hr = sourceMediaType->GetGUID(MF_MT_SUBTYPE, &sourceSubtype);
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMFMediaType> outputType;
    hr = MFCreateMediaType(&outputType);
    if (FAILED(hr))
    {
        return hr;
    }

    UINT32 width = 0;
    UINT32 height = 0;
    MFGetAttributeSize(sourceMediaType, MF_MT_FRAME_SIZE, &width, &height);

    hr = outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Image);
    if (FAILED(hr))
    {
        return hr;
    }

    if (IsJpegLikeSubtype(sourceSubtype))
    {
        hr = outputType->SetGUID(MF_MT_SUBTYPE, MFImageFormat_JPEG);
    }
    else if (IsNv12Subtype(sourceSubtype))
    {
        return MF_E_INVALIDMEDIATYPE;
    }
    else if (IsRgb32Subtype(sourceSubtype))
    {
        hr = outputType->SetGUID(MF_MT_SUBTYPE, MFImageFormat_RGB32);
    }
    else
    {
        return MF_E_INVALIDMEDIATYPE;
    }

    if (FAILED(hr))
    {
        return hr;
    }

    if (width != 0 && height != 0)
    {
        hr = MFSetAttributeSize(outputType.Get(), MF_MT_FRAME_SIZE, width, height);
        if (FAILED(hr))
        {
            return hr;
        }
    }

    *sinkMediaType = outputType.Detach();
    return S_OK;
}

void SafeShutdownActivatedSource(IMFActivate* activate, IMFMediaSource* source)
{
    if (activate != nullptr)
    {
        activate->ShutdownObject();
        return;
    }

    if (source != nullptr)
    {
        source->Shutdown();
    }
}

class CaptureEngineCallback final : public IMFCaptureEngineOnEventCallback
{
public:
    CaptureEngineCallback()
        : m_initializedEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
          m_preparedEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
          m_photoEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
          m_previewStartedEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
          m_previewStoppedEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr))
    {
    }

    ~CaptureEngineCallback()
    {
        if (m_initializedEvent != nullptr)
        {
            CloseHandle(m_initializedEvent);
        }
        if (m_preparedEvent != nullptr)
        {
            CloseHandle(m_preparedEvent);
        }
        if (m_photoEvent != nullptr)
        {
            CloseHandle(m_photoEvent);
        }
        if (m_previewStartedEvent != nullptr)
        {
            CloseHandle(m_previewStartedEvent);
        }
        if (m_previewStoppedEvent != nullptr)
        {
            CloseHandle(m_previewStoppedEvent);
        }
    }

    bool IsUsable() const
    {
        return m_initializedEvent != nullptr &&
               m_preparedEvent != nullptr &&
               m_photoEvent != nullptr &&
               m_previewStartedEvent != nullptr &&
               m_previewStoppedEvent != nullptr;
    }

    HRESULT WaitForInitialize(DWORD timeoutMs)
    {
        return WaitForEvent(m_initializedEvent, &m_initializeStatus, timeoutMs);
    }

    HRESULT WaitForPrepare(DWORD timeoutMs)
    {
        return WaitForEvent(m_preparedEvent, &m_prepareStatus, timeoutMs);
    }

    HRESULT WaitForPhoto(DWORD timeoutMs)
    {
        return WaitForEvent(m_photoEvent, &m_photoStatus, timeoutMs);
    }

    HRESULT WaitForPreviewStart(DWORD timeoutMs)
    {
        return WaitForEvent(m_previewStartedEvent, &m_previewStartedStatus, timeoutMs);
    }

    HRESULT WaitForPreviewStop(DWORD timeoutMs)
    {
        return WaitForEvent(m_previewStoppedEvent, &m_previewStoppedStatus, timeoutMs);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if (object == nullptr)
        {
            return E_POINTER;
        }

        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFCaptureEngineOnEventCallback))
        {
            *object = static_cast<IMFCaptureEngineOnEventCallback*>(this);
            AddRef();
            return S_OK;
        }

        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return static_cast<ULONG>(InterlockedIncrement(&m_refCount));
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const LONG count = InterlockedDecrement(&m_refCount);
        if (count == 0)
        {
            delete this;
        }
        return static_cast<ULONG>(count);
    }

    HRESULT STDMETHODCALLTYPE OnEvent(IMFMediaEvent* eventObject) override
    {
        if (eventObject == nullptr)
        {
            return E_POINTER;
        }

        GUID eventGuid = GUID_NULL;
        HRESULT hr = eventObject->GetExtendedType(&eventGuid);
        if (FAILED(hr))
        {
            return hr;
        }

        HRESULT status = S_OK;
        hr = eventObject->GetStatus(&status);
        if (FAILED(hr))
        {
            status = hr;
        }

        if (eventGuid == MF_CAPTURE_ENGINE_INITIALIZED)
        {
            m_initializeStatus = status;
            SetEvent(m_initializedEvent);
        }
        else if (eventGuid == MF_CAPTURE_ENGINE_PREVIEW_STARTED)
        {
            m_previewStartedStatus = status;
            SetEvent(m_previewStartedEvent);
        }
        else if (eventGuid == MF_CAPTURE_ENGINE_PREVIEW_STOPPED)
        {
            m_previewStoppedStatus = status;
            SetEvent(m_previewStoppedEvent);
        }
        else if (eventGuid == MF_CAPTURE_SINK_PREPARED)
        {
            m_prepareStatus = status;
            SetEvent(m_preparedEvent);
        }
        else if (eventGuid == MF_CAPTURE_ENGINE_PHOTO_TAKEN)
        {
            m_photoStatus = status;
            SetEvent(m_photoEvent);
        }
        else if (eventGuid == MF_CAPTURE_ENGINE_ERROR)
        {
            SignalAll(status);
        }

        return S_OK;
    }

private:
    void SignalAll(HRESULT status)
    {
        m_initializeStatus = status;
        m_prepareStatus = status;
        m_photoStatus = status;
        m_previewStartedStatus = status;
        m_previewStoppedStatus = status;

        SetEvent(m_initializedEvent);
        SetEvent(m_preparedEvent);
        SetEvent(m_photoEvent);
        SetEvent(m_previewStartedEvent);
        SetEvent(m_previewStoppedEvent);
    }

    HRESULT WaitForEvent(HANDLE handle, HRESULT* status, DWORD timeoutMs)
    {
        if (handle == nullptr || status == nullptr)
        {
            return E_HANDLE;
        }

        const DWORD waitResult = WaitForSingleObject(handle, timeoutMs);
        if (waitResult == WAIT_OBJECT_0)
        {
            return *status;
        }
        if (waitResult == WAIT_TIMEOUT)
        {
            return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
        }
        return HRESULT_FROM_WIN32(GetLastError());
    }

    LONG m_refCount = 1;
    HANDLE m_initializedEvent = nullptr;
    HANDLE m_preparedEvent = nullptr;
    HANDLE m_photoEvent = nullptr;
    HANDLE m_previewStartedEvent = nullptr;
    HANDLE m_previewStoppedEvent = nullptr;
    HRESULT m_initializeStatus = E_PENDING;
    HRESULT m_prepareStatus = E_PENDING;
    HRESULT m_photoStatus = E_PENDING;
    HRESULT m_previewStartedStatus = E_PENDING;
    HRESULT m_previewStoppedStatus = E_PENDING;
};

class PhotoSampleCallback final : public IMFCaptureEngineOnSampleCallback
{
public:
    PhotoSampleCallback()
        : m_sampleEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr))
    {
    }

    ~PhotoSampleCallback()
    {
        if (m_sampleEvent != nullptr)
        {
            CloseHandle(m_sampleEvent);
        }
    }

    bool IsUsable() const
    {
        return m_sampleEvent != nullptr;
    }

    HRESULT WaitForSample(DWORD timeoutMs)
    {
        if (m_sampleEvent == nullptr)
        {
            return E_HANDLE;
        }

        const DWORD waitResult = WaitForSingleObject(m_sampleEvent, timeoutMs);
        if (waitResult == WAIT_OBJECT_0)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_status;
        }
        if (waitResult == WAIT_TIMEOUT)
        {
            return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
        }
        return HRESULT_FROM_WIN32(GetLastError());
    }

    HRESULT CopyBytes(std::vector<BYTE>* bytes) const
    {
        if (bytes == nullptr)
        {
            return E_POINTER;
        }

        std::lock_guard<std::mutex> lock(m_mutex);
        if (FAILED(m_status))
        {
            return m_status;
        }

        *bytes = m_bytes;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if (object == nullptr)
        {
            return E_POINTER;
        }

        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFCaptureEngineOnSampleCallback))
        {
            *object = static_cast<IMFCaptureEngineOnSampleCallback*>(this);
            AddRef();
            return S_OK;
        }

        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return static_cast<ULONG>(InterlockedIncrement(&m_refCount));
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const LONG count = InterlockedDecrement(&m_refCount);
        if (count == 0)
        {
            delete this;
        }
        return static_cast<ULONG>(count);
    }

    HRESULT STDMETHODCALLTYPE OnSample(IMFSample* sample) override
    {
        if (sample == nullptr)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_status = E_POINTER;
            SetEvent(m_sampleEvent);
            return E_POINTER;
        }

        ComPtr<IMFMediaBuffer> buffer;
        HRESULT hr = sample->ConvertToContiguousBuffer(&buffer);
        if (FAILED(hr))
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_status = hr;
            SetEvent(m_sampleEvent);
            return hr;
        }

        BYTE* data = nullptr;
        DWORD maxLength = 0;
        DWORD currentLength = 0;
        hr = buffer->Lock(&data, &maxLength, &currentLength);
        if (FAILED(hr))
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_status = hr;
            SetEvent(m_sampleEvent);
            return hr;
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_bytes.assign(data, data + currentLength);
            m_status = S_OK;
        }

        buffer->Unlock();
        SetEvent(m_sampleEvent);
        return S_OK;
    }

private:
    mutable std::mutex m_mutex;
    LONG m_refCount = 1;
    HANDLE m_sampleEvent = nullptr;
    HRESULT m_status = E_PENDING;
    std::vector<BYTE> m_bytes;
};

HRESULT App::EnumerateCapabilities(const DeviceInfo& device, std::vector<CapabilityInfo>* capabilities)
{
    capabilities->clear();

    ComPtr<IMFMediaSource> source;
    HRESULT hr = device.activate->ActivateObject(IID_PPV_ARGS(&source));
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMFMediaSourceEx> sourceEx;
    source.As(&sourceEx);

    ComPtr<IMFPresentationDescriptor> presentationDescriptor;
    hr = source->CreatePresentationDescriptor(&presentationDescriptor);
    if (FAILED(hr))
    {
        SafeShutdownActivatedSource(device.activate.Get(), source.Get());
        return hr;
    }

    DWORD streamCount = 0;
    hr = presentationDescriptor->GetStreamDescriptorCount(&streamCount);
    if (FAILED(hr))
    {
        SafeShutdownActivatedSource(device.activate.Get(), source.Get());
        return hr;
    }

    for (DWORD streamIndex = 0; streamIndex < streamCount; ++streamIndex)
    {
        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> streamDescriptor;
        hr = presentationDescriptor->GetStreamDescriptorByIndex(streamIndex, &selected, &streamDescriptor);
        if (FAILED(hr))
        {
            SafeShutdownActivatedSource(device.activate.Get(), source.Get());
            return hr;
        }

        DWORD streamId = 0;
        hr = streamDescriptor->GetStreamIdentifier(&streamId);
        if (FAILED(hr))
        {
            SafeShutdownActivatedSource(device.activate.Get(), source.Get());
            return hr;
        }

        ComPtr<IMFAttributes> streamAttributes;
        if (sourceEx)
        {
            sourceEx->GetStreamAttributes(streamId, &streamAttributes);
        }

        UINT32 isStillImage = 0;
        UINT32 isIndependentStill = 0;
        GUID streamCategory = GUID_NULL;
        if (streamAttributes)
        {
            streamAttributes->GetUINT32(MF_DEVICESTREAM_IMAGE_STREAM, &isStillImage);
            streamAttributes->GetUINT32(MF_DEVICESTREAM_INDEPENDENT_IMAGE_STREAM, &isIndependentStill);
            streamAttributes->GetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, &streamCategory);
        }

        const std::wstring streamName = GetAllocatedMfString(streamDescriptor.Get(), MF_SD_STREAM_NAME);

        ComPtr<IMFMediaTypeHandler> typeHandler;
        hr = streamDescriptor->GetMediaTypeHandler(&typeHandler);
        if (FAILED(hr))
        {
            SafeShutdownActivatedSource(device.activate.Get(), source.Get());
            return hr;
        }

        DWORD mediaTypeCount = 0;
        hr = typeHandler->GetMediaTypeCount(&mediaTypeCount);
        if (FAILED(hr))
        {
            SafeShutdownActivatedSource(device.activate.Get(), source.Get());
            return hr;
        }

        for (DWORD mediaTypeIndex = 0; mediaTypeIndex < mediaTypeCount; ++mediaTypeIndex)
        {
            ComPtr<IMFMediaType> mediaType;
            hr = typeHandler->GetMediaTypeByIndex(mediaTypeIndex, &mediaType);
            if (FAILED(hr))
            {
                continue;
            }

            CapabilityInfo capability;
            capability.streamIndex = streamIndex;
            capability.streamId = streamId;
            capability.mediaTypeIndex = mediaTypeIndex;
            capability.isStillImageStream =
                (isStillImage != 0) ||
                (streamCategory == PINNAME_IMAGE) ||
                (streamCategory == PINNAME_VIDEO_STILL);
            capability.isIndependentStillImageStream = isIndependentStill != 0;
            capability.streamCategory = streamCategory;
            capability.streamName = streamName;

            mediaType->GetGUID(MF_MT_MAJOR_TYPE, &capability.majorType);
            mediaType->GetGUID(MF_MT_SUBTYPE, &capability.subtype);
            MFGetAttributeSize(mediaType.Get(), MF_MT_FRAME_SIZE, &capability.width, &capability.height);
            MFGetAttributeRatio(mediaType.Get(), MF_MT_FRAME_RATE, &capability.frameRateNumerator, &capability.frameRateDenominator);

            capabilities->push_back(std::move(capability));
        }
    }

    SafeShutdownActivatedSource(device.activate.Get(), source.Get());
    return S_OK;
}

HRESULT App::TryCaptureSample(IMFMediaSource* source,
                              const CapabilityInfo& capability,
                              std::filesystem::path* outputPath)
{
    HRESULT hr = EnsureCaptureDirectoryExists();
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMFAttributes> readerAttributes;
    hr = MFCreateAttributes(&readerAttributes, 2);
    if (FAILED(hr))
    {
        return hr;
    }

    hr = readerAttributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMFSourceReader> reader;
    hr = MFCreateSourceReaderFromMediaSource(source, readerAttributes.Get(), &reader);
    if (FAILED(hr))
    {
        return hr;
    }

    reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    hr = reader->SetStreamSelection(capability.streamIndex, TRUE);
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMFMediaType> nativeType;
    hr = reader->GetNativeMediaType(capability.streamIndex, capability.mediaTypeIndex, &nativeType);
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMFMediaType> requestedType;
    hr = MFCreateMediaType(&requestedType);
    if (FAILED(hr))
    {
        return hr;
    }

    requestedType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    requestedType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (capability.width != 0 && capability.height != 0)
    {
        MFSetAttributeSize(requestedType.Get(), MF_MT_FRAME_SIZE, capability.width, capability.height);
    }
    if (capability.frameRateNumerator != 0 && capability.frameRateDenominator != 0)
    {
        MFSetAttributeRatio(requestedType.Get(), MF_MT_FRAME_RATE, capability.frameRateNumerator, capability.frameRateDenominator);
    }

    hr = reader->SetCurrentMediaType(capability.streamIndex, nullptr, requestedType.Get());
    if (FAILED(hr))
    {
        hr = reader->SetCurrentMediaType(capability.streamIndex, nullptr, nativeType.Get());
        if (FAILED(hr))
        {
            return hr;
        }
    }

    ComPtr<IMFMediaType> activeType;
    hr = reader->GetCurrentMediaType(capability.streamIndex, &activeType);
    if (FAILED(hr))
    {
        return hr;
    }

    GUID activeSubtype = GUID_NULL;
    activeType->GetGUID(MF_MT_SUBTYPE, &activeSubtype);

    UINT32 width = capability.width;
    UINT32 height = capability.height;
    MFGetAttributeSize(activeType.Get(), MF_MT_FRAME_SIZE, &width, &height);

    for (int attempt = 0; attempt < 90; ++attempt)
    {
        DWORD actualStreamIndex = 0;
        DWORD streamFlags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;

        hr = reader->ReadSample(capability.streamIndex,
                                0,
                                &actualStreamIndex,
                                &streamFlags,
                                &timestamp,
                                &sample);
        if (FAILED(hr))
        {
            return hr;
        }

        if ((streamFlags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
        {
            return MF_E_END_OF_STREAM;
        }

        if (sample == nullptr)
        {
            continue;
        }

        ComPtr<IMFMediaBuffer> buffer;
        hr = sample->ConvertToContiguousBuffer(&buffer);
        if (FAILED(hr))
        {
            return hr;
        }

        BYTE* bytes = nullptr;
        DWORD maxLength = 0;
        DWORD currentLength = 0;
        hr = buffer->Lock(&bytes, &maxLength, &currentLength);
        if (FAILED(hr))
        {
            return hr;
        }

        const GUID capturedSubtype = InferCapturedSubtype(activeSubtype, currentLength, width, height);
        const HRESULT saveHr = SaveCapturedSample(capturedSubtype, bytes, currentLength, width, height, outputPath);
        buffer->Unlock();

        if (FAILED(saveHr))
        {
            return saveHr;
        }
        return S_OK;
    }

    return MF_E_HW_MFT_FAILED_START_STREAMING;
}

HRESULT App::CaptureToFile(const DeviceInfo& device, const CapabilityInfo& capability, std::filesystem::path* outputPath)
{
    if (capability.isStillImageStream)
    {
        return CaptureStillWithCaptureEngine(device, capability, outputPath);
    }

    ComPtr<IMFMediaSource> source;
    HRESULT hr = device.activate->ActivateObject(IID_PPV_ARGS(&source));
    if (FAILED(hr))
    {
        return hr;
    }

    hr = TryCaptureSample(source.Get(), capability, outputPath);
    SafeShutdownActivatedSource(device.activate.Get(), source.Get());
    return hr;
}

void App::ToggleLiveStream()
{
    if (m_previewEngine)
    {
        CloseLiveStream();
        return;
    }

    const DeviceInfo* device = SelectedDevice();
    if (device == nullptr)
    {
        AppendLog(L"No camera is selected.");
        return;
    }

    const CapabilityInfo* capability = PreferredPreviewCapability();
    if (capability == nullptr)
    {
        AppendLog(L"No previewable video stream is available. Try Inspect first.");
        return;
    }

    const std::wstring description = DescribeCapability(*capability);
    AppendLog(L"Opening live stream from stream " + std::to_wstring(capability->streamIndex) + L", media type " +
              std::to_wstring(capability->mediaTypeIndex) + L" (" + description + L")...");

    const HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(m_window, GWLP_HINSTANCE));
    std::wstring title = L"Live Stream - " + device->friendlyName;
    m_previewWindow = CreateWindowExW(0,
                                      kPreviewWindowClassName,
                                      title.c_str(),
                                      WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                      CW_USEDEFAULT,
                                      CW_USEDEFAULT,
                                      960,
                                      720,
                                      m_window,
                                      nullptr,
                                      instance,
                                      this);
    if (m_previewWindow == nullptr)
    {
        AppendLog(L"Failed to create the live-stream window.");
        return;
    }

    ShowWindow(m_previewWindow, SW_SHOWNORMAL);
    UpdateWindow(m_previewWindow);

    const HRESULT hr = StartLivePreview(*device, *capability);
    if (FAILED(hr))
    {
        AppendLog(L"Live stream failed to start: " + HrToString(hr));
        if (m_previewWindow != nullptr)
        {
            DestroyWindow(m_previewWindow);
            m_previewWindow = nullptr;
        }
        return;
    }

    if (m_liveStreamButton != nullptr)
    {
        SetWindowTextW(m_liveStreamButton, L"Stop Stream");
    }
    AppendLog(L"Live stream started.");
}

void App::CloseLiveStream()
{
    if (!m_previewEngine && m_previewWindow == nullptr)
    {
        return;
    }

    if (m_previewEngine)
    {
        const HRESULT hr = m_previewEngine->StopPreview();
        if (FAILED(hr))
        {
            AppendLog(L"Stopping the live stream reported: " + HrToString(hr));
        }
        else if (auto* callbackRaw = static_cast<CaptureEngineCallback*>(m_previewCallback.Get()))
        {
            const HRESULT waitHr = callbackRaw->WaitForPreviewStop(5000);
            if (FAILED(waitHr) && waitHr != HRESULT_FROM_WIN32(WAIT_TIMEOUT))
            {
                AppendLog(L"Waiting for preview shutdown reported: " + HrToString(waitHr));
            }
        }
    }

    m_previewEngine.Reset();
    m_previewCallback.Reset();

    if (m_previewWindow != nullptr)
    {
        const HWND previewWindow = m_previewWindow;
        m_previewWindow = nullptr;
        DestroyWindow(previewWindow);
    }

    if (m_liveStreamButton != nullptr)
    {
        SetWindowTextW(m_liveStreamButton, L"Live Stream");
    }
}

HRESULT App::StartLivePreview(const DeviceInfo& device, const CapabilityInfo& capability)
{
    if (m_previewWindow == nullptr)
    {
        return E_HANDLE;
    }

    auto* callbackRaw = new (std::nothrow) CaptureEngineCallback();
    if (callbackRaw == nullptr)
    {
        return E_OUTOFMEMORY;
    }

    ComPtr<IMFCaptureEngineOnEventCallback> callback;
    callback.Attach(callbackRaw);
    if (!callbackRaw->IsUsable())
    {
        return E_HANDLE;
    }

    ComPtr<IMFCaptureEngineClassFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_MFCaptureEngineClassFactory,
                                  nullptr,
                                  CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&factory));
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMFCaptureEngine> engine;
    hr = factory->CreateInstance(CLSID_MFCaptureEngine, IID_PPV_ARGS(&engine));
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMFAttributes> attributes;
    hr = MFCreateAttributes(&attributes, 2);
    if (FAILED(hr))
    {
        return hr;
    }

    hr = attributes->SetUINT32(MF_CAPTURE_ENGINE_USE_VIDEO_DEVICE_ONLY, TRUE);
    if (FAILED(hr))
    {
        return hr;
    }

    hr = engine->Initialize(callback.Get(), attributes.Get(), nullptr, device.activate.Get());
    if (FAILED(hr))
    {
        return hr;
    }

    hr = callbackRaw->WaitForInitialize(10000);
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMFCaptureSource> captureSource;
    hr = engine->GetSource(&captureSource);
    if (FAILED(hr))
    {
        return hr;
    }

    const DWORD sourceStreamIndex = capability.streamIndex;

    ComPtr<IMFMediaType> previewMediaType;
    ComPtr<IMFMediaType> firstPreviewMediaType;
    for (DWORD mediaTypeIndex = 0;; ++mediaTypeIndex)
    {
        ComPtr<IMFMediaType> candidateType;
        hr = captureSource->GetAvailableDeviceMediaType(sourceStreamIndex, mediaTypeIndex, &candidateType);
        if (hr == MF_E_NO_MORE_TYPES)
        {
            break;
        }
        if (FAILED(hr))
        {
            return hr;
        }

        if (!firstPreviewMediaType)
        {
            firstPreviewMediaType = candidateType;
        }

        if (MediaTypeMatchesCapability(candidateType.Get(), capability))
        {
            previewMediaType = candidateType;
            break;
        }
    }

    if (!previewMediaType)
    {
        previewMediaType = firstPreviewMediaType;
    }
    if (!previewMediaType)
    {
        return MF_E_NO_MORE_TYPES;
    }

    hr = captureSource->SetCurrentDeviceMediaType(sourceStreamIndex, previewMediaType.Get());
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMFMediaType> currentPreviewMediaType;
    hr = captureSource->GetCurrentDeviceMediaType(sourceStreamIndex, &currentPreviewMediaType);
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMFCaptureSink> captureSink;
    hr = engine->GetSink(MF_CAPTURE_ENGINE_SINK_TYPE_PREVIEW, &captureSink);
    if (FAILED(hr))
    {
        return hr;
    }

    ComPtr<IMFCapturePreviewSink> previewSink;
    hr = captureSink.As(&previewSink);
    if (FAILED(hr))
    {
        return hr;
    }

    previewSink->RemoveAllStreams();

    hr = previewSink->SetRenderHandle(m_previewWindow);
    if (FAILED(hr))
    {
        return hr;
    }

    DWORD sinkStreamIndex = 0;
    hr = previewSink->AddStream(sourceStreamIndex, currentPreviewMediaType.Get(), nullptr, &sinkStreamIndex);
    if (FAILED(hr))
    {
        return hr;
    }

    hr = previewSink->Prepare();
    if (FAILED(hr))
    {
        return hr;
    }

    hr = callbackRaw->WaitForPrepare(10000);
    if (FAILED(hr))
    {
        return hr;
    }

    hr = engine->StartPreview();
    if (FAILED(hr))
    {
        return hr;
    }

    hr = callbackRaw->WaitForPreviewStart(10000);
    if (FAILED(hr))
    {
        engine->StopPreview();
        return hr;
    }

    m_previewEngine = engine;
    m_previewCallback = callback;
    return S_OK;
}

HRESULT App::CaptureStillWithCaptureEngine(const DeviceInfo& device,
                                           const CapabilityInfo& capability,
                                           std::filesystem::path* outputPath)
{
    auto failStage = [this](const wchar_t* stage, HRESULT hrToReport) -> HRESULT
    {
        AppendLog(std::wstring(L"Photo stage failed at ") + stage + L": " + HrToString(hrToReport));
        return hrToReport;
    };

    HRESULT hr = EnsureCaptureDirectoryExists();
    if (FAILED(hr))
    {
        return failStage(L"EnsureCaptureDirectoryExists", hr);
    }

    auto* callbackRaw = new (std::nothrow) CaptureEngineCallback();
    if (callbackRaw == nullptr)
    {
        return failStage(L"CaptureEngineCallback allocation", E_OUTOFMEMORY);
    }

    ComPtr<IMFCaptureEngineOnEventCallback> callback;
    callback.Attach(callbackRaw);

    if (!callbackRaw->IsUsable())
    {
        return failStage(L"CaptureEngineCallback initialization", E_HANDLE);
    }

    auto* sampleCallbackRaw = new (std::nothrow) PhotoSampleCallback();
    if (sampleCallbackRaw == nullptr)
    {
        return failStage(L"PhotoSampleCallback allocation", E_OUTOFMEMORY);
    }

    ComPtr<IMFCaptureEngineOnSampleCallback> sampleCallback;
    sampleCallback.Attach(sampleCallbackRaw);

    if (!sampleCallbackRaw->IsUsable())
    {
        return failStage(L"PhotoSampleCallback initialization", E_HANDLE);
    }

    ComPtr<IMFCaptureEngineClassFactory> factory;
    hr = CoCreateInstance(CLSID_MFCaptureEngineClassFactory,
                          nullptr,
                          CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&factory));
    if (FAILED(hr))
    {
        return failStage(L"CoCreateInstance(CLSID_MFCaptureEngineClassFactory)", hr);
    }

    ComPtr<IMFCaptureEngine> engine;
    hr = factory->CreateInstance(CLSID_MFCaptureEngine, IID_PPV_ARGS(&engine));
    if (FAILED(hr))
    {
        return failStage(L"CreateInstance(CLSID_MFCaptureEngine)", hr);
    }

    ComPtr<IMFAttributes> attributes;
    hr = MFCreateAttributes(&attributes, 2);
    if (FAILED(hr))
    {
        return failStage(L"MFCreateAttributes", hr);
    }

    hr = attributes->SetUINT32(MF_CAPTURE_ENGINE_USE_VIDEO_DEVICE_ONLY, TRUE);
    if (FAILED(hr))
    {
        return failStage(L"SetUINT32(MF_CAPTURE_ENGINE_USE_VIDEO_DEVICE_ONLY)", hr);
    }

    hr = engine->Initialize(callback.Get(), attributes.Get(), nullptr, device.activate.Get());
    if (FAILED(hr))
    {
        return failStage(L"IMFCaptureEngine::Initialize", hr);
    }

    hr = callbackRaw->WaitForInitialize(10000);
    if (FAILED(hr))
    {
        return failStage(L"WaitForInitialize", hr);
    }

    ComPtr<IMFCaptureSource> captureSource;
    hr = engine->GetSource(&captureSource);
    if (FAILED(hr))
    {
        return failStage(L"IMFCaptureEngine::GetSource", hr);
    }

    const DWORD sourceStreamIndex = capability.streamIndex;

    ComPtr<IMFMediaType> photoMediaType;
    ComPtr<IMFMediaType> firstPhotoMediaType;
    for (DWORD mediaTypeIndex = 0;; ++mediaTypeIndex)
    {
        ComPtr<IMFMediaType> candidateType;
        hr = captureSource->GetAvailableDeviceMediaType(sourceStreamIndex, mediaTypeIndex, &candidateType);
        if (hr == MF_E_NO_MORE_TYPES)
        {
            break;
        }
        if (FAILED(hr))
        {
            return failStage(L"IMFCaptureSource::GetAvailableDeviceMediaType", hr);
        }

        if (!firstPhotoMediaType)
        {
            firstPhotoMediaType = candidateType;
        }

        if (MediaTypeMatchesCapability(candidateType.Get(), capability))
        {
            photoMediaType = candidateType;
            break;
        }
    }

    if (!photoMediaType)
    {
        photoMediaType = firstPhotoMediaType;
    }

    if (!photoMediaType)
    {
        return failStage(L"Photo media type selection", MF_E_NO_MORE_TYPES);
    }

    hr = captureSource->SetCurrentDeviceMediaType(sourceStreamIndex, photoMediaType.Get());
    if (FAILED(hr))
    {
        return failStage(L"IMFCaptureSource::SetCurrentDeviceMediaType", hr);
    }

    ComPtr<IMFMediaType> currentPhotoMediaType;
    hr = captureSource->GetCurrentDeviceMediaType(sourceStreamIndex, &currentPhotoMediaType);
    if (FAILED(hr))
    {
        return failStage(L"IMFCaptureSource::GetCurrentDeviceMediaType", hr);
    }

    ComPtr<IMFCaptureSink> captureSink;
    hr = engine->GetSink(MF_CAPTURE_ENGINE_SINK_TYPE_PHOTO, &captureSink);
    if (FAILED(hr))
    {
        return failStage(L"IMFCaptureEngine::GetSink(PHOTO)", hr);
    }

    captureSink->RemoveAllStreams();

    ComPtr<IMFCapturePhotoSink> photoSink;
    hr = captureSink.As(&photoSink);
    if (FAILED(hr))
    {
        return failStage(L"QueryInterface(IMFCapturePhotoSink)", hr);
    }

    ComPtr<IMFMediaType> photoSinkMediaType;
    hr = CreatePhotoSinkMediaType(currentPhotoMediaType.Get(), &photoSinkMediaType);
    if (FAILED(hr))
    {
        photoSinkMediaType = currentPhotoMediaType;
    }

    DWORD sinkStreamIndex = 0;
    hr = photoSink->AddStream(sourceStreamIndex, photoSinkMediaType.Get(), nullptr, &sinkStreamIndex);
    if (FAILED(hr))
    {
        return failStage(L"IMFCapturePhotoSink::AddStream", hr);
    }

    hr = photoSink->SetSampleCallback(sampleCallback.Get());
    if (FAILED(hr))
    {
        return failStage(L"IMFCapturePhotoSink::SetSampleCallback", hr);
    }

    hr = photoSink->Prepare();
    if (FAILED(hr))
    {
        return failStage(L"IMFCapturePhotoSink::Prepare", hr);
    }

    hr = callbackRaw->WaitForPrepare(10000);
    if (FAILED(hr))
    {
        return failStage(L"WaitForPrepare", hr);
    }

    hr = engine->TakePhoto();
    if (FAILED(hr))
    {
        return failStage(L"IMFCaptureEngine::TakePhoto", hr);
    }

    hr = sampleCallbackRaw->WaitForSample(15000);
    if (FAILED(hr))
    {
        return failStage(L"WaitForSample", hr);
    }

    hr = callbackRaw->WaitForPhoto(15000);
    if (FAILED(hr))
    {
        return failStage(L"WaitForPhoto", hr);
    }

    std::vector<BYTE> bytes;
    hr = sampleCallbackRaw->CopyBytes(&bytes);
    if (FAILED(hr))
    {
        return failStage(L"CopyPhotoSampleBytes", hr);
    }

    GUID currentSubtype = GUID_NULL;
    currentPhotoMediaType->GetGUID(MF_MT_SUBTYPE, &currentSubtype);
    UINT32 width = 0;
    UINT32 height = 0;
    MFGetAttributeSize(currentPhotoMediaType.Get(), MF_MT_FRAME_SIZE, &width, &height);

    const GUID capturedSubtype = InferCapturedSubtype(currentSubtype, bytes.size(), width, height);
    hr = SaveCapturedSample(capturedSubtype,
                            bytes.data(),
                            static_cast<DWORD>(bytes.size()),
                            width,
                            height,
                            outputPath);
    if (FAILED(hr))
    {
        return failStage(L"WritePhotoSampleToFile", hr);
    }
    return S_OK;
}

} // namespace stillcapture
