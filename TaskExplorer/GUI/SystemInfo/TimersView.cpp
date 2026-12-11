#include "stdafx.h"
#include "TimersView.h"
#include "../TaskExplorer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>

#include <unistd.h>

//
// The three sources, in the order a reader thinks of them: what the system runs
// on a schedule, then what cron runs, then what starts at login.
//
void CTimersView::LoadEntries()
{
	LoadTimers(false);
	LoadTimers(true);
	LoadCron();
	LoadAutostart();
}

//
// list-timers has the times as numbers in its JSON, but not the schedule; that
// comes from one "systemctl show" for all the timers together:
//
//   TimersCalendar={ OnCalendar=*-*-* 07..23:30:00 ; next_elapse=... }
//   TimersMonotonic={ OnUnitActiveSec=1d ; next_elapse=... }
//
// A property is repeated once per trigger, and blocks are separated by a blank
// line.
//
void CTimersView::LoadTimers(bool bUser)
{
	QStringList Base;
	if (bUser)
		Base << "--user";

	QString Error;
	const QByteArray Json = RunQuery("systemctl", QStringList(Base) << "list-timers" << "--all" << "-o" << "json" << "--no-pager", &Error);
	const QJsonArray Timers = QJsonDocument::fromJson(Json).array();
	if (Timers.isEmpty())
	{
		if (!Error.isEmpty())
			AddError((bUser ? tr("user timers: ") : tr("timers: ")) + Error);
		return;
	}

	QStringList Units;
	foreach(const QJsonValue& Timer, Timers)
		Units.append(Timer.toObject().value("unit").toString());

	QMap<QString, QMultiMap<QString, QString>> Props;
	{
		const QByteArray Show = RunQuery("systemctl", QStringList(Base) << "show" << "--no-pager"
			<< "-p" << "Id" << "-p" << "TimersCalendar" << "-p" << "TimersMonotonic"
			<< "-p" << "UnitFileState" << "-p" << "FragmentPath" << "-p" << "Description" << Units);

		QMultiMap<QString, QString> Block;
		auto Flush = [&]() {
			if (Block.contains("Id"))
				Props.insert(Block.value("Id"), Block);
			Block.clear();
		};
		foreach(const QByteArray& RawLine, Show.split('\n'))
		{
			const QString Line = QString::fromUtf8(RawLine);
			if (Line.trimmed().isEmpty())
			{
				Flush();
				continue;
			}
			const int Eq = Line.indexOf('=');
			if (Eq > 0)
				Block.insert(Line.left(Eq), Line.mid(Eq + 1));
		}
		Flush();
	}

	QTreeWidgetItem* pGroup = AddGroup(bUser ? tr("systemd timers (user)") : tr("systemd timers (system)"));

	foreach(const QJsonValue& Value, Timers)
	{
		const QJsonObject Timer = Value.toObject();
		const QString Unit = Timer.value("unit").toString();
		const QString Activates = Timer.value("activates").toString();
		const QMultiMap<QString, QString> Unit_ = Props.value(Unit);

		QStringList Schedule;
		foreach(const QString& Key, QStringList() << "TimersCalendar" << "TimersMonotonic")
		{
			foreach(const QString& Trigger, Unit_.values(Key))
			{
				// "{ OnCalendar=daily ; next_elapse=... }" -> "OnCalendar=daily"
				QString Spec = Trigger;
				Spec.remove(QRegularExpression("^\\{\\s*"));
				Spec = Spec.section(" ; ", 0, 0).trimmed();
				if (!Spec.isEmpty())
					Schedule.append(Spec);
			}
		}

		QTreeWidgetItem* pItem = new QTreeWidgetItem();
		pItem->setText(eName, Unit);
		pItem->setToolTip(eName, Unit_.value("Description"));
		pItem->setText(eSchedule, Schedule.join("; "));
		SetWhen(pItem, eNextRun, (quint64)Timer.value("next").toDouble());
		SetWhen(pItem, eLastRun, (quint64)Timer.value("last").toDouble());
		pItem->setText(eRuns, Activates);
		const QString State = Unit_.value("UnitFileState");
		pItem->setText(eStatus, State);
		pItem->setText(eSource, Unit_.value("FragmentPath"));
		pItem->setData(eName, eRoleFile, Unit_.value("FragmentPath"));
		pItem->setData(eName, eRoleCommand, QString("systemctl %1start %2").arg(bUser ? "--user " : "").arg(Activates));

		// Listed by --all but never going to fire on its own.
		if (Timer.value("next").isNull() || State == "disabled" || State == "masked")
			SetDimmed(pItem);

		pGroup->addChild(pItem);
	}
}

//
// A crontab line. The system format (/etc/crontab, /etc/cron.d) has a user
// field between the schedule and the command; a user's own crontab does not.
//
void CTimersView::LoadCronFile(QTreeWidgetItem* pGroup, const QString& Path, bool bSystemFormat, const QString& User)
{
	QByteArray Data;
	if (Path.isEmpty())
	{
		// This user's crontab, which only the crontab program may read.
		int ExitCode = 0;
		Data = RunQuery("crontab", QStringList() << "-l", NULL, &ExitCode);
		if (ExitCode != 0)
			return;	// "no crontab for <user>"
	}
	else
	{
		QFile File(Path);
		if (!File.open(QIODevice::ReadOnly))
			return;
		Data = File.readAll();
	}

	static const QSet<QString> Specials = { "@reboot", "@yearly", "@annually", "@monthly", "@weekly", "@daily", "@midnight", "@hourly" };

	foreach(const QByteArray& RawLine, Data.split('\n'))
	{
		const QString Line = QString::fromUtf8(RawLine).trimmed();
		if (Line.isEmpty() || Line.startsWith('#'))
			continue;

		QStringList Fields = Line.split(QRegularExpression("\\s+"));
		// An environment assignment: SHELL=/bin/sh, MAILTO="".
		if (Fields[0].contains('=') && !Fields[0].startsWith('@'))
			continue;

		const int ScheduleFields = Specials.contains(Fields[0]) ? 1 : 5;
		const int CommandAt = ScheduleFields + (bSystemFormat ? 1 : 0);
		if (Fields.size() <= CommandAt)
			continue;

		const QString Schedule = Fields.mid(0, ScheduleFields).join(' ');
		const QString RunAs = bSystemFormat ? Fields[ScheduleFields] : User;
		const QString Command = Fields.mid(CommandAt).join(' ');

		//
		// A name for the row. A crontab command is usually shell - "test -x
		// /usr/sbin/anacron || ( cd / && run-parts --report /etc/cron.daily )" -
		// whose first word says nothing. What it runs, then: the run-parts
		// directory, else the cron.d file it came from, else the program.
		//
		QString Name;
		const QRegularExpressionMatch RunParts = QRegularExpression("run-parts\\b[^/]*(/\\S+)").match(Command);
		if (RunParts.hasMatch())
			Name = QFileInfo(RunParts.captured(1).remove(QRegularExpression("[;)}]+$"))).fileName();
		else if (Path.startsWith("/etc/cron.d/"))
			Name = QFileInfo(Path).fileName();
		else
			Name = QFileInfo(Fields[CommandAt]).fileName();

		QTreeWidgetItem* pItem = new QTreeWidgetItem();
		pItem->setText(eName, Name);
		pItem->setText(eSchedule, Schedule);
		pItem->setText(eRuns, Command);
		pItem->setToolTip(eRuns, Command);
		pItem->setText(eStatus, RunAs.isEmpty() ? QString() : tr("as %1").arg(RunAs));
		pItem->setText(eSource, Path.isEmpty() ? tr("crontab of %1").arg(User) : Path);
		pItem->setData(eName, eRoleFile, Path);
		pItem->setData(eName, eRoleCommand, Command);
		pGroup->addChild(pItem);
	}
}

void CTimersView::LoadCron()
{
	QTreeWidgetItem* pGroup = AddGroup(tr("cron"));

	LoadCronFile(pGroup, "/etc/crontab", true);
	foreach(const QFileInfo& Info, QDir("/etc/cron.d").entryInfoList(QDir::Files, QDir::Name))
		LoadCronFile(pGroup, Info.absoluteFilePath(), true);

	// Every user's crontab where they can be read (as root); otherwise this
	// user's own, through crontab -l.
	const QDir Spool("/var/spool/cron/crontabs");
	if (Spool.isReadable() && geteuid() == 0)
	{
		foreach(const QFileInfo& Info, Spool.entryInfoList(QDir::Files, QDir::Name))
			LoadCronFile(pGroup, Info.absoluteFilePath(), false, Info.fileName());
	}
	else
		LoadCronFile(pGroup, QString(), false, qEnvironmentVariable("USER"));

	//
	// The run-parts directories. On a systemd machine with anacron these run
	// from anacron, at the time anacrontab gives, rather than from crontab.
	//
	foreach(const QString& Period, QStringList() << "hourly" << "daily" << "weekly" << "monthly")
	{
		foreach(const QFileInfo& Info, QDir("/etc/cron." + Period).entryInfoList(QDir::Files, QDir::Name))
		{
			if (Info.fileName().startsWith('.') || Info.fileName() == "placeholder")
				continue;

			QTreeWidgetItem* pItem = new QTreeWidgetItem();
			pItem->setText(eName, Info.fileName());
			pItem->setText(eSchedule, Period);
			pItem->setText(eRuns, Info.absoluteFilePath());
			pItem->setText(eSource, "/etc/cron." + Period);
			pItem->setData(eName, eRoleFile, Info.absoluteFilePath());
			pItem->setData(eName, eRoleCommand, Info.absoluteFilePath());

			//
			// run-parts runs only executables whose names are letters, digits,
			// _ and - (Debian's rule): "backup.sh" is silently never run, which
			// is exactly the kind of thing this view is for.
			//
			if (!Info.isExecutable())
			{
				pItem->setText(eStatus, tr("not executable - never runs"));
				SetDimmed(pItem);
			}
			else if (Info.fileName().contains(QRegularExpression("[^A-Za-z0-9_-]")))
			{
				pItem->setText(eStatus, tr("skipped by run-parts (name)"));
				SetDimmed(pItem);
			}
			else
				pItem->setText(eStatus, tr("as root"));

			pGroup->addChild(pItem);
		}
	}
}

//
// XDG autostart: *.desktop files in the user's config directory and in each
// system config directory, the first of a given file name winning - which is
// how a user disables a system entry, with a copy that says Hidden=true.
//
void CTimersView::LoadAutostart()
{
	QTreeWidgetItem* pGroup = AddGroup(tr("Autostart at login (XDG)"));

	QString UserDir = qEnvironmentVariable("XDG_CONFIG_HOME");
	if (UserDir.isEmpty())
		UserDir = QDir::homePath() + "/.config";
	QStringList Dirs;
	Dirs.append(UserDir + "/autostart");
	QString SystemDirs = qEnvironmentVariable("XDG_CONFIG_DIRS");
	if (SystemDirs.isEmpty())
		SystemDirs = "/etc/xdg";
	foreach(const QString& Dir, SystemDirs.split(':', Qt::SkipEmptyParts))
		Dirs.append(Dir + "/autostart");

	const QStringList Desktops = qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(':', Qt::SkipEmptyParts);

	QMap<QString, QStringList> ByName;	// file name -> every path, in precedence order
	foreach(const QString& Dir, Dirs)
	{
		foreach(const QFileInfo& Info, QDir(Dir).entryInfoList(QStringList() << "*.desktop", QDir::Files, QDir::Name))
			ByName[Info.fileName()].append(Info.absoluteFilePath());
	}

	for (auto It = ByName.begin(); It != ByName.end(); ++It)
	{
		const QString Path = It.value().first();

		QMap<QString, QString> Entry;
		{
			QFile File(Path);
			if (!File.open(QIODevice::ReadOnly))
				continue;
			bool bInSection = false;
			foreach(const QByteArray& RawLine, File.readAll().split('\n'))
			{
				const QString Line = QString::fromUtf8(RawLine).trimmed();
				if (Line.startsWith('['))
				{
					bInSection = (Line == "[Desktop Entry]");
					continue;
				}
				const int Eq = Line.indexOf('=');
				if (bInSection && Eq > 0)
					Entry.insert(Line.left(Eq).trimmed(), Line.mid(Eq + 1).trimmed());
			}
		}

		auto IsTrue = [](const QString& Value) { return Value.compare("true", Qt::CaseInsensitive) == 0; };

		QString Status;
		bool bActive = true;
		if (IsTrue(Entry.value("Hidden")))
		{
			Status = tr("disabled (Hidden)");
			bActive = false;
		}
		else if (Entry.contains("X-GNOME-Autostart-enabled") && !IsTrue(Entry.value("X-GNOME-Autostart-enabled")))
		{
			Status = tr("disabled");
			bActive = false;
		}
		else if (Entry.contains("OnlyShowIn")
			&& !std::any_of(Desktops.begin(), Desktops.end(), [&](const QString& D) { return Entry.value("OnlyShowIn").split(';').contains(D); }))
		{
			Status = tr("only for %1").arg(Entry.value("OnlyShowIn").split(';', Qt::SkipEmptyParts).join(", "));
			bActive = false;
		}
		else if (std::any_of(Desktops.begin(), Desktops.end(), [&](const QString& D) { return Entry.value("NotShowIn").split(';').contains(D); }))
		{
			Status = tr("not for %1").arg(Desktops.join(", "));
			bActive = false;
		}
		else if (Entry.contains("TryExec") && QStandardPaths::findExecutable(Entry.value("TryExec")).isEmpty()
			&& !QFileInfo(Entry.value("TryExec")).isExecutable())
		{
			Status = tr("program not installed");
			bActive = false;
		}
		else
			Status = tr("enabled");

		if (It.value().size() > 1)
			Status += " - " + tr("overrides %1").arg(It.value().mid(1).join(", "));

		QTreeWidgetItem* pItem = new QTreeWidgetItem();
		pItem->setText(eName, Entry.value("Name", It.key()));
		pItem->setToolTip(eName, Entry.value("Comment"));
		pItem->setText(eSchedule, tr("at login"));
		pItem->setText(eRuns, Entry.value("Exec"));
		pItem->setToolTip(eRuns, Entry.value("Exec"));
		pItem->setText(eStatus, Status);
		pItem->setText(eSource, Path);
		pItem->setData(eName, eRoleFile, Path);
		pItem->setData(eName, eRoleCommand, Entry.value("Exec"));
		if (!bActive)
			SetDimmed(pItem);
		pGroup->addChild(pItem);
	}
}
