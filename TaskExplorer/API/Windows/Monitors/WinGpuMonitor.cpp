/*
 * System Informer Extended Tools -
 *   qt port of gpumon.c
 *
 * Copyright (C) 2011-2015 wj32
 * Copyright (C) 2016-2022 dmex
 * Copyright (C) 2019-2022 David Xanatos
 *
 * This file is part of Task Explorer and contains System Informer code.
 *
 */

#include "stdafx.h"
#include "WinGpuMonitor.h"
#include "../ProcessHacker.h"
#include "../ProcessHacker/GpuCounters.h"
#include "../WinProcess.h"
#include "../WindowsAPI.h"
#include "../../../../MiscHelpers/Common/Settings.h"

 // d3dkmddi requires the WDK (dmex)
#if defined(NTDDI_WIN10_CO) && (NTDDI_VERSION >= NTDDI_WIN10_CO)
#ifdef __has_include
#if __has_include (<dxmini.h>) && \
__has_include (<d3dkmddi.h>) && \
__has_include (<d3dkmthk.h>)
#include <dxmini.h>
#include <d3dkmddi.h>
#include <d3dkmthk.h>
#else
#include "d3dkmt/d3dkmthk.h"
#endif
#else
#include "d3dkmt/d3dkmthk.h"
#endif
#else
#include "d3dkmt/d3dkmthk.h"
#endif

/*typedef struct _D3DKMT_QUERYSTATISTICS_SEGMENT_INFORMATION_V1
{
    ULONG CommitLimit;
    ULONG BytesCommitted;
    ULONG BytesResident;
    D3DKMT_QUERYSTATISTICS_MEMORY Memory;
    ULONG Aperture; // boolean
    ULONGLONG TotalBytesEvictedByPriority[D3DKMT_MaxAllocationPriorityClass];
    ULONG64 SystemMemoryEndAddress;
    struct
    {
        ULONG64 PreservedDuringStandby : 1;
        ULONG64 PreservedDuringHibernate : 1;
        ULONG64 PartiallyPreservedDuringHibernate : 1;
        ULONG64 Reserved : 61;
    } PowerFlags;
    ULONG64 Reserved[7];
} D3DKMT_QUERYSTATISTICS_SEGMENT_INFORMATION_V1, * PD3DKMT_QUERYSTATISTICS_SEGMENT_INFORMATION_V1;*/

#define D3D11_NO_HELPERS
#include <d3d11.h>

#include <cfgmgr32.h>
#include <ntddvdeo.h>

#define BYTES_NEEDED_FOR_BITS(Bits) ((((Bits) + sizeof(ULONG) * 8 - 1) / 8) & ~(SIZE_T)(sizeof(ULONG) - 1)) // divide round up

//
// Compute adapters announce themselves under their own interface class, not the
// display one. A neural processor has no display attached and so appears only
// here; ntddvdeo.h declares the display GUID but not this one.
//
// Defined rather than DEFINE_GUID'd: without INITGUID that macro only declares
// the symbol, leaving it for a GUID library to carry.
static const GUID ET_GUID_COMPUTE_DEVICE_ARRIVAL =
	{ 0x1024e4c9, 0x47c9, 0x48d3, { 0xb4, 0xa8, 0xf9, 0xdf, 0x78, 0x52, 0x3b, 0x53 } };

//
// The DXCore attributes a driver claims for its adapter, as GUID strings in the
// adapter's registry key. This is what tells a graphics adapter from a neural
// processor or a media accelerator - they are all WDDM adapters and all answer
// the same D3DKMT statistics queries - and is how the display stack itself
// (HardwareDevices!GraphicsQueryAdapterAttributes) decides.
//
static const GUID ET_DXCORE_ADAPTER_ATTRIBUTE_D3D11_GRAPHICS =
	{ 0x8c47866b, 0x7583, 0x450d, { 0xf0, 0xf0, 0x6b, 0xad, 0xa8, 0x95, 0xaf, 0x4b } };
static const GUID ET_DXCORE_ADAPTER_ATTRIBUTE_D3D12_GRAPHICS =
	{ 0x0c9ece4d, 0x2f6e, 0x4f01, { 0x8c, 0x96, 0xe8, 0x9e, 0x33, 0x1b, 0x47, 0xb1 } };
static const GUID ET_DXCORE_ADAPTER_ATTRIBUTE_D3D12_CORE_COMPUTE =
	{ 0x248e2800, 0xa793, 0x4724, { 0xab, 0xaa, 0x23, 0xa6, 0xde, 0x1b, 0xe0, 0x90 } };
static const GUID ET_DXCORE_HARDWARE_TYPE_ATTRIBUTE_GPU =
	{ 0xb69eb219, 0x3ded, 0x4464, { 0x97, 0x9f, 0xa0, 0x0b, 0xd4, 0x68, 0x70, 0x06 } };
static const GUID ET_DXCORE_HARDWARE_TYPE_ATTRIBUTE_COMPUTE_ACCELERATOR =
	{ 0xe0b195da, 0x58ef, 0x4a22, { 0x90, 0xf1, 0x1f, 0x28, 0x16, 0x9c, 0xab, 0x8d } };
static const GUID ET_DXCORE_HARDWARE_TYPE_ATTRIBUTE_NPU =
	{ 0xd46140c4, 0xadd7, 0x451b, { 0x9e, 0x56, 0x06, 0xfe, 0x8c, 0x3b, 0x58, 0xed } };
static const GUID ET_DXCORE_HARDWARE_TYPE_ATTRIBUTE_MEDIA_ACCELERATOR =
	{ 0x66bdb96a, 0x050b, 0x44c7, { 0xa4, 0xfd, 0xd1, 0x44, 0xce, 0x0a, 0xb4, 0x43 } };

//
// How many update cycles a neural processor keeps being read for after the last
// time anybody asked for its numbers. Long enough that a reader on a slower
// cadence than the collector does not keep switching it off and on.
//
#define ET_NPU_IDLE_CYCLES 10

struct SAdapterAttributes
{
	SAdapterAttributes()
	{
		Valid = false;
		TypeGpu = false;
		TypeComputeAccelerator = false;
		TypeNpu = false;
		TypeMediaAccelerator = false;
		D3D11Graphics = false;
		D3D12Graphics = false;
		D3D12CoreCompute = false;
	}

	//
	// False where the driver reports no attributes at all. Everything below is
	// then meaningless and the adapter has to be taken at face value - which,
	// for anything enumerated here, means treating it as a GPU.
	//
	bool Valid;

	bool TypeGpu;
	bool TypeComputeAccelerator;
	bool TypeNpu;
	bool TypeMediaAccelerator;

	bool D3D11Graphics;
	bool D3D12Graphics;
	bool D3D12CoreCompute;
};

struct SGpuAdapter
{
	SGpuAdapter()
	{
		SegmentCount = 0;
		NodeCount = 0;
		//FirstNodeIndex = 0;
	}

	LUID AdapterLuid;
	quint32 SegmentCount;
	quint32 NodeCount;
	//quint32 FirstNodeIndex;

	CGpuMonitor::SGpuInfo Info;

	RTL_BITMAP ApertureBitMap;
	QVector<ulong> ApertureBitMapBuffer;

	QVector<SDelta64> TotalTimeDeltas;
};

CWinGpuMonitor::CWinGpuMonitor(QObject *parent)
	: CGpuMonitor(parent)
{
	m_UseCounters = false;

	//m_GpuTotalNodeCount = 0;
	//m_GpuTotalSegmentCount = 0;
	//m_GpuNextNodeIndex = 0;

	//m_GpuDedicatedLimit = 0;
	//m_GpuDedicatedUsage = 0;
	//m_GpuSharedLimit = 0;
	//m_GpuSharedUsage = 0;

	//m_GpuNodeUsage = 0;

	m_ClockTotalRunningTimeFrequency = 0;

	//
	// Compute-only adapters are enumerated from Win10 22H2 on; before that the
	// display stack does not report them and there is nothing to read.
	//
	m_NpuSupported = WindowsVersion >= WINDOWS_10_22H2;
	m_NpuPresent = false;
	m_NpuEnabled = false;

	//
	// Starts idle, so the first enumeration finds out whether there is an NPU
	// without taking on the cost of watching it. Asking for the list is what
	// starts that - see GetAllNpuList.
	//
	m_NpuUseCounter = ET_NPU_IDLE_CYCLES + 1;

    EtPerfCounterInitialization();
}

CWinGpuMonitor::~CWinGpuMonitor()
{
	foreach(SGpuAdapter* adapter, m_GpuAdapterList)
		delete adapter;
	m_GpuAdapterList.clear();
}

bool CWinGpuMonitor::Init()
{
	if (!UpdateAdapters())
		return false;

	return true;
}

QString CWinGpuMonitor::QueryDeviceProperty(/*DEVINST*/quint32 DeviceHandle, const /*DEVPROPKEY*/struct _DEVPROPKEY *DeviceProperty)
{
    CONFIGRET result;
    PBYTE buffer;
    ULONG bufferSize;
    DEVPROPTYPE propertyType;

    bufferSize = 0x80;
    buffer = (PBYTE)PhAllocate(bufferSize);
    propertyType = DEVPROP_TYPE_EMPTY;

    if ((result = CM_Get_DevNode_Property(
        DeviceHandle,
        DeviceProperty,
        &propertyType,
        buffer,
        &bufferSize,
        0
        )) == CR_BUFFER_SMALL)
    {
        PhFree(buffer);
        buffer = (PBYTE)PhAllocate(bufferSize);

        result = CM_Get_DevNode_Property(
            DeviceHandle,
            DeviceProperty,
            &propertyType,
            buffer,
            &bufferSize,
            0
            );
    }

    if (result != CR_SUCCESS)
    {
        PhFree(buffer);
        return QString();
    }

    switch (propertyType)
    {
    case DEVPROP_TYPE_STRING:
        {
            // bufferSize is a byte count that INCLUDES the terminating L'\0'.
            // Passing bufferSize/sizeof(wchar_t) as the length copied that null
            // into the string, which rendered as a stray glyph after the adapter
            // name (trimmed() strips whitespace, not embedded nulls). Drop the
            // terminator from the count.
            int wchars = (int)(bufferSize / sizeof(wchar_t));
            if (wchars > 0 && ((PWCHAR)buffer)[wchars - 1] == L'\0')
                wchars--;
            return QString::fromWCharArray((PWCHAR)buffer, wchars).trimmed();
        }
        break;
    case DEVPROP_TYPE_FILETIME:
        {
            LARGE_INTEGER FileTime;
			FileTime.HighPart = ((PFILETIME)buffer)->dwHighDateTime;
			FileTime.LowPart = ((PFILETIME)buffer)->dwLowDateTime;
            
			return QDateTime::fromSecsSinceEpoch(FILETIME2time(FileTime.QuadPart)).toString("dd.MM.yyyy hh:mm:ss");
        }
        break;
    case DEVPROP_TYPE_UINT32:
        {
			return QString::number(*(PULONG)buffer);
        }
        break;
    case DEVPROP_TYPE_UINT64:
        {
			return QString::number(*(PULONG64)buffer);
        }
        break;
    }
    PhFree(buffer);

    return QString();
}

QString CWinGpuMonitor::QueryDeviceRegistryProperty(
	/*DEVINST*/quint32 DeviceHandle, 
	quint32 DeviceProperty
    )
{
    CONFIGRET result;
    
    ULONG bufferSize = 0x80;
    PPH_STRING string = PhCreateStringEx(NULL, bufferSize);

	DEVPROPTYPE devicePropertyType;
    if ((result = CM_Get_DevNode_Registry_Property(
        DeviceHandle,
        DeviceProperty,
        &devicePropertyType,
        (PBYTE)string->Buffer,
        &bufferSize,
        0
        )) == CR_BUFFER_SMALL)
    {
        PhDereferenceObject(string);
        string = PhCreateStringEx(NULL, bufferSize);

        result = CM_Get_DevNode_Registry_Property(
            DeviceHandle,
            DeviceProperty,
            &devicePropertyType,
            (PBYTE)string->Buffer,
            &bufferSize,
            0
            );
    }

	QString Str = CastPhString(string).trimmed();
	if (result != CR_SUCCESS)
		return QString();
	return Str;
}

quint64 CWinGpuMonitor::QueryGpuInstalledMemory(
	/*DEVINST*/quint32 DeviceHandle
    )
{
    ULONG64 installedMemory = ULLONG_MAX;
    HKEY keyHandle;

    if (CM_Open_DevInst_Key(
        DeviceHandle,
        KEY_READ,
        0,
        RegDisposition_OpenExisting,
        &keyHandle,
        CM_REGISTRY_SOFTWARE
        ) == CR_SUCCESS)
    {
        installedMemory = PhQueryRegistryUlong64Z(keyHandle, L"HardwareInformation.qwMemorySize");

        if (installedMemory == ULLONG_MAX)
            installedMemory = PhQueryRegistryUlongZ(keyHandle, L"HardwareInformation.MemorySize");

        if (installedMemory == ULONG_MAX) // HACK
            installedMemory = ULLONG_MAX;

        // Intel GPU devices incorrectly create the key with type REG_BINARY.
        if (installedMemory == ULLONG_MAX)
        {
            PH_STRINGREF valueName;
            PKEY_VALUE_PARTIAL_INFORMATION buffer;

            PhInitializeStringRef(&valueName, L"HardwareInformation.MemorySize");

            if (NT_SUCCESS(PhQueryValueKey(keyHandle, &valueName, KeyValuePartialInformation, (PVOID*)&buffer)))
            {
                if (buffer->Type == REG_BINARY)
                {
                    if (buffer->DataLength == sizeof(ULONG))
                        installedMemory = *(PULONG)buffer->Data;
                }

                PhFree(buffer);
            }
        }

        NtClose(keyHandle);
    }

    return installedMemory;
}

bool CWinGpuMonitor::QueryDeviceProperties(
    _In_ const wchar_t* DeviceInterface, 
    _Out_opt_ QString* Description, 
    _Out_opt_ QString* DriverDate, 
    _Out_opt_ QString* DriverVersion, 
    _Out_opt_ QString* LocationInfo, 
    _Out_opt_ quint64* InstalledMemory
    )
{
    DEVPROPTYPE devicePropertyType;
    DEVINST deviceInstanceHandle;
    ULONG deviceInstanceIdLength = MAX_DEVICE_ID_LEN;
    WCHAR deviceInstanceId[MAX_DEVICE_ID_LEN];

    if (CM_Get_Device_Interface_Property(
        DeviceInterface,
        &DEVPKEY_Device_InstanceId,
        &devicePropertyType,
        (PBYTE)deviceInstanceId,
        &deviceInstanceIdLength,
        0
        ) != CR_SUCCESS)
    {
        return FALSE;
    }

    if (CM_Locate_DevNode(
        &deviceInstanceHandle,
        deviceInstanceId,
        CM_LOCATE_DEVNODE_NORMAL
        ) != CR_SUCCESS)
    {
        return false;
    }

    if (Description)
        *Description = QueryDeviceProperty(deviceInstanceHandle, &DEVPKEY_Device_DeviceDesc); // DEVPKEY_Device_Manufacturer
    if (DriverDate)
        *DriverDate = QueryDeviceProperty(deviceInstanceHandle, &DEVPKEY_Device_DriverDate);
    if (DriverVersion)
        *DriverVersion = QueryDeviceProperty(deviceInstanceHandle, &DEVPKEY_Device_DriverVersion);
    if (LocationInfo)
        *LocationInfo = QueryDeviceProperty(deviceInstanceHandle, &DEVPKEY_Device_LocationInfo);
    if (InstalledMemory)
        *InstalledMemory = QueryGpuInstalledMemory(deviceInstanceHandle);
    // EtpQueryDeviceProperty(deviceInstanceHandle, &DEVPKEY_Device_Manufacturer);

    // Undocumented device properties (Win10 only)
    //DEFINE_DEVPROPKEY(DEVPKEY_Gpu_Luid, 0x60b193cb, 0x5276, 0x4d0f, 0x96, 0xfc, 0xf1, 0x73, 0xab, 0xad, 0x3e, 0xc6, 2); // DEVPROP_TYPE_UINT64
    //DEFINE_DEVPROPKEY(DEVPKEY_Gpu_PhysicalAdapterIndex, 0x60b193cb, 0x5276, 0x4d0f, 0x96, 0xfc, 0xf1, 0x73, 0xab, 0xad, 0x3e, 0xc6, 3); // DEVPROP_TYPE_UINT32

    return true;
}

//
// The engine types CGpuMonitor names are the display kernel's own.
//
static_assert(CGpuMonitor::eEngineOther           == DXGK_ENGINE_TYPE_OTHER,            "engine other");
static_assert(CGpuMonitor::eEngine3D              == DXGK_ENGINE_TYPE_3D,               "engine 3d");
static_assert(CGpuMonitor::eEngineVideoDecode     == DXGK_ENGINE_TYPE_VIDEO_DECODE,     "engine video decode");
static_assert(CGpuMonitor::eEngineVideoEncode     == DXGK_ENGINE_TYPE_VIDEO_ENCODE,     "engine video encode");
static_assert(CGpuMonitor::eEngineVideoProcessing == DXGK_ENGINE_TYPE_VIDEO_PROCESSING, "engine video processing");
static_assert(CGpuMonitor::eEngineSceneAssembly   == DXGK_ENGINE_TYPE_SCENE_ASSEMBLY,   "engine scene assembly");
static_assert(CGpuMonitor::eEngineCopy            == DXGK_ENGINE_TYPE_COPY,             "engine copy");
static_assert(CGpuMonitor::eEngineOverlay         == DXGK_ENGINE_TYPE_OVERLAY,          "engine overlay");
static_assert(CGpuMonitor::eEngineCrypto          == DXGK_ENGINE_TYPE_CRYPTO,           "engine crypto");
//
// DXGK_ENGINE_TYPE_VIDEO_CODEC (9) postdates the d3dkmdt.h bundled here, so
// there is nothing to assert eEngineVideoCodec against. The value is fixed by
// the display kernel either way.
//

D3D_FEATURE_LEVEL EtQueryAdapterFeatureLevel(
    _In_ LUID AdapterLuid
    )
{
    static PH_INITONCE initOnce = PH_INITONCE_INIT;
    static PFN_D3D11_CREATE_DEVICE D3D11CreateDevice_I = NULL;
    static HRESULT (WINAPI *CreateDXGIFactory1_I)(_In_ REFIID riid, _Out_ PVOID *ppFactory) = NULL;
    D3D_FEATURE_LEVEL d3dFeatureLevelResult = (D3D_FEATURE_LEVEL)0;
    IDXGIFactory1 *dxgiFactory;
    IDXGIAdapter* dxgiAdapter;

    if (PhBeginInitOnce(&initOnce))
    {
        PVOID dxgi;
        PVOID d3d11;

        if (dxgi = PhLoadLibrary(L"dxgi.dll"))
        {
            CreateDXGIFactory1_I = (HRESULT(WINAPI*)(_In_ REFIID riid, _Out_ PVOID * ppFactory))PhGetProcedureAddress(dxgi, "CreateDXGIFactory1", 0);
        }

        if (d3d11 = PhLoadLibrary(L"d3d11.dll"))
        {
            D3D11CreateDevice_I = (PFN_D3D11_CREATE_DEVICE)PhGetProcedureAddress(d3d11, "D3D11CreateDevice", 0);
        }

        PhEndInitOnce(&initOnce);
    }

    if (!CreateDXGIFactory1_I || !SUCCEEDED(CreateDXGIFactory1_I(*(_GUID*)&IID_IDXGIFactory1, (PVOID*)&dxgiFactory)))
        return d3dFeatureLevelResult;

    for (UINT i = 0; i < 25; i++)
    {
        DXGI_ADAPTER_DESC dxgiAdapterDescription;

        if (!SUCCEEDED(IDXGIFactory1_EnumAdapters(dxgiFactory, i, &dxgiAdapter)))
            break;

        if (SUCCEEDED(IDXGIAdapter_GetDesc(dxgiAdapter, &dxgiAdapterDescription)))
        {
            if (RtlIsEqualLuid(&dxgiAdapterDescription.AdapterLuid, &AdapterLuid))
            {
                D3D_FEATURE_LEVEL d3dFeatureLevel[] =
                {
                    D3D_FEATURE_LEVEL_12_1,
                    D3D_FEATURE_LEVEL_12_0,
                    D3D_FEATURE_LEVEL_11_1,
                    D3D_FEATURE_LEVEL_11_0,
                    D3D_FEATURE_LEVEL_10_1,
                    D3D_FEATURE_LEVEL_10_0,
                    D3D_FEATURE_LEVEL_9_3,
                    D3D_FEATURE_LEVEL_9_2,
                    D3D_FEATURE_LEVEL_9_1
                };
                D3D_FEATURE_LEVEL d3ddeviceFeatureLevel;
                ID3D11Device* d3d11device;

                if (D3D11CreateDevice_I && SUCCEEDED(D3D11CreateDevice_I(
                    dxgiAdapter,
                    D3D_DRIVER_TYPE_UNKNOWN,
                    NULL,
                    0,
                    d3dFeatureLevel,
                    RTL_NUMBER_OF(d3dFeatureLevel),
                    D3D11_SDK_VERSION,
                    &d3d11device,
                    &d3ddeviceFeatureLevel,
                    NULL
                    )))
                {
                    d3dFeatureLevelResult = d3ddeviceFeatureLevel;
                    ID3D11Device_Release(d3d11device);
                    IDXGIAdapter_Release(dxgiAdapter);
                    break;
                }
            }
        }

        IDXGIAdapter_Release(dxgiAdapter);
    }

    IDXGIFactory1_Release(dxgiFactory);
    return d3dFeatureLevelResult;
}

NTSTATUS EtQueryAdapterInformation(_In_ D3DKMT_HANDLE AdapterHandle, _In_ KMTQUERYADAPTERINFOTYPE InformationClass,  _Out_writes_bytes_opt_(InformationLength) PVOID Information,  _In_ UINT32 InformationLength)
{
    D3DKMT_QUERYADAPTERINFO queryAdapterInfo;

    memset(&queryAdapterInfo, 0, sizeof(D3DKMT_QUERYADAPTERINFO));

    queryAdapterInfo.hAdapter = AdapterHandle;
    queryAdapterInfo.Type = InformationClass;
    queryAdapterInfo.pPrivateDriverData = Information;
    queryAdapterInfo.PrivateDriverDataSize = InformationLength;

    return D3DKMTQueryAdapterInfo(&queryAdapterInfo);
}

BOOLEAN EtpIsGpuSoftwareDevice(_In_ D3DKMT_HANDLE AdapterHandle)
{
    D3DKMT_ADAPTERTYPE adapterType;

    memset(&adapterType, 0, sizeof(D3DKMT_ADAPTERTYPE));

    if (NT_SUCCESS(EtQueryAdapterInformation(AdapterHandle, KMTQAITYPE_ADAPTERTYPE, &adapterType, sizeof(D3DKMT_ADAPTERTYPE))))
    {
        if (adapterType.SoftwareDevice) // adapterType.HybridIntegrated
        {
            return TRUE;
        }
    }

    return FALSE;
}

NTSTATUS EtOpenAdapterFromDeviceName(_Out_ D3DKMT_HANDLE* AdapterHandle, _Out_opt_ LUID* AdapterLuid, _In_ const wchar_t* DeviceName)
{
    D3DKMT_OPENADAPTERFROMDEVICENAME openAdapterFromDeviceName;

    memset(&openAdapterFromDeviceName, 0, sizeof(D3DKMT_OPENADAPTERFROMDEVICENAME));
    openAdapterFromDeviceName.pDeviceName = (PWSTR)DeviceName;

    NTSTATUS status = D3DKMTOpenAdapterFromDeviceName(&openAdapterFromDeviceName);

    if (NT_SUCCESS(status))
    {
        *AdapterHandle = openAdapterFromDeviceName.hAdapter;
        if (AdapterLuid)
            *AdapterLuid = openAdapterFromDeviceName.AdapterLuid;
    }

    return status;
}

//
// Reads one multi-string value out of an adapter's registry key through the
// display kernel, which is the only way to reach it: the key lives under the
// driver's own store and is not addressable by path.
//
static D3DDDI_QUERYREGISTRY_INFO* EtpQueryAdapterProperty(_In_ D3DKMT_HANDLE AdapterHandle, _In_ const wchar_t* PropertyName)
{
    ULONG queryBufferLength = FIELD_OFFSET(D3DDDI_QUERYREGISTRY_INFO, OutputString[MAX_PATH]);
    D3DDDI_QUERYREGISTRY_INFO* queryBuffer = (D3DDDI_QUERYREGISTRY_INFO*)PhAllocateZero(queryBufferLength);

    queryBuffer->QueryType = D3DDDI_QUERYREGISTRY_ADAPTERKEY;
    queryBuffer->QueryFlags.TranslatePath = 1;
    queryBuffer->ValueType = REG_MULTI_SZ;

    // The buffer is zeroed, so a copy that stops short of the last cell is
    // still terminated.
    SIZE_T nameLength = wcslen(PropertyName) * sizeof(WCHAR);
    if (nameLength > sizeof(queryBuffer->ValueName) - sizeof(WCHAR))
        nameLength = sizeof(queryBuffer->ValueName) - sizeof(WCHAR);
    memcpy(queryBuffer->ValueName, PropertyName, nameLength);

    if (!NT_SUCCESS(EtQueryAdapterInformation(AdapterHandle, KMTQAITYPE_QUERYREGISTRY, queryBuffer, queryBufferLength)))
    {
        PhFree(queryBuffer);
        return NULL;
    }

    if (queryBuffer->Status == D3DDDI_QUERYREGISTRY_STATUS_BUFFER_OVERFLOW)
    {
        //
        // OutputValueSize is the size of the value alone, so the header has to
        // be added back on; asking for the bare value size again returns the
        // same overflow for ever.
        //
        queryBufferLength = FIELD_OFFSET(D3DDDI_QUERYREGISTRY_INFO, OutputString) + queryBuffer->OutputValueSize;
        queryBuffer = (D3DDDI_QUERYREGISTRY_INFO*)PhReAllocate(queryBuffer, queryBufferLength);

        if (!NT_SUCCESS(EtQueryAdapterInformation(AdapterHandle, KMTQAITYPE_QUERYREGISTRY, queryBuffer, queryBufferLength)))
        {
            PhFree(queryBuffer);
            return NULL;
        }
    }

    if (queryBuffer->Status != D3DDDI_QUERYREGISTRY_STATUS_SUCCESS)
    {
        PhFree(queryBuffer);
        return NULL;
    }

    return queryBuffer;
}

//
// What the driver says the adapter is for.
//
// Port of ExtendedTools' EtQueryAdapterAttributes, itself a reimplementation of
// HardwareDevices!GraphicsQueryAdapterAttributes. The value is a multi-string
// of DXCore attribute GUIDs; older drivers spell the value name DXAttributes
// rather than DXCoreAttributes, and the oldest report neither.
//
static bool EtQueryAdapterAttributes(_In_ D3DKMT_HANDLE AdapterHandle, _Out_ SAdapterAttributes* Attributes)
{
    *Attributes = SAdapterAttributes();

    D3DDDI_QUERYREGISTRY_INFO* adapterAttributes = EtpQueryAdapterProperty(AdapterHandle, L"DXCoreAttributes");
    if (!adapterAttributes)
        adapterAttributes = EtpQueryAdapterProperty(AdapterHandle, L"DXAttributes");
    if (!adapterAttributes)
        return false;

    for (PWSTR attribute = adapterAttributes->OutputString; *attribute; attribute += PhCountStringZ(attribute) + 1)
    {
        GUID guid;
        UNICODE_STRING string;

        RtlInitUnicodeString(&string, attribute);

        if (!NT_SUCCESS(RtlGUIDFromString(&string, &guid)))
            break;

        if (IsEqualGUID(guid, ET_DXCORE_HARDWARE_TYPE_ATTRIBUTE_GPU))
            Attributes->TypeGpu = true;
        else if (IsEqualGUID(guid, ET_DXCORE_HARDWARE_TYPE_ATTRIBUTE_COMPUTE_ACCELERATOR))
            Attributes->TypeComputeAccelerator = true;
        else if (IsEqualGUID(guid, ET_DXCORE_HARDWARE_TYPE_ATTRIBUTE_NPU))
            Attributes->TypeNpu = true;
        else if (IsEqualGUID(guid, ET_DXCORE_HARDWARE_TYPE_ATTRIBUTE_MEDIA_ACCELERATOR))
            Attributes->TypeMediaAccelerator = true;
        else if (IsEqualGUID(guid, ET_DXCORE_ADAPTER_ATTRIBUTE_D3D11_GRAPHICS))
            Attributes->D3D11Graphics = true;
        else if (IsEqualGUID(guid, ET_DXCORE_ADAPTER_ATTRIBUTE_D3D12_GRAPHICS))
            Attributes->D3D12Graphics = true;
        else if (IsEqualGUID(guid, ET_DXCORE_ADAPTER_ATTRIBUTE_D3D12_CORE_COMPUTE))
            Attributes->D3D12CoreCompute = true;
    }

    PhFree(adapterAttributes);

    Attributes->Valid = true;
    return true;
}

BOOLEAN EtCloseAdapterHandle(_In_ D3DKMT_HANDLE AdapterHandle)
{
    D3DKMT_CLOSEADAPTER closeAdapter;

    memset(&closeAdapter, 0, sizeof(D3DKMT_CLOSEADAPTER));
    closeAdapter.hAdapter = AdapterHandle;

    return NT_SUCCESS(D3DKMTCloseAdapter(&closeAdapter));
}

D3DKMT_DRIVERVERSION EtpGetGpuWddmVersion(_In_ D3DKMT_HANDLE AdapterHandle)
{
    D3DKMT_DRIVERVERSION driverVersion;

    memset(&driverVersion, 0, sizeof(D3DKMT_DRIVERVERSION));

    if (NT_SUCCESS(EtQueryAdapterInformation(AdapterHandle, KMTQAITYPE_DRIVERVERSION, &driverVersion, sizeof(D3DKMT_ADAPTERTYPE))))
    {
        return driverVersion;
    }

    return KMT_DRIVERVERSION_WDDM_1_0;
}


//PETP_GPU_ADAPTER EtpAddDisplayAdapter(
//    _In_ PWSTR DeviceInterface,
//    _In_ D3DKMT_HANDLE AdapterHandle,
//    _In_ LUID AdapterLuid, 
//    _In_ ULONG NumberOfSegments, 
//    _In_ ULONG NumberOfNodes
//    )
SGpuAdapter* CWinGpuMonitor::AddDisplayAdapter(const wchar_t* DeviceInterface, /*D3DKMT_HANDLE*/quint32 AdapterHandle, /*LUID**/struct _LUID* pAdapterLuid, quint32 NumberOfSegments, quint32 NumberOfNodes, int DeviceType)
{
	SGpuAdapter* adapter = new SGpuAdapter();

    adapter->Info.DeviceInterface = QString::fromWCharArray(DeviceInterface);
    adapter->Info.DeviceType = DeviceType;
    adapter->AdapterLuid = *pAdapterLuid;
    adapter->NodeCount = NumberOfNodes;
    adapter->SegmentCount = NumberOfSegments;

	adapter->ApertureBitMapBuffer.fill(0, BYTES_NEEDED_FOR_BITS(NumberOfSegments) / sizeof(quint32));

	adapter->TotalTimeDeltas.resize(NumberOfNodes);

    RtlInitializeBitMap(&adapter->ApertureBitMap, adapter->ApertureBitMapBuffer.data(), NumberOfSegments);

    QString description;
    QString driverDate;
    QString driverVersion;
    QString locationInfo;
    ULONG64 installedMemory;
	if (QueryDeviceProperties(DeviceInterface, &description, &driverDate, &driverVersion, &locationInfo, &installedMemory))
	{
		adapter->Info.Description = description;
		adapter->Info.DriverDate = driverDate;
		adapter->Info.DriverVersion = driverVersion;
		adapter->Info.LocationInfo = locationInfo;
		adapter->Info.InstalledMemory = installedMemory;
	}

    D3DKMT_QUERY_DEVICE_IDS adapterDeviceId;
    memset(&adapterDeviceId, 0, sizeof(D3DKMT_QUERY_DEVICE_IDS));
	if (NT_SUCCESS(EtQueryAdapterInformation(AdapterHandle, KMTQAITYPE_PHYSICALADAPTERDEVICEIDS, &adapterDeviceId, sizeof(D3DKMT_QUERY_DEVICE_IDS))))
	{
		adapter->Info.VendorID = adapterDeviceId.DeviceIds.VendorID;
		adapter->Info.DeviceID = adapterDeviceId.DeviceIds.DeviceID;
	}

	/*D3DKMT_ADAPTER_PERFDATA adapterPerfData;
    memset(&adapterPerfData, 0, sizeof(D3DKMT_ADAPTER_PERFDATA));
	if (NT_SUCCESS(EtQueryAdapterInformation(AdapterHandle, KMTQAITYPE_ADAPTERPERFDATA, &adapterPerfData, sizeof(D3DKMT_ADAPTER_PERFDATA))))
	{
	}*/

    if (WindowsVersion >= WINDOWS_10_RS4) // Note: Changed to RS4 due to reports of BSODs on LTSB versions of RS3
    {
        for (ULONG i = 0; i < adapter->NodeCount; i++)
        {
            D3DKMT_NODEMETADATA metaDataInfo;

            memset(&metaDataInfo, 0, sizeof(D3DKMT_NODEMETADATA));
            metaDataInfo.NodeOrdinalAndAdapterIndex = MAKEWORD(i, 0);

            if (NT_SUCCESS(EtQueryAdapterInformation(
                AdapterHandle,
                KMTQAITYPE_NODEMETADATA,
                &metaDataInfo,
                sizeof(D3DKMT_NODEMETADATA)
                )))
            {
				adapter->Info.Nodes.append(SGpuNode(i, metaDataInfo.NodeData.EngineType, QString::fromWCharArray(metaDataInfo.NodeData.FriendlyName)));
            }
            else
            {
				adapter->Info.Nodes.append(SGpuNode(i));
            }
        }
    }
	else
	{
        for (ULONG i = 0; i < adapter->NodeCount; i++)
			adapter->Info.Nodes.append(SGpuNode(i));
	}

	return adapter;
}

//BOOLEAN EtpInitializeD3DStatistics(
//    VOID
//    )
bool CWinGpuMonitor::UpdateAdapters()
{
	//
	// What this pass is built for, remembered so UpdateGpuStats can tell when
	// it stops matching and the list wants rebuilding.
	//
	m_NpuEnabled = m_NpuSupported && m_NpuUseCounter <= ET_NPU_IDLE_CYCLES;

	//
	// Both interface classes, not just the display one.
	//
	// A compute-only adapter - which is what a neural processor is - announces
	// itself under the compute class alone, so enumerating displays missed it
	// outright. An adapter that is both appears in both lists, hence the
	// de-duplication by LUID below: the device interface paths differ, so the
	// adapter would otherwise be added twice and counted twice.
	//
	const GUID* InterfaceClasses[] = { &GUID_DISPLAY_DEVICE_ARRIVAL, &ET_GUID_COMPUTE_DEVICE_ARRIVAL };

	QMap<QString, SGpuAdapter*> OldAdapters = GetAdapterList();
	QVector<quint64> SeenAdapters;	// a handful of entries; not worth hashing
	bool Enumerated = false;
	int ProcessedCount = 0;

	//
	// Rediscovered every pass rather than latched - an NPU can be disabled in
	// the device manager - but only committed once the enumeration has actually
	// produced something, so a transient failure does not report the hardware
	// away.
	//
	bool NpuPresent = false;

	for (int Class = 0; Class < (int)RTL_NUMBER_OF(InterfaceClasses); Class++)
	{
		ULONG deviceInterfaceListLength = 0;

		if (CM_Get_Device_Interface_List_Size(
			&deviceInterfaceListLength,
			(PGUID)InterfaceClasses[Class],
			NULL,
			CM_GET_DEVICE_INTERFACE_LIST_PRESENT
			) != CR_SUCCESS)
		{
			continue;
		}

		PWSTR deviceInterfaceList = (PWSTR)PhAllocateZero(deviceInterfaceListLength * sizeof(WCHAR));

		if (CM_Get_Device_Interface_List(
			(PGUID)InterfaceClasses[Class],
			NULL,
			deviceInterfaceList,
			deviceInterfaceListLength,
			CM_GET_DEVICE_INTERFACE_LIST_PRESENT
			) != CR_SUCCESS)
		{
			PhFree(deviceInterfaceList);
			continue;
		}

		Enumerated = true;

		for (PWSTR deviceInterface = deviceInterfaceList; *deviceInterface; deviceInterface += PhCountStringZ(deviceInterface) + 1)
		{
			D3DKMT_HANDLE adapterHandle = 0;
			LUID adapterLuid;

			if (!NT_SUCCESS(EtOpenAdapterFromDeviceName(&adapterHandle, &adapterLuid, deviceInterface)))
				continue;

			const quint64 LuidKey = ((quint64)(ULONG)adapterLuid.HighPart << 32) | (ULONG)adapterLuid.LowPart;
			if (SeenAdapters.contains(LuidKey))
			{
				EtCloseAdapterHandle(adapterHandle);
				continue;
			}
			SeenAdapters.append(LuidKey);

			//
			// Software adapters are dropped, but only once something real has
			// been found: the Microsoft Basic Render Driver is all a machine
			// without a display adapter has, and reporting nothing there is
			// worse than reporting it.
			//
			if (WindowsVersion >= WINDOWS_10_RS4 && ProcessedCount > 0) // Note: Changed to RS4 due to reports of BSODs on LTSB versions of RS3
			{
				if (EtpIsGpuSoftwareDevice(adapterHandle))
				{
					EtCloseAdapterHandle(adapterHandle);
					continue;
				}
			}

			//
			// Sort graphics adapters from the rest.
			//
			// Only an adapter positively identified as an accelerator and not
			// as anything graphical is taken out of the GPU list: drivers that
			// predate the hardware-type attributes - some AMD ones - advertise
			// D3D graphics without claiming the GPU type, and were being thrown
			// away by a test that asked for the type alone (System Informer
			// #2924).
			//
			SAdapterAttributes attributes;
			EtQueryAdapterAttributes(adapterHandle, &attributes);

			int DeviceType = eDeviceGpu;
			if (attributes.Valid &&
				!attributes.TypeGpu &&
				!attributes.TypeComputeAccelerator &&
				!attributes.D3D11Graphics &&
				!attributes.D3D12Graphics &&
				!attributes.D3D12CoreCompute &&
				(attributes.TypeNpu || attributes.TypeMediaAccelerator))
			{
				//
				// A media accelerator is neither a GPU nor an NPU and is never
				// monitored; an NPU is noted as present either way, because
				// that is what decides whether the GUI offers its plot at all.
				//
				if (attributes.TypeNpu)
					NpuPresent = true;

				if (!attributes.TypeNpu || !m_NpuEnabled)
				{
					EtCloseAdapterHandle(adapterHandle);
					continue;
				}

				DeviceType = eDeviceNpu;
			}

			QString DeviceInterface = QString::fromWCharArray(deviceInterface);

			SGpuAdapter* gpuAdapter = OldAdapters.take(DeviceInterface);
			if (gpuAdapter == NULL)
			{
				D3DKMT_QUERYSTATISTICS queryStatistics;
				memset(&queryStatistics, 0, sizeof(D3DKMT_QUERYSTATISTICS));

				queryStatistics.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
				queryStatistics.AdapterLuid = adapterLuid;
				if (NT_SUCCESS(D3DKMTQueryStatistics(&queryStatistics)))
				{
					QWriteLocker Locker(&m_StatsMutex);

					gpuAdapter = AddDisplayAdapter(deviceInterface, adapterHandle, &adapterLuid,
						queryStatistics.QueryResult.AdapterInformation.NbSegments, queryStatistics.QueryResult.AdapterInformation.NodeCount, DeviceType);

					m_GpuAdapterList.insert(gpuAdapter->Info.DeviceInterface, gpuAdapter);

					//
					if (WindowsVersion >= WINDOWS_10_RS4) // Note: Changed to RS4 due to reports of BSODs on LTSB versions of RS3
					{
						D3DKMT_SEGMENTSIZEINFO segmentInfo;
						memset(&segmentInfo, 0, sizeof(D3DKMT_SEGMENTSIZEINFO));
			            if (NT_SUCCESS(EtQueryAdapterInformation(
		    	            adapterHandle,
		        	        KMTQAITYPE_GETSEGMENTSIZE,
		            	    &segmentInfo,
		                	sizeof(D3DKMT_SEGMENTSIZEINFO)
			                )))
						{
							gpuAdapter->Info.Memory.DedicatedLimit += segmentInfo.DedicatedVideoMemorySize;
							gpuAdapter->Info.Memory.SharedLimit += segmentInfo.SharedSystemMemorySize;
						}

                        /*D3DKMT_ADAPTER_PERFDATACAPS perfCaps;
                        memset(&perfCaps, 0, sizeof(D3DKMT_ADAPTER_PERFDATACAPS));
            		    if (NT_SUCCESS(EtQueryAdapterInformation(
		                    adapterHandle,
        		            KMTQAITYPE_ADAPTERPERFDATA_CAPS,
                		    &perfCaps,
		                    sizeof(D3DKMT_ADAPTER_PERFDATACAPS)
        		            )))
                        {
                            EtGpuTemperatureLimit += max(perfCaps.TemperatureWarning, perfCaps.TemperatureMax);
                            EtGpuFanRpmLimit += perfCaps.MaxFanRPM;
                        }*/
					}
					//


					for (ULONG ii = 0; ii < gpuAdapter->SegmentCount; ii++)
					{
						memset(&queryStatistics, 0, sizeof(D3DKMT_QUERYSTATISTICS));
						queryStatistics.Type = D3DKMT_QUERYSTATISTICS_SEGMENT;
						queryStatistics.AdapterLuid = adapterLuid;
						queryStatistics.QuerySegment.SegmentId = ii;

						if (NT_SUCCESS(D3DKMTQueryStatistics(&queryStatistics)))
						{
							ULONG64 commitLimit;
							ULONG aperture;

							if (WindowsVersion >= WINDOWS_8)
							{
								commitLimit = queryStatistics.QueryResult.SegmentInformation.CommitLimit;
								aperture = queryStatistics.QueryResult.SegmentInformation.Aperture;
							}
							else
							{
	                            PD3DKMT_QUERYSTATISTICS_SEGMENT_INFORMATION_V1 segmentInfo;

	                            segmentInfo = (PD3DKMT_QUERYSTATISTICS_SEGMENT_INFORMATION_V1)&queryStatistics.QueryResult;
	                            commitLimit = segmentInfo->CommitLimit;
	                            aperture = segmentInfo->Aperture;
							}

							if (WindowsVersion < WINDOWS_10_RS4) // Note: Changed to RS4 due to reports of BSODs on LTSB versions of RS3
							{
								if (aperture)
									gpuAdapter->Info.Memory.SharedLimit += commitLimit;
								else
									gpuAdapter->Info.Memory.DedicatedLimit += commitLimit;
							}

							if (aperture)
								RtlSetBits(&gpuAdapter->ApertureBitMap, ii, 1);
						}
					}
				}
			}
			else if (gpuAdapter->Info.DeviceType != DeviceType)
			{
				//
				// A driver update can change what an adapter claims to be.
				//
				QWriteLocker Locker(&m_StatsMutex);
				gpuAdapter->Info.DeviceType = DeviceType;
			}

			EtCloseAdapterHandle(adapterHandle);

			ProcessedCount++;
		}

		PhFree(deviceInterfaceList);
	}

	if (!Enumerated)
		return false;

	m_NpuPresent = NpuPresent;

	//
	// Whatever is left in OldAdapters was not enumerated this time - the device
	// is gone, or NPU monitoring was just turned off.
	//
	{
		QWriteLocker Locker(&m_StatsMutex);
		foreach(const QString& DeviceInterface, OldAdapters.keys())
			delete m_GpuAdapterList.take(DeviceInterface);
	}

	return true;
}

//VOID EtpUpdateProcessSegmentInformation(
//    _In_ PET_PROCESS_BLOCK Block
//    )
void CWinGpuMonitor::UpdateProcessStats(const CProcessPtr& pProcess, quint64 elapsedTime)
{
	QSharedPointer<CWinProcess> pWinProcess = pProcess.staticCast<CWinProcess>();

    ULONG64 dedicatedUsage = 0;
    ULONG64 sharedUsage = 0;
	ULONG64 commitUsage = 0;

	QStringList CurrentAdapter;
	ULONG64 totalRunningTime = 0;

	if (pWinProcess->m_GpuUpdateCounter > 10)
		return; // if we did not use the GPU stats for 10 update cycles stop updating them untill thay are needed

	HANDLE QueryHandle = pWinProcess->GetQueryHandle();
	if (!QueryHandle)
		return;

	QReadLocker AdapterLocker(&m_StatsMutex);

	foreach(SGpuAdapter* gpuAdapter, m_GpuAdapterList)
	{
		//
		// Graphics adapters only. The per-process GPU columns say GPU, and a
		// process's time on a neural processor is not GPU time.
		//
		if (gpuAdapter->Info.DeviceType != eDeviceGpu)
			continue;

		for (ULONG j = 0; j < gpuAdapter->SegmentCount; j++)
		{
			D3DKMT_QUERYSTATISTICS queryStatistics;
			memset(&queryStatistics, 0, sizeof(D3DKMT_QUERYSTATISTICS));
			queryStatistics.Type = D3DKMT_QUERYSTATISTICS_PROCESS_SEGMENT;
			queryStatistics.AdapterLuid = gpuAdapter->AdapterLuid;
			queryStatistics.hProcess = QueryHandle;
			queryStatistics.QueryProcessSegment.SegmentId = j;

			if (NT_SUCCESS(D3DKMTQueryStatistics(&queryStatistics)))
			{
				ULONG64 bytesCommitted;

				if (WindowsVersion >= WINDOWS_8)
					bytesCommitted = queryStatistics.QueryResult.ProcessSegmentInformation.BytesCommitted;
				else
					bytesCommitted = (ULONG)queryStatistics.QueryResult.ProcessSegmentInformation.BytesCommitted;

				if (RtlCheckBit(&gpuAdapter->ApertureBitMap, j))
					sharedUsage += bytesCommitted;
				else
					dedicatedUsage += bytesCommitted;
			}
		}

		ULONG64 adapterRunningTime = 0;
		for (ULONG j = 0; j < gpuAdapter->NodeCount; j++)
		{
			D3DKMT_QUERYSTATISTICS queryStatistics;
			memset(&queryStatistics, 0, sizeof(D3DKMT_QUERYSTATISTICS));
			queryStatistics.Type = D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
			queryStatistics.AdapterLuid = gpuAdapter->AdapterLuid;
			queryStatistics.hProcess = QueryHandle;
			queryStatistics.QueryProcessNode.NodeId = j;

			if (NT_SUCCESS(D3DKMTQueryStatistics(&queryStatistics)))
			{
				//ULONG64 runningTime;
				//runningTime = queryStatistics.QueryResult.ProcessNodeInformation.RunningTime.QuadPart;
				//PhUpdateDelta(&Block->GpuTotalRunningTimeDelta[j], runningTime);

				adapterRunningTime += queryStatistics.QueryResult.ProcessNodeInformation.RunningTime.QuadPart;
				totalRunningTime += queryStatistics.QueryResult.ProcessNodeInformation.RunningTime.QuadPart;
				//totalContextSwitches += queryStatistics.QueryResult.ProcessNodeInformation.ContextSwitch;
			}
		}

		if (adapterRunningTime > 0)
			CurrentAdapter.append(gpuAdapter->Info.Description);

		/*D3DKMT_QUERYSTATISTICS queryStatistics;
		memset(&queryStatistics, 0, sizeof(D3DKMT_QUERYSTATISTICS));
		queryStatistics.Type = D3DKMT_QUERYSTATISTICS_PROCESS;
		queryStatistics.AdapterLuid = gpuAdapter->AdapterLuid;
		queryStatistics.ProcessHandle = QueryHandle;

		if (NT_SUCCESS(D3DKMTQueryStatistics(&queryStatistics)))
		{
			//commitUsage += queryStatistics.QueryResult.ProcessInformation.SystemMemory.BytesAllocated;
			Statistics->BytesAllocated += queryStatistics.QueryResult.ProcessInformation.SystemMemory.BytesAllocated;
			Statistics->BytesReserved += queryStatistics.QueryResult.ProcessInformation.SystemMemory.BytesReserved;
			Statistics->WriteCombinedBytesAllocated += queryStatistics.QueryResult.ProcessInformation.SystemMemory.WriteCombinedBytesAllocated;
			Statistics->WriteCombinedBytesReserved += queryStatistics.QueryResult.ProcessInformation.SystemMemory.WriteCombinedBytesReserved;
			Statistics->CachedBytesAllocated += queryStatistics.QueryResult.ProcessInformation.SystemMemory.CachedBytesAllocated;
			Statistics->CachedBytesReserved += queryStatistics.QueryResult.ProcessInformation.SystemMemory.CachedBytesReserved;
			Statistics->SectionBytesAllocated += queryStatistics.QueryResult.ProcessInformation.SystemMemory.SectionBytesAllocated;
			Statistics->SectionBytesReserved += queryStatistics.QueryResult.ProcessInformation.SystemMemory.SectionBytesReserved;
		}*/
	}

	QWriteLocker StatsLocker(&pWinProcess->m_StatsMutex);

	pWinProcess->m_GpuUpdateCounter++;

	pWinProcess->m_GpuStats.GpuDedicatedUsage = dedicatedUsage;
	pWinProcess->m_GpuStats.GpuSharedUsage = sharedUsage;

	pWinProcess->m_GpuStats.GpuTimeUsage.Delta.Update(totalRunningTime);
	pWinProcess->m_GpuStats.GpuTimeUsage.Calculate(elapsedTime);
	
	pWinProcess->m_GpuStats.GpuAdapter = CurrentAdapter.join(",");
}

//VOID EtpUpdateSystemSegmentInformation(
//    VOID
//    )
void CWinGpuMonitor::UpdateSystemStats()
{
    //ULONG64 dedicatedUsage = 0;
    //ULONG64 sharedUsage = 0;
    foreach(SGpuAdapter* gpuAdapter, m_GpuAdapterList)
	{
		ULONG64 dedicatedUsage = 0;
		ULONG64 sharedUsage = 0;

        for (ULONG j = 0; j < gpuAdapter->SegmentCount; j++)
        {
			D3DKMT_QUERYSTATISTICS queryStatistics;
            memset(&queryStatistics, 0, sizeof(D3DKMT_QUERYSTATISTICS));
            queryStatistics.Type = D3DKMT_QUERYSTATISTICS_SEGMENT;
            queryStatistics.AdapterLuid = gpuAdapter->AdapterLuid;
            queryStatistics.QuerySegment.SegmentId = j;

            if (NT_SUCCESS(D3DKMTQueryStatistics(&queryStatistics)))
            {
                ULONG64 bytesCommitted;

                if (WindowsVersion >= WINDOWS_8)
                    bytesCommitted = queryStatistics.QueryResult.SegmentInformation.BytesResident;
                else
                    bytesCommitted = (ULONG)queryStatistics.QueryResult.SegmentInformation.BytesResident;

                if (RtlCheckBit(&gpuAdapter->ApertureBitMap, j))
                    sharedUsage += bytesCommitted;
                else
                    dedicatedUsage += bytesCommitted;
            }
        }

		gpuAdapter->Info.Memory.DedicatedUsage = dedicatedUsage;
		gpuAdapter->Info.Memory.SharedUsage = sharedUsage;
    }

    //m_GpuDedicatedUsage = dedicatedUsage;
    //m_GpuSharedUsage = sharedUsage;

    foreach(SGpuAdapter* gpuAdapter, m_GpuAdapterList)
	{
        for (ULONG j = 0; j < gpuAdapter->NodeCount; j++)
        {
			D3DKMT_QUERYSTATISTICS queryStatistics;
            memset(&queryStatistics, 0, sizeof(D3DKMT_QUERYSTATISTICS));
            queryStatistics.Type = D3DKMT_QUERYSTATISTICS_NODE;
            queryStatistics.AdapterLuid = gpuAdapter->AdapterLuid;
            queryStatistics.QueryNode.NodeId = j;

            if (NT_SUCCESS(D3DKMTQueryStatistics(&queryStatistics)))
            {
                ULONG64 runningTime;
                //ULONG64 systemRunningTime;

                runningTime = queryStatistics.QueryResult.NodeInformation.GlobalInformation.RunningTime.QuadPart;
                //systemRunningTime = queryStatistics.QueryResult.NodeInformation.SystemInformation.RunningTime.QuadPart;

				gpuAdapter->TotalTimeDeltas[j].Update(runningTime);
            }
        }
    }

	LARGE_INTEGER performanceCounter, performanceFrequency;
    NtQueryPerformanceCounter(&performanceCounter, &performanceFrequency);
	m_ClockTotalRunningTimeDelta.Update(performanceCounter.QuadPart);
	m_ClockTotalRunningTimeFrequency = performanceFrequency.QuadPart;
}

//VOID NTAPI EtGpuProcessesUpdatedCallback(
//    _In_opt_ PVOID Parameter,
//    _In_opt_ PVOID Context
//    )
bool CWinGpuMonitor::UpdateGpuStats()
{
	//
	// Neural processors come and go from the adapter list as readers come and
	// go, so rebuild it as soon as what it holds stops matching what is wanted
	// rather than leaving that to the next hardware event.
	//
	// Counted up here and reset by the readers, so a plot being added starts
	// the collection and the plot going away stops it ET_NPU_IDLE_CYCLES later.
	//
	m_NpuUseCounter++;

	if (m_NpuEnabled != (m_NpuSupported && m_NpuUseCounter <= ET_NPU_IDLE_CYCLES))
		UpdateAdapters();

	// Update global statistics.
	QWriteLocker Locker(&m_StatsMutex);

    UpdateSystemStats();


    // Update global gpu usage. 
    // total GPU node elapsed time in micro-seconds
    double elapsedTime = (DOUBLE)(m_ClockTotalRunningTimeDelta.Delta * 10000000ULL / m_ClockTotalRunningTimeFrequency);

    if (1) {

        EtUpdatePerfCounterData();

        //gpuTotal = EtLookupTotalGpuUtilization();
        //dedicatedTotal = EtLookupTotalGpuDedicated();
        //sharedTotal = EtLookupTotalGpuShared();

        foreach(SGpuAdapter * gpuAdapter, m_GpuAdapterList)
        {
            //
            // Per adapter, not carried over from the previous one: an adapter's
            // usage is the busiest of its own engines. Hoisted out of the loop,
            // this made every adapter report at least what the one before it
            // did, so an idle second GPU - or an NPU - followed the first.
            //
            float tempGpuUsage = 0;

            for (ULONG j = 0; j < gpuAdapter->NodeCount; j++)
            {
                FLOAT usage = EtLookupTotalGpuAdapterEngineUtilization(gpuAdapter->AdapterLuid, j);

                gpuAdapter->Info.Nodes[j].TimeUsage = usage;

                if (usage > tempGpuUsage)
                    tempGpuUsage = usage;
            }

            gpuAdapter->Info.TimeUsage = tempGpuUsage;
        }
    }
    else
    {
        if (elapsedTime != 0)
        {
            foreach(SGpuAdapter * gpuAdapter, m_GpuAdapterList)
            {
                float tempGpuUsage = 0;

                for (ULONG j = 0; j < gpuAdapter->NodeCount; j++)
                {
                    FLOAT usage = (float)(gpuAdapter->TotalTimeDeltas[j].Delta / elapsedTime);

                    if (usage > 1)
                        usage = 1;

                    gpuAdapter->Info.Nodes[j].TimeUsage = usage;

                    if (usage > tempGpuUsage)
                        tempGpuUsage = usage;
                }

                gpuAdapter->Info.TimeUsage = tempGpuUsage;
            }
        }
    }

	//m_GpuNodeUsage = tempGpuUsage;

	Locker.unlock();

	//if (!theConf->GetBool("Options/GPUStatsGetPerProcess", false))
	//	return true;
	
	// Update per-process statistics.
	// the global is right here: this monitor reads local adapters through D3DKMT,
	// so it can only ever describe the machine it is running on
	foreach(const CProcessPtr& pProcess, theSystem->GetProcessList())
		UpdateProcessStats(pProcess, elapsedTime);

	return true;
}

//
// Graphics adapters and neural processors are read the same way and kept in one
// list; only which of them a caller asked about differs.
//
QMap<QString, CGpuMonitor::SGpuInfo> CWinGpuMonitor::GetDeviceList(int DeviceType)
{
	QReadLocker Locker(&m_StatsMutex);

	QMap<QString, CGpuMonitor::SGpuInfo> List;
	foreach(SGpuAdapter* gpuAdapter, m_GpuAdapterList)
	{
		if (gpuAdapter->Info.DeviceType != DeviceType)
			continue;

		List.insert(gpuAdapter->Info.DeviceInterface, gpuAdapter->Info);
	}
	return List;
}

CGpuMonitor::SGpuMemory CWinGpuMonitor::GetDeviceMemory(int DeviceType)
{
	SGpuMemory TotalMemory;

	QReadLocker Locker(&m_StatsMutex);
	foreach(SGpuAdapter* gpuAdapter, m_GpuAdapterList)
	{
		if (gpuAdapter->Info.DeviceType != DeviceType)
			continue;

		TotalMemory.DedicatedLimit += gpuAdapter->Info.Memory.DedicatedLimit;
		TotalMemory.DedicatedUsage += gpuAdapter->Info.Memory.DedicatedUsage;
		TotalMemory.SharedLimit += gpuAdapter->Info.Memory.SharedLimit;
		TotalMemory.SharedUsage += gpuAdapter->Info.Memory.SharedUsage;
	}

	return TotalMemory;
}

QMap<QString, CGpuMonitor::SGpuInfo> CWinGpuMonitor::GetAllGpuList()
{
	return GetDeviceList(eDeviceGpu);
}

CGpuMonitor::SGpuMemory CWinGpuMonitor::GetGpuMemory()
{
	return GetDeviceMemory(eDeviceGpu);
}

//
// Asking is what turns the collection on. There is no setting for it: anything
// that displays NPU usage reads one of these every update - the graph bar does
// while its NPU plot exists - and the counter climbing past ET_NPU_IDLE_CYCLES
// is how the monitor learns that nothing does any more.
//
QMap<QString, CGpuMonitor::SGpuInfo> CWinGpuMonitor::GetAllNpuList()
{
	m_NpuUseCounter = 0;

	return GetDeviceList(eDeviceNpu);
}

CGpuMonitor::SGpuMemory CWinGpuMonitor::GetNpuMemory()
{
	m_NpuUseCounter = 0;

	return GetDeviceMemory(eDeviceNpu);
}

//
// Whether there is an NPU here to monitor, as opposed to whether one is being
// monitored right now. What the GUI asks before offering the plot, so that the
// plot is not offered on a machine where it could only ever read zero.
//
bool CWinGpuMonitor::HasNpuSupport()
{
	return m_NpuSupported && m_NpuPresent;
}

