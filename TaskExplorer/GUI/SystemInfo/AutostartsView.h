#pragma once
#include "AutostartViewBase.h"

struct ITaskFolder;			// COM, forward declared so taskschd.h stays in the .cpp
struct IRegisteredTask;

//
// The Windows side of the autostart tab, the counterpart of CTimersView. Three
// sources, each its own group, the way Autoruns groups them:
//
//   Scheduled Tasks   the Task Scheduler tree, read through its COM API - the
//                     Windows answer to systemd timers and cron, with the
//                     trigger, the action, and the last and next run
//   Run keys          HKLM and HKCU ...\CurrentVersion\Run and RunOnce, the
//                     32 bit (Wow6432Node) views, and the Explorer\Run policy
//   Startup folders   the per user and the common Startup folder, shortcuts
//                     resolved to what they launch
//
// Windows only, and local only: it reads this machine's registry and scheduler
// directly.
//
class CAutostartsView : public CAutostartViewBase
{
	Q_OBJECT
public:
	CAutostartsView(QWidget* parent = 0) : CAutostartViewBase(parent) {}

protected:
	virtual void			LoadEntries();

	void					LoadScheduledTasks();
	void					LoadTaskFolder(QTreeWidgetItem* pGroup, ITaskFolder* pFolder);
	void					AddTask(QTreeWidgetItem* pGroup, IRegisteredTask* pTask);

	void					LoadRunKeys();
	void					LoadStartupFolders();
};
