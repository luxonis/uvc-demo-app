#include "app.h"

#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <mfapi.h>
#include <strmif.h>
#include <vidcap.h>

#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace stillcapture
{
namespace
{
constexpr std::array<BYTE, 16> kPreferredVendorExtensionUnitBytes = {
    0x73, 0xA1, 0x9A, 0xDC,
    0xB9, 0x77,
    0x45, 0xA6,
    0x96, 0x34, 0xDC, 0xBF, 0x2A, 0x7A, 0x8D, 0x2B,
};

struct DeviceControlInterfaces
{
    ComPtr<IMFMediaSource> source;
    ComPtr<IAMVideoProcAmp> videoProcAmp;
    ComPtr<IAMCameraControl> cameraControl;
    ComPtr<IKsTopologyInfo> topology;
};

GUID GuidFromRawBytes(const std::array<BYTE, 16>& bytes)
{
    GUID guid = {};
    static_assert(sizeof(guid) == 16, "GUID must be 16 bytes.");
    std::memcpy(&guid, bytes.data(), bytes.size());
    return guid;
}

GUID GuidFromCanonicalByteSequence(const std::array<BYTE, 16>& bytes)
{
    GUID guid = {};
    guid.Data1 = (static_cast<unsigned long>(bytes[0]) << 24) |
                 (static_cast<unsigned long>(bytes[1]) << 16) |
                 (static_cast<unsigned long>(bytes[2]) << 8) |
                 static_cast<unsigned long>(bytes[3]);
    guid.Data2 = static_cast<unsigned short>((static_cast<unsigned short>(bytes[4]) << 8) |
                                             static_cast<unsigned short>(bytes[5]));
    guid.Data3 = static_cast<unsigned short>((static_cast<unsigned short>(bytes[6]) << 8) |
                                             static_cast<unsigned short>(bytes[7]));
    for (size_t i = 0; i < 8; ++i)
    {
        guid.Data4[i] = bytes[8 + i];
    }
    return guid;
}

void ShutdownActivatedSource(IMFActivate* activate, IMFMediaSource* source)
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

HRESULT OpenDeviceControlInterfaces(const DeviceInfo& device, DeviceControlInterfaces* interfaces)
{
    if (interfaces == nullptr)
    {
        return E_POINTER;
    }

    *interfaces = {};

    HRESULT hr = device.activate->ActivateObject(IID_PPV_ARGS(&interfaces->source));
    if (FAILED(hr))
    {
        return hr;
    }

    interfaces->source.As(&interfaces->videoProcAmp);
    interfaces->source.As(&interfaces->cameraControl);
    interfaces->source.As(&interfaces->topology);
    return S_OK;
}

void CloseDeviceControlInterfaces(const DeviceInfo& device,
                                  DeviceControlInterfaces* interfaces,
                                  bool shutdownSource)
{
    if (interfaces == nullptr)
    {
        return;
    }

    if (shutdownSource)
    {
        ShutdownActivatedSource(device.activate.Get(), interfaces->source.Get());
    }
    *interfaces = {};
}

HRESULT ReadVideoProcAmpControl(IAMVideoProcAmp* controls,
                                long property,
                                NumericControlInfo* info)
{
    if (info == nullptr)
    {
        return E_POINTER;
    }

    *info = {};

    if (controls == nullptr)
    {
        info->status = E_NOINTERFACE;
        return S_OK;
    }

    long minimum = 0;
    long maximum = 0;
    long step = 0;
    long defaultValue = 0;
    long capsFlags = 0;
    HRESULT hr = controls->GetRange(property, &minimum, &maximum, &step, &defaultValue, &capsFlags);
    if (FAILED(hr))
    {
        info->status = hr;
        return S_OK;
    }

    long currentValue = 0;
    long currentFlags = 0;
    hr = controls->Get(property, &currentValue, &currentFlags);
    if (FAILED(hr))
    {
        info->status = hr;
        return S_OK;
    }

    info->available = true;
    info->supportsAuto = (capsFlags & VideoProcAmp_Flags_Auto) != 0;
    info->isAuto = (currentFlags & VideoProcAmp_Flags_Auto) != 0;
    info->minimum = minimum;
    info->maximum = maximum;
    info->step = step;
    info->defaultValue = defaultValue;
    info->currentValue = currentValue;
    info->status = S_OK;
    return S_OK;
}

HRESULT ReadCameraControl(IAMCameraControl* controls,
                          long property,
                          NumericControlInfo* info)
{
    if (info == nullptr)
    {
        return E_POINTER;
    }

    *info = {};

    if (controls == nullptr)
    {
        info->status = E_NOINTERFACE;
        return S_OK;
    }

    long minimum = 0;
    long maximum = 0;
    long step = 0;
    long defaultValue = 0;
    long capsFlags = 0;
    HRESULT hr = controls->GetRange(property, &minimum, &maximum, &step, &defaultValue, &capsFlags);
    if (FAILED(hr))
    {
        info->status = hr;
        return S_OK;
    }

    long currentValue = 0;
    long currentFlags = 0;
    hr = controls->Get(property, &currentValue, &currentFlags);
    if (FAILED(hr))
    {
        info->status = hr;
        return S_OK;
    }

    info->available = true;
    info->supportsAuto = (capsFlags & CameraControl_Flags_Auto) != 0;
    info->isAuto = (currentFlags & CameraControl_Flags_Auto) != 0;
    info->minimum = minimum;
    info->maximum = maximum;
    info->step = step;
    info->defaultValue = defaultValue;
    info->currentValue = currentValue;
    info->status = S_OK;
    return S_OK;
}

HRESULT ReadNodeName(IKsTopologyInfo* topology, DWORD nodeId, std::wstring* nodeName)
{
    if (nodeName == nullptr)
    {
        return E_POINTER;
    }

    nodeName->clear();
    if (topology == nullptr)
    {
        return E_NOINTERFACE;
    }

    std::array<WCHAR, 256> buffer = {};
    DWORD nameLength = 0;
    HRESULT hr = topology->get_NodeName(nodeId,
                                        buffer.data(),
                                        static_cast<DWORD>(buffer.size() * sizeof(WCHAR)),
                                        &nameLength);
    if (FAILED(hr) || nameLength == 0)
    {
        return hr;
    }

    *nodeName = buffer.data();
    return S_OK;
}

HRESULT TryReadVendorValue(IKsControl* ksControl,
                           DWORD nodeId,
                           REFGUID propertySet,
                           ULONG propertyId,
                           ULONG valueSize,
                           int32_t* value)
{
    if (ksControl == nullptr || value == nullptr)
    {
        return E_POINTER;
    }

    if (valueSize == 0 || valueSize > sizeof(unsigned long))
    {
        return E_INVALIDARG;
    }

    KSP_NODE property = {};
    property.Property.Set = propertySet;
    property.Property.Id = propertyId;
    property.Property.Flags = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_TOPOLOGY;
    property.NodeId = nodeId;

    ULONG bytesReturned = 0;
    std::array<BYTE, sizeof(int32_t)> rawBytes = {};
    const HRESULT hr = ksControl->KsProperty(reinterpret_cast<PKSPROPERTY>(&property),
                                             sizeof(property),
                                             rawBytes.data(),
                                             valueSize,
                                             &bytesReturned);
    if (FAILED(hr))
    {
        return hr;
    }

    if (bytesReturned < valueSize)
    {
        return E_FAIL;
    }

    switch (valueSize)
    {
    case 1:
        *value = static_cast<int32_t>(rawBytes[0]);
        return S_OK;
    case 4:
    {
        int32_t rawValue = 0;
        std::memcpy(&rawValue, rawBytes.data(), sizeof(rawValue));
        *value = rawValue;
        return S_OK;
    }
    default:
        return E_INVALIDARG;
    }
}

HRESULT TryReadExtensionUnitInfo(IKsControl* ksControl,
                                 DWORD nodeId,
                                 REFGUID extensionPropertySet,
                                 GUID* extensionGuid,
                                 BYTE* controlCount)
{
    if (ksControl == nullptr || extensionGuid == nullptr || controlCount == nullptr)
    {
        return E_POINTER;
    }

    KSP_NODE property = {};
    property.Property.Set = extensionPropertySet;
    property.Property.Id = KSPROPERTY_EXTENSION_UNIT_INFO;
    property.Property.Flags = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_TOPOLOGY;
    property.NodeId = nodeId;

    ULONG bytesReturned = 0;
    HRESULT hr = ksControl->KsProperty(reinterpret_cast<PKSPROPERTY>(&property),
                                       sizeof(property),
                                       nullptr,
                                       0,
                                       &bytesReturned);
    if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_MORE_DATA))
    {
        return hr;
    }

    if (bytesReturned < sizeof(GUID) + sizeof(BYTE))
    {
        return E_FAIL;
    }

    std::vector<BYTE> buffer(bytesReturned);
    hr = ksControl->KsProperty(reinterpret_cast<PKSPROPERTY>(&property),
                               sizeof(property),
                               buffer.data(),
                               static_cast<ULONG>(buffer.size()),
                               &bytesReturned);
    if (FAILED(hr))
    {
        return hr;
    }

    if (bytesReturned < sizeof(GUID) + sizeof(BYTE))
    {
        return E_FAIL;
    }

    std::memcpy(extensionGuid, buffer.data(), sizeof(GUID));
    *controlCount = buffer[sizeof(GUID)];
    return S_OK;
}

HRESULT WriteVendorValue(IKsControl* ksControl,
                         DWORD nodeId,
                         REFGUID propertySet,
                         ULONG propertyId,
                         ULONG valueSize,
                         int32_t value)
{
    if (ksControl == nullptr)
    {
        return E_POINTER;
    }

    if (valueSize == 0 || valueSize > sizeof(unsigned long))
    {
        return E_INVALIDARG;
    }

    KSP_NODE property = {};
    property.Property.Set = propertySet;
    property.Property.Id = propertyId;
    property.Property.Flags = KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_TOPOLOGY;
    property.NodeId = nodeId;

    int32_t rawValue = value;
    switch (valueSize)
    {
    case 1:
    {
        uint8_t rawByte = static_cast<uint8_t>(std::clamp(value, 0, 255));
        ULONG bytesReturned = 0;
        return ksControl->KsProperty(reinterpret_cast<PKSPROPERTY>(&property),
                                     sizeof(property),
                                     &rawByte,
                                     valueSize,
                                     &bytesReturned);
    }
    case 4:
        break;
    default:
        return E_INVALIDARG;
    }

    ULONG bytesReturned = 0;
    return ksControl->KsProperty(reinterpret_cast<PKSPROPERTY>(&property),
                                 sizeof(property),
                                 &rawValue,
                                 valueSize,
                                 &bytesReturned);
}

void AddCandidateGuid(std::vector<GUID>* guids, REFGUID candidate)
{
    if (guids == nullptr || candidate == GUID_NULL)
    {
        return;
    }

    for (const GUID& existing : *guids)
    {
        if (InlineIsEqualGUID(existing, candidate))
        {
            return;
        }
    }

    guids->push_back(candidate);
}

ULONG VendorValueSizeForPropertyId(ULONG propertyId)
{
    if (propertyId == 2 || propertyId == 4)
    {
        return sizeof(uint8_t);
    }

    return sizeof(int32_t);
}

struct VendorExtensionUnitInfo
{
    bool found = false;
    DWORD nodeId = 0;
    GUID propertySet = GUID_NULL;
    BYTE controlCount = 0;
    HRESULT status = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    std::wstring nodeName;
    std::wstring nodeTypeText;
};

HRESULT FindVendorExtensionUnit(IKsTopologyInfo* topology, VendorExtensionUnitInfo* info)
{
    if (info == nullptr)
    {
        return E_POINTER;
    }

    *info = {};

    if (topology == nullptr)
    {
        info->status = E_NOINTERFACE;
        return S_OK;
    }

    DWORD nodeCount = 0;
    HRESULT hr = topology->get_NumNodes(&nodeCount);
    if (FAILED(hr))
    {
        info->status = hr;
        return S_OK;
    }

    HRESULT lastFailure = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    const GUID preferredExtensionGuidRaw = GuidFromRawBytes(kPreferredVendorExtensionUnitBytes);
    const GUID preferredExtensionGuidCanonical = GuidFromCanonicalByteSequence(kPreferredVendorExtensionUnitBytes);

    for (DWORD nodeId = 0; nodeId < nodeCount; ++nodeId)
    {
        GUID nodeType = GUID_NULL;
        hr = topology->get_NodeType(nodeId, &nodeType);
        if (FAILED(hr))
        {
            lastFailure = hr;
            continue;
        }

        if (!InlineIsEqualGUID(nodeType, KSNODETYPE_DEV_SPECIFIC))
        {
            continue;
        }

        std::wstring nodeName;
        ReadNodeName(topology, nodeId, &nodeName);

        ComPtr<IKsControl> ksControl;
        hr = topology->CreateNodeInstance(nodeId,
                                          __uuidof(IKsControl),
                                          reinterpret_cast<void**>(ksControl.GetAddressOf()));
        if (FAILED(hr))
        {
            lastFailure = hr;
            continue;
        }

        std::vector<GUID> propertySets;
        AddCandidateGuid(&propertySets, preferredExtensionGuidRaw);
        AddCandidateGuid(&propertySets, preferredExtensionGuidCanonical);

        GUID discoveredExtensionGuid = GUID_NULL;
        BYTE discoveredControlCount = 0;
        hr = TryReadExtensionUnitInfo(ksControl.Get(),
                                      nodeId,
                                      preferredExtensionGuidRaw,
                                      &discoveredExtensionGuid,
                                      &discoveredControlCount);
        if (SUCCEEDED(hr))
        {
            AddCandidateGuid(&propertySets, discoveredExtensionGuid);
        }
        else
        {
            lastFailure = hr;
        }

        if (discoveredControlCount == 0)
        {
            hr = TryReadExtensionUnitInfo(ksControl.Get(),
                                          nodeId,
                                          preferredExtensionGuidCanonical,
                                          &discoveredExtensionGuid,
                                          &discoveredControlCount);
            if (SUCCEEDED(hr))
            {
                AddCandidateGuid(&propertySets, discoveredExtensionGuid);
            }
            else
            {
                lastFailure = hr;
            }
        }

        for (const GUID& propertySet : propertySets)
        {
            const ULONG maxPropertyId = std::max<ULONG>(static_cast<ULONG>(kVendorControlCount),
                                                        discoveredControlCount != 0 ? static_cast<ULONG>(discoveredControlCount) : 1UL);
            for (ULONG propertyId = 1; propertyId <= maxPropertyId; ++propertyId)
            {
                int32_t currentValue = 0;
                hr = TryReadVendorValue(ksControl.Get(),
                                        nodeId,
                                        propertySet,
                                        propertyId,
                                        sizeof(currentValue),
                                        &currentValue);
                if (FAILED(hr))
                {
                    lastFailure = hr;
                    continue;
                }

                info->found = true;
                info->nodeId = nodeId;
                info->propertySet = propertySet;
                info->controlCount = discoveredControlCount;
                info->status = S_OK;
                info->nodeTypeText = GuidToString(nodeType);
                info->nodeName = nodeName;
                return S_OK;
            }
        }
    }

    info->status = lastFailure;
    return S_OK;
}

HRESULT ReadVendorControls(IKsTopologyInfo* topology,
                           std::array<VendorControlInfo, kVendorControlCount>* infos)
{
    if (infos == nullptr)
    {
        return E_POINTER;
    }

    *infos = {};

    VendorExtensionUnitInfo extensionInfo;
    HRESULT hr = FindVendorExtensionUnit(topology, &extensionInfo);
    if (FAILED(hr))
    {
        return hr;
    }

    if (!extensionInfo.found)
    {
        for (size_t i = 0; i < infos->size(); ++i)
        {
            VendorControlInfo& info = (*infos)[i];
            info.propertyId = static_cast<ULONG>(i + 1);
            info.valueSize = VendorValueSizeForPropertyId(info.propertyId);
            info.status = extensionInfo.status;
        }
        return S_OK;
    }

    ComPtr<IKsControl> ksControl;
    hr = topology->CreateNodeInstance(extensionInfo.nodeId,
                                      __uuidof(IKsControl),
                                      reinterpret_cast<void**>(ksControl.GetAddressOf()));
    if (FAILED(hr))
    {
        for (size_t i = 0; i < infos->size(); ++i)
        {
            VendorControlInfo& info = (*infos)[i];
            info.nodeId = extensionInfo.nodeId;
            info.propertySet = extensionInfo.propertySet;
            info.propertyId = static_cast<ULONG>(i + 1);
            info.valueSize = VendorValueSizeForPropertyId(info.propertyId);
            info.status = hr;
            info.nodeName = extensionInfo.nodeName;
            info.nodeTypeText = extensionInfo.nodeTypeText;
        }
        return S_OK;
    }

    for (size_t i = 0; i < infos->size(); ++i)
    {
        VendorControlInfo& info = (*infos)[i];
        info.nodeId = extensionInfo.nodeId;
        info.propertySet = extensionInfo.propertySet;
        info.propertyId = static_cast<ULONG>(i + 1);
        info.valueSize = VendorValueSizeForPropertyId(info.propertyId);
        info.nodeName = extensionInfo.nodeName;
        info.nodeTypeText = extensionInfo.nodeTypeText;

        int32_t currentValue = 0;
        hr = TryReadVendorValue(ksControl.Get(),
                                extensionInfo.nodeId,
                                extensionInfo.propertySet,
                                info.propertyId,
                                info.valueSize,
                                &currentValue);
        if (FAILED(hr))
        {
            info.status = hr;
            continue;
        }

        info.available = true;
        info.currentValue = currentValue;
        info.status = S_OK;
    }

    return S_OK;
}
} // namespace

HRESULT App::ReadDeviceControls(const DeviceInfo& device, DeviceControlInfo* controls)
{
    if (controls == nullptr)
    {
        return E_POINTER;
    }

    *controls = {};

    DeviceControlInterfaces interfaces;
    HRESULT hr = OpenDeviceControlInterfaces(device, &interfaces);
    if (FAILED(hr))
    {
        return hr;
    }

    const HRESULT brightnessHr = ReadVideoProcAmpControl(interfaces.videoProcAmp.Get(),
                                                         VideoProcAmp_Brightness,
                                                         &controls->brightness);
    const HRESULT exposureHr = ReadCameraControl(interfaces.cameraControl.Get(),
                                                 CameraControl_Exposure,
                                                 &controls->exposure);
    const HRESULT vendorHr = ReadVendorControls(interfaces.topology.Get(), &controls->vendorControls);

    // Shutting down the activated source while preview is running tears down the live stream.
    CloseDeviceControlInterfaces(device, &interfaces, m_previewEngine == nullptr);

    if (FAILED(brightnessHr))
    {
        return brightnessHr;
    }
    if (FAILED(exposureHr))
    {
        return exposureHr;
    }
    if (FAILED(vendorHr))
    {
        return vendorHr;
    }

    return S_OK;
}

HRESULT App::ApplyDeviceControls(const DeviceInfo& device,
                                 const DeviceControlInfo& controls,
                                 bool setBrightness,
                                 bool setExposure,
                                 const std::array<bool, kVendorControlCount>& setVendorControls)
{
    DeviceControlInterfaces interfaces;
    HRESULT hr = OpenDeviceControlInterfaces(device, &interfaces);
    if (FAILED(hr))
    {
        return hr;
    }

    const bool shutdownSource = (m_previewEngine == nullptr);

    if (setBrightness)
    {
        if (interfaces.videoProcAmp == nullptr)
        {
            CloseDeviceControlInterfaces(device, &interfaces, shutdownSource);
            return E_NOINTERFACE;
        }

        hr = interfaces.videoProcAmp->Set(VideoProcAmp_Brightness,
                                          controls.brightness.currentValue,
                                          VideoProcAmp_Flags_Manual);
        if (FAILED(hr))
        {
            CloseDeviceControlInterfaces(device, &interfaces, shutdownSource);
            return hr;
        }
    }

    if (setExposure)
    {
        if (interfaces.cameraControl == nullptr)
        {
            CloseDeviceControlInterfaces(device, &interfaces, shutdownSource);
            return E_NOINTERFACE;
        }

        hr = interfaces.cameraControl->Set(CameraControl_Exposure,
                                           controls.exposure.currentValue,
                                           controls.exposure.isAuto ? CameraControl_Flags_Auto : CameraControl_Flags_Manual);
        if (FAILED(hr))
        {
            CloseDeviceControlInterfaces(device, &interfaces, shutdownSource);
            return hr;
        }
    }

    ComPtr<IKsControl> vendorKsControl;
    DWORD vendorNodeId = 0;
    bool vendorNodeOpen = false;

    for (size_t i = 0; i < setVendorControls.size(); ++i)
    {
        if (!setVendorControls[i])
        {
            continue;
        }

        const VendorControlInfo& vendor = controls.vendorControls[i];
        if (!vendor.available)
        {
            CloseDeviceControlInterfaces(device, &interfaces, shutdownSource);
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        }

        if (interfaces.topology == nullptr)
        {
            CloseDeviceControlInterfaces(device, &interfaces, shutdownSource);
            return E_NOINTERFACE;
        }

        if (!vendorNodeOpen || vendor.nodeId != vendorNodeId)
        {
            vendorKsControl.Reset();
            hr = interfaces.topology->CreateNodeInstance(vendor.nodeId,
                                                         __uuidof(IKsControl),
                                                         reinterpret_cast<void**>(vendorKsControl.GetAddressOf()));
            if (FAILED(hr))
            {
                CloseDeviceControlInterfaces(device, &interfaces, shutdownSource);
                return hr;
            }

            vendorNodeId = vendor.nodeId;
            vendorNodeOpen = true;
        }

        hr = WriteVendorValue(vendorKsControl.Get(),
                              vendor.nodeId,
                              vendor.propertySet,
                              vendor.propertyId,
                              vendor.valueSize,
                              vendor.currentValue);
        if (FAILED(hr))
        {
            CloseDeviceControlInterfaces(device, &interfaces, shutdownSource);
            return hr;
        }
    }

    CloseDeviceControlInterfaces(device, &interfaces, shutdownSource);
    return S_OK;
}
} // namespace stillcapture
