#pragma once
#include "AutostartViewBase.h"

//
// The Linux side of the autostart tab. Three sources, each its own group:
//
//   systemd timers   system and user, with the schedule, the next and the last run
//   cron             /etc/crontab, /etc/cron.d, the cron.hourly / daily / ...
//                    directories, and this user's crontab
//   XDG autostart    what the desktop starts at login, and whether each entry
//                    is disabled, overridden, or not meant for this desktop
//
// Linux only, and local only. The shell - the tree, the columns, the refresh
// and the menu - is in CAutostartViewBase; CAutostartsView is the Windows
// counterpart, reading the Task Scheduler, the Run keys and the Startup folders
// into the same columns.
//
class CTimersView : public CAutostartViewBase
{
	Q_OBJECT
public:
	CTimersView(QWidget* parent = 0) : CAutostartViewBase(parent) {}

protected:
	virtual void			LoadEntries();

	void					LoadTimers(bool bUser);
	void					LoadCron();
	void					LoadCronFile(QTreeWidgetItem* pGroup, const QString& Path, bool bSystemFormat, const QString& User = QString());
	void					LoadAutostart();
};
