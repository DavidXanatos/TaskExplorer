#include "stdafx.h"
#include "WindowsAPI.h"
#include "../../SVC/WndAgents.h"
#include "ProcessHacker.h"
#include "ProcessHacker/appsup.h"   // PhShellExecuteUserString
#include "ProcessHacker/pooltable.h"
#include "ProcessHacker/RunAs.h"    // SelectedRunAsMode
#include "ProcessHacker/syssccpu.h"
#include "WinHandle.h"
#include <lm.h>
#include "Monitors/WinGpuMonitor.h"
#include "Monitors/WinNetMonitor.h"
#include "Monitors/WinDiskMonitor.h"
#include "../../SVC/TaskService.h"
#include "../../MiscHelpers/Common/Settings.h"
//#include "SystemHacker/SystemHacker.h"

extern "C" {
#include <winsta.h>
}

quint32 g_fileObjectTypeIndex = ULONG_MAX;
quint32 g_EtwRegistrationTypeIndex = ULONG_MAX;

struct SWindowsAPI
{
	SWindowsAPI()
	{
		Processes = NULL;
		bFullProcessInfo = false;
		sysTotalTime = 0;
		sysTotalCycleTime = 0;

		PowerInformation = NULL;
		InterruptInformation = NULL;
		CurrentPerformanceDistribution = NULL;
		PreviousPerformanceDistribution = NULL;

		CpuIdleCycleTime = NULL;
		CpuSystemCycleTime = NULL;

		memset(&DpcsProcessInformation, 0, sizeof(SYSTEM_PROCESS_INFORMATION));
		RtlInitUnicodeString(&DpcsProcessInformation.ImageName, L"DPCs");
		DpcsProcessInformation.UniqueProcessId = DPCS_PROCESS_ID;
		DpcsProcessInformation.InheritedFromUniqueProcessId = SYSTEM_IDLE_PROCESS_ID;

		memset(&InterruptsProcessInformation, 0, sizeof(SYSTEM_PROCESS_INFORMATION));
		RtlInitUnicodeString(&InterruptsProcessInformation.ImageName, L"Interrupts");
		InterruptsProcessInformation.UniqueProcessId = INTERRUPTS_PROCESS_ID;
		InterruptsProcessInformation.InheritedFromUniqueProcessId = SYSTEM_IDLE_PROCESS_ID;

		memset(&PoolTableDB, 0, sizeof(PoolTableDB));
		
		PoolStatsOk = false;
	}

	~SWindowsAPI()
	{
		if (Processes)
			PhFree(Processes);

		delete[] PowerInformation;
		delete[] InterruptInformation;
		if (CurrentPerformanceDistribution)
			PhFree(CurrentPerformanceDistribution);
		if (PreviousPerformanceDistribution)
			PhFree(PreviousPerformanceDistribution);

		delete[] CpuIdleCycleTime;

		delete[] CpuSystemCycleTime;
	}

	QReadWriteLock ProcLocker;
	PVOID Processes;
	bool bFullProcessInfo;
	quint64 sysTotalTime;
	quint64 sysTotalCycleTime;

	PPROCESSOR_POWER_INFORMATION PowerInformation;
	PSYSTEM_INTERRUPT_INFORMATION InterruptInformation;
	PSYSTEM_PROCESSOR_PERFORMANCE_DISTRIBUTION CurrentPerformanceDistribution;
	PSYSTEM_PROCESSOR_PERFORMANCE_DISTRIBUTION PreviousPerformanceDistribution;

	SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION CpuTotals;

	PLARGE_INTEGER CpuIdleCycleTime;
	PLARGE_INTEGER CpuSystemCycleTime;

	SDelta64 CpuIdleCycleDelta;
	SDelta64 CpuSystemCycleDelta;

	SYSTEM_PROCESS_INFORMATION DpcsProcessInformation;
	SYSTEM_PROCESS_INFORMATION InterruptsProcessInformation;

	// ensure we handle overflows of this coutners properly
	SUnOverflow PageReadCount;
	SUnOverflow CacheReadCount;

	SUnOverflow MappedPagesWriteCount;
	SUnOverflow DirtyPagesWriteCount;
	SUnOverflow CcLazyWritePages;

	POOLTAG_CONTEXT PoolTableDB;
	bool PoolStatsOk;
};

quint64 GetInstalledMemory()
{
	static BOOL (WINAPI *getPhysicallyInstalledSystemMemory)(PULONGLONG) = NULL;

	static PH_STRINGREF kernel32_dll = PH_STRINGREF_INIT(L"kernel32.dll");
	if (!getPhysicallyInstalledSystemMemory) 
		getPhysicallyInstalledSystemMemory = (BOOL(WINAPI*)(PULONGLONG))PhGetDllProcedureAddress(&kernel32_dll, "GetPhysicallyInstalledSystemMemory", 0);

	ULONGLONG InstalledMemory = 0;
    if (getPhysicallyInstalledSystemMemory && getPhysicallyInstalledSystemMemory(&InstalledMemory))
    {
		InstalledMemory *= 1024;
    }
    else
    {
		InstalledMemory = UInt32x32To64(PhSystemBasicInformation.NumberOfPhysicalPages, PAGE_SIZE);
    }

	return InstalledMemory;
}

CWindowsAPI::CWindowsAPI(QObject *parent) : CSystemAPI(parent)
{
	m_TotalGuiObjects = 0;
	m_TotalUserObjects = 0;
	m_TotalWndObjects = 0;

	//m_UseDiskCounters = eDontUse;
	m_UseDiskCounters = false;

	m_InstalledMemory = 0;
	m_AvailableMemory = 0;
	m_ReservedMemory = 0;

	m_pEventMonitor = NULL;
	m_pDebugMonitor = NULL;
	m_pFirewallMonitor = NULL;
	m_pGpuMonitor = NULL;
	m_pSymbolProvider = NULL;
	m_pSidResolver = NULL;
	m_pDnsResolver = NULL;
	m_pSandboxieAPI = NULL;

	m_bTestSigning = false;
	m_bCKSEnabled = false;

	//m_uDriverStatus = 0;
	//m_uDriverFeatures = 0;

	//m_RpcUpdatePending = false;

	m = new SWindowsAPI();
}

//
// Driver callback, so it has no object and no this: whatever the kernel
// reports happened on the machine this code is running on, which is what
// theSystem means inside a core.
//
bool KernelProcessMonitor(quint64 ProcessId, quint64 ParentId, const QString& FileName, const QString& CommandLine)
{
	QSharedPointer<CWinProcess> pProcess = theSystem->GetProcessByID(ProcessId, true).staticCast<CWinProcess>();
	if (pProcess && !pProcess->IsFullyInitialized()) {
		pProcess->SetParentId(ParentId);
		pProcess->CloseHandle(); // close the handle such that we can re open it later and re scan teh process once its fully up
	}

	CPersistentPresetPtr PersistentPreset = theSystem->FindPersistentPreset(FileName, CommandLine); // free callback: the kernel driver only reports the local machine
	if (PersistentPreset) {
		CPersistentPresetDataPtr Preset = PersistentPreset->GetData();
		if (Preset->bTerminate)
			return false;
	}
	return true;
}

bool CWindowsAPI::Init()
{
//	InitPH();

	//if(WindowsVersion >= WINDOWS_10_RS1)
	//	SetThreadDescription(GetCurrentThread(), L"Process Enumerator");

	SYSTEM_CODEINTEGRITY_INFORMATION sci = {sizeof(SYSTEM_CODEINTEGRITY_INFORMATION)};
	if(NT_SUCCESS(NtQuerySystemInformation(SystemCodeIntegrityInformation, &sci, sizeof(sci), NULL)))
	{
		bool bCodeIntegrityEnabled = !!(sci.CodeIntegrityOptions & /*CODEINTEGRITY_OPTION_ENABLED*/ 0x1);
		bool bTestSigningEnabled = !!(sci.CodeIntegrityOptions & /*CODEINTEGRITY_OPTION_TESTSIGN*/ 0x2);

		m_bTestSigning = (!bCodeIntegrityEnabled || bTestSigningEnabled);
	}

	HANDLE keyHandle;
	static PH_STRINGREF keyName = PH_STRINGREF_INIT(L"SYSTEM\\CurrentControlSet\\Control\\CI\\Protected");
	if (NT_SUCCESS(PhOpenKey(&keyHandle, KEY_READ, PH_KEY_LOCAL_MACHINE, &keyName, 0 )))
	{
		m_bCKSEnabled = PhQueryRegistryUlongZ(keyHandle, L"Licensed") == 1;

		NtClose(keyHandle);
	}
	
//#ifdef _DEBUG
//	if (!PhIsExecutingInWow64() && theConf->GetBool("Options/UseHackerDriver", false))
//	{
//	//	QPair<QString, QString> Driver = SelectDriver();
//	//	InitDriver(Driver.first, Driver.second);
//		InitHackerDriver();
//	}
//#endif

	static PH_INITONCE initOnce = PH_INITONCE_INIT;
	if (PhBeginInitOnce(&initOnce))
    {
        static PH_STRINGREF fileTypeName = PH_STRINGREF_INIT(L"File");
        g_fileObjectTypeIndex = PhGetObjectTypeNumber(&fileTypeName);

		static PH_STRINGREF EtwRegistrationTypeName = PH_STRINGREF_INIT(L"EtwRegistration");
        g_EtwRegistrationTypeIndex = PhGetObjectTypeNumber(&EtwRegistrationTypeName);
		
        PhEndInitOnce(&initOnce);
    }

	m_CpusStats.resize(PhSystemBasicInformation.NumberOfProcessors);

	if (!InitCpuCount())
	{
		m_NumaCount = 1;
		m_PackageCount = 1;
		m_CoreCount = PhSystemBasicInformation.NumberOfProcessors;
	}
	// Note: we must ensure m_CpuCount is the same as NumberOfProcessors
	m_CpuCount = PhSystemBasicInformation.NumberOfProcessors;

	m->CpuIdleCycleTime = new LARGE_INTEGER[PhSystemBasicInformation.NumberOfProcessors];
	memset(m->CpuIdleCycleTime, 0, sizeof(LARGE_INTEGER)*PhSystemBasicInformation.NumberOfProcessors);
	
	m->CpuSystemCycleTime = new LARGE_INTEGER[PhSystemBasicInformation.NumberOfProcessors];
	memset(m->CpuSystemCycleTime, 0, sizeof(LARGE_INTEGER)*PhSystemBasicInformation.NumberOfProcessors);

	m_InstalledMemory = ::GetInstalledMemory();
	m_AvailableMemory = UInt32x32To64(PhSystemBasicInformation.NumberOfPhysicalPages, PAGE_SIZE);
	m_ReservedMemory = m_InstalledMemory - UInt32x32To64(PhSystemBasicInformation.NumberOfPhysicalPages, PAGE_SIZE);

	m->PowerInformation =  new PROCESSOR_POWER_INFORMATION[PhSystemBasicInformation.NumberOfProcessors];
	if (!NT_SUCCESS(NtPowerInformation((POWER_INFORMATION_LEVEL)ProcessorInformation, NULL, 0, m->PowerInformation, sizeof(PROCESSOR_POWER_INFORMATION) * PhSystemBasicInformation.NumberOfProcessors)))
		memset(m->PowerInformation, 0, sizeof(PROCESSOR_POWER_INFORMATION)*PhSystemBasicInformation.NumberOfProcessors);

	m->InterruptInformation = new SYSTEM_INTERRUPT_INFORMATION[PhSystemBasicInformation.NumberOfProcessors];

	CHAR brandString[49];
    NtQuerySystemInformation(SystemProcessorBrandString, brandString, sizeof(brandString), NULL);
	m_CPU_String = QString(brandString);

	LoadPoolTagDatabase(&m->PoolTableDB);

	InitWindowsInfo();
	
	wchar_t machine[UNCLEN + 1];
	DWORD machine_len = UNCLEN + 1;
    GetComputerName(machine, &machine_len);
	m_HostName = QString::fromWCharArray(machine);

	wchar_t user[UNLEN + 1];
	DWORD user_len = UNLEN + 1;
	GetUserName(user, &user_len);
	m_UserName = QString::fromWCharArray(user);

	m_SystemDir = CastPhString(PhGetSystemDirectory());

	extern bool (*g_KernelProcessMonitor)(quint64 ProcessId, quint64 ParentId, const QString& FileName, const QString& CommandLine);
	g_KernelProcessMonitor = KernelProcessMonitor;
	if (theConf->GetBool("Options/MonitorSys", false))
		KphSetSystemMon(true);

	if (theConf->GetBool("Options/MonitorETW", false))
		MonitorETW(true);

	if (theConf->GetBool("Options/MonitorFirewall", false))
		MonitorFW(true);

	//if (int DbgMode = theConf->GetInt("Options/MonitorDbg", 0))
	//	MonitorDbg((CWinDbgMonitor::EModes)DbgMode);

	m_pGpuMonitor = new CWinGpuMonitor();
	m_pGpuMonitor->Init();

	m_pNetMonitor = new CWinNetMonitor();
	m_pNetMonitor->Init();

	m_pDiskMonitor = new CWinDiskMonitor();
	m_pDiskMonitor->Init();

	m_pSymbolProvider = new CSymbolProvider();
	//
	// Relayed onto the API's own signal so the status bar does not have to know
	// that a symbol provider exists, let alone reach through to it.
	//
	connect(m_pSymbolProvider, SIGNAL(StatusMessage(const QString&)), this, SIGNAL(StatusMessage(const QString&)));
	m_pSymbolProvider->Init();

	m_pSidResolver = new CSidResolver();
	m_pSidResolver->Init();

	m_pDnsResolver = new CDnsResolver();
	m_pDnsResolver->SetSystem(sharedFromThis());
	connect(m_pDnsResolver, SIGNAL(DnsCacheUpdated()), this, SIGNAL(DnsCacheUpdated()));
	m_pDnsResolver->Init();

	if (theConf->GetBool("Options/UseSandboxie", false))
		m_pSandboxieAPI = new CSandboxieAPI();

	return true;
}

//QPair<QString, QString> CWindowsAPI::SelectDriver()
//{
//	QString DeviceName;
//	QString FileName = theConf->GetString("Options/DriverFile");
//	if (!FileName.isEmpty())
//		DeviceName = theConf->GetString("Options/DriverDevice");
//	else
//	{
//		if (QFile::exists(QApplication::applicationDirPath() + "/systeminformer.sys"))
//		{
//			DeviceName = "KSystemInformer";
//			FileName = "systeminformer.sys";
//		}
//	}
//	return qMakePair(DeviceName, FileName);
//}

//STATUS CWindowsAPI::InitDriver(QString DeviceName, QString FileName)
//{
//	if (KphCommsIsConnected())
//		return OK;
//
//	m_DriverFileName = FileName;
//	m_DriverDeviceName = DeviceName;
//
//	STATUS Status = InitKPH(DeviceName, FileName);
//	/*if (!Status.IsError())  // todo: xxxx si
//	{
//		CLIENT_ID clientId;
//
//		clientId.UniqueProcess = NtCurrentProcessId();
//		clientId.UniqueThread = NULL;
//
//		// Note: when KphSecuritySignatureCheck is enabled the connection does not fail only the later atempt to use teh driver,
//		//			hence we have to test if the driver is usable and if not disconnect.
//		HANDLE ProcessHandle = NULL;
//		NTSTATUS status = KphOpenProcess(&ProcessHandle, PROCESS_QUERY_INFORMATION, &clientId);
//		if (NT_SUCCESS(status))
//			NtClose(ProcessHandle);
//		else
//		{
//			Status = ERR(TE_AccessKernelDriver, QVariantList() << CastPhString(PhGetNtMessage(status)), status);
//
//			KphDisconnect();
//		}
//	}*/
//
//	m_uDriverStatus = Status.GetStatus();
//	if (Status.IsError())
//		qDebug() << CTaskExplorer::FormatError(Status);
//	else
//	{
//		ULONG Features = 0;
//		//KphGetFeatures(&Features); // todo: xxxx si
//		m_uDriverFeatures = Features;
//	}
//
//	return Status;
//}

//STATUS CWindowsAPI::InitHackerDriver()
//{
//	if (KshIsConnected())
//		return OK;
//
//	STATUS Status = InitKSH();
//
//	ULONG Features = 0;
//	if (Status.IsError())
//		qDebug() << CTaskExplorer::FormatError(Status);
//	else
//	{
//		KshGetFeatures(&Features);
//	}
//
//	return Status;
//}

CWindowsAPI::~CWindowsAPI()
{
	extern bool (*g_KernelProcessMonitor)(quint64 ProcessId, quint64 ParentId, const QString& FileName, const QString& CommandLine);
	g_KernelProcessMonitor = NULL;

	delete m_pEventMonitor;
	delete m_pFirewallMonitor;
	delete m_pDebugMonitor;

	delete m_pGpuMonitor;
	delete m_pNetMonitor;
	delete m_pDiskMonitor;

	delete m_pSymbolProvider;
	delete m_pSidResolver;
	delete m_pDnsResolver;

	FreePoolTagDatabase(&m->PoolTableDB);

	delete m;
}

void CWindowsAPI::GetSymbolFromAddress(quint64 ProcessId, quint64 Address, QObject* pReceiver, const char* pSlot)
{
	GetSymbolProvider()->GetSymbolFromAddress(ProcessId, Address, pReceiver, pSlot);
}

//
// Machine-wide commands, moved down from CTaskExplorer's menu handlers.
//
#ifdef _DEBUG
FORCEINLINE ULONG CWindowsAPI__ObjectTypeCount(_In_ PPH_OBJECT_TYPE ObjectType)
{
	PH_OBJECT_TYPE_INFORMATION info;
	memset(&info, 0, sizeof(PH_OBJECT_TYPE_INFORMATION));
	if (ObjectType) PhGetObjectTypeInformation(ObjectType, &info);
	return info.NumberOfObjects;
}
#endif

void CWindowsAPI::DumpObjectCounts() const
{
#ifdef _DEBUG
	PH_STRING_BUILDER stringBuilder;
	PhInitializeStringBuilder(&stringBuilder, 50);
	PhAppendStringBuilder2(&stringBuilder, L"OBJECT INFORMATION\r\n");

#define OBJECT_TYPE_COUNT(Type) PhAppendFormatStringBuilder(&stringBuilder, \
    TEXT(#Type) L": %lu objects\r\n", CWindowsAPI__ObjectTypeCount(Type))

	// ref
	OBJECT_TYPE_COUNT(PhObjectTypeObject);

	// basesup
	OBJECT_TYPE_COUNT(PhStringType);
	OBJECT_TYPE_COUNT(PhBytesType);
	OBJECT_TYPE_COUNT(PhListType);
	OBJECT_TYPE_COUNT(PhPointerListType);
	OBJECT_TYPE_COUNT(PhHashtableType);
	OBJECT_TYPE_COUNT(PhFileStreamType);

	// ph
	OBJECT_TYPE_COUNT(PhSymbolProviderType);

#ifdef DEBUG
	PhAppendStringBuilder2(&stringBuilder, L"STATISTIC INFORMATION\r\n");

#define PRINT_STATISTIC(Name) PhAppendFormatStringBuilder(&stringBuilder, \
    TEXT(#Name) L": %u\r\n", PhLibStatisticsBlock.Name)

	PRINT_STATISTIC(BaseThreadsCreated);
	PRINT_STATISTIC(BaseThreadsCreateFailed);
	PRINT_STATISTIC(BaseStringBuildersCreated);
	PRINT_STATISTIC(BaseStringBuildersResized);
	PRINT_STATISTIC(RefObjectsCreated);
	PRINT_STATISTIC(RefObjectsDestroyed);
	PRINT_STATISTIC(RefObjectsAllocated);
	PRINT_STATISTIC(RefObjectsFreed);
	PRINT_STATISTIC(RefObjectsAllocatedFromSmallFreeList);
	PRINT_STATISTIC(RefObjectsFreedToSmallFreeList);
	PRINT_STATISTIC(RefObjectsAllocatedFromTypeFreeList);
	PRINT_STATISTIC(RefObjectsFreedToTypeFreeList);
	PRINT_STATISTIC(RefObjectsDeleteDeferred);
	PRINT_STATISTIC(RefAutoPoolsCreated);
	PRINT_STATISTIC(RefAutoPoolsDestroyed);
	PRINT_STATISTIC(RefAutoPoolsDynamicAllocated);
	PRINT_STATISTIC(RefAutoPoolsDynamicResized);
	PRINT_STATISTIC(QlBlockSpins);
	PRINT_STATISTIC(QlBlockWaits);
	PRINT_STATISTIC(QlAcquireExclusiveBlocks);
	PRINT_STATISTIC(QlAcquireSharedBlocks);
	PRINT_STATISTIC(WqWorkQueueThreadsCreated);
	PRINT_STATISTIC(WqWorkQueueThreadsCreateFailed);
	PRINT_STATISTIC(WqWorkItemsQueued);
#endif

	DbgPrint(L"%s\n", CastPhString(PhFinalStringBuilderString(&stringBuilder)).utf16());
#endif
}

STATUS CWindowsAPI::PowerAction(EPowerAction Action, bool bForce, int SoftForce)
{
	BOOL bSuccess = FALSE;

	switch (Action)
	{
	case ePowerLock:		bSuccess = LockWorkStation(); break;
	case ePowerLogOff:		bSuccess = ExitWindowsEx(EWX_LOGOFF, 0); break;
	case ePowerSleep:		bSuccess = NT_SUCCESS(NtInitiatePowerAction(PowerActionSleep, PowerSystemSleeping1, 0, FALSE)); break;
	case ePowerHibernate:	bSuccess = NT_SUCCESS(NtInitiatePowerAction(PowerActionHibernate, PowerSystemSleeping1, 0, FALSE)); break;
	case ePowerRestartToOptions: bSuccess = ExitWindowsEx(EWX_REBOOT | EWX_BOOTOPTIONS, 0); break;
	case ePowerHybridShutdown:	bSuccess = ExitWindowsEx(EWX_POWEROFF | EWX_HYBRID_SHUTDOWN, 0); break;

	case ePowerRestart:
		if (!bForce)
			bSuccess = ExitWindowsEx(EWX_REBOOT, 0);
		else switch (SoftForce)
		{
		// skip WM_QUERYENDSESSION - no effect when terminal services is enabled
		case 1:  bSuccess = ExitWindowsEx(EWX_REBOOT | EWX_FORCE, 0); break;
		// only terminate what stopped answering WM_QUERYENDSESSION / WM_ENDSESSION
		case 2:  bSuccess = ExitWindowsEx(EWX_REBOOT | EWX_FORCEIFHUNG, 0); break;
		default: bSuccess = NtShutdownSystem(ShutdownReboot); break;
		}
		break;

	case ePowerShutdown:
		// EWX_SHUTDOWN alone does not power off, so try the poweroff variant first
		if (!bForce)
			bSuccess = ExitWindowsEx(EWX_POWEROFF, 0) || ExitWindowsEx(EWX_SHUTDOWN, 0);
		else switch (SoftForce)
		{
		case 1:  bSuccess = ExitWindowsEx(EWX_POWEROFF | EWX_FORCE, 0) || ExitWindowsEx(EWX_SHUTDOWN | EWX_FORCE, 0); break;
		case 2:  bSuccess = ExitWindowsEx(EWX_POWEROFF | EWX_FORCEIFHUNG, 0) || ExitWindowsEx(EWX_SHUTDOWN | EWX_FORCEIFHUNG, 0); break;
		default: bSuccess = NtShutdownSystem(ShutdownPowerOff); break;
		}
		break;
	}

	if (!bSuccess)
		return ERR(TE_Generic, QVariantList() << CastPhString(PhGetWin32Message(GetLastError())), GetLastError());
	return OK;
}

STATUS CWindowsAPI::MemoryCommand(EMemoryCommand Command)
{
	NTSTATUS status;

	if (Command == eMemCombinePages)
	{
		MEMORY_COMBINE_INFORMATION_EX combineInfo = { 0 };
		status = NtSetSystemInformation(SystemCombinePhysicalMemoryInformation, &combineInfo, sizeof(MEMORY_COMBINE_INFORMATION_EX));
	}
	else
	{
		SYSTEM_MEMORY_LIST_COMMAND command;
		switch (Command)
		{
		case eMemFlushModifiedList:			command = MemoryFlushModifiedList; break;
		case eMemPurgeStandbyList:			command = MemoryPurgeStandbyList; break;
		case eMemPurgeLowPriorityStandby:	command = MemoryPurgeLowPriorityStandbyList; break;
		default:							command = MemoryEmptyWorkingSets; break;
		}

		status = NtSetSystemInformation(SystemMemoryListInformation, &command, sizeof(SYSTEM_MEMORY_LIST_COMMAND));

		// these need a privilege the GUI may not hold; the elevated worker does
		if (status == STATUS_PRIVILEGE_NOT_HELD)
		{
			QString SocketName = CTaskService::RunWorker();
			if (!SocketName.isEmpty())
			{
				QVariantMap Parameters;
				Parameters["Command"] = (int)command;

				QVariantMap Request;
				Request["Command"] = "FreeMemory";
				Request["Parameters"] = Parameters;

				status = CTaskService::SendCommand(SocketName, Request).toInt();
			}
		}
	}

	if (!NT_SUCCESS(status))
		return ERR(TE_MemoryOperation, status);
	return OK;
}

STATUS CWindowsAPI::UserSessionAction(quint32 SessionId, EUserAction Action, const QString& Password)
{
	BOOLEAN bSuccess = FALSE;

	switch (Action)
	{
	case eUserConnect:
		bSuccess = WinStationConnectW(NULL, SessionId, LOGONID_CURRENT,
			(wchar_t*)Password.toStdWString().c_str(), TRUE);
		break;
	case eUserDisconnect:
		bSuccess = WinStationDisconnect(NULL, SessionId, FALSE);
		break;
	case eUserLogoff:
		bSuccess = WinStationReset(NULL, SessionId, FALSE);
		break;
	}

	if (!bSuccess)
		return ERR(TE_Generic, QVariantList() << CastPhString(PhGetWin32Message(GetLastError())), GetLastError());
	return OK;
}

bool CWindowsAPI::IsSystemMonitorOn() const
{
	return KphCommsIsConnected() && KphGetSystemMon();
}

STATUS CWindowsAPI::SetSystemMonitor(bool bEnable)
{

	if (!KphCommsIsConnected())
		return ERR(TE_KernelDriverConnected);

	KphSetSystemMon(bEnable);
	return OK;
}

STATUS CWindowsAPI::ShowRunDialog(ERunDialogMode Mode)
{
	switch (Mode)
	{
	case eRunAsUser:				SelectedRunAsMode = RUNAS_MODE_ADMIN; break;
	case eRunAsLimited:				SelectedRunAsMode = RUNAS_MODE_LIMITED; break;
	case eRunAsTrustedInstaller:	SelectedRunAsMode = RUNAS_MODE_SYS; break;
	default:						SelectedRunAsMode = 0; break;
	}

	PhShowRunFileDialog(PhMainWndHandle, NULL, NULL, NULL,
		(PWSTR)L"Type the name of a program that will be opened as system with the TrustedInstaller token.", 0);
	return OK;
}

STATUS CWindowsAPI::RestartElevated()
{
	//
	// CStatus::Native is a bare platform failure: MH_Native carrying the wording
	// produced here, because only this machine can say what an NTSTATUS means.
	// The previous GetLastError() call read the error channel after
	// PhShellProcessHackerEx had already made other calls on it.
	//
	NTSTATUS status = PhShellProcessHackerEx(NULL, NULL, (PWSTR)L"", SW_SHOW, PH_SHELL_EXECUTE_ADMIN, 0, 0, NULL);
	if (status == STATUS_CANCELLED)
		return ERR(TE_UserCanceled);	// the UAC prompt was refused
	if (!NT_SUCCESS(status))
		return CStatus::Native((long)status);
	return OK;
}

static NTSTATUS NTAPI CWindowsAPI__OpenServiceControlManager(_Out_ PHANDLE Handle, _In_ ACCESS_MASK DesiredAccess, _In_opt_ PVOID Context)
{
	SC_HANDLE serviceHandle = OpenSCManager(NULL, NULL, DesiredAccess);
	if (serviceHandle)
	{
		*Handle = serviceHandle;
		return STATUS_SUCCESS;
	}
	return PhGetLastWin32ErrorAsNtStatus();
}

NTSTATUS NTAPI CWindowsAPI__OpenServiceControlManagerFwd(_Out_ PHANDLE Handle, _In_ ACCESS_MASK DesiredAccess, _In_opt_ PVOID Context)
{
	Q_UNUSED(Context);
	return CWindowsAPI__OpenServiceControlManager(Handle, DesiredAccess, NULL);
}

bool CWindowsAPI::HandleNativeNotify(void* pHeader, qintptr* pResult)
{
	LRESULT ret;
	if (!PhMwpOnNotify((NMHDR*)pHeader, &ret))
		return false;
	*pResult = (qintptr)ret;
	return true;
}

CSystemAPI::EArchitecture CWindowsAPI::GetArchitecture() const
{
	if (IsOnARM64())
		return eArchArm64;
#ifdef _WIN64
	return eArchAmd64;
#else
	return eArchX86;
#endif
}

QString CWindowsAPI::GetStatusMessage(quint32 Status) const
{
	return CastPhString(PhGetNtMessage((NTSTATUS)Status));
}

//
// Kernel driver status, moved down from CDriverWindow and the title bar.
//
CSystemAPI::SKernelDriver CWindowsAPI::GetKernelDriver() const
{
	SKernelDriver Info;

	if (!KphCommsIsConnected())
		return Info;

	Info.Connected = true;
	Info.DynDataLoaded = g_KsiDynDataLoaded;

	switch (KphLevelEx(FALSE))
	{
	case KphLevelNone:	Info.Level = eKernelLevelNone; break;
	case KphLevelMin:	Info.Level = eKernelLevelMin; break;
	case KphLevelLow:	Info.Level = eKernelLevelLow; break;
	case KphLevelMed:	Info.Level = eKernelLevelMed; break;
	case KphLevelHigh:	Info.Level = eKernelLevelHigh; break;
	case KphLevelMax:	Info.Level = eKernelLevelMax; break;
	}

	//
	// The driver reports why it trusts us less than it could. Reported as flags;
	// the view puts them into words.
	//
	KPH_PROCESS_STATE processState = KphGetCurrentProcessState();
	if ((processState != 0) && (processState & KPH_PROCESS_STATE_MAXIMUM) != KPH_PROCESS_STATE_MAXIMUM)
	{
		if (!BooleanFlagOn(processState, KPH_PROCESS_SECURELY_CREATED))		Info.Weaknesses |= eKsiNotSecurelyCreated;
		if (!BooleanFlagOn(processState, KPH_PROCESS_VERIFIED_PROCESS))		Info.Weaknesses |= eKsiUnverifiedImage;
		if (!BooleanFlagOn(processState, KPH_PROCESS_PROTECTED_PROCESS))	Info.Weaknesses |= eKsiInactiveProtections;
		if (!BooleanFlagOn(processState, KPH_PROCESS_NO_UNTRUSTED_IMAGES))	Info.Weaknesses |= eKsiUntrustedImages;
		if (!BooleanFlagOn(processState, KPH_PROCESS_NOT_BEING_DEBUGGED))	Info.Weaknesses |= eKsiBeingDebugged;
		if (!BooleanFlagOn(processState, KPH_PROCESS_NO_WRITABLE_FILE_OBJECT)) Info.Weaknesses |= eKsiWritableFileObject;
		if (!BooleanFlagOn(processState, KPH_PROCESS_CREATE_NOTIFICATION))	Info.Weaknesses |= eKsiNoCreateNotification;
		if ((processState & KPH_PROCESS_STATE_MINIMUM) != KPH_PROCESS_STATE_MINIMUM) Info.Weaknesses |= eKsiTamperedImage;
	}

	return Info;
}

STATUS CWindowsAPI::LoadDynData(const QString& DriverPath)
{
	// the caller passes the application directory; where the driver sits under it
	// is the backend's business
	return KsiActivateDynData(KsiGetDriverPath(DriverPath), KphLevelMax);
}

//
// The object namespace, moved down from CNtObjectModel.
//
typedef struct _CWindowsAPI__DIR_ENUM_CONTEXT
{
	QList<CSystemAPI::SNtObject> FoundObjects;

} CWindowsAPI__DIR_ENUM_CONTEXT, *PCWindowsAPI__DIR_ENUM_CONTEXT;

static NTSTATUS NTAPI CWindowsAPI__EnumDirectoryObjectsCallback(_In_ HANDLE RootDirectory, _In_ PPH_STRINGREF Name, _In_ PPH_STRINGREF TypeName, _In_opt_ PVOID Context)
{
	PCWindowsAPI__DIR_ENUM_CONTEXT context = (PCWindowsAPI__DIR_ENUM_CONTEXT)Context;

	CSystemAPI::SNtObject NtObject;
	NtObject.Name = QString::fromWCharArray(Name->Buffer, Name->Length / sizeof(wchar_t));
	NtObject.Type = QString::fromWCharArray(TypeName->Buffer, TypeName->Length / sizeof(wchar_t));
	context->FoundObjects.append(NtObject);

	return STATUS_SUCCESS;
}

QList<CSystemAPI::SNtObject> CWindowsAPI::EnumObjectDirectory(const QString& Path) const
{
	CWindowsAPI__DIR_ENUM_CONTEXT enumContext;

	std::wstring Name = Path.toStdWString();

	HANDLE directoryHandle;
	OBJECT_ATTRIBUTES oa;
	UNICODE_STRING name;
	name.Buffer = (wchar_t*)Name.c_str();
	name.Length = (USHORT)(Name.length() * sizeof(wchar_t));
	name.MaximumLength = (USHORT)((Name.length() + 1) * sizeof(wchar_t));

	InitializeObjectAttributes(&oa, &name, 0, NULL, NULL);

	if (!NT_SUCCESS(NtOpenDirectoryObject(&directoryHandle, DIRECTORY_QUERY, &oa)))
		return enumContext.FoundObjects;

	PhEnumDirectoryObjects(directoryHandle, CWindowsAPI__EnumDirectoryObjectsCallback, &enumContext);

	NtClose(directoryHandle);

	return enumContext.FoundObjects;
}

//
// The atom table, moved down from CAtomView - which read it through phlib
// directly, so it could only ever have shown the local machine's.
//
static NTSTATUS CWindowsAPI__EnumAtomTable(PATOM_TABLE_INFORMATION* AtomTable)
{
	ULONG bufferSize = 0x1000;
	PVOID buffer = PhAllocate(bufferSize);
	memset(buffer, 0, bufferSize);

	NTSTATUS status = NtQueryInformationAtom(RTL_ATOM_INVALID_ATOM, AtomTableInformation, buffer, bufferSize, &bufferSize);
	if (!NT_SUCCESS(status))
	{
		PhFree(buffer);
		return status;
	}

	*AtomTable = (PATOM_TABLE_INFORMATION)buffer;
	return status;
}

static NTSTATUS CWindowsAPI__QueryAtom(RTL_ATOM Atom, PATOM_BASIC_INFORMATION* AtomInfo)
{
	ULONG bufferSize = 0x1000;
	PVOID buffer = PhAllocate(bufferSize);
	memset(buffer, 0, bufferSize);

	NTSTATUS status = NtQueryInformationAtom(Atom, AtomBasicInformation, buffer, bufferSize, &bufferSize);
	if (!NT_SUCCESS(status))
	{
		PhFree(buffer);
		return status;
	}

	*AtomInfo = (PATOM_BASIC_INFORMATION)buffer;
	return status;
}

QList<CSystemAPI::SAtom> CWindowsAPI::GetAtomTable() const
{
	QList<SAtom> Atoms;

	PATOM_TABLE_INFORMATION atomTable = NULL;
	if (!NT_SUCCESS(CWindowsAPI__EnumAtomTable(&atomTable)))
		return Atoms;

	for (ULONG i = 0; i < atomTable->NumberOfAtoms; i++)
	{
		SAtom Atom;
		Atom.Id = atomTable->Atoms[i];

		PATOM_BASIC_INFORMATION atomInfo = NULL;
		if (!NT_SUCCESS(CWindowsAPI__QueryAtom(atomTable->Atoms[i], &atomInfo)))
		{
			Atom.Unreadable = true;
		}
		else
		{
			Atom.Name = QString::fromWCharArray(atomInfo->Name);
			Atom.RefCount = atomInfo->UsageCount;
			Atom.Pinned = (atomInfo->Flags & RTL_ATOM_PINNED) == RTL_ATOM_PINNED;
			PhFree(atomInfo);
		}

		Atoms.append(Atom);
	}

	PhFree(atomTable);
	return Atoms;
}

STATUS CWindowsAPI::DeleteAtom(quint32 AtomId)
{
	//
	// An atom lives until its usage count reaches zero, so one delete is rarely
	// enough - loop until the entry is gone or stops responding.
	//
	NTSTATUS status = STATUS_SUCCESS;
	for (;;)
	{
		status = NtDeleteAtom((RTL_ATOM)AtomId);
		if (!NT_SUCCESS(status))
			break;

		PATOM_BASIC_INFORMATION atomInfo = NULL;
		if (!NT_SUCCESS(CWindowsAPI__QueryAtom((RTL_ATOM)AtomId, &atomInfo)))
			return OK; // gone

		const USHORT UsageCount = atomInfo->UsageCount;
		PhFree(atomInfo);

		if (UsageCount < 1)
			return OK;
	}

	return ERR(TE_DeleteAtom, status);
}

CSystemAPI::SMemoryList CWindowsAPI::GetMemoryList() const
{
	SMemoryList List;

	SYSTEM_MEMORY_LIST_INFORMATION Info;
	if (!NT_SUCCESS(NtQuerySystemInformation(SystemMemoryListInformation, &Info, sizeof(SYSTEM_MEMORY_LIST_INFORMATION), NULL)))
		return List;

	List.Available = true;
	List.Zeroed = (quint64)Info.ZeroPageCount * PAGE_SIZE;
	List.Free = (quint64)Info.FreePageCount * PAGE_SIZE;
	List.Modified = (quint64)Info.ModifiedPageCount * PAGE_SIZE;
	List.ModifiedNoWrite = (quint64)Info.ModifiedNoWritePageCount * PAGE_SIZE;
	List.Bad = (quint64)Info.BadPageCount * PAGE_SIZE;
	for (int i = 0; i < 8; i++)
	{
		List.StandbyByPriority[i] = (quint64)Info.PageCountByPriority[i] * PAGE_SIZE;
		List.RepurposedByPriority[i] = (quint64)Info.RepurposedPagesByPriority[i] * PAGE_SIZE;
	}
	return List;
}
QList<CSystemAPI::SHandleType> CWindowsAPI::GetHandleTypes() const
{
	QList<SHandleType> Types;

	POBJECT_TYPES_INFORMATION objectTypes;
	if (NT_SUCCESS(PhEnumObjectTypes(&objectTypes)))
	{
		POBJECT_TYPE_INFORMATION objectType = (POBJECT_TYPE_INFORMATION)PH_FIRST_OBJECT_TYPE(objectTypes);
		for (ULONG i = 0; i < objectTypes->NumberOfTypes; i++)
		{
			SHandleType Type;
			Type.Name = QString::fromWCharArray(objectType->TypeName.Buffer, objectType->TypeName.Length / sizeof(wchar_t));
			//
			// Before 8.1 the table did not carry an index, so it is the
			// position plus the two reserved entries.
			//
			Type.Index = (WindowsVersion >= WINDOWS_8_1) ? objectType->TypeIndex : (int)i + 2;
			Types.append(Type);

			objectType = (POBJECT_TYPE_INFORMATION)PH_NEXT_OBJECT_TYPE(objectType);
		}
		PhFree(objectTypes);
	}

	return Types;
}

//
// The abstract mode bits happen to match CWinDbgMonitor's, so these are a
// straight pass-through; kept explicit so the two can diverge later.
//
int CWindowsAPI::GetDebugMonitor() const
{
	return (int)const_cast<CWindowsAPI*>(this)->GetDbgMonitor();
}

STATUS CWindowsAPI::SetDebugMonitor(int Modes)
{
	return MonitorDbg((CWinDbgMonitor::EModes)Modes);
}

quint64 CWindowsAPI::GetKernelProcessId() const
{
	return (quint64)SYSTEM_PROCESS_ID;
}

void CWindowsAPI::GetAddressFromSymbol(quint64 ProcessId, const QString& Symbol, QObject* pReceiver, const char* pSlot)
{
	if (m_pSymbolProvider)
		m_pSymbolProvider->GetAddressFromSymbol(ProcessId, Symbol, pReceiver, pSlot);
}

void CWindowsAPI::CancelSymbolJob(quint64 JobId)
{
	if (m_pSymbolProvider)
		m_pSymbolProvider->CancelJob(JobId);
}

int CWindowsAPI::GetEtwHandleTypeIndex() const
{
	return g_EtwRegistrationTypeIndex == ULONG_MAX ? -1 : (int)g_EtwRegistrationTypeIndex;
}

int CWindowsAPI::GetFileHandleTypeIndex() const
{
	return g_fileObjectTypeIndex == ULONG_MAX ? -1 : (int)g_fileObjectTypeIndex;
}

quint64 CWindowsAPI::GetCpuTimeDivider() const
{
	return CPU_TIME_DIVIDER;
}

bool CWindowsAPI::HasCapability(ECapability Capability) const
{
	CWindowsAPI* This = const_cast<CWindowsAPI*>(this);
	switch (Capability)
	{
	case eCapEtw:				return This->IsMonitoringETW();
	case eCapExtProcInfo:		return This->HasExtProcInfo();
	case eCapProcessFreeze:		return true;
	case eCapKernelDriver:		return KphCommsIsConnected() ? true : false;
	case eCapFirewallLog:		return This->IsMonitoringFW();
	case eCapPoolTable:			return KphCommsIsConnected() ? true : false;
	case eCapSandboxie:			return m_pSandboxieAPI != NULL;
	case eCapSymbols:			return m_pSymbolProvider != NULL;
	case eCapMemoryWrite:		return This->RootAvaiable();
	case eCapProcessDump:		return true;
	case eCapSecurityEditor:	return true;
	//
	// Reading an audit list needs SeSecurityPrivilege, which is only held
	// when running elevated. Without it the open falls back to the access
	// list alone, so the tab would be permanently empty.
	//
	case eCapAuditEditor:		return This->RootAvaiable();
	case eCapCGroups:			return false;
	default:					return CSystemAPI::HasCapability(Capability);
	}
}

bool CWindowsAPI::RootAvaiable()
{
	return PhGetOwnTokenAttributes().Elevated;
}


void CWindowsAPI::MonitorETW(bool bEnable)
{
	if (bEnable == (m_pEventMonitor != NULL))
		return;

	if (!RootAvaiable())
		return;

	if (bEnable)
	{
#ifdef USE_KRABS
		m_pEventMonitor = new CEtwEventMonitor();
#else
		m_pEventMonitor = new CEventMonitor();
#endif

		connect(m_pEventMonitor, SIGNAL(NetworkEvent(int, quint64, quint64, quint32, quint32, const QHostAddress&, quint16, const QHostAddress&, quint16)), this, SLOT(OnNetworkEvent(int, quint64, quint64, quint32, quint32, QHostAddress, quint16, QHostAddress, quint16)));
		connect(m_pEventMonitor, SIGNAL(DnsResEvent(quint64, quint64, const QString&, const QStringList&)), this, SLOT(OnDnsResEvent(quint64, quint64, const QString&, const QStringList&)));

		connect(m_pEventMonitor, SIGNAL(FileEvent(int, quint64, quint64, quint64, const QString&)), this, SLOT(OnFileEvent(int, quint64, quint64, quint64, const QString&)));
		connect(m_pEventMonitor, SIGNAL(DiskEvent(int, quint64, quint64, quint64, quint32, quint32, quint64)), this, SLOT(OnDiskEvent(int, quint64, quint64, quint64, quint32, quint32, quint64)));

		connect(m_pEventMonitor, SIGNAL(ProcessEvent(int, quint32, QString, QString, quint32, quint64)), this, SLOT(OnProcessEvent(int, quint32, QString, QString, quint32, quint64)));

		if (m_pEventMonitor->Init())
			return;
	}

	delete m_pEventMonitor;
	m_pEventMonitor = NULL;
}

void CWindowsAPI::MonitorFW(bool bEnable)
{
	if (bEnable == (m_pFirewallMonitor != NULL))
		return;

	if (bEnable)
	{
		// Note: the FwpmNetEventSubscribe mechanism, does not seam to provide a PID, WTF?!
		//			So instead we wil enable the firewall auditing policy and monitor the event log :p
		//m_pFirewallMonitor = new CFirewallMonitor();
		m_pFirewallMonitor = new CFwEventMonitor();

		connect(m_pFirewallMonitor, SIGNAL(NetworkEvent(int, quint64, quint64, quint32, quint32, const QHostAddress&, quint16, const QHostAddress&, quint16)), this, SLOT(OnNetworkEvent(int, quint64, quint64, quint32, quint32, QHostAddress, quint16, QHostAddress, quint16)));

		if (m_pFirewallMonitor->Init())
			return;
	}

	delete m_pFirewallMonitor;
	m_pFirewallMonitor = NULL;
}

STATUS CWindowsAPI::MonitorDbg(CWinDbgMonitor::EModes Mode)
{
	if (Mode == GetDbgMonitor())
		return OK;

	if (Mode != CWinDbgMonitor::eNone)
	{
		if (!m_pDebugMonitor)
		{
			m_pDebugMonitor = new CWinDbgMonitor();
			connect(m_pDebugMonitor, SIGNAL(DebugMessage(quint64, const QString&, const QDateTime&)), this, SLOT(OnDebugMessage(quint64, const QString&, const QDateTime&)));
		}

		STATUS status = m_pDebugMonitor->SetMonitor(Mode);

		foreach(const CProcessPtr& pProcess, m_ProcessMap)
		{
			bool bSystem = (pProcess->GetProcessId() == (quint64)SYSTEM_PROCESS_ID);
			if((bSystem ? (Mode & CWinDbgMonitor::eKernel) : (Mode & CWinDbgMonitor::eUser)) == 0)
				pProcess->ClearDebugMessages();
		}

		return status;
	}
	
	delete m_pDebugMonitor;
	m_pDebugMonitor = NULL;
	return OK;
}

void CWindowsAPI::OnDebugMessage(quint64 PID, const QString& Message, const QDateTime& TimeStamp)
{
	CProcessPtr pProcess = GetProcessByID(PID, true);
	pProcess->AddDebugMessage(Message, TimeStamp);
}

// PhpUpdateCpuInformation
quint64 CWindowsAPI::UpdateCpuStats(bool SetCpuUsage)
{
	QWriteLocker Locker(&m_StatsMutex);

	PSYSTEM_PROCESSOR_PERFORMANCE_INFORMATION CpuInformation = new SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION[PhSystemBasicInformation.NumberOfProcessors];
    NtQuerySystemInformation(SystemProcessorPerformanceInformation, CpuInformation, sizeof(SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION) * (ULONG)PhSystemBasicInformation.NumberOfProcessors, NULL);

	memset(&m->CpuTotals, 0, sizeof(SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION));
	

	quint64 totalTime;
    for (ulong i = 0; i < (ulong)PhSystemBasicInformation.NumberOfProcessors; i++)
    {
        PSYSTEM_PROCESSOR_PERFORMANCE_INFORMATION cpuInfo = &CpuInformation[i];

        cpuInfo->KernelTime.QuadPart -= cpuInfo->IdleTime.QuadPart;

        m->CpuTotals.DpcTime.QuadPart += cpuInfo->DpcTime.QuadPart;
        m->CpuTotals.IdleTime.QuadPart += cpuInfo->IdleTime.QuadPart;
        m->CpuTotals.InterruptCount += cpuInfo->InterruptCount;
        m->CpuTotals.InterruptTime.QuadPart += cpuInfo->InterruptTime.QuadPart;
        m->CpuTotals.KernelTime.QuadPart += cpuInfo->KernelTime.QuadPart;
        m->CpuTotals.UserTime.QuadPart += cpuInfo->UserTime.QuadPart;

		SCpuStats& CpuStats = m_CpusStats[i];

		CpuStats.KernelDelta.Update(cpuInfo->KernelTime.QuadPart);
		CpuStats.UserDelta.Update(cpuInfo->UserTime.QuadPart);
		CpuStats.IdleDelta.Update(cpuInfo->IdleTime.QuadPart);

        if (SetCpuUsage)
        {
            totalTime = CpuStats.KernelDelta.Delta + CpuStats.UserDelta.Delta + CpuStats.IdleDelta.Delta;

			CpuStats.KernelUsage = totalTime != 0 ? (float)CpuStats.KernelDelta.Delta / totalTime : 0.0f;
			CpuStats.UserUsage = totalTime != 0 ? (float)CpuStats.UserDelta.Delta / totalTime : 0.0f;
        }
    }

	m_CpuStats.KernelDelta.Update(m->CpuTotals.KernelTime.QuadPart);
	m_CpuStats.UserDelta.Update(m->CpuTotals.UserTime.QuadPart);
	m_CpuStats.IdleDelta.Update(m->CpuTotals.IdleTime.QuadPart);

    totalTime = m_CpuStats.KernelDelta.Delta + m_CpuStats.UserDelta.Delta + m_CpuStats.IdleDelta.Delta;

    if (SetCpuUsage)
    {
		totalTime = m_CpuStats.KernelDelta.Delta + m_CpuStats.UserDelta.Delta + m_CpuStats.IdleDelta.Delta;

		m_CpuStats.KernelUsage = totalTime != 0 ? (float)m_CpuStats.KernelDelta.Delta / totalTime : 0.0f;
		m_CpuStats.UserUsage = totalTime != 0 ? (float)m_CpuStats.UserDelta.Delta / totalTime : 0.0f;
    }

	delete[] CpuInformation;


	//////////////////////////////
	// Update CPU Clock speeds

    if (m->PreviousPerformanceDistribution)
        PhFree(m->PreviousPerformanceDistribution);
    m->PreviousPerformanceDistribution = m->CurrentPerformanceDistribution;
    m->CurrentPerformanceDistribution = NULL;
    PhSipQueryProcessorPerformanceDistribution((PVOID*)&m->CurrentPerformanceDistribution);


	// ToDo: don't just look on [0] use all cpus

	double cpuGhz = 0;
	double cpuFraction = 0;
    if (PhSipGetCpuFrequencyFromDistribution(m->CurrentPerformanceDistribution, m->PreviousPerformanceDistribution, &cpuFraction))
        cpuGhz = (double)m->PowerInformation[0].MaxMhz * cpuFraction / 1000;
	else
		cpuGhz = (double)m->PowerInformation[0].CurrentMhz / 1000;
   
	m_CpuBaseClock = (double)m->PowerInformation[0].MaxMhz / 1000;
	m_CpuCurrentClock = cpuGhz;

    return totalTime;
}
//

// PhpUpdateCpuCycleInformation
quint64 CWindowsAPI::UpdateCpuCycleStats()
{			
	QWriteLocker Locker(&m_StatsMutex);

    // Idle

    // We need to query this separately because the idle cycle time in SYSTEM_PROCESS_INFORMATION doesn't give us data for individual processors.
    NtQuerySystemInformation(SystemProcessorIdleCycleTimeInformation, m->CpuIdleCycleTime, sizeof(LARGE_INTEGER) * PhSystemBasicInformation.NumberOfProcessors, NULL);

	quint64 totalIdle = 0;
    for (ulong i = 0; i < (ulong)PhSystemBasicInformation.NumberOfProcessors; i++)
        totalIdle += m->CpuIdleCycleTime[i].QuadPart;

	m->CpuIdleCycleDelta.Update(totalIdle);


    // System
    NtQuerySystemInformation(SystemProcessorCycleTimeInformation, m->CpuSystemCycleTime, sizeof(LARGE_INTEGER) * PhSystemBasicInformation.NumberOfProcessors, NULL);

    quint64 totalSys = 0;
    for (ulong i = 0; i < (ulong)PhSystemBasicInformation.NumberOfProcessors; i++)
        totalSys += m->CpuSystemCycleTime[i].QuadPart;

	m->CpuSystemCycleDelta.Update(totalSys);	


	return m->CpuIdleCycleDelta.Delta;
}
//

// PhpUpdateCpuCycleUsageInformation
void CWindowsAPI::UpdateCPUCycles(quint64 TotalCycleTime, quint64 IdleCycleTime)
{
    FLOAT baseCpuUsage;
    FLOAT totalTimeDelta;
    ULONG64 totalTime;

    // Cycle time is not only lacking for kernel/user components, but also for individual
    // processors. We can get the total idle cycle time for individual processors but
    // without knowing the total cycle time for individual processors, this information
    // is useless.
    //
    // We'll start by calculating the total CPU usage, then we'll calculate the kernel/user
    // components. In the event that the corresponding CPU time deltas are zero, we'll split
    // the CPU usage evenly across the kernel/user components. CPU usage for individual
    // processors is left untouched, because it's too difficult to provide an estimate.
    //
    // Let I_1, I_2, ..., I_n be the idle cycle times and T_1, T_2, ..., T_n be the
    // total cycle times. Let I'_1, I'_2, ..., I'_n be the idle CPU times and T'_1, T'_2, ...,
    // T'_n be the total CPU times.
    // We know all I'_n, T'_n and I_n, but we only know sigma(T). The "real" total CPU usage is
    // sigma(I)/sigma(T), and the "real" individual CPU usage is I_n/T_n. The problem is that
    // we don't know T_n; we only know sigma(T). Hence we need to find values i_1, i_2, ..., i_n
    // and t_1, t_2, ..., t_n such that:
    // sigma(i)/sigma(t) ~= sigma(I)/sigma(T), and
    // i_n/t_n ~= I_n/T_n
    //
    // Solution 1: Set i_n = I_n and t_n = sigma(T)*T'_n/sigma(T'). Then:
    // sigma(i)/sigma(t) = sigma(I)/(sigma(T)*sigma(T')/sigma(T')) = sigma(I)/sigma(T), and
    // i_n/t_n = I_n/T'_n*sigma(T')/sigma(T) ~= I_n/T_n since I_n/T'_n ~= I_n/T_n and sigma(T')/sigma(T) ~= 1.
    // However, it is not guaranteed that i_n/t_n <= 1, which may lead to CPU usages over 100% being displayed.
    //
    // Solution 2: Set i_n = I'_n and t_n = T'_n. Then:
    // sigma(i)/sigma(t) = sigma(I')/sigma(T') ~= sigma(I)/sigma(T) since I'_n ~= I_n and T'_n ~= T_n.
    // i_n/t_n = I'_n/T'_n ~= I_n/T_n as above.
    // Not scaling at all is currently the best solution, since it's fast, simple and guarantees that i_n/t_n <= 1.

    baseCpuUsage = TotalCycleTime ? 1 - (FLOAT)IdleCycleTime / TotalCycleTime : 0;
    totalTimeDelta = (FLOAT)(m_CpuStats.KernelDelta.Delta + m_CpuStats.UserDelta.Delta);

    if (totalTimeDelta != 0)
    {
        m_CpuStats.KernelUsage = totalTimeDelta != 0 ? baseCpuUsage * ((FLOAT)m_CpuStats.KernelDelta.Delta / totalTimeDelta) : 0;
        m_CpuStats.UserUsage = totalTimeDelta != 0 ? baseCpuUsage * ((FLOAT)m_CpuStats.UserDelta.Delta / totalTimeDelta) : 0;
    }
    else
    {
        m_CpuStats.KernelUsage = baseCpuUsage / 2;
        m_CpuStats.UserUsage = baseCpuUsage / 2;
    }

    for (ulong i = 0; i < (ulong)PhSystemBasicInformation.NumberOfProcessors; i++)
    {
		SCpuStats& CpuStats = m_CpusStats[i];

        totalTime = CpuStats.KernelDelta.Delta + CpuStats.UserDelta.Delta + CpuStats.IdleDelta.Delta;

        if (totalTime != 0)
        {
            CpuStats.KernelUsage = (FLOAT)CpuStats.KernelDelta.Delta / totalTime;
            CpuStats.UserUsage = (FLOAT)CpuStats.UserDelta.Delta / totalTime;
        }
        else
        {
            CpuStats.KernelUsage = 0;
            CpuStats.UserUsage = 0;
        }
    }
}
//

void CWindowsAPI::UpdatePerfStats()
{
	SYSTEM_PERFORMANCE_INFORMATION PerfInformation;
	NtQuerySystemInformation(SystemPerformanceInformation, &PerfInformation, sizeof(SYSTEM_PERFORMANCE_INFORMATION), NULL);

	QWriteLocker Locker(&m_StatsMutex);

	m_Stats.Io.SetRead(PerfInformation.IoReadTransferCount.QuadPart, PerfInformation.IoReadOperationCount);
	m_Stats.Io.SetWrite(PerfInformation.IoWriteTransferCount.QuadPart, PerfInformation.IoWriteOperationCount);
	m_Stats.Io.SetOther(PerfInformation.IoOtherTransferCount.QuadPart, PerfInformation.IoOtherOperationCount);

	//SYSTEM_INFO SystemInfo;
	//GetSystemInfo(&SystemInfo);
	//SystemInfo.dwPageSize // todo: use this instead of PAGE_SIZE

	//m_Stats.MMapIo.ReadRaw = m->PageReadCount.FixValue(PerfInformation.PageReadCount) * SystemInfo.dwPageSize;
	m_Stats.MMapIo.ReadRaw = (m->PageReadCount.FixValue(PerfInformation.PageReadCount) + m->CacheReadCount.FixValue(PerfInformation.CacheReadCount)) * PAGE_SIZE;
	m_Stats.MMapIo.ReadCount = (quint64)PerfInformation.PageReadIoCount + (quint64)PerfInformation.CacheIoCount;
	
	//m_Stats.MMapIo.WriteRaw = ((quint64)PerfInformation.MappedPagesWriteCount + (quint64)PerfInformation.DirtyPagesWriteCount + (quint64)PerfInformation.CcLazyWritePages) * SystemInfo.dwPageSize;
	m_Stats.MMapIo.WriteRaw = (m->MappedPagesWriteCount.FixValue(PerfInformation.MappedPagesWriteCount) + m->DirtyPagesWriteCount.FixValue(PerfInformation.DirtyPagesWriteCount) + m->CcLazyWritePages.FixValue(PerfInformation.CcLazyWritePages)) * PAGE_SIZE;
	m_Stats.MMapIo.WriteCount = (quint64)PerfInformation.MappedWriteIoCount + (quint64)PerfInformation.DirtyWriteIoCount + (quint64)PerfInformation.CcLazyWriteIos;

	m_CpuStats.PageFaultsDelta.Update(PerfInformation.PageFaultCount);
	m_CpuStats.PageReadsDelta.Update(PerfInformation.PageReadCount);
	m_CpuStats.PageFileWritesDelta.Update(PerfInformation.DirtyPagesWriteCount);
	m_CpuStats.MappedWritesDelta.Update(PerfInformation.MappedPagesWriteCount);

	if (PerfInformation.PagedPoolAllocs || PerfInformation.PagedPoolFrees || PerfInformation.NonPagedPoolAllocs || PerfInformation.NonPagedPoolFrees)
	{
		m->PoolStatsOk = true;
		m_CpuStats.PagedAllocsDelta.Update(PerfInformation.PagedPoolAllocs);
		m_CpuStats.PagedFreesDelta.Update(PerfInformation.PagedPoolFrees);
		m_CpuStats.NonPagedAllocsDelta.Update(PerfInformation.NonPagedPoolAllocs);
		m_CpuStats.NonPagedFreesDelta.Update(PerfInformation.NonPagedPoolFrees);
	}

	m_CommitedMemory = UInt32x32To64(PerfInformation.CommittedPages, PAGE_SIZE);
	m_CommitedMemoryPeak = UInt32x32To64(PerfInformation.PeakCommitment, PAGE_SIZE);
	m_MemoryLimit = UInt32x32To64(PerfInformation.CommitLimit, PAGE_SIZE);
	m_PagedPool = UInt32x32To64(PerfInformation.PagedPoolPages, PAGE_SIZE);
	m_PersistentPagedPool = UInt32x32To64(PerfInformation.ResidentPagedPoolPage, PAGE_SIZE);
	m_NonPagedPool = UInt32x32To64(PerfInformation.NonPagedPoolPages, PAGE_SIZE);
	m_PhysicalUsed = UInt32x32To64(PhSystemBasicInformation.NumberOfPhysicalPages - PerfInformation.AvailablePages, PAGE_SIZE);
	m_CacheMemory = UInt32x32To64(PerfInformation.ResidentSystemCachePage, PAGE_SIZE);
	m_KernelMemory = UInt32x32To64(PerfInformation.ResidentSystemCodePage, PAGE_SIZE);
	m_DriverMemory = UInt32x32To64(PerfInformation.ResidentSystemDriverPage, PAGE_SIZE);

	quint64 TotalSwapMemory = 0;
	quint64 SwapedOutMemory = 0;

	PVOID PageFiles;
	if (NT_SUCCESS(PhEnumPagefiles(&PageFiles)))
    {
		m_PageFiles.clear();

		for (PSYSTEM_PAGEFILE_INFORMATION pagefile = PH_FIRST_PAGEFILE(PageFiles); pagefile; pagefile = PH_NEXT_PAGEFILE(pagefile))
		{
			TotalSwapMemory += UInt32x32To64(pagefile->TotalSize, PAGE_SIZE);
			SwapedOutMemory += UInt32x32To64(pagefile->TotalInUse, PAGE_SIZE);

	        PPH_STRING fileName = PhCreateStringFromUnicodeString(&pagefile->PageFileName);
		    PPH_STRING newFileName = PhGetFileName(fileName);
			PhDereferenceObject(fileName);

			SPageFile PageFile;
			PageFile.Path = CastPhString(newFileName);
			PageFile.TotalSize = UInt32x32To64(pagefile->TotalSize, PAGE_SIZE);
			PageFile.TotalInUse = UInt32x32To64(pagefile->TotalInUse, PAGE_SIZE);
			PageFile.PeakUsage = UInt32x32To64(pagefile->PeakUsage, PAGE_SIZE);
			m_PageFiles.append(PageFile);
		}

        PhFree(PageFiles);
    }

	m_TotalSwapMemory = TotalSwapMemory;
	m_SwapedOutMemory = SwapedOutMemory;

    ULONG64 dpcCount = 0;
    if (NT_SUCCESS(NtQuerySystemInformation(SystemInterruptInformation, m->InterruptInformation, sizeof(SYSTEM_INTERRUPT_INFORMATION) * PhSystemBasicInformation.NumberOfProcessors, NULL)))
    {
        for (int i = 0; i < PhSystemBasicInformation.NumberOfProcessors; i++)
            dpcCount += m->InterruptInformation[i].DpcCount;
    }

	m_CpuStats.ContextSwitchesDelta.Update(PerfInformation.ContextSwitches);
	m_CpuStats.InterruptsDelta.Update(m->CpuTotals.InterruptCount);
	m_CpuStats.DpcsDelta.Update(dpcCount);
	m_CpuStats.SystemCallsDelta.Update(PerfInformation.SystemCalls);	
}

void CWindowsAPI::UpdateSambaStats()
{
	QWriteLocker Locker(&m_StatsMutex);

	STAT_WORKSTATION_0* wrkStat = NULL;
	if (NT_SUCCESS(NetStatisticsGet(NULL, (PWSTR)L"LanmanWorkstation", 0, 0, (LPBYTE*)&wrkStat)) && wrkStat != NULL)
	{
		m_Stats.SambaClient.SetReceive(wrkStat->BytesReceived.QuadPart, 0 /*wrkStat->SmbsReceived*/);
		m_Stats.SambaClient.SetSend(wrkStat->BytesTransmitted.QuadPart, 0 /*wrkStat->SmbsTransmitted*/);

		NetApiBufferFree(wrkStat);
	}

	_STAT_SERVER_0* srvStat = NULL;
	if (NT_SUCCESS(NetStatisticsGet(NULL, (PWSTR)L"LanmanServer", 0, 0, (LPBYTE*)&srvStat)) && srvStat != NULL)
	{
		m_Stats.SambaServer.SetReceive((LARGE_INTEGER { srvStat->sts0_bytesrcvd_low, (LONG)srvStat->sts0_bytesrcvd_high }).QuadPart, 0 /*???*/);
		m_Stats.SambaServer.SetSend((LARGE_INTEGER { srvStat->sts0_bytessent_low, (LONG)srvStat->sts0_bytessent_high }).QuadPart, 0 /*???*/);

		NetApiBufferFree(srvStat);
	}
}

bool CWindowsAPI::UpdateAll()
{
#ifdef _DEBUG
	static quint64 start = 0;

	//if(start)
	//	qDebug() << "time passed since last UpdateAll" << (GetCurCycle() - start) / 1000000.0 << "s";

	start = GetCurCycle();
#endif

	UpdateProcessList();
	UpdateSocketList();

	UpdateSysStats();

	UpdateServiceList();

#ifdef _DEBUG
	//qDebug() << "UpdateAll took" << (GetCurCycle() - start) / 1000000.0 << "s";
#endif
	return true;
}

bool CWindowsAPI::UpdateSysStats()
{
	m_pGpuMonitor->UpdateGpuStats();
	m_pNetMonitor->UpdateNetStats();
	m_pDiskMonitor->UpdateDiskStats();

	//if (m_pSandboxieAPI)
	//	m_pSandboxieAPI->UpdateSandboxes();

	UpdatePerfStats();

	UpdateSambaStats();

	QWriteLocker StatsLocker(&m_StatsMutex);
	m_Stats.UpdateStats();

	return true;
}

bool CWindowsAPI::UpdateProcessList()
{
	bool EnableCycleCpuUsage = theConf->GetBool("Options/EnableCycleCpuUsage", true);
	int iLinuxStyleCPU = theConf->GetInt("Options/LinuxStyleCPU", 2);

	quint64 sysTotalTime = UpdateCpuStats(!EnableCycleCpuUsage); // total time for this update period
	quint64 sysTotalCycleTime = 0; // total cycle time for this update period
    quint64 sysIdleCycleTime = EnableCycleCpuUsage ? UpdateCpuCycleStats() : 0; // total idle cycle time for this update period
	quint64 sysTotalTimePerCPU = sysTotalTime / m_CpuCount;

	QSet<quint64> Added;
	QSet<quint64> Changed;
	QSet<quint64> Removed;

	PVOID processes;
	bool bFullProcessInfo = (WindowsVersion >= WINDOWS_8) && RootAvaiable();
	if (!bFullProcessInfo || !NT_SUCCESS(PhEnumProcessesEx(&processes, SystemFullProcessInformation)))
	{
		bFullProcessInfo = false; // API not supported
		if (!NT_SUCCESS(PhEnumProcesses(&processes)))
			return false;
	}

	// Comment from: procprv.c
    // Add the fake processes to the PID std::list.
    //
    // On Windows 7 the two fake processes are merged into "Interrupts" since we can only get cycle
    // time information both DPCs and Interrupts combined.

    if (EnableCycleCpuUsage)
    {
        m->InterruptsProcessInformation.KernelTime.QuadPart = m->CpuTotals.DpcTime.QuadPart + m->CpuTotals.InterruptTime.QuadPart;
        m->InterruptsProcessInformation.CycleTime = m->CpuSystemCycleDelta.Value;
        sysTotalCycleTime += m->CpuSystemCycleDelta.Delta;
    }
    else
    {
        m->DpcsProcessInformation.KernelTime = m->CpuTotals.DpcTime;
        m->InterruptsProcessInformation.KernelTime = m->CpuTotals.InterruptTime;
    }
	//
	// The two invented processes have no start time of their own - they are
	// memset structures, so they claimed the epoch, and the Start Time column
	// read 01.01.1970 while a viewer watching through a daemon showed nothing
	// at all.
	//
	// Interrupts and DPCs have been serviced since the machine came up, so the
	// boot instant is the honest answer.
	//
	// Taken from the System process rather than from
	// SystemTimeOfDayInformation.BootTime, which is an absolute time but not
	// this one: it is adjusted for the time the machine spent asleep, so that
	// CurrentTime minus BootTime equals the uptime GetTickCount64 reports.
	// After a night suspended it therefore names an instant the machine was
	// not switched on at - measured here as 19:10 against a real boot of
	// 09:04, ten hours of sleep apart.
	//
	// The System process is created at the real boot, is in the same units as
	// every other CreateTime here and comes out of the same snapshot, so it
	// costs nothing and cannot disagree with the rest of the list. Measured:
	// 09:04:38 against a reported boot of 09:04:29.
	//
	// Once. A machine does not boot twice while this object lives.
	//
	bool bSetFakeCreateTime = !m->InterruptsProcessInformation.CreateTime.QuadPart;

	float CpuStatsDPCUsage = 0;

	quint32 newTotalProcesses = 0;
	quint32 newTotalThreads = 0;
	quint32 newTotalHandles = 0;

	quint32 newTotalGuiObjects = 0;
	quint32 newTotalUserObjects = 0;
	quint32 newTotalWndObjects = EnumWindows();

	bool MonitorTokenChange = theConf->GetBool("Options/MonitorTokenChange", false);

	/*if (!HasExtProcInfo() || theConf->GetBool("Options/DiskAlwaysUseETW", false))
		m_UseDiskCounters = eDontUse;
	else if (m_pDiskMonitor->AllDisksSupported())
		m_UseDiskCounters = eUseForSystem;
	else
		m_UseDiskCounters = eForProgramsOnly;*/

	m_UseDiskCounters = HasExtProcInfo() && m_pDiskMonitor->AllDisksSupported() && !theConf->GetBool("Options/DiskAlwaysUseETW", false);

	PROCESS_DISK_COUNTERS DiskCounters;
	memset(&DiskCounters, 0, sizeof(DiskCounters));

	QList<CProcessPtr> NewProcessList;

	// Copy the process Map
	QMap<SProcessUID, CProcessPtr>	OldProcesses = GetProcessMap();

	for (PSYSTEM_PROCESS_INFORMATION process = PH_FIRST_PROCESS(processes); process != NULL; )
	{
		quint64 ProcessID = (quint64)process->UniqueProcessId;

		//
		// Passed on to the two invented processes below - see bSetFakeCreateTime.
		// The System process is reached long before they are: they are appended
		// after the real list has been walked.
		//
		if (bSetFakeCreateTime && ProcessID == (quint64)SYSTEM_PROCESS_ID && process->CreateTime.QuadPart)
		{
			m->DpcsProcessInformation.CreateTime = process->CreateTime;
			m->InterruptsProcessInformation.CreateTime = process->CreateTime;
			bSetFakeCreateTime = false;
		}

		SProcessUID UID(ProcessID, process->CreateTime.QuadPart);

		// take all running processes out of the copyed std::map
		QSharedPointer<CWinProcess> pProcess = OldProcesses.take(UID).staticCast<CWinProcess>();
		bool bAdd = false;
		if (pProcess.isNull())
		{
			QWriteLocker Locker(&m_ProcessMutex);
			CProcessPtr &pProcessRef = m_ProcessMap[UID];
			if (pProcessRef.isNull()) // sometimes the proces was added already by sys mon or etw mon so only create one if non is listed
			{
				//
				// Destroyed through deleteLater, like the system that collects them.
				//
				// These objects live in their collector's thread and are called into from it -
				// UpdateHandles, UpdateThreads, UpdateModules, a stack trace - while the
				// references to them are held by views and models in the interface thread. So
				// the last reference is very often dropped on the *other* thread: a panel is
				// told to show something else, a machine goes away and its rows are pruned, and
				// a QSharedPointer with the default deleter then runs the destructor right
				// there, in the interface thread, possibly while the collector's thread is
				// inside one of these objects.
				//
				// Qt removes an object's pending events when it is destroyed, which covers a
				// call that has not started. It cannot cover one that has: by then the event has
				// been taken off the queue and the slot is running against memory the other
				// thread is about to free. That is a crash inside a member function with a
				// "this" that still looks entirely plausible.
				//
				// deleteLater posts the destruction to the object's own thread instead, where it
				// runs between events rather than during one.
				//
				pProcessRef = QSharedPointer<CWinProcess>(new CWinProcess(), &QObject::deleteLater);
				pProcessRef->SetSystem(sharedFromThis());
				m_ProcessByPID[ProcessID] = pProcessRef;
			}
			pProcess = pProcessRef.staticCast<CWinProcess>();
		}
		
		// processes can be added in this enum or by GetProcessByID called from other places (sys mon, etw mon)
		if (pProcess->GetParentUId().Get() == 0)
			NewProcessList.append(pProcess);
		
		if(!pProcess->IsFullyInitialized())
		{
			bAdd = true;
			pProcess->InitStaticData(process, bFullProcessInfo);
		}

		bool bChanged = false;
		bChanged = pProcess->UpdateDynamicData(process, bFullProcessInfo, EnableCycleCpuUsage ? 0 : (iLinuxStyleCPU == 1 ? sysTotalTimePerCPU : sysTotalTime), sysTotalTimePerCPU);

		if (EnableCycleCpuUsage)
			sysTotalCycleTime += pProcess->GetCpuStats().CycleDelta.Delta;

		//pProcess->UpdateThreadData(process, bFullProcessInfo, EnableCycleCpuUsage ? 0 : (iLinuxStyleCPU ? sysTotalTimePerCPU : sysTotalTime)); // a thread can ever only use one CPU to use linux style ylways

		pProcess->UpdateTokenData(MonitorTokenChange);

		pProcess->SetWndHandles(GetWindowByPID((quint64)process->UniqueProcessId).count());

		if (bAdd)
			Added.insert(ProcessID);
		else if (bChanged)
			Changed.insert(ProcessID);

		newTotalProcesses++;
        newTotalThreads += process->NumberOfThreads;
        newTotalHandles += process->HandleCount;
		
		newTotalGuiObjects += pProcess->GetGdiHandles();
		newTotalUserObjects += pProcess->GetUserHandles();

		//if (m_UseDiskCounters == eUseForSystem && PH_IS_REAL_PROCESS_ID(process->UniqueProcessId))
		if (m_UseDiskCounters && PH_IS_REAL_PROCESS_ID(process->UniqueProcessId))
		{
			PSYSTEM_PROCESS_INFORMATION_EXTENSION processExtension = bFullProcessInfo ? PH_EXTENDED_PROCESS_EXTENSION(process) : PH_PROCESS_EXTENSION(process);
			DiskCounters.BytesRead += processExtension->DiskCounters.BytesRead;
			DiskCounters.BytesWritten += processExtension->DiskCounters.BytesWritten;
			DiskCounters.FlushOperationCount += processExtension->DiskCounters.FlushOperationCount;
			DiskCounters.ReadOperationCount += processExtension->DiskCounters.ReadOperationCount;
			DiskCounters.WriteOperationCount += processExtension->DiskCounters.WriteOperationCount;
		}

        // Trick ourselves into thinking that the fake processes
        // are on the std::list.
        if (process == &m->InterruptsProcessInformation)
        {
			CpuStatsDPCUsage += pProcess->GetCpuStats().CpuUsage;
            process = NULL;
        }
        else if (process == &m->DpcsProcessInformation)
        {
			CpuStatsDPCUsage += pProcess->GetCpuStats().CpuUsage;
            process = &m->InterruptsProcessInformation;
        }
        else
        {
            process = PH_NEXT_PROCESS(process);

            if (process == NULL)
            {
                if (EnableCycleCpuUsage)
                    process = &m->InterruptsProcessInformation;
                else
                    process = &m->DpcsProcessInformation;
            }
        }
	}

	foreach(auto& pProcess, NewProcessList)
	{
		auto pParent = GetProcessByID(pProcess->GetParentId()).objectCast<CWinProcess>();
		if(pParent)
			pProcess->SetParentUId(SProcessUID(pParent->GetProcessId(), pParent->GetRawCreateTime()));
		else
		{
#ifdef _DEBUG
			qDebug() << "Parent process not found for PID" << pProcess->GetProcessId() << "Parent PID:" << pProcess->GetParentId();
#endif
			pProcess->SetParentUId(SProcessUID(pProcess->GetParentId(), time(NULL) * 1000));
		}
	}

	QMap<quint64, CProcessPtr>	Processes = GetProcessList();

	if (EnableCycleCpuUsage)
	{
		quint64 sysTotalCycleTimePerCPU = sysTotalCycleTime / m_CpuCount;

		foreach(const CProcessPtr& pProcess, Processes)
		{
			if (pProcess->IsMarkedForRemoval())
				continue;

			pProcess.staticCast<CWinProcess>()->UpdateCPUCycles(iLinuxStyleCPU == 1 ? sysTotalTimePerCPU : sysTotalTime, iLinuxStyleCPU == 1 ? sysTotalCycleTimePerCPU : sysTotalCycleTime);
		}

		UpdateCPUCycles(sysTotalCycleTime, sysIdleCycleTime);
	}

	// parent retention
	QMap<quint64, int> ChildCount;
	if (theConf->GetBool("Options/EnableParentRetention", true))
	{
		foreach(const CProcessPtr& pProcess, Processes) {
			CProcessPtr pParent = Processes.value(pProcess->GetParentId());
			if (!pParent.isNull() && pProcess->ValidateParent(pParent.data()))
				ChildCount[pProcess->GetParentId()]++;
		}
	}

	// purle all processes left as thay are not longer running

	QWriteLocker Locker(&m_ProcessMutex);
	foreach(SProcessUID UID, OldProcesses.keys())
	{
		QSharedPointer<CWinProcess> pProcess = m_ProcessMap.value(UID).staticCast<CWinProcess>();
		if (pProcess->CanBeRemoved() && !ChildCount.contains(pProcess->GetProcessId()))
		{
			auto F = m_ProcessByPID.find(pProcess->GetProcessId());
			if (F != m_ProcessByPID.end()) {
				if(F.value() == pProcess)
					m_ProcessByPID.erase(F);
			}
			m_ProcessMap.remove(UID);
			Removed.insert(pProcess->GetProcessId());
		}
		else if (!pProcess->IsMarkedForRemoval())
		{
			if (pProcess->IsHiddenProcess() && pProcess->CheckIsRunning())
				continue;

			pProcess->MarkForRemoval();
			pProcess->UnInit();
			Changed.insert(pProcess->GetProcessId());
		}
	}
	Locker.unlock();

	// Cache processes for later use when updating threads
	QWriteLocker ProcLocker(&m->ProcLocker);
	if (m->Processes)
		PhFree(m->Processes);
	m->Processes = processes;
	m->bFullProcessInfo = bFullProcessInfo;
	m->sysTotalTime = sysTotalTime;
	m->sysTotalCycleTime = sysTotalCycleTime;
	ProcLocker.unlock();

	// PhFree(processes);

	emit ProcessListUpdated(Added, Changed, Removed);

	QWriteLocker StatsLocker(&m_StatsMutex);

	m_TotalProcesses = newTotalProcesses;
    m_TotalThreads = newTotalThreads;
    m_TotalHandles = newTotalHandles;

	m_TotalGuiObjects = newTotalGuiObjects;
	m_TotalUserObjects = newTotalUserObjects;
	m_TotalWndObjects = newTotalWndObjects;

	m_CpuStatsDPCUsage = CpuStatsDPCUsage; // & interrupts

	//if (m_UseDiskCounters == eUseForSystem)
	if (m_UseDiskCounters)
	{
		m_Stats.Disk.SetRead(DiskCounters.BytesRead, DiskCounters.ReadOperationCount);
		m_Stats.Disk.SetWrite(DiskCounters.BytesWritten, DiskCounters.WriteOperationCount);
		// DiskCounters.FlushOperationCount // todo
	}

	return true;
}

int CWindowsAPI::FindHiddenProcesses()
{
	int count = 0;

	PVOID processes; // get the most up do date std::list
	if (!NT_SUCCESS(PhEnumProcesses(&processes)))
		return count; 

	HANDLE processHandle = NULL;
	for (;;)
	{
		HANDLE enumProcessHandle;
		if (!NT_SUCCESS(NtGetNextProcess(processHandle, PROCESS_QUERY_LIMITED_INFORMATION, 0, 0, &enumProcessHandle)))
			break;
		if(processHandle != NULL)
			NtClose(processHandle);
		processHandle = enumProcessHandle;

		PROCESS_EXTENDED_BASIC_INFORMATION basicInfo;
		if (!NT_SUCCESS(PhGetProcessExtendedBasicInformation(processHandle, &basicInfo)))
			continue; // wa cant do anythign with this one
		
		if (PhFindProcessInformation(processes, basicInfo.BasicInfo.UniqueProcessId))
			continue; // already known
			
		QSharedPointer<CWinProcess> pProcess = GetProcessByID((quint64)basicInfo.BasicInfo.UniqueProcessId, true).staticCast<CWinProcess>();
		if (!pProcess)
			continue; // should not happen but in case
		
		if (!basicInfo.IsProcessDeleting) {
			pProcess->MarkAsHidden();
			count++;
		}

		if (!pProcess->IsFullyInitialized())
		{
			pProcess->SetParentId((quint64)basicInfo.BasicInfo.InheritedFromUniqueProcessId);

			KERNEL_USER_TIMES times;
			if (NT_SUCCESS(PhGetProcessTimes(processHandle, &times)))
				pProcess->SetRawCreateTime(times.CreateTime.QuadPart);

			if (!pProcess->IsHandleValid())
			{
				PPH_STRING fileName;
				if (NT_SUCCESS(PhGetProcessImageFileName(processHandle, &fileName)))
				{
					QString FileName = CastPhString(PhGetFileName(fileName));
					QString FileNameNt = CastPhString(fileName);
					pProcess->SetFileName(FileName, FileNameNt);

					int pos = FileName.lastIndexOf("\\");
					pProcess->SetName(FileName.mid(pos + 1));
				}
			}
		}
	}
	if(processHandle != NULL)
		NtClose(processHandle);

    PhFree(processes);

	return count;
}

bool CWindowsAPI::UpdateThreads(CWinProcess* pProcess)
{
	HANDLE ProcessId = (HANDLE)pProcess->GetProcessId();

	QReadLocker Locker(&m->ProcLocker);
	PSYSTEM_PROCESS_INFORMATION process = m->Processes ? PhFindProcessInformation(m->Processes, ProcessId) : NULL;
	if (process == NULL)
		return false;

	bool EnableCycleCpuUsage = theConf->GetBool("Options/EnableCycleCpuUsage", true);
	int iLinuxStyleCPU = theConf->GetInt("Options/LinuxStyleCPU", 2);

	return pProcess->UpdateThreadData(process, m->bFullProcessInfo, iLinuxStyleCPU ? (m->sysTotalTime / m_CpuCount) : m->sysTotalTime, EnableCycleCpuUsage ? (iLinuxStyleCPU ? (m->sysTotalCycleTime / m_CpuCount) : m->sysTotalCycleTime) : 0);
}

QSharedPointer<CWinProcess> CWindowsAPI::TryAddProcessByID_NoLock(quint64 ProcessId)
{
	QSharedPointer<CWinProcess> pProcess = m_ProcessByPID.value(ProcessId).staticCast<CWinProcess>();
	if(pProcess) // just in case between CSystemAPI::GetProcessByID and QWriteLocker something happened
		return pProcess;

	// Destroyed through deleteLater; see the note in UpdateProcessList.
	pProcess = QSharedPointer<CWinProcess>(new CWinProcess(), &QObject::deleteLater);
	pProcess->SetSystem(sharedFromThis());
	pProcess->moveToThread(this->thread());
	pProcess->InitStaticData(ProcessId);
	//ASSERT(!m_ProcessList.contains(ProcessId)); 
	m_ProcessMap.insert(SProcessUID(ProcessId, pProcess->GetRawCreateTime()), pProcess);
	m_ProcessByPID[ProcessId] = pProcess;

	return pProcess;
}

CProcessPtr CWindowsAPI::GetProcessByID(quint64 ProcessId, bool bAddIfNew)
{
	QSharedPointer<CWinProcess> pProcess = CSystemAPI::GetProcessByID(ProcessId, false).staticCast<CWinProcess>();
	if (!pProcess && bAddIfNew) {
		QWriteLocker Locker(&m_ProcessMutex);
		pProcess = TryAddProcessByID_NoLock(ProcessId);
	}
	return pProcess;
}

struct CWindowsAPI__WndEnumStruct
{
	QHash<quint64, QPair<quint64, quint64> > OldWindows; // QMap<HWND, QPair<PID, TID> >

	QReadWriteLock* pWindowMutex;
	QHash<quint64, QMultiMap<quint64, quint64> >* pWindowMap; // QMap<PID, HWND>
	QHash<quint64, QPair<quint64, quint64> >* pWindowRevMap; // QMap<HWND, QPair<PID, TID> >
};

void CWindowsAPI__WndEnumProc(quint64 hWnd, /*quint64 hParent,*/ void* Param)
{
	CWindowsAPI__WndEnumStruct* pContext = (CWindowsAPI__WndEnumStruct*)Param;

	if (!pContext->OldWindows.remove(hWnd))
	{
		ULONG processId;
		ULONG threadId = GetWindowThreadProcessId((HWND)hWnd, &processId);

		QWriteLocker Locker(pContext->pWindowMutex);
		pContext->pWindowMap->operator[](processId).insertMulti(threadId, hWnd);
		pContext->pWindowRevMap->insert(hWnd, qMakePair((quint64)processId, (quint64)threadId));
	}
}

quint32 CWindowsAPI::EnumWindows()
{
	//
	// The desktops this process cannot stand on. Off unless switched on, and
	// rate limited inside - see CWndAgents, which explains why a window list
	// needs a process in the session to be enumerated at all.
	//
	CWndAgents::Instance()->Update();

	CWindowsAPI__WndEnumStruct Context;
	Context.OldWindows = m_WindowRevMap;

	Context.pWindowMutex = &m_WindowMutex;
	Context.pWindowMap = &m_WindowMap;
	Context.pWindowRevMap = &m_WindowRevMap;

	CWinWnd::EnumAllWindows(CWindowsAPI__WndEnumProc, &Context);

	QWriteLocker Locker(Context.pWindowMutex);
	for (QHash<quint64, QPair<quint64, quint64> >::iterator I = Context.OldWindows.begin(); I != Context.OldWindows.end(); ++I)
	{
		quint64 hWnd = I.key();
		QPair<quint64, quint64> PidTid = Context.pWindowRevMap->take(hWnd);

		QHash<quint64, QMultiMap<quint64, quint64> >::iterator J = Context.pWindowMap->find(PidTid.first);
		if (J != Context.pWindowMap->end())
		{
			J->remove(PidTid.second, hWnd);
			if (J->isEmpty())
				Context.pWindowMap->erase(J);
		}
	}

	return m_WindowRevMap.size();
}

void CWindowsAPI::OnHardwareChanged()
{
	m_HardwareChangePending = false;

	m_pGpuMonitor->UpdateAdapters();
	m_pNetMonitor->UpdateAdapters();
	m_pDiskMonitor->UpdateDisks();
}

quint64	CWindowsAPI::GetCpuIdleCycleTime(int index)
{
	QReadLocker Locker(&m_StatsMutex);

	if (index < PhSystemBasicInformation.NumberOfProcessors)
		return m->CpuIdleCycleTime[index].QuadPart;
	return 0;
}

static BOOLEAN NetworkImportDone = FALSE;

QMultiMap<quint64, CSocketPtr>::const_iterator FindSocketEntry(QMultiMap<quint64, CSocketPtr> &Sockets, quint64 ProcessId, quint32 ProtocolType, 
							const QHostAddress& LocalAddress, quint16 LocalPort, const QHostAddress& RemoteAddress, quint16 RemotePort, CSocketInfo::EMatchMode Mode)
{
	quint64 HashID = CSocketInfo::MkHash(ProcessId, ProtocolType, LocalAddress, LocalPort, RemoteAddress, RemotePort);

	for (QMultiMap<quint64, CSocketPtr>::const_iterator I = Sockets.constFind(HashID); I != Sockets.constEnd() && I.key() == HashID; I++)
	{
		if (I.value().staticCast<CWinSocket>()->Match(ProcessId, ProtocolType, LocalAddress, LocalPort, RemoteAddress, RemotePort, Mode))
			return I;
	}

	// no matching entry
	return Sockets.constEnd();
}

bool CWindowsAPI::UpdateSocketList()
{
	if (!NetworkImportDone)
    {
        WSADATA wsaData;
        // Make sure WSA is initialized. (wj32)
        WSAStartup(WINSOCK_VERSION, &wsaData);
        NetworkImportDone = TRUE;
    }

	// Note: Important; first we must update the DNS cache to be able to properly assign DNS entries to the sockets!!!
	if(theConf->GetBool("Options/MonitorDnsCache", false))
		UpdateDnsCache();


	QSet<quint64> Added;
	QSet<quint64> Changed;
	QSet<quint64> Removed;

	QVector<CWinSocket::SSocket> connections = CWinSocket::GetNetworkConnections();

	//QWriteLocker Locker(&m_SocketMutex);
	
	// Copy the socket std::map Map
	QMultiMap<quint64, CSocketPtr> OldSockets = GetSocketList();

	for (ulong i = 0; i < connections.size(); i++)
	{
		QSharedPointer<CWinSocket> pSocket;

		bool bAdd = false;
		QMultiMap<quint64, CSocketPtr>::const_iterator I = FindSocketEntry(OldSockets, (quint64)connections[i].ProcessId, (quint64)connections[i].ProtocolType, 
			connections[i].LocalEndpoint.Address, connections[i].LocalEndpoint.Port, connections[i].RemoteEndpoint.Address, connections[i].RemoteEndpoint.Port, CSocketInfo::eStrict);
		if (I == OldSockets.constEnd())
		{
			pSocket = QSharedPointer<CWinSocket>(new CWinSocket());
			pSocket->SetSystem(sharedFromThis());
			bAdd = pSocket->InitStaticData((quint64)connections[i].ProcessId, (quint64)connections[i].ProtocolType, 
				connections[i].LocalEndpoint.Address, connections[i].LocalEndpoint.Port, connections[i].RemoteEndpoint.Address, connections[i].RemoteEndpoint.Port);

			if ((quint64)connections[i].ProcessId)
			{
				CProcessPtr pProcess = this->GetProcessByID((quint64)connections[i].ProcessId, true); // Note: this will add the process and load some basic data if it does not already exist
				pSocket->LinkProcess(pProcess);
				pProcess->AddSocket(pSocket);
			}

			QWriteLocker Locker(&m_SocketMutex);
			m_SocketList.insertMulti(pSocket->m_HashID, pSocket);
		}
		else
		{
			pSocket = I.value().staticCast<CWinSocket>();
			OldSockets.erase(I);
		}

		bool bChanged = false;
		if (bAdd || !pSocket->HasStaticDataEx()) { // on network events we may add new, yet un enumerated, sockets 
			pSocket->InitStaticDataEx(&(connections[i]), bAdd);
			bChanged = true;
		}
		bChanged = pSocket->UpdateDynamicData(&(connections[i]));

		if (bAdd)
			Added.insert(pSocket->m_HashID);
		else if (bChanged)
			Changed.insert(pSocket->m_HashID);
	}

	quint64 UdpPersistenceTime = theConf->GetUInt64("Options/UdpPersistenceTime", 3000);
	// For UDP Traffic keep the pseudo connections listed for a while
	for (QMultiMap<quint64, CSocketPtr>::iterator I = OldSockets.begin(); I != OldSockets.end(); )
	{
		QSharedPointer<CWinSocket> pSocket = I.value().staticCast<CWinSocket>();
		bool bIsUDPPseudoCon = (pSocket->GetProtocolType() & NET_TYPE_PROTOCOL_UDP) != 0 && pSocket->GetRemotePort() != 0;

		if (!pSocket->HasStaticDataEx())
		{
			// this is eider a UDP pseudo connection bIsUDPPseudoCon == true or
			// this was a real socket, but it was closed before we could get its data from the connection Table
			pSocket->InitStaticDataEx(NULL, false);
		}
		
		if (bIsUDPPseudoCon && pSocket->GetIdleTime() < UdpPersistenceTime) // Active UDP pseudo connection
		{
			pSocket->UpdateStats();
			I = OldSockets.erase(I);
		}
		else // closed connection
		{
			quint32 State = pSocket->GetState();
			if (State != -1 && State != MIB_TCP_STATE_CLOSED)
				pSocket->SetClosed();
			I++;
		}
	}

	QWriteLocker Locker(&m_SocketMutex);
	// purge all sockets left as thay are not longer running
	for(QMultiMap<quint64, CSocketPtr>::iterator I = OldSockets.begin(); I != OldSockets.end(); ++I)
	{
		QSharedPointer<CWinSocket> pSocket = I.value().staticCast<CWinSocket>();
		if (pSocket->CanBeRemoved())
		{
			if(CProcessPtr pProcess = pSocket->GetProcess().toStrongRef().staticCast<CProcessInfo>())
				pProcess->RemoveSocket(pSocket);
			m_SocketList.remove(I.key(), I.value());
			Removed.insert(I.key());
		}
		else if (!pSocket->IsMarkedForRemoval()) 
		{
			pSocket->MarkForRemoval();
		}
	}
	Locker.unlock();

	emit SocketListUpdated(Added, Changed, Removed);

	return true;
}

CSocketPtr CWindowsAPI::FindSocket(quint64 ProcessId, quint32 ProtocolType,
	const QHostAddress& LocalAddress, quint16 LocalPort, const QHostAddress& RemoteAddress, quint16 RemotePort, CSocketInfo::EMatchMode Mode)
{
	QReadLocker Locker(&m_SocketMutex);

	QMultiMap<quint64, CSocketPtr>::const_iterator I = FindSocketEntry(m_SocketList, ProcessId, ProtocolType, LocalAddress, LocalPort, RemoteAddress, RemotePort, Mode);
	if (I == m_SocketList.constEnd())
		return CSocketPtr();
	return I.value();
}

void CWindowsAPI::AddNetworkIO(int Type, quint32 TransferSize, bool bLAN)
{
	QWriteLocker Locker(&m_StatsMutex);

	switch (Type)
	{
	case EtwNetworkReceiveType:	
		m_Stats.Net.AddReceive(TransferSize); 
		if(bLAN) 
			m_Stats.Lan.AddReceive(TransferSize); 
		break;
	case EtwNetworkSendType:	
		m_Stats.Net.AddSend(TransferSize); 
		if(bLAN) 
			m_Stats.Lan.AddSend(TransferSize); 
		break;
	}
}

void CWindowsAPI::AddDiskIO(int Type, quint32 TransferSize)
{
	QWriteLocker Locker(&m_StatsMutex);

	switch (Type)
	{
	case EtwDiskReadType:		m_Stats.Disk.AddRead(TransferSize); break;
	case EtwDiskWriteType:		m_Stats.Disk.AddWrite(TransferSize); break;
	}
}

void CWindowsAPI::OnNetworkEvent(int Type, quint64 ProcessId, quint64 ThreadId, quint32 ProtocolType, quint32 TransferSize, // note ThreadId is always -1
								QHostAddress LocalAddress, quint16 LocalPort, QHostAddress RemoteAddress, quint16 RemotePort)
{
    // Note: there is always the possibility of us receiving the event too early,
    // before the process item or network item is created. 

	bool bLAN = false;
	if (theConf->GetBool("Options/ShowLanPlot", false))
		bLAN = m_pNetMonitor->IsLanIP(RemoteAddress);

	AddNetworkIO(Type, TransferSize, bLAN);

	CSocketInfo::EMatchMode Mode = CSocketInfo::eFuzzy;

	if ((ProtocolType & NET_TYPE_PROTOCOL_UDP) != 0 && theConf->GetBool("Options/UseUDPPseudoConnectins", false))
		Mode = CSocketInfo::eStrict;

	QSharedPointer<CWinSocket> pSocket = FindSocket(ProcessId, ProtocolType, LocalAddress, LocalPort, RemoteAddress, RemotePort, Mode).staticCast<CWinSocket>();
	bool bAdd = false;
	if (pSocket.isNull())
	{
		//qDebug() << ProcessId  << Type << LocalAddress.toString() << LocalPort << RemoteAddress.toString() << RemotePort;

		pSocket = QSharedPointer<CWinSocket>(new CWinSocket());
		pSocket->SetSystem(sharedFromThis());
		bAdd = pSocket->InitStaticData(ProcessId, ProtocolType, LocalAddress, LocalPort, RemoteAddress, RemotePort);

		if (ProcessId)
		{
			CProcessPtr pProcess = this->GetProcessByID(ProcessId, true); // Note: this will add the process and load some basic data if it does not already exist
			pSocket->LinkProcess(pProcess);
			pProcess->AddSocket(pSocket);
		}

		if (Type == EvlFirewallBlocked)
			pSocket->SetBlocked();
		QWriteLocker Locker(&m_SocketMutex);
		m_SocketList.insertMulti(pSocket->m_HashID, pSocket);
	}

	QSharedPointer<CWinProcess> pProcess = pSocket->GetProcess().toStrongRef().staticCast<CWinProcess>();
    if (!pProcess.isNull())
		pProcess->AddNetworkIO(Type, TransferSize);

	pSocket->AddNetworkIO(Type, TransferSize);
}

void CWindowsAPI::OnDnsResEvent(quint64 ProcessId, quint64 ThreadId, const QString& HostName, const QStringList& Results)
{
	if (Results.size() == 1 && Results.first() == HostName)
		return;
	/*
	"192.168.163.1" "192.168.163.1;"
	"localhost" "[::1]:8307;127.0.0.1:8307;" <- wtf is this why is there a port?!
	"DESKTOP" "fe80::189a:f1c3:3e87:be81%12;192.168.10.12;"
	"telemetry.malwarebytes.com" "54.149.69.204;54.200.191.52;54.70.191.27;54.149.66.105;54.244.17.248;54.148.98.86;"
	"web.whatsapp.com" "31.13.84.51;"
	*/
	//qDebug() << HostName << Results.join(";");

	QList<QHostAddress> Addresses;
	foreach(const QString& Result, Results)
	{
		QHostAddress Address(Result);
		if (Address.isNull())
		{
			QUrl url("bla://" + Result);
			Address = QHostAddress(url.host());
		}

		if (!Address.isNull())
			Addresses.append(Address);
	}
	if (Addresses.isEmpty())
		return;

	CProcessPtr pProcess = this->GetProcessByID(ProcessId, true); // Note: this will add the process and load some basic data if it does not already exist
	if (!pProcess.isNull())
		pProcess->UpdateDns(HostName, Addresses);
}

void CWindowsAPI::OnFileEvent(int Type, quint64 FileId, quint64 ProcessId, quint64 ThreadId, const QString& FileName)
{
	// Since Windows 8, we no longer get the correct process/thread IDs in the
	// event headers for file events. 

#ifdef USE_ETW_FILE_IO
	QWriteLocker Locker(&m_FileNameMutex);

	switch (Type)
    {
    case EtwFileNameType: // Name
        break;
    case EtwFileCreateType: // FileCreate
	case EtwFileRundownType:
		m_FileNames.insert(FileId, FileName);
        break;
    case EtwFileDeleteType: // FileDelete
		m_FileNames.remove(FileId);
        break;
    }
#endif
}

#ifdef USE_ETW_FILE_IO
QString CWindowsAPI::GetFileNameByID(quint64 FileId) const
{
	QReadLocker Locker(&m_FileNameMutex);
	return m_FileNames.value(FileId, MakePlaceholder(TE_NAME_UNKNOWN_FILE));
}
#endif

void CWindowsAPI::OnDiskEvent(int Type, quint64 FileId, quint64 ProcessId, quint64 ThreadId, quint32 IrpFlags, quint32 TransferSize, quint64 HighResResponseTime)
{
	// todo: FileName ist often unknown and FileId doesn't seam to have relations to open handled
	//			we want to be able to show for eadch open file the i/o that must be doable somehow...

#ifdef USE_ETW_FILE_IO
	QString FileName = GetFileNameByID(FileId);
	qDebug() << "FileName:" << FileName;
#endif

	/*QReadLocker Locker(&m_OpenFilesMutex);
	qint64 shortest_distance = LLONG_MAX;
	for (auto I = m_HandleByObject.begin(); I != m_HandleByObject.end(); ++I)
	{
		qint64 distance = abs((long long)(I.key() - FileId));
		if(distance < shortest_distance)
			shortest_distance = distance;
	}
	qDebug() << "shortest_distance" << shortest_distance;*/

	//if (m_UseDiskCounters == eUseForSystem)
	if (m_UseDiskCounters)
		return;

	AddDiskIO(Type, TransferSize);

	//if (m_UseDiskCounters == eForProgramsOnly)
	//	return;

	QSharedPointer<CWinProcess> pProcess;
	if (ProcessId != -1)
		pProcess = GetProcessByID(ProcessId).staticCast<CWinProcess>();
	else
		pProcess = GetProcessByThreadID(ThreadId).staticCast<CWinProcess>();

	if (!pProcess.isNull())
		pProcess->AddDiskIO(Type, TransferSize);

	//pHandle->AddDiskIO(Type, TransferSize);

}

void CWindowsAPI::OnProcessEvent(int Type, quint32 ProcessId, QString CommandLine, QString FileName, quint32 ParentId, quint64 TimeStamp)
{
	if (Type != EtwProcessStarted)
		return;

	if (KphGetSystemMon())
		return; // nothing to do when the driver is helping

	QSharedPointer<CWinProcess> pProcess = GetProcessByID(ProcessId, true).staticCast<CWinProcess>();
	if (pProcess)
	{
		// Note: the etw mechanism is a bit slow so the process may be terminates already 
		//			so try at std::list to fill in what little we know from the event metadata.
		if (!pProcess->IsFullyInitialized())
		{
			pProcess->SetParentId(ParentId);
			pProcess->SetRawCreateTime(TimeStamp);

			if (!pProcess->IsHandleValid()) // check if we failed to pen the process (as it already terminated)
			{
				pProcess->SetName(FileName);
				pProcess->SetCommandLineStr(CommandLine);
				
				QString FilePath = GetPathFromCmd(CommandLine, ProcessId, FileName, ParentId);
				if (!FilePath.isEmpty())
					pProcess->SetFileName(FilePath, "\\??\\" + FilePath);
			}
		}
	}
}

bool CWindowsAPI::UpdateOpenFileList()
{
	QSet<quint64> Added;
	QSet<quint64> Changed;
	QSet<quint64> Removed;

    PSYSTEM_HANDLE_INFORMATION_EX handleInfo;
    if (!NT_SUCCESS(PhEnumHandlesEx(&handleInfo)))
        return false;

	bool bGetDanymicData = theConf->GetBool("Options/OpenFileGetPosition", false);

	quint64 TimeStamp = GetTime() * 1000;

	// Copy the handle Map
	QMap<quint64, CHandlePtr> OldHandles = GetOpenFilesList();

	//if (!KphCommsIsConnected())
	//{
	//	PhFree(handleInfo);
	//	return false;
	//}

	QMap<HANDLE, HANDLE> ProcessHandles;

	for (int i = 0; i < handleInfo->NumberOfHandles; i++)
	{
		PSYSTEM_HANDLE_TABLE_ENTRY_INFO_EX handle = &handleInfo->Handles[i];

		// Note: to make this much mroe efficient we would need to add a call to the PH driver that only executes NTSTATUS KphQueryNameObject
		//			without the need of having a valid process handle

		// Only std::list fiel handles
		if (handle->ObjectTypeIndex != g_fileObjectTypeIndex)
			continue;

		quint64 HandleID = CWinHandle::MakeID((quint64)handle->HandleValue, (quint64)handle->UniqueProcessId);

		QSharedPointer<CWinHandle> pWinHandle = OldHandles.take(HandleID).staticCast<CWinHandle>();

		bool WasReused = false;
		// Comment from: hndlprv.c
		// Also compare the object pointers to make sure a
        // different object wasn't re-opened with the same
        // handle value. This isn't 100% accurate as pool
        // addresses may be re-used, but it works well.
		if (handle->Object && !pWinHandle.isNull() && (quint64)handle->Object != pWinHandle->GetObjectAddress())
			WasReused = true;

		bool bAdd = false;
		if (pWinHandle.isNull())
		{
			pWinHandle = QSharedPointer<CWinHandle>(new CWinHandle());
			pWinHandle->SetSystem(sharedFromThis());
			bAdd = true;
		}
		
		if (WasReused)
			Removed.insert(HandleID);

		HANDLE &ProcessHandle = ProcessHandles[handle->UniqueProcessId];

		if (bAdd || WasReused || bGetDanymicData)
		{
			if (ProcessHandle == NULL)
			{
				if (!NT_SUCCESS(PhOpenProcess(&ProcessHandle, PROCESS_QUERY_INFORMATION | PROCESS_DUP_HANDLE, (HANDLE)handle->UniqueProcessId)))
					continue;
			}
		}

		if (bAdd || WasReused)
		{
			pWinHandle->InitStaticData(handle, TimeStamp);
            pWinHandle->InitExtData(handle,(quint64)ProcessHandle);	

			// ignore results without a valid file Name
			if (pWinHandle->GetFileName().isEmpty())
				continue; 

			if (bAdd)
			{
				Added.insert(HandleID);
				QWriteLocker Locker(&m_OpenFilesMutex);
				ASSERT(!m_OpenFilesList.contains(HandleID));
				m_OpenFilesList.insert(HandleID, pWinHandle);
				//m_HandleByObject.insertMulti(pWinHandle->GetObjectAddress(), pWinHandle);
			}
		}
		
		if (bGetDanymicData)
		{
			if (pWinHandle->UpdateDynamicData(handle, (quint64)ProcessHandle))
				Changed.insert(HandleID);
		}

		//if (pWinHandle->GetProcess().isNull())
		//	pWinHandle->SetProcess(GetProcessByID(handle->UniqueProcessId));
	}

	foreach(HANDLE ProcessHandle, ProcessHandles)
		NtClose(ProcessHandle);
	ProcessHandles.clear();

	PhFree(handleInfo);

	QWriteLocker Locker(&m_OpenFilesMutex);
	// purle all handles left as thay are not longer valid
	foreach(quint64 HandleID, OldHandles.keys())
	{
		QSharedPointer<CWinHandle> pWinHandle = OldHandles.value(HandleID).staticCast<CWinHandle>();
		if (pWinHandle->CanBeRemoved())
		{
			//m_HandleByObject.remove(pWinHandle->GetObjectAddress(), pWinHandle);
			m_OpenFilesList.remove(HandleID);
			Removed.insert(HandleID);
		}
		else if (!pWinHandle->IsMarkedForRemoval())
		{
			pWinHandle->MarkForRemoval();
			Changed.insert(HandleID); 
		}
	}
	Locker.unlock();
    
	emit OpenFileListUpdated(Added, Changed, Removed);

	return true;
}

VOID PhpWorkaroundWindows10ServiceTypeBug(_Inout_ LPENUM_SERVICE_STATUS_PROCESS ServieEntry)
{
    // https://github.com/processhacker2/processhacker/issues/120 (dmex)
    if (ServieEntry->ServiceStatusProcess.dwServiceType == SERVICE_WIN32)
        ServieEntry->ServiceStatusProcess.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    if (ServieEntry->ServiceStatusProcess.dwServiceType == (SERVICE_WIN32 | SERVICE_USER_SHARE_PROCESS | SERVICE_USERSERVICE_INSTANCE))
        ServieEntry->ServiceStatusProcess.dwServiceType = SERVICE_USER_SHARE_PROCESS | SERVICE_USERSERVICE_INSTANCE;
}

bool CWindowsAPI::UpdateServiceList(bool bRefresh)
{
	QSet<QString> Added;
	QSet<QString> Changed;
	QSet<QString> Removed;

    SC_HANDLE scManagerHandle = OpenSCManager(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE);

	if (!scManagerHandle)
		return false;

	ULONG numberOfServices;
    LPENUM_SERVICE_STATUS_PROCESS services;
	if (!NT_SUCCESS(PhEnumServices(&services, &numberOfServices))) {
		CloseServiceHandle(scManagerHandle);
		return false;
	}

	QMap<QString, CServicePtr> OldService = GetServiceList();

	for (ULONG i = 0; i < numberOfServices; i++)
	{
		LPENUM_SERVICE_STATUS_PROCESS service = &services[i];

        if (WindowsVersion >= WINDOWS_10_RS2)
            PhpWorkaroundWindows10ServiceTypeBug(service);

		QString Name = QString::fromWCharArray(service->lpServiceName).toLower(); // its not case sensitive

		QSharedPointer<CWinService> pService = OldService.take(Name).staticCast<CWinService>();

		bool bAdd = false;
		if (pService.isNull())
		{
			pService = QSharedPointer<CWinService>(new CWinService());
			pService->SetSystem(sharedFromThis());
			bAdd = pService->InitStaticData(service);
			QWriteLocker Locker(&m_ServiceMutex);
			ASSERT(!m_ServiceList.contains(Name));
			m_ServiceList.insert(Name, pService);
		}

		bool bChanged = false;

		quint64 uOldServicePID = pService->GetPID();
		if (pService->UpdatePID(service)) // true if changed
		{
			QWriteLocker Locker(&m_ServiceMutex);
			if (uOldServicePID != 0)
			{
				QList<QString>* pList = &m_ServiceByPID[uOldServicePID];
				pList->removeAll(Name);
				if (pList->isEmpty())
					m_ServiceByPID.remove(uOldServicePID);
			}

			quint64 uServicePID = pService->GetPID();
			if (uServicePID != 0)
			{
				QList<QString>* pList = &m_ServiceByPID[uServicePID];
				if (!pList->contains(Name)) // just in case
					pList->append(Name);
			}
			Locker.unlock();

			if (uOldServicePID)
			{
				QSharedPointer<CWinProcess> pProcess = GetProcessByID(uOldServicePID, false).staticCast<CWinProcess>();
				if(pProcess)
					pProcess->RemoveService(Name);
			}

			if (uServicePID)
			{
				QSharedPointer<CWinProcess> pProcess = GetProcessByID(uServicePID, true).staticCast<CWinProcess>();
				if(pProcess)
					pProcess->AddService(Name);
			}
		}

		bChanged = pService->UpdateDynamicData(&scManagerHandle, service, bRefresh);

		if (bAdd)
			Added.insert(Name);
		else if (bChanged)
			Changed.insert(Name);
	}

	QWriteLocker Locker(&m_ServiceMutex);
	foreach(const QString& Name, OldService.keys())
	{
		QSharedPointer<CWinService> pService = m_ServiceList.value(Name).staticCast<CWinService>();
		pService->UnInit();
		if (pService->CanBeRemoved())
		{
			m_ServiceList.remove(Name);
			Removed.insert(Name);
		}
		else if (!pService->IsMarkedForRemoval())
			pService->MarkForRemoval();
	}
	Locker.unlock();

	PhFree(services);

	CloseServiceHandle(scManagerHandle);
    
	emit ServiceListUpdated(Added, Changed, Removed);

	return true;
}

bool CWindowsAPI::UpdateDriverList() 
{
	QSet<QString> Added;
	QSet<QString> Changed;
	QSet<QString> Removed;

	PRTL_PROCESS_MODULES ModuleInfo = NULL;
	ULONG len = 0;
	NTSTATUS status = NtQuerySystemInformation(SystemModuleInformation, NULL, 0, &len);
	if (status == STATUS_INFO_LENGTH_MISMATCH)
		ModuleInfo = (PRTL_PROCESS_MODULES)malloc(len);
	
	status = NtQuerySystemInformation(SystemModuleInformation, ModuleInfo, len, NULL);
    if(!NT_SUCCESS(status))
    {
		free(ModuleInfo);
        return false;
    }
 
	QMap<QString, CDriverPtr> OldDrivers = GetDriverList();

    for(int i=0;i<ModuleInfo->NumberOfModules;i++)
    {
		PRTL_PROCESS_MODULE_INFORMATION Module = &ModuleInfo->Modules[i];
		QString BinaryPath = (char*)Module->FullPathName;

		QSharedPointer<CWinDriver> pWinDriver = OldDrivers.take(BinaryPath).staticCast<CWinDriver>();

		bool bAdd = false;
		if (pWinDriver.isNull())
		{
			pWinDriver = QSharedPointer<CWinDriver>(new CWinDriver());
			pWinDriver->SetSystem(sharedFromThis());
			bAdd = pWinDriver->InitStaticData(Module);
			QWriteLocker Locker(&m_DriverMutex);
			ASSERT(!m_DriverList.contains(BinaryPath));
			m_DriverList.insert(BinaryPath, pWinDriver);
		}

		bool bChanged = false;
		//bChanged = pWinDriver->UpdateDynamicData();
			
		if (bAdd)
			Added.insert(BinaryPath);
		else if (bChanged)
			Changed.insert(BinaryPath);
    }

	QWriteLocker Locker(&m_DriverMutex);
	foreach(const QString& Name, OldDrivers.keys())
	{
		QSharedPointer<CWinDriver> pDriver = m_DriverList.value(Name).staticCast<CWinDriver>();
		if (pDriver->CanBeRemoved())
		{
			m_DriverList.remove(Name);
			Removed.insert(Name);
		}
		else if (!pDriver->IsMarkedForRemoval())
			pDriver->MarkForRemoval();
	}
	Locker.unlock();
 
    free(ModuleInfo);

	emit DriverListUpdated(Added, Changed, Removed);

	return true; 
}

void CWindowsAPI::ClearPersistence()
{
	foreach(const CProcessPtr& pProcess, GetProcessList())
		pProcess->ClearPersistence();

	foreach(const CSocketPtr& pSocket, GetSocketList())
		pSocket->ClearPersistence();

	foreach(const CHandlePtr& pWinHandle, GetOpenFilesList())
		pWinHandle->ClearPersistence();

	foreach(const CServicePtr& pService, GetServiceList())
		pService->ClearPersistence();

	foreach(const CDriverPtr& pDriver, GetDriverList())
		pDriver->ClearPersistence();

	foreach(const CPoolEntryPtr& pPoolEntry, GetPoolTableList())
		pPoolEntry->ClearPersistence();



	m_pDnsResolver->ClearPersistence();
}

bool CWindowsAPI::UpdateRpcList(void* server, void* protocol, QMap<QString, CRpcEndpointPtr>& OldRpcTableList, QSet<QString> &Added, QSet<QString> &Changed)
{
	RPC_WSTR szStringBinding = NULL;
	RPC_BINDING_HANDLE hRpc;
	RPC_EP_INQ_HANDLE hInq;
	RPC_STATUS rpcErr;
	RPC_STATUS rpcErr2;

	rpcErr = RpcStringBindingCompose(NULL, (RPC_WSTR)protocol, (RPC_WSTR)server, NULL, NULL, &szStringBinding);
	if (rpcErr != RPC_S_OK) {
		return false;
	}

	rpcErr = RpcBindingFromStringBinding(szStringBinding, &hRpc);
	if (rpcErr != RPC_S_OK) {
		RpcStringFree(&szStringBinding);
		return false;
	}

	rpcErr = RpcMgmtEpEltInqBegin(hRpc, RPC_C_EP_ALL_ELTS, NULL, NULL, NULL, &hInq);
	if (rpcErr != RPC_S_OK) {
		RpcStringFree(&szStringBinding);
		RpcBindingFree(&hRpc);
		return false;
	}

	do {
		RPC_IF_ID IfId;					// _Out_ IfId
		RPC_BINDING_HANDLE hEnumBind;	// _Out_opt Binding: Returns binding handle from the endpoint-std::map element
		UUID uuid;						// _Out_opt ObjectUuid: Returns the object UUID from the endpoint-std::map element.
		RPC_WSTR szAnnot;				// _Out_opt Annotation: Returns the annotation string for the endpoint-std::map element. 

		rpcErr = RpcMgmtEpEltInqNext(hInq, &IfId, &hEnumBind, &uuid, &szAnnot);
		if (rpcErr == RPC_S_OK) {
			RPC_WSTR str = NULL;

			QString sIfId;
			if (UuidToString(&(IfId.Uuid), &str) == RPC_S_OK) {
				sIfId = QString::fromWCharArray((wchar_t*)str); // IfId.VersMajor, IfId.VersMinor
				RpcStringFree(&str);
			}

			QString sBinding;
			if (RpcBindingToStringBinding(hEnumBind, &str) == RPC_S_OK) {
				sBinding = QString::fromWCharArray((wchar_t*)str);
				RpcStringFree(&str);
			}

			QString ID = sIfId + " " + sBinding;
			CRpcEndpointPtr pRpcEndpoint = OldRpcTableList.take(ID);

			bool bAdd = false;
			if (pRpcEndpoint.isNull())
			{
				//
				// Built as the Windows class and kept as the portable one: the
				// list is of CRpcEndpointInfo now, so that a view reading it
				// does not have to know which machine answered.
				//
				pRpcEndpoint = QSharedPointer<CRpcEndpoint>(new CRpcEndpoint());
				pRpcEndpoint->SetSystem(sharedFromThis());
				pRpcEndpoint->m_IfId = sIfId;
				pRpcEndpoint->m_Binding = sBinding;
				QWriteLocker Locker(&m_RpcTableMutex);
				if (m_RpcTableList.contains(ID))
					continue; // skip duplicates
				//ASSERT(!m_RpcTableList.contains(ID));
				m_RpcTableList.insert(ID, pRpcEndpoint);
				pRpcEndpoint->m_Description = QString::fromWCharArray((wchar_t*)szAnnot);
			}

			//bool bChanged = false;
			//bChanged = pRpcEndpoint->UpdateDynamicData(hEnumBind);

			if (bAdd)
				Added.insert(ID);
			//else if (bChanged)
			//	Changed.insert(ID);

			RpcBindingFree(&hEnumBind);
			RpcStringFree(&szAnnot);
		}
	} while (rpcErr != RPC_X_NO_MORE_ENTRIES);

	RpcStringFree(&szStringBinding);
	RpcBindingFree(&hRpc);

	return true;
}

bool CWindowsAPI::UpdateRpcList()
{
	//if (m_RpcUpdatePending)
	//	return false;
	//m_RpcUpdatePending = true;

	QSet<QString> Added;
	QSet<QString> Changed;
	QSet<QString> Removed;

	QMap<QString, CRpcEndpointPtr> OldRpcTableList = GetRpcTableList();

	UpdateRpcList(NULL, (PWSTR)L"ncalrpc", OldRpcTableList, Added, Changed);

	/*RPC_WSTR protocols[] = {
		(RPC_WSTR)L"ncacn_ip_tcp",
		(RPC_WSTR)L"ncadg_ip_udp",
		(RPC_WSTR)L"ncacn_np",
		(RPC_WSTR)L"ncacn_nb_tcp",
		(RPC_WSTR)L"ncacn_http",
	};
	for (int i = 0; i < 5; i++) {
		UpdateRpcList(L"127.0.0.1", protocols[i], OldRpcTableList, Added, Changed);
	}*/

	QWriteLocker Locker(&m_RpcTableMutex);
	foreach(QString TagName, OldRpcTableList.keys())
	{
		CRpcEndpointPtr pRpcEndpoint = m_RpcTableList.value(TagName);
		if (pRpcEndpoint->CanBeRemoved())
		{
			m_RpcTableList.remove(TagName);
			Removed.insert(TagName);
		}
		else if (!pRpcEndpoint->IsMarkedForRemoval())
			pRpcEndpoint->MarkForRemoval();
	}
	Locker.unlock();

	emit RpcListUpdated(Added, Changed, Removed);

	//m_RpcUpdatePending = false;

	return true;
}

bool CWindowsAPI::UpdatePoolTable()
{
	QSet<quint64> Added;
	QSet<quint64> Changed;
	QSet<quint64> Removed;

	PSYSTEM_POOLTAG_INFORMATION poolTagTable;
    if (!NT_SUCCESS(EnumPoolTagTable((void**)&poolTagTable)))
    {
        return false;
    }

	QMap<quint64, CPoolEntryPtr> OldPoolTable = GetPoolTableList();

    quint64 PagedPoolAllocs = 0;
    quint64 PagedPoolFrees = 0;
    quint64 NonPagedPoolAllocs = 0;
    quint64 NonPagedPoolFrees = 0;

	for (ULONG i = 0; i < poolTagTable->Count; i++)
	{
		SYSTEM_POOLTAG poolTagInfo = poolTagTable->TagInfo[i];
		quint64 TagName = poolTagInfo.TagUlong;

		CPoolEntryPtr pPoolEntry = OldPoolTable.take(TagName);
		
		bool bAdd = false;
		if (pPoolEntry.isNull())
		{
			//
			// Built as the Windows class and kept as the portable one; the
			// static data goes in through the Windows half, which is the only
			// part that knows what a pool tag is.
			//
			QSharedPointer<CWinPoolEntry> pNew = QSharedPointer<CWinPoolEntry>(new CWinPoolEntry());
			pNew->SetSystem(sharedFromThis());
			QPair<QString, QString> Info = UpdatePoolTagBinaryName(&m->PoolTableDB, TagName);
			bAdd = pNew->InitStaticData(TagName, Info.first, Info.second);
			pPoolEntry = pNew;
			QWriteLocker Locker(&m_PoolTableMutex);
			ASSERT(!m_PoolTableList.contains(TagName));
			m_PoolTableList.insert(TagName, pPoolEntry);
		}

		bool bChanged = false;
		bChanged = pPoolEntry.staticCast<CWinPoolEntry>()->UpdateDynamicData(&poolTagInfo);
		
		PagedPoolAllocs += poolTagInfo.PagedAllocs;
		PagedPoolFrees += poolTagInfo.PagedFrees;
		NonPagedPoolAllocs += poolTagInfo.NonPagedAllocs;
		NonPagedPoolFrees += poolTagInfo.NonPagedFrees;

		if (bAdd)
			Added.insert(TagName);
		else if (bChanged)
			Changed.insert(TagName);
	}

	QWriteLocker Locker(&m_PoolTableMutex);
	foreach(quint64 TagName, OldPoolTable.keys())
	{
		CPoolEntryPtr pPoolEntry = m_PoolTableList.value(TagName);
		if (pPoolEntry->CanBeRemoved())
		{
			m_PoolTableList.remove(TagName);
			Removed.insert(TagName);
		}
		else if (!pPoolEntry->IsMarkedForRemoval())
			pPoolEntry->MarkForRemoval();
	}
	Locker.unlock();

	PhFree(poolTagTable);

	emit PoolListUpdated(Added, Changed, Removed);

	if (!m->PoolStatsOk)
	{
		// Note: Winsows 10 starting with 1809 does not longer seam to provide a value for:
		//			PagedPoolAllocs, PagedPoolFrees, NonPagedPoolAllocs, NonPagedPoolFrees
		QWriteLocker Locker(&m_StatsMutex);
		m_CpuStats.PagedAllocsDelta.Update64(PagedPoolAllocs);
		m_CpuStats.PagedFreesDelta.Update64(PagedPoolFrees);
		m_CpuStats.NonPagedAllocsDelta.Update64(NonPagedPoolAllocs);
		m_CpuStats.NonPagedFreesDelta.Update64(NonPagedPoolFrees);
	}

	return true; 
}

//
// A Qt resource holds the bytes of a file. The logos are PNGs, so they are
// handed on as they are rather than decoded into an image and encoded again.
//
static QByteArray CWinHelper__ReadResource(const QString& Path)
{
	QFile File(Path);
	if (!File.open(QIODevice::ReadOnly))
		return QByteArray();
	return File.readAll();
}

bool CWindowsAPI::InitWindowsInfo()
{
	//bool bServer = false;
	QString ReleaseId;
	HANDLE keyHandle;
	static PH_STRINGREF currentVersion = PH_STRINGREF_INIT(L"Software\\Microsoft\\Windows NT\\CurrentVersion");
    if (NT_SUCCESS(PhOpenKey(&keyHandle, KEY_READ, PH_KEY_LOCAL_MACHINE, &currentVersion, 0)))
    {
		m_SystemName = CastPhString(PhQueryRegistryStringZ(keyHandle, L"ProductName"));
		m_SystemType = CastPhString(PhQueryRegistryStringZ(keyHandle, L"InstallationType"));
		//bServer = m_SystemType == "Server";
		ReleaseId = CastPhString(PhQueryRegistryStringZ(keyHandle, L"ReleaseId"));

        NtClose(keyHandle);
    }

	if (WindowsVersion == WINDOWS_NEW)
		m_SystemIcon = CWinHelper__ReadResource(":/WinLogos/WinNew");
	// Windows 2000
	else if (PhOsVersion.MajorVersion == 5 && PhOsVersion.MinorVersion == 0)
		m_SystemIcon = CWinHelper__ReadResource(":/WinLogos/Win2k");
	// Windows XP, Windows Server 2003
	else if (PhOsVersion.MajorVersion == 5 && PhOsVersion.MinorVersion > 0)
		m_SystemIcon = CWinHelper__ReadResource(":/WinLogos/WinXP");
	// Windows Vista, Windows Server 2008
	else if (PhOsVersion.MajorVersion == 6 && PhOsVersion.MinorVersion == 0)
		m_SystemIcon = CWinHelper__ReadResource(":/WinLogos/Win6");
    // Windows 7, Windows Server 2008 R2
	else if (PhOsVersion.MajorVersion == 6 && PhOsVersion.MinorVersion == 1)
		m_SystemIcon = CWinHelper__ReadResource(":/WinLogos/Win7");
    // Windows 8, Windows Server 2012
	else if (PhOsVersion.MajorVersion == 6 && PhOsVersion.MinorVersion == 2)
		m_SystemIcon = CWinHelper__ReadResource(":/WinLogos/Win8");
    // Windows 8.1, Windows Server 2012 R2
	else if (PhOsVersion.MajorVersion == 6 && PhOsVersion.MinorVersion == 3)
		m_SystemIcon = CWinHelper__ReadResource(":/WinLogos/Win8");
    // Windows 10, Windows Server 2016
	else if (PhOsVersion.MajorVersion == 10 && PhOsVersion.MinorVersion == 0) {
		if (PhOsVersion.BuildNumber < 22000)
			m_SystemIcon = CWinHelper__ReadResource(":/WinLogos/Win10");
		else
			m_SystemIcon = CWinHelper__ReadResource(":/WinLogos/Win11");
	}
	else
		m_SystemIcon = CWinHelper__ReadResource(":/WinLogos/WinOld");

	//
	// The numbers, not a sentence made of them.
	//
	// 22000 and up is Windows 11 as far as a reader is concerned, while the
	// kernel still calls itself 10.0 - so the correction is made here, on the
	// copy being reported.
	//
	// It used to be made by writing 11 into PhOsVersion itself, which left
	// every later reader of that global looking at a major version no kernel
	// has. Nothing was going wrong today - xphdata.c builds the driver's
	// dynamic package out of it and tests for 10, but that is behind
	// XPH_USE_DYN_DATA and not compiled - and GetWindowsVersionString() reads
	// the same field to print the kernel's own numbers.
	//
	m_SystemMajor = PhOsVersion.MajorVersion;
	if (PhOsVersion.MajorVersion == 10 && PhOsVersion.MinorVersion == 0 && PhOsVersion.BuildNumber >= 22000)
		m_SystemMajor = 11;
	m_SystemMinor = PhOsVersion.MinorVersion;
	m_SystemBuildNumber = PhOsVersion.BuildNumber;
	m_SystemReleaseId = ReleaseId;

	return true;
}

quint64 CWindowsAPI::GetUpTime() const
{
	return GetTickCount64() / 1000;
}

QList<CSystemAPI::SUser> CWindowsAPI::GetUsers() const
{
	QList<SUser> List;

	PSESSIONIDW sessions;
    ULONG numberOfSessions;
    if (WinStationEnumerateW(NULL, &sessions, &numberOfSessions))
    {
        for (ULONG i = 0; i < numberOfSessions; i++)
        {
			ULONG returnLength;
			WINSTATIONINFORMATION winStationInfo;
            if (!WinStationQueryInformationW(NULL, sessions[i].SessionId, WinStationInformation, &winStationInfo, sizeof(WINSTATIONINFORMATION), &returnLength))
            {
                winStationInfo.Domain[0] = UNICODE_NULL;
                winStationInfo.UserName[0] = UNICODE_NULL;
            }

            if (winStationInfo.Domain[0] == UNICODE_NULL || winStationInfo.UserName[0] == UNICODE_NULL)
                continue; // Probably the Services or RDP-Tcp session.

			SUser User;
			User.UserName = QString::fromWCharArray(winStationInfo.Domain) + "\\" + QString::fromWCharArray(winStationInfo.UserName);
			User.SessionId = sessions[i].SessionId;

			//
			// The same value in the form the rest of the program keys on. Windows
			// numbers its sessions, so nothing is lost saying it twice - see
			// SUser::SessionKey, which exists because logind does not.
			//
			User.SessionKey = QString::number(sessions[i].SessionId);

			static_assert(eSessionActive       == State_Active,       "session active");
			static_assert(eSessionConnected    == State_Connected,    "session connected");
			static_assert(eSessionConnectQuery == State_ConnectQuery, "session connect query");
			static_assert(eSessionShadow       == State_Shadow,       "session shadow");
			static_assert(eSessionDisconnected == State_Disconnected, "session disconnected");
			static_assert(eSessionIdle         == State_Idle,         "session idle");
			static_assert(eSessionListen       == State_Listen,       "session listen");
			static_assert(eSessionReset        == State_Reset,        "session reset");
			static_assert(eSessionDown         == State_Down,         "session down");
			static_assert(eSessionInit         == State_Init,         "session init");

			User.State = (int)sessions[i].State;

			List.append(User);
        }

        WinStationFreeMemory(sessions);
    }

	return List;
}

bool CWindowsAPI::HasExtProcInfo() const
{
	return (WindowsVersion >= WINDOWS_10_RS3 && !PhIsExecutingInWow64());
}

QMultiMap<QString, CDnsCacheEntryPtr> CWindowsAPI::GetDnsEntryList() const
{
	return m_pDnsResolver->GetEntryList();
}

bool CWindowsAPI::UpdateDnsCache()
{
	return m_pDnsResolver->UpdateDnsCache();
}

void CWindowsAPI::FlushDnsCache()
{
	m_pDnsResolver->FlushDnsCache();
}

//////////////////////////////////////////////////
//

typedef BOOL (WINAPI *LPFN_GLPI)(PSYSTEM_LOGICAL_PROCESSOR_INFORMATION, PDWORD);

// Helper function to count set bits in the processor mask.
DWORD CountSetBits(ULONG_PTR bitMask)
{
    DWORD LSHIFT = sizeof(ULONG_PTR)*8 - 1;
    DWORD bitSetCount = 0;
    ULONG_PTR bitTest = (ULONG_PTR)1 << LSHIFT;    
    DWORD i;
    
    for (i = 0; i <= LSHIFT; ++i)
    {
        bitSetCount += ((bitMask & bitTest)?1:0);
        bitTest/=2;
    }

    return bitSetCount;
}

bool CWindowsAPI::InitCpuCount()
{
	LPFN_GLPI getLogicalProcessorInformation = (LPFN_GLPI)GetProcAddress(GetModuleHandle(L"kernel32"), "GetLogicalProcessorInformation");
	if (NULL == getLogicalProcessorInformation)
	{
		qDebug() << "GetLogicalProcessorInformation is not supported.";
		return false;
	}

	DWORD logicalProcessorCount = 0;
	DWORD numaNodeCount = 0;
	DWORD processorCoreCount = 0;
	DWORD processorL1CacheCount = 0;
	DWORD processorL2CacheCount = 0;
	DWORD processorL3CacheCount = 0;
	DWORD processorPackageCount = 0;

	PSYSTEM_LOGICAL_PROCESSOR_INFORMATION buffer = NULL;
	DWORD returnLength = 0;
	DWORD rc = getLogicalProcessorInformation(buffer, &returnLength);
	buffer = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION)malloc(returnLength);
	rc = getLogicalProcessorInformation(buffer, &returnLength);

	if (!NT_SUCCESS(rc))
	{
		qDebug() << "GetLogicalProcessorInformation Error:" << GetLastError();
		free(buffer);
		return false;
	}

	DWORD byteOffset = 0;
	for (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION ptr = buffer; byteOffset + sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION) <= returnLength; ptr++, byteOffset += sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION))
	{
		switch (ptr->Relationship)
		{
		case RelationNumaNode:
			// Non-NUMA systems report a single record of this type.
			numaNodeCount++;
			break;

		case RelationProcessorCore:
			processorCoreCount++;
			// A hyperthreaded core supplies more than one logical processor.
			logicalProcessorCount += CountSetBits(ptr->ProcessorMask);
			break;

		case RelationCache:
		{
			// Cache data is in ptr->Cache, one CACHE_DESCRIPTOR structure for each cache. 
			PCACHE_DESCRIPTOR Cache = &ptr->Cache;
			if (Cache->Level == 1)
				processorL1CacheCount++;
			else if (Cache->Level == 2)
				processorL2CacheCount++;
			else if (Cache->Level == 3)
				processorL3CacheCount++;
			break;
		}

		case RelationProcessorPackage:
			// Logical processors share a physical package.
			processorPackageCount++;
			break;

		default:
			qDebug() << "Error: Unsupported LOGICAL_PROCESSOR_RELATIONSHIP value.\n";
		}
	}

	free(buffer);

	m_CoreCount = processorCoreCount;
	m_CpuCount = logicalProcessorCount;
	m_NumaCount = numaNodeCount;
	m_PackageCount = processorPackageCount;

	return m_CoreCount > 0 && m_CpuCount > 0;
}

// MSDN: FILETIME Contains a 64-bit value representing the number of 100-nanosecond intervals since January 1, 1601 (UTC).

quint64 FILETIME2ms(quint64 fileTime)
{
	if (fileTime < 116444736000000000ULL)
		return 0;
	return (fileTime - 116444736000000000ULL) / 10000ULL;
}

time_t FILETIME2time(quint64 fileTime)
{
	return FILETIME2ms(fileTime) / 1000ULL;
}


