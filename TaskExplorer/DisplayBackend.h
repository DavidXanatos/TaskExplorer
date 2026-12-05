#pragma once

#include <QString>

class QWidget;

//
// The display backend Qt uses on Linux: X11 (which under a Wayland desktop
// means XWayland) or Wayland. Chosen in the options, applied at the next start.
//
// The default is automatic: Wayland on a Wayland desktop, X11 elsewhere. The
// Windows tab is not affected either way - X11Helper opens its own connection
// to $DISPLAY, which under a Wayland desktop is XWayland whichever backend the
// window itself uses, so it lists the same windows (those of programs running
// through XWayland; native Wayland windows are visible to no X11 client).
//
// A start with Wayland that fails falls back to X11 in two ways:
//
//   * Qt is given a list ("wayland;xcb"), so when the Wayland plugin cannot
//     load or cannot reach a compositor, Qt itself goes on with X11 - and the
//     other way round ("xcb;wayland"): a Wayland desktop without XWayland gets
//     Wayland rather than no window at all;
//
//   * a start that gets past that but never shows its window (a crash, a hang
//     the user kills) leaves a marker file; the next start sees it, uses X11,
//     sets the option back to X11 and says why.
//
// A QT_QPA_PLATFORM the user set themselves always wins.
//
namespace DisplayBackend
{
	enum EChoice { eAuto, eX11, eWayland };

	EChoice		FromString(const QString& Value);	// "auto", "x11", "wayland"
	QString		ToString(EChoice Choice);

	struct SStart
	{
		EChoice	Choice = eX11;
		QString	Platform;					// what QT_QPA_PLATFORM was set to
		QString	Marker;						// the marker of this start, "" when none was written
		bool	bFromEnvironment = false;	// the user set QT_QPA_PLATFORM: left alone
		bool	bFellBack = false;			// the previous start with Wayland did not finish
	};

	//
	// Before the application object exists: decides the platform and sets
	// QT_QPA_PLATFORM. MarkerDir is a per-user folder for the marker file.
	//
	SStart		Prepare(EChoice Choice, const QString& MarkerDir);

	//
	// Once the main window is up: the marker is removed a few seconds later,
	// and the user told when this start fell back to X11.
	//
	void		Started(const SStart& Start, QWidget* pParent, const QString& AppName);

	//
	// Starts this program again, with the same arguments, as soon as the running
	// one has exited (a single-instance program would otherwise hand the new start
	// back to the old one), then quits. The new start reads the option afresh.
	//
	bool		Restart(const SStart& Start);

	// The current start's state, kept for the options window's restart.
	SStart&		Current();
}
