#include "stdafx.h"
#include "AutostartsView.h"
#include "../TaskExplorer.h"

#include <QDir>
#include <QFileInfo>
#include <QFileIconProvider>

#include <taskschd.h>
#include <shlobj.h>

//
// A BSTR, as a QString, freeing it. The getters below hand out a fresh BSTR
// each time, so every one goes through here.
//
static QString TakeBstr(BSTR b)
{
	if (!b)
		return QString();
	QString s = QString::fromWCharArray(b, SysStringLen(b));
	SysFreeString(b);
	return s;
}

//
// An OLE automation date (local time, 0.0 meaning "never") as microseconds
// since the epoch, which is what SetWhen wants.
//
static quint64 DateToUsec(DATE Date)
{
	if (Date == 0.0)
		return 0;
	SYSTEMTIME st;
	if (!VariantTimeToSystemTime(Date, &st))
		return 0;
	QDateTime When(QDate(st.wYear, st.wMonth, st.wDay), QTime(st.wHour, st.wMinute, st.wSecond), Qt::LocalTime);
	if (!When.isValid())
		return 0;
	return (quint64)When.toMSecsSinceEpoch() * 1000;
}

static QString ExpandEnv(const QString& Value)
{
	if (!Value.contains('%'))
		return Value;
	wchar_t Buffer[1024];
	DWORD Len = ExpandEnvironmentStringsW((const wchar_t*)Value.utf16(), Buffer, 1024);
	if (Len == 0 || Len > 1024)
		return Value;
	return QString::fromWCharArray(Buffer, Len - 1);	// Len counts the terminator
}

//
// The program a command line runs - the quoted path, or the first word - with
// its environment variables expanded, so we can point at where it lives.
//
static QString ExeFromCommand(const QString& Command)
{
	QString Exe = Command.trimmed();
	if (Exe.startsWith('"'))
		Exe = Exe.mid(1).section('"', 0, 0);
	else
		Exe = Exe.section(' ', 0, 0);
	return ExpandEnv(Exe);
}

//
// Where to reveal an entry: the folder its program lives in, so "Open file"
// opens Explorer there rather than ever launching the program itself.
//
static QString LocationOf(const QString& Exe)
{
	if (Exe.isEmpty())
		return QString();
	const QString Dir = QFileInfo(Exe).absolutePath();
	return QDir(Dir).exists() ? Dir : QString();
}

//
// The shell icon of the program an entry runs, the way Autoruns shows it.
// Looked up through the shell (so an .exe gives its own embedded icon) and
// cached by path, since the same program turns up across several entries.
//
static QIcon IconForExe(const QString& Exe)
{
	static QFileIconProvider Provider;
	static QHash<QString, QIcon> Cache;

	// A transparent stand-in the size of a small icon, so a row without an icon
	// still indents its text like the rows that have one.
	static QIcon Blank;
	if (Blank.isNull())
	{
		QPixmap Pixmap(16, 16);
		Pixmap.fill(Qt::transparent);
		Blank = QIcon(Pixmap);
	}

	if (Exe.isEmpty())
		return Blank;

	const QString Key = Exe.toLower();
	const auto It = Cache.find(Key);
	if (It != Cache.end())
		return It.value();

	QIcon Icon;
	const QFileInfo Info(Exe);
	if (Info.exists())
		Icon = Provider.icon(Info);
	if (Icon.isNull() || Icon.availableSizes().isEmpty())
		Icon = Blank;
	Cache.insert(Key, Icon);
	return Icon;
}

//
// A .lnk resolved to what it launches: "target args". Needs COM up, which
// LoadEntries sees to.
//
static QString ResolveLnk(const QString& LnkPath)
{
	QString Result;
	IShellLinkW* pLink = NULL;
	if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&pLink)) && pLink)
	{
		IPersistFile* pFile = NULL;
		if (SUCCEEDED(pLink->QueryInterface(IID_IPersistFile, (void**)&pFile)) && pFile)
		{
			if (SUCCEEDED(pFile->Load((const wchar_t*)LnkPath.utf16(), STGM_READ)))
			{
				wchar_t Target[MAX_PATH] = { 0 };
				if (SUCCEEDED(pLink->GetPath(Target, MAX_PATH, NULL, 0)))
					Result = QString::fromWCharArray(Target);
				wchar_t Args[1024] = { 0 };
				if (!Result.isEmpty() && SUCCEEDED(pLink->GetArguments(Args, 1024)) && Args[0])
					Result += " " + QString::fromWCharArray(Args);
			}
			pFile->Release();
		}
		pLink->Release();
	}
	return Result;
}

static QString TriggerLabel(int Type)
{
	switch (Type)
	{
	case TASK_TRIGGER_EVENT:				return CAutostartsView::tr("On event");
	case TASK_TRIGGER_TIME:					return CAutostartsView::tr("One time");
	case TASK_TRIGGER_DAILY:				return CAutostartsView::tr("Daily");
	case TASK_TRIGGER_WEEKLY:				return CAutostartsView::tr("Weekly");
	case TASK_TRIGGER_MONTHLY:				return CAutostartsView::tr("Monthly");
	case TASK_TRIGGER_MONTHLYDOW:			return CAutostartsView::tr("Monthly");
	case TASK_TRIGGER_IDLE:					return CAutostartsView::tr("On idle");
	case TASK_TRIGGER_REGISTRATION:			return CAutostartsView::tr("At registration");
	case TASK_TRIGGER_BOOT:					return CAutostartsView::tr("At startup");
	case TASK_TRIGGER_LOGON:				return CAutostartsView::tr("At log on");
	case TASK_TRIGGER_SESSION_STATE_CHANGE:	return CAutostartsView::tr("On session change");
	default:								return CAutostartsView::tr("Other");
	}
}

//
// COM up for the whole reload: both the Task Scheduler and the shortcut
// resolver want it, so it is done once here rather than per source.
//
void CAutostartsView::LoadEntries()
{
	const HRESULT hrInit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

	LoadScheduledTasks();
	LoadRunKeys();
	LoadStartupFolders();

	if (SUCCEEDED(hrInit))
		CoUninitialize();
}

void CAutostartsView::LoadScheduledTasks()
{
	QTreeWidgetItem* pGroup = AddGroup(tr("Scheduled Tasks"));

	ITaskService* pService = NULL;
	if (FAILED(CoCreateInstance(CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER, IID_ITaskService, (void**)&pService)) || !pService)
	{
		AddError(tr("Task Scheduler not available"));
		return;
	}

	VARIANT vEmpty;
	VariantInit(&vEmpty);
	if (SUCCEEDED(pService->Connect(vEmpty, vEmpty, vEmpty, vEmpty)))
	{
		BSTR bRoot = SysAllocString(L"\\");
		ITaskFolder* pRoot = NULL;
		if (SUCCEEDED(pService->GetFolder(bRoot, &pRoot)) && pRoot)
		{
			LoadTaskFolder(pGroup, pRoot);
			pRoot->Release();
		}
		SysFreeString(bRoot);
	}
	else
		AddError(tr("cannot connect to the Task Scheduler"));

	pService->Release();
}

//
// A scheduler folder: its tasks, then its subfolders - the whole "\" tree.
//
void CAutostartsView::LoadTaskFolder(QTreeWidgetItem* pGroup, ITaskFolder* pFolder)
{
	IRegisteredTaskCollection* pTasks = NULL;
	if (SUCCEEDED(pFolder->GetTasks(TASK_ENUM_HIDDEN, &pTasks)) && pTasks)
	{
		LONG Count = 0;
		pTasks->get_Count(&Count);
		for (LONG i = 1; i <= Count; i++)	// 1 based
		{
			VARIANT vIndex;
			VariantInit(&vIndex);
			vIndex.vt = VT_I4;
			vIndex.lVal = i;
			IRegisteredTask* pTask = NULL;
			if (SUCCEEDED(pTasks->get_Item(vIndex, &pTask)) && pTask)
			{
				AddTask(pGroup, pTask);
				pTask->Release();
			}
		}
		pTasks->Release();
	}

	ITaskFolderCollection* pFolders = NULL;
	if (SUCCEEDED(pFolder->GetFolders(0, &pFolders)) && pFolders)
	{
		LONG Count = 0;
		pFolders->get_Count(&Count);
		for (LONG i = 1; i <= Count; i++)
		{
			VARIANT vIndex;
			VariantInit(&vIndex);
			vIndex.vt = VT_I4;
			vIndex.lVal = i;
			ITaskFolder* pSub = NULL;
			if (SUCCEEDED(pFolders->get_Item(vIndex, &pSub)) && pSub)
			{
				LoadTaskFolder(pGroup, pSub);
				pSub->Release();
			}
		}
		pFolders->Release();
	}
}

void CAutostartsView::AddTask(QTreeWidgetItem* pGroup, IRegisteredTask* pTask)
{
	BSTR bName = NULL;	pTask->get_Name(&bName);
	BSTR bPath = NULL;	pTask->get_Path(&bPath);
	const QString Name = TakeBstr(bName);
	const QString Path = TakeBstr(bPath);

	VARIANT_BOOL bEnabled = VARIANT_TRUE;	pTask->get_Enabled(&bEnabled);
	TASK_STATE State = TASK_STATE_UNKNOWN;	pTask->get_State(&State);
	DATE Last = 0, Next = 0;
	pTask->get_LastRunTime(&Last);
	pTask->get_NextRunTime(&Next);

	// The triggers and the first exec action, from the definition.
	QStringList Schedule;
	QString Command;
	ITaskDefinition* pDef = NULL;
	if (SUCCEEDED(pTask->get_Definition(&pDef)) && pDef)
	{
		ITriggerCollection* pTriggers = NULL;
		if (SUCCEEDED(pDef->get_Triggers(&pTriggers)) && pTriggers)
		{
			LONG Count = 0;
			pTriggers->get_Count(&Count);
			for (LONG i = 1; i <= Count; i++)
			{
				ITrigger* pTrigger = NULL;
				if (SUCCEEDED(pTriggers->get_Item(i, &pTrigger)) && pTrigger)
				{
					TASK_TRIGGER_TYPE2 Type = TASK_TRIGGER_EVENT;
					pTrigger->get_Type(&Type);
					const QString Label = TriggerLabel(Type);
					if (!Schedule.contains(Label))
						Schedule.append(Label);
					pTrigger->Release();
				}
			}
			pTriggers->Release();
		}

		IActionCollection* pActions = NULL;
		if (SUCCEEDED(pDef->get_Actions(&pActions)) && pActions)
		{
			LONG Count = 0;
			pActions->get_Count(&Count);
			for (LONG i = 1; i <= Count && Command.isEmpty(); i++)
			{
				IAction* pAction = NULL;
				if (SUCCEEDED(pActions->get_Item(i, &pAction)) && pAction)
				{
					TASK_ACTION_TYPE Type = TASK_ACTION_EXEC;
					pAction->get_Type(&Type);
					if (Type == TASK_ACTION_EXEC)
					{
						IExecAction* pExec = NULL;
						if (SUCCEEDED(pAction->QueryInterface(IID_IExecAction, (void**)&pExec)) && pExec)
						{
							BSTR bExe = NULL, bArgs = NULL;
							pExec->get_Path(&bExe);
							pExec->get_Arguments(&bArgs);
							Command = TakeBstr(bExe);
							const QString Args = TakeBstr(bArgs);
							if (!Args.isEmpty())
								Command += " " + Args;
							pExec->Release();
						}
					}
					pAction->Release();
				}
			}
			pActions->Release();
		}
		pDef->Release();
	}

	QString Status;
	bool bActive = (bEnabled != VARIANT_FALSE) && State != TASK_STATE_DISABLED;
	if (!bActive)
		Status = tr("disabled");
	else if (State == TASK_STATE_RUNNING)
		Status = tr("running");
	else if (State == TASK_STATE_QUEUED)
		Status = tr("queued");
	else
		Status = tr("ready");

	const QString Exe = ExeFromCommand(Command);

	QTreeWidgetItem* pItem = new QTreeWidgetItem();
	pItem->setText(eName, Name);
	pItem->setIcon(eName, IconForExe(Exe));
	pItem->setToolTip(eName, Path);
	pItem->setText(eSchedule, Schedule.join("; "));
	SetWhen(pItem, eNextRun, DateToUsec(Next));
	SetWhen(pItem, eLastRun, DateToUsec(Last));
	pItem->setText(eRuns, Command);
	pItem->setToolTip(eRuns, Command);
	pItem->setText(eStatus, Status);
	pItem->setText(eSource, Path);
	pItem->setData(eName, eRoleFile, LocationOf(Exe));
	pItem->setData(eName, eRoleCommand, Command);
	if (!bActive)
		SetDimmed(pItem);
	pGroup->addChild(pItem);
}

//
// The Run / RunOnce keys, and the Explorer\Run policy, in both the machine and
// the user hive and - on 64 bit Windows - the 32 bit (Wow6432Node) view of the
// machine one. Each string value is one entry: the name and the command line.
//
void CAutostartsView::LoadRunKeys()
{
	QTreeWidgetItem* pGroup = AddGroup(tr("Run keys (registry)"));

	auto AddValues = [&](HKEY hRoot, const wchar_t* SubKey, REGSAM Extra, const QString& Source, bool bRunOnce)
	{
		HKEY hKey = NULL;
		if (RegOpenKeyExW(hRoot, SubKey, 0, KEY_READ | Extra, &hKey) != ERROR_SUCCESS)
			return;

		for (DWORD Index = 0; ; Index++)
		{
			wchar_t Name[512];
			BYTE Data[4096];
			DWORD NameLen = 512, DataLen = sizeof(Data), Type = 0;
			const LONG r = RegEnumValueW(hKey, Index, Name, &NameLen, NULL, &Type, Data, &DataLen);
			if (r != ERROR_SUCCESS)
				break;
			if (Type != REG_SZ && Type != REG_EXPAND_SZ)
				continue;

			const QString ValueName = QString::fromWCharArray(Name, NameLen);
			const QString Command = QString::fromWCharArray((const wchar_t*)Data).trimmed();
			if (Command.isEmpty())
				continue;

			const QString Exe = ExeFromCommand(Command);

			QTreeWidgetItem* pItem = new QTreeWidgetItem();
			pItem->setText(eName, ValueName);
			pItem->setIcon(eName, IconForExe(Exe));
			pItem->setText(eSchedule, tr("at logon"));
			pItem->setText(eRuns, Command);
			pItem->setToolTip(eRuns, Command);
			pItem->setText(eStatus, bRunOnce ? tr("runs once") : tr("enabled"));
			pItem->setText(eSource, Source);
			pItem->setData(eName, eRoleFile, LocationOf(Exe));
			pItem->setData(eName, eRoleCommand, Command);
			pGroup->addChild(pItem);
		}
		RegCloseKey(hKey);
	};

	const wchar_t* Run = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
	const wchar_t* RunOnce = L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce";
	const wchar_t* Policy = L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer\\Run";

	AddValues(HKEY_LOCAL_MACHINE, Run, 0, "HKLM\\Software\\Microsoft\\Windows\\CurrentVersion\\Run", false);
	AddValues(HKEY_LOCAL_MACHINE, RunOnce, 0, "HKLM\\Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce", true);
	AddValues(HKEY_CURRENT_USER, Run, 0, "HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run", false);
	AddValues(HKEY_CURRENT_USER, RunOnce, 0, "HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce", true);
#ifdef _WIN64
	// The 32 bit view of the machine keys lives physically under Wow6432Node;
	// only the HKLM keys are redirected, so there is no HKCU counterpart here.
	AddValues(HKEY_LOCAL_MACHINE, Run, KEY_WOW64_32KEY, "HKLM\\Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Run", false);
	AddValues(HKEY_LOCAL_MACHINE, RunOnce, KEY_WOW64_32KEY, "HKLM\\Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\RunOnce", true);
#endif
	AddValues(HKEY_LOCAL_MACHINE, Policy, 0, "HKLM\\Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer\\Run", false);
	AddValues(HKEY_CURRENT_USER, Policy, 0, "HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer\\Run", false);
}

//
// The Startup folders - this user's and the common one. Each file starts at
// login; a .lnk is resolved to what it launches.
//
void CAutostartsView::LoadStartupFolders()
{
	QTreeWidgetItem* pGroup = AddGroup(tr("Startup folders"));

	auto AddFolder = [&](int Csidl)
	{
		wchar_t Path[MAX_PATH];
		if (SHGetFolderPathW(NULL, Csidl, NULL, SHGFP_TYPE_CURRENT, Path) != S_OK)
			return;
		const QString Dir = QString::fromWCharArray(Path);

		foreach(const QFileInfo& Info, QDir(Dir).entryInfoList(QDir::Files, QDir::Name))
		{
			if (Info.fileName().compare("desktop.ini", Qt::CaseInsensitive) == 0)
				continue;

			QString Command;
			if (Info.suffix().compare("lnk", Qt::CaseInsensitive) == 0)
				Command = ResolveLnk(Info.absoluteFilePath());
			if (Command.isEmpty())
				Command = QDir::toNativeSeparators(Info.absoluteFilePath());

			QTreeWidgetItem* pItem = new QTreeWidgetItem();
			pItem->setText(eName, Info.completeBaseName());
			pItem->setIcon(eName, IconForExe(ExeFromCommand(Command)));
			pItem->setText(eSchedule, tr("at login"));
			pItem->setText(eRuns, Command);
			pItem->setToolTip(eRuns, Command);
			pItem->setText(eStatus, tr("enabled"));
			pItem->setText(eSource, QDir::toNativeSeparators(Dir));
			pItem->setData(eName, eRoleFile, Dir);	// the folder, so "Open file" reveals it rather than launching
			pItem->setData(eName, eRoleCommand, Command);
			pGroup->addChild(pItem);
		}
	};

	AddFolder(CSIDL_STARTUP);			// this user's Startup folder
	AddFolder(CSIDL_COMMON_STARTUP);	// the all-users Startup folder
}
