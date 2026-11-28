#pragma once

#include "../../Monitors/GpuMonitor.h"

class CWinGpuMonitor : public CGpuMonitor
{
	Q_OBJECT

	TRACK_OBJECT(CWinGpuMonitor)
public:
	CWinGpuMonitor(QObject *parent = nullptr);
    virtual ~CWinGpuMonitor();

	virtual bool		Init();

	virtual bool		UpdateAdapters();

	static QString QueryDeviceProperty(/*DEVINST*/quint32 DeviceHandle, const /*DEVPROPKEY*/struct _DEVPROPKEY *DeviceProperty);
	static QString QueryDeviceRegistryProperty(/*DEVINST*/quint32 DeviceHandle, quint32 DeviceProperty);
	static quint64 QueryGpuInstalledMemory(/*DEVINST*/quint32 DeviceHandle);
	static bool QueryDeviceProperties(const wchar_t* DeviceInterface, QString* Description, QString* DriverDate, QString* DriverVersion, QString* LocationInfo, quint64* InstalledMemory);


	virtual bool		UpdateGpuStats();

	virtual QMap<QString, CGpuMonitor::SGpuInfo> GetAllGpuList();
	virtual SGpuMemory			GetGpuMemory();

	virtual QMap<QString, CGpuMonitor::SGpuInfo> GetAllNpuList();
	virtual SGpuMemory			GetNpuMemory();
	virtual bool				HasNpuSupport();

protected:

	QMap<QString, struct SGpuAdapter*> GetAdapterList() { QReadLocker Locker(&m_StatsMutex); return m_GpuAdapterList; }

	struct SGpuAdapter*	AddDisplayAdapter(const wchar_t* DeviceInterface, /*D3DKMT_HANDLE*/quint32 AdapterHandle, /*LUID**/struct _LUID* AdapterLuid, quint32 NumberOfSegments, quint32 NumberOfNodes, int DeviceType);

	void				UpdateSystemStats();
	void				UpdateProcessStats(const CProcessPtr& pProcess, quint64 elapsedTime);

	QMap<QString, CGpuMonitor::SGpuInfo> GetDeviceList(int DeviceType);
	SGpuMemory			GetDeviceMemory(int DeviceType);

	bool				m_UseCounters;

	//
	// Whether neural processors are being read, and whether there is anything
	// to read.
	//
	// Collected only while something is actually asking - an NPU is another
	// adapter to query every tick, and nothing displaying its numbers means
	// nobody wants them. m_NpuUseCounter counts update cycles since the last
	// reader and is reset by GetAllNpuList/GetNpuMemory, the same way
	// CProcessInfo::m_GpuUpdateCounter gates the per-process GPU statistics.
	//
	// m_NpuEnabled is what the adapter list was last built for, so the list is
	// rebuilt when that stops matching. m_NpuPresent says whether the machine
	// has an NPU at all, which is noticed while classifying adapters whether
	// one is being monitored or not.
	//
	bool				m_NpuEnabled;
	bool				m_NpuSupported;
	bool				m_NpuPresent;
	volatile quint32	m_NpuUseCounter;


	//quint32				m_GpuTotalNodeCount;
	//quint32				m_GpuTotalSegmentCount;
	//quint32				m_GpuNextNodeIndex;

	//quint64				m_GpuDedicatedLimit;
	//quint64				m_GpuDedicatedUsage;
	//quint64				m_GpuSharedLimit;
	//quint64				m_GpuSharedUsage;

	//float				m_GpuNodeUsage;

	QMap<QString, struct SGpuAdapter*> m_GpuAdapterList;

	SDelta64			m_ClockTotalRunningTimeDelta;
	quint64				m_ClockTotalRunningTimeFrequency;

	mutable QReadWriteLock		m_StatsMutex;
};
