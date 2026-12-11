#pragma once
#include <qwidget.h>
#include "../../../MiscHelpers/Common/PanelView.h"

class QToolButton;
class QLabel;

//
// A list of everything that runs on its own - on a schedule or at login - laid
// out the same way on every platform, so that the Windows tab and the Linux tab
// read as one thing:
//
//   Name | Schedule | Next run | Last run | Runs | Status | Source
//
// The shell lives here: the tree, the columns, the grouping, the refresh and
// the context menu. What fills it is platform specific and is the one thing a
// subclass provides, in LoadEntries():
//
//   CTimersView     (Linux)   systemd timers, cron, XDG autostart
//   CAutostartsView (Windows) Task Scheduler, the Run keys, the Startup folders
//
// so that someone who knows the one tab can read the other: systemd timers and
// cron map to the Task Scheduler, XDG autostart to the Run keys and Startup
// folders. A subclass calls AddGroup once per source and hangs its items under
// that group.
//
// Local only: each subclass reads the machine it runs on directly.
//
class CAutostartViewBase : public QWidget
{
	Q_OBJECT
public:
	CAutostartViewBase(QWidget* parent = 0);
	virtual ~CAutostartViewBase();

	enum EColumns
	{
		eName = 0,
		eSchedule,
		eNextRun,
		eLastRun,
		eRuns,
		eStatus,
		eSource,
		eCount
	};

public slots:
	void					Refresh();
	void					Reload();

private slots:
	void					OnOpenFile();
	void					OnCopyCommand();

protected:
	//
	// Fill the tree. Called with it already cleared: add a group per source
	// with AddGroup and hang the entries under it, and report any trouble with
	// AddError so it shows in the status line. The per-group counts, the folded
	// state and the status line are done for you once this returns.
	//
	virtual void			LoadEntries() = 0;

	enum
	{
		eRoleFile = Qt::UserRole,	// a file to open: the unit, the .desktop, the task, the shortcut
		eRoleCommand,				// the command, for "Copy command"
		eRoleSort,					// a time, so a time column sorts by the moment not the text
		eRoleGroupKey,				// a group's name without its count, to remember it folded
	};

	QTreeWidgetItem*		AddGroup(const QString& Name);
	void					AddError(const QString& Error)		{ m_Errors.append(Error); }

	// "2026-12-08 21:00:00 (in 1 h 20 min)" - the moment, and how far off it is.
	static QString			FormatWhen(quint64 Usec);
	static void				SetWhen(QTreeWidgetItem* pItem, int Column, quint64 Usec);
	static void				SetDimmed(QTreeWidgetItem* pItem);

	// Runs a short-lived query (systemctl, crontab, ...) with a capped wait.
	static QByteArray		RunQuery(const QString& Program, const QStringList& Args, QString* pError = NULL, int* pExitCode = NULL);

	CPanelWidgetEx*			GetTree() const						{ return m_pTree; }

	QVBoxLayout*			m_pMainLayout;

	QWidget*				m_pToolBar;
	QToolButton*			m_pRefreshBtn;
	QLabel*					m_pStatus;

	CPanelWidgetEx*			m_pTree;

	QAction*				m_pOpenFile;
	QAction*				m_pCopyCommand;

	QStringList				m_Errors;
	bool					m_bLoaded;
};
