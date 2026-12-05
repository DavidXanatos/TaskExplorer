#include "stdafx.h"
#include "DisplayBackend.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMessageBox>
#include <QProcess>
#include <QTimer>

namespace DisplayBackend
{

SStart& Current()
{
	static SStart Start;
	return Start;
}

EChoice FromString(const QString& Value)
{
	if (Value.compare("wayland", Qt::CaseInsensitive) == 0)
		return eWayland;
	if (Value.compare("auto", Qt::CaseInsensitive) == 0)
		return eAuto;
	return eX11;
}

QString ToString(EChoice Choice)
{
	switch (Choice)
	{
	case eAuto:		return "auto";
	case eWayland:	return "wayland";
	default:		return "x11";
	}
}

SStart Prepare(EChoice Choice, const QString& MarkerDir)
{
	SStart Start;
	Start.Choice = Choice;

	const QByteArray Env = qgetenv("QT_QPA_PLATFORM");
	if (!Env.isEmpty())
	{
		Start.bFromEnvironment = true;
		Start.Platform = QString::fromLocal8Bit(Env);
		return Current() = Start;
	}

	//
	// The previous start tried Wayland and never got as far as removing its
	// marker: this one uses X11.
	//
	const QString Marker = MarkerDir + "/display-backend.starting";
	if (QFile::exists(Marker))
	{
		QFile::remove(Marker);
		Start.bFellBack = true;
		Start.Choice = Choice = eX11;
	}

	const bool bWaylandSession = !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") || qgetenv("XDG_SESSION_TYPE") == "wayland";
	switch (Choice)
	{
	case eWayland:	Start.Platform = "wayland;xcb"; break;
	case eAuto:		Start.Platform = bWaylandSession ? "wayland;xcb" : "xcb;wayland"; break;
	default:		Start.Platform = "xcb;wayland"; break;	// a Wayland desktop without XWayland: Wayland rather than nothing
	}
	qputenv("QT_QPA_PLATFORM", Start.Platform.toLocal8Bit());

	if (Start.Platform.startsWith("wayland"))
	{
		QDir().mkpath(MarkerDir);
		QFile File(Marker);
		if (File.open(QIODevice::WriteOnly))
		{
			File.write("wayland\n");
			Start.Marker = Marker;
		}
	}
	return Current() = Start;
}

void Started(const SStart& Start, QWidget* pParent, const QString& AppName)
{
	if (!Start.Marker.isEmpty())
	{
		// Shown and running: this start counts as one that worked.
		const QString Marker = Start.Marker;
		QTimer::singleShot(5000, [Marker]() { QFile::remove(Marker); });
	}

	if (Start.bFellBack)
	{
		QMessageBox::information(pParent, AppName,
			QCoreApplication::translate("DisplayBackend",
				"The last start with the Wayland display backend did not get as far as its window, so this time X11 is used "
				"and the option is set back to X11.\n\nIt can be changed under Options."));
	}
	else if (Start.Choice == eWayland && !Start.bFromEnvironment && QGuiApplication::platformName() != "wayland"
			 && !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))	// no Wayland desktop at all (root, ssh): X11 is simply right
	{
		QMessageBox::information(pParent, AppName,
			QCoreApplication::translate("DisplayBackend",
				"Wayland could not be used here (no Wayland desktop, or Qt's Wayland support could not start), so X11 is "
				"used instead."));
	}
}

bool Restart(const SStart& Start)
{
	//
	// A shell waits for this process to end and then starts the program again.
	// QT_QPA_PLATFORM is the one this start set, unless the user set it: the new
	// start must decide from the option, not inherit the old decision.
	//
	QStringList Args;
	Args << "-c"
		 << (Start.bFromEnvironment ? "while kill -0 \"$1\" 2>/dev/null; do sleep 0.2; done; shift; exec \"$@\""
									: "while kill -0 \"$1\" 2>/dev/null; do sleep 0.2; done; shift; exec env -u QT_QPA_PLATFORM \"$@\"")
		 << "sh" << QString::number(QCoreApplication::applicationPid()) << QCoreApplication::applicationFilePath()
		 << QCoreApplication::arguments().mid(1);
	if (!QProcess::startDetached("/bin/sh", Args))
		return false;
	QCoreApplication::quit();
	return true;
}

}
