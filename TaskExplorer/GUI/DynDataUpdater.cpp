/*
 * Task Explorer -
 *   fetching the kernel-version-specific offsets the driver needs.
 *
 * This drives a progress dialog and a download, so it belongs with the GUI; it
 * used to sit in API/Windows/ProcessHacker.cpp and reach back up into
 * CTaskExplorer, which was one of the two edges keeping the API layer from
 * being a library of its own.
 */

#include "stdafx.h"
#include "TaskExplorer.h"
#include "OnlineUpdater.h"	// MakeUpdateUrl - the TaskExplorer side of the two sources
#include "../API/SystemAPI.h"
#ifdef WIN32
#include "../API/Windows/ProcessHacker.h" // IsOnARM64
#include "../API/Windows/WinHelper.h"     // the driver and kernel version helpers
#endif
#include "../../MiscHelpers/Common/Settings.h"
#include "../../MiscHelpers/Archive/Archive.h"
#include "../../MiscHelpers/Common/ProgressDialog.h"
#include "../../MiscHelpers/Common/CheckableMessageBox.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

//
// The System Informer build whose ksidyn.bin is currently installed.
//
// DynData itself carries no revision: KPH_DYN_CONFIG has a Version, but that is
// the layout version kphlib compiled against, and the coverage is a list of
// kernel {class, machine, timestamp, image size} tuples with no date anywhere in
// it. So what gets remembered is where the file came from - and since System
// Informer's build number is its release date (4.0.26241 is day 241 of 2026),
// comparing that is comparing dates.
//
#define SETTING_DYNDATA_SI_VERSION "OptionsKSI/DynDataSIVersion"

//
// The build timestamp of the TaskExplorer DynData release that is installed,
// the same idea for the other source.
//
// Kept apart from the System Informer one rather than sharing a key: the two
// carry different kinds of value and are compared against their own source, so
// changing which source is asked first must not make one look at the other's
// marker.
//
#define SETTING_DYNDATA_TE_BUILD "OptionsKSI/DynDataTEBuild"

//
// Fetch without asking first, when the driver turns out not to know this
// kernel.
//
// Off by default: the fetch is a download of a few megabytes from a third
// party, and doing that unasked on somebody's behalf is their decision to
// make. With it on, the question is skipped and the progress dialog is the
// only thing that appears.
//
const char* CTaskExplorer::SETTING_DYNDATA_AUTO = "OptionsKSI/DynDataAutoUpdate";

//
// Do not bring the update up at all.
//
// The other standing answer to the same question: ticking "don't ask in the
// future" and answering no records this, where answering yes records
// DYNDATA_AUTO. It hides the offer and not the feature - the driver window's
// button still fetches on demand, which is also the way back from a mis-click,
// along with the checkbox next to it.
//
const char* CTaskExplorer::SETTING_DYNDATA_NO_PROMPT = "OptionsKSI/DynDataNoPrompt";

//
// Which source to ask first, "SI" or "TE".
//
// Two of them answer the same need. System Informer's canary builds carry
// DynData and are the default. A TaskExplorer release can carry it too, as a
// zip of the two files alone, which is what this is for: the canary channel
// does not always move as often as a kernel ships, and an out-of-band release
// can cover the gap.
//
// Whichever is named is asked first and the other is the fallback - a source
// that has nothing newer, or cannot be reached, hands over rather than ending
// the attempt.
//
const char* CTaskExplorer::SETTING_DYNDATA_SOURCE = "OptionsKSI/DynDataSource";

//
// A build timestamp as the service reports it.
//
// To the second, not to the day: two releases can go out on the same date, and
// a date alone would make the second of them look like the first and never be
// fetched.
//
// Accepted spellings are ISO 8601 with a time - with or without milliseconds
// and with or without a zone - the same with a space in place of the T, and the
// compact yyyyMMddHHmmss. A bare date still parses, as midnight, so a release
// that names only a day keeps working.
//
static QDateTime ParseBuildTime(const QString& Time)
{
	QDateTime Parsed = QDateTime::fromString(Time, Qt::ISODateWithMs);
	if (Parsed.isValid())
		return Parsed;

	static const char* Formats[] = {
		"yyyy-MM-dd HH:mm:ss",
		"yyyy-MM-dd HH:mm",
		"yyyyMMddHHmmss",
		"yyyyMMdd",
	};

	for (const char* Format : Formats)
	{
		Parsed = QDateTime::fromString(Time, QString::fromLatin1(Format));
		if (Parsed.isValid())
			return Parsed;
	}

	return QDateTime();
}

//
// Anything that parses is ordered; anything that does not is compared as text,
// where merely differing counts as newer. The service offers one build at a
// time, so a value that is not the one on disk is the one to take - which also
// makes a deliberate rollback work.
//
static bool IsTeBuildNewer(const QString& Build, const QString& Than)
{
	if (Build.isEmpty())
		return false;
	if (Than.isEmpty())
		return true;

	const QDateTime New = ParseBuildTime(Build);
	const QDateTime Old = ParseBuildTime(Than);
	if (New.isValid() && Old.isValid())
		return New > Old;

	return Build != Than;
}

//
// Whether Version is newer than Than, component by component as numbers.
//
// Not COnlineUpdater::VersionToInt, which packs each component into one byte:
// System Informer's build number does not fit in one, and 26241 & 0xFF == 129
// would make most comparisons nonsense. An empty Than is older than anything,
// so a machine that has never recorded one always gets the download.
//
static bool IsSiVersionNewer(const QString& Version, const QString& Than)
{
	if (Version.isEmpty())
		return false;
	if (Than.isEmpty())
		return true;

	const QStringList New = Version.split(".");
	const QStringList Old = Than.split(".");

	for (int i = 0; i < qMax(New.count(), Old.count()); i++)
	{
		const uint New_i = i < New.count() ? New[i].toUInt() : 0;
		const uint Old_i = i < Old.count() ? Old[i].toUInt() : 0;
		if (New_i != Old_i)
			return New_i > Old_i;
	}

	return false;
}

//
// How loading the kernel driver went, from the entry point.
//
// The offer to fix an unsupported kernel is made when the window first appears
// rather than during startup, so the one piece of state that crosses that gap
// is kept here, where the offer is.
//
static STATUS g_DrvLoadStatus = OK;

void CTaskExplorer::SetDriverLoadStatus(const STATUS& Status)
{
	g_DrvLoadStatus = Status;
}

//
// DynData has just been loaded into a driver that was already running. Offer to
// start again so it counts.
//
void CTaskExplorer::OfferRestartForDriver()
{
#ifdef WIN32
	const CSystemAPI::SKernelDriver Driver = theSystem->GetKernelDriver();

	//
	// Nothing to gain where the driver already trusts this process as far as it
	// goes. That happens when the offsets were never what was holding the level
	// back - with LSA protection on, the driver can satisfy itself about a
	// process without them - and asking for a restart there would be asking for
	// nothing.
	//
	if (!Driver.Connected || Driver.Level >= CSystemAPI::eKernelLevelMax)
		return;

	QString Message = tr("DynData has been loaded into the running driver, but it came too late for this process.<br />"
		"<br />"
		"The driver decides how far it trusts a process when that process is created, and it needs this "
		"kernel's offsets to establish the protection - which is what matters when LSA protection "
		"(RunAsPPL) is off. TaskExplorer was started before the offsets were there, so it is still not "
		"recognized as secure, and loading them now cannot change that for a process that is already "
		"running.<br />"
		"<br />"
		"Current driver level: %1.<br />"
		"<br />"
		"Restart TaskExplorer now so it is recognized properly?")
		.arg(GetKernelLevelString(Driver.Level));

	if (QMessageBox::question(this, "TaskExplorer", Message, QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) != QMessageBox::Yes)
		return;

	//
	// Started with -multi because this instance has not gone yet. Without it
	// the new process would find this one holding the single-instance endpoint,
	// tell it to show its window, and quit - leaving the old process, which is
	// the one that cannot be recognized.
	//
	if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), QStringList() << "-multi"))
	{
		QMessageBox::warning(this, "TaskExplorer", tr("Failed to restart TaskExplorer, please restart it yourself."));
		return;
	}

	OnExit();
#endif // WIN32
}

void CTaskExplorer::OfferDynDataUpdate()
{
#ifdef WIN32
	//
	// Once per run. Set before anything is decided, so a window shown, hidden
	// and shown again does not ask twice.
	//
	if (m_bDynDataOffered)
		return;
	m_bDynDataOffered = true;

	STATUS DrvStatus = g_DrvLoadStatus;

	const QString AppDir = QCoreApplication::applicationDirPath().replace("/", "\\");

	//
	// How far the DynData update has got: 0 before one has been tried, 1 once
	// one was applied and the driver still would not take it. Initialise it to
	// 2 to force the dialog up on a machine where the driver loads fine.
	//
	// There is no state for "the update itself failed". UpdateDynData reports
	// that in its own progress dialog and the loop ends there; a state for it
	// only produced a third telling of the same thing, with an NTSTATUS
	// formatted from a message code that never had one.
	//
	//
	// Cleared after it has been acted on once. If the update goes through and
	// the driver still will not take it, the loop comes back with nothing left
	// to offer and that is worth saying out loud rather than retrying silently.
	//
	bool bAuto = theConf->GetBool(SETTING_DYNDATA_AUTO, false);

	//
	// Asked, once, not to bring this up again - and only for the one thing that
	// question was about. A driver that failed to load for some other reason is
	// still reported; that is not what was silenced.
	//
	if (!bAuto && IsUnsupportedKernel(DrvStatus.GetStatus()) && theConf->GetBool(SETTING_DYNDATA_NO_PROMPT, false))
		return;

	int DynDataUpdate = 0;
	while (DrvStatus.IsError() || DynDataUpdate == 2)
	{
		QString Message;
		QMessageBox::StandardButtons buttons = QMessageBox::Ok;
		if (IsUnsupportedKernel(DrvStatus.GetStatus()) || DynDataUpdate != 0)
		{
			//
			// Named, not numbered. This used to print phlib's WINDOWS_*
			// ordinal - "Windows 118" - which is a number for comparing
			// versions and not one anybody can look up or report.
			//
			// It names the operating system itself, so %1 below stands alone
			// rather than having "Windows" put in front of it.
			//
			QString windowsVersion = GetWindowsVersionString();
			QString kernelVersion = GetKernelVersionString();

			Message = tr("The current DynData for the KTaskExplorer driver does not yet supported on your windows kernel version.<br />"
				"You can check for <a href=\"https://github.com/DavidXanatos/TaskExplorer/releases\">TaskExplorer updates on github</a>, "
				"or grab the latest ksidyn.bin and ksidyn.sig from <a href=\"https://systeminformer.sourceforge.io/downloads\">the latest SystemInformer</a> "
				"and put them in the instalaltion directors next to KTaskExplorer.sys.<br />"
				"Instalation Directory: %4<br />"
				"<br />"
				"Operating System Details:<br />"
				"&nbsp;&nbsp;&nbsp;&nbsp;%1<br />"
				"&nbsp;&nbsp;&nbsp;&nbsp;Windows Kernel %2<br />"
				"&nbsp;&nbsp;&nbsp;&nbsp;TaskExplorer %3<br />"
				"<br />").arg(windowsVersion).arg(kernelVersion).arg(GetVersion()).arg(AppDir);

			if (DynDataUpdate == 1)
				Message += tr("Update did not resolve the issue.");
			else {
				Message += tr("Do you want to try to download updated DynData?");
				buttons = QMessageBox::Yes | QMessageBox::No;
			}
		}
		else {
			Message = tr("Failed to load KTaskExplorer driver, %1, Error: 0x%2 (%3).").arg(FormatError(DrvStatus)).arg((quint32)DrvStatus.GetStatus(), 8, 16, QChar('0')).arg(GetNtStatusMessage(DrvStatus.GetStatus()));
		}

		//
		// QDialogButtonBox and QMessageBox number their standard buttons the
		// same, which is what lets the two dialogs below be read as one answer.
		//
		static_assert((int)QDialogButtonBox::Yes == (int)QMessageBox::Yes, "Yes");
		static_assert((int)QDialogButtonBox::No == (int)QMessageBox::No, "No");

		int Ret;
		if (bAuto && buttons.testFlag(QMessageBox::Yes))
		{
			//
			// Answered for them. Only where there was a question to answer -
			// the passes that have nothing to offer but Ok still show it, so
			// "update did not resolve the issue" is not swallowed.
			//
			bAuto = false;
			Ret = QMessageBox::Yes;
		}
		else if (buttons.testFlag(QMessageBox::Yes))
		{
			//
			// The question, with the option of answering it once and for all.
			//
			// Which answer is remembered decides what gets remembered: yes
			// becomes "fetch it without asking", no becomes "do not bring this
			// up". Both are written either way round, so a box left ticked
			// cannot record one of them and leave the other standing from
			// before.
			//
			bool bRemember = false;
			Ret = CCheckableMessageBox::question(this, "TaskExplorer", Message,
				tr("Don't ask in the future"), &bRemember,
				QDialogButtonBox::Yes | QDialogButtonBox::No, QDialogButtonBox::Yes,
				QMessageBox::Warning);

			if (bRemember)
			{
				const bool bYes = (Ret == QDialogButtonBox::Yes);
				theConf->SetValue(SETTING_DYNDATA_AUTO, bYes);
				theConf->SetValue(SETTING_DYNDATA_NO_PROMPT, !bYes);
			}
		}
		else
		{
			//
			// Nothing to decide, so no checkbox. Parented to the window now
			// that there is one, so it is modal to the program rather than to
			// the desktop, and lands on top of it.
			//
			QMessageBox MsgBox(QMessageBox::Warning, "TaskExplorer", Message, buttons, this);
			MsgBox.setDefaultButton(QMessageBox::Ok);

			Ret = MsgBox.exec();
		}

		if (Ret == QMessageBox::Yes)
		{
			STATUS Status = UpdateDynData(AppDir);
			if (Status.IsError()) {
				//
				// Every failure UpdateDynData can return is a TE_Message - a
				// sentence it has already put in front of the user and left
				// there for three seconds - so it is taken as said and the
				// loop ends. A status of any other kind would be one nobody
				// has reported yet, hence the box.
				//
				if (Status.GetMsgCode() != TE_Message)
					QMessageBox::critical(this, "TaskExplorer", tr("Failed to update DynData, %1.").arg(FormatError(Status)));

				break;
			}

			//
			// Pushed into the driver that is already running, where startup
			// used to take it down and bring it back up.
			//
			// Startup had no choice: theSystem does not exist that early, and
			// activating DynData goes through it. By the time the window is on
			// screen it does, so the same call the driver window's button makes
			// is available - and is the better one anyway. A reload now would
			// pull the driver out from under a live collector, and KPH grants
			// the maximum level only to a process it watched being created, so
			// coming back up would cost this one the level it already holds.
			//
			DrvStatus = theSystem->LoadDynData(AppDir);
			DynDataUpdate = 1;

			// The title badge is built from the driver's state - see UpdateTitle.
			UpdateDriverState();

			//
			// The offsets are in the driver, but the level this process was
			// given was settled without them. Loop over first: on success the
			// condition above ends it, and the restart offer is the last word
			// either way.
			//
			if (!DrvStatus.IsError())
			{
				OfferRestartForDriver();
				break;
			}

			continue;
		}

		break;
	}
#endif // WIN32
}

// DynData is the Windows driver's kernel offsets; only Windows code calls this
// (OfferDynDataUpdate's WIN32 part and DriverWindow), and it needs CArchive,
// which the Linux build does not have.
#ifdef WIN32
STATUS CTaskExplorer::UpdateDynData(const QString& AppDir)
{
	STATUS Status;

	CProgressDialog Progress(tr("Updating DynData"));
	QNetworkAccessManager Manager;

	QString Folder = theConf->GetConfigDir() + "\\Temp";
	QDir().mkpath(Folder);

	auto FailWithMessage = [&](const QString& Message) {
		Status = ERR(TE_Message, QVariantList() << Message);
		Progress.ShowProgress(Message);
		QTimer::singleShot(3000, [&] {Progress.close();});
	};

	//
	// The sources, in the order they will be asked. See
	// SETTING_DYNDATA_SOURCE.
	//
	QStringList Sources;
	if (theConf->GetString(SETTING_DYNDATA_SOURCE, "SI").compare("TE", Qt::CaseInsensitive) == 0)
		Sources << "TE" << "SI";
	else
		Sources << "SI" << "TE";

	int NextSource = 0;
	QStringList Refusals;				// what each source said, for the message at the end
	std::function<void()> TryNextSource;

	// The code in the setting, as something to put in a message.
	auto SourceName = [&](const QString& Source) {
		return Source.compare("TE", Qt::CaseInsensitive) == 0 ? tr("TaskExplorer") : tr("System Informer");
	};

	//
	// This source has nothing for us. Not an outcome on its own: the next one is
	// asked, and only once every source has refused does it become a failure.
	//
	// Queued, because this runs from inside a reply's finished handler and the
	// next source resets the same holder - which would delete the reply we are
	// standing in. Bound to Manager so it cannot outlive the attempt.
	//
	auto SourceRefused = [&](const QString& Source, const QString& Reason) {
		Refusals.append(tr("%1: %2").arg(SourceName(Source)).arg(Reason));
		QTimer::singleShot(0, &Manager, [&]() { TryNextSource(); });
	};

	auto ApplyUpdate = [&](const QString& FileName, const QString& Source, const QString& Version){

		CArchive Archive(FileName);

		if (Archive.Open() != ERR_7Z_OK) {
			SourceRefused(Source, tr("failed to open the archive"));
			return;
		}

		bool IsBoxArchive = false;

		QMap<int, QIODevice*> Files;

		// theSystem may not exist yet: at startup UpdateDynData runs from the
		// driver-load loop in main(), before CTaskExplorer's constructor calls
		// InitLocalSystem() to create theSystem. Reaching through it here caused a
		// null-pointer crash. The architecture is a static property of the machine,
		// so read it directly rather than via theSystem->GetArchitecture().
#ifdef WIN32
		const bool bArm64 = IsOnARM64();
#else
		const bool bArm64 = theSystem && theSystem->GetArchitecture() == CSystemAPI::eArchArm64;
#endif

		//
		// Two layouts. A System Informer build archive keeps the files under an
		// architecture folder, because it carries every architecture; a
		// TaskExplorer DynData release is a zip of the two files alone, already
		// for one. The folder is looked for first, so nothing changes for the
		// archive that has it.
		//
		int bin = Archive.FindByPath(bArm64 ? "arm64/ksidyn.bin" : "amd64/ksidyn.bin");
		int sig = Archive.FindByPath(bArm64 ? "arm64/ksidyn.sig" : "amd64/ksidyn.sig");

		if (bin == -1 || sig == -1) {
			bin = Archive.FindByPath("ksidyn.bin");
			sig = Archive.FindByPath("ksidyn.sig");
		}

		if (bin == -1 || sig == -1) {
			SourceRefused(Source, tr("the archive holds no DynData for this architecture"));
//#ifndef _DEBUG
			QFile::remove(FileName);
//#endif
			return;
		}

		QString DrvPath;
		QString DrvFileName = theConf->GetString("OptionsKSI/FileName", "KTaskExplorer.sys");
		if (DrvFileName.contains("\\")) 
			DrvPath = Split2(DrvFileName, "\\", true).first;
		else if (bArm64)
			DrvPath = AppDir + "\\ARM64";
		else
			DrvPath = AppDir + "\\AMD64";

		Files.insert(bin, new QFile(DrvPath + "\\ksidyn.bin.tmp"));
		Files.insert(sig, new QFile(DrvPath + "\\ksidyn.sig.tmp"));

		if (!Archive.Extract(&Files)) {
			SourceRefused(Source, tr("failed to extract the files"));
//#ifndef _DEBUG
			QFile::remove(FileName);
//#endif
			return;
		}

//#ifndef _DEBUG
		QFile::remove(FileName);
//#endif


		QFile::remove(DrvPath + "\\ksidyn.bin.bak");
		QFile::remove(DrvPath + "\\ksidyn.sig.bak");

		QFile::rename(DrvPath + "\\ksidyn.bin", DrvPath + "\\ksidyn.bin.bak");
		QFile::rename(DrvPath + "\\ksidyn.sig", DrvPath + "\\ksidyn.sig.bak");

		QFile::rename(DrvPath + "\\ksidyn.bin.tmp", DrvPath + "\\ksidyn.bin");
		QFile::rename(DrvPath + "\\ksidyn.sig.tmp", DrvPath + "\\ksidyn.sig");

		//
		// Recorded only now, with the new files actually in place - and against
		// the source it came from, so the other source's marker still describes
		// what that source last gave us.
		//
		// Written on every path that got this far, including the one where the
		// reply carried no version at all: there the key is cleared, so the next
		// check has nothing to compare against and fetches rather than trusting
		// a marker that belongs to an older file.
		//
		const bool bFromTE = Source.compare("TE", Qt::CaseInsensitive) == 0;
		theConf->SetValue(bFromTE ? SETTING_DYNDATA_TE_BUILD : SETTING_DYNDATA_SI_VERSION, Version);

		Archive.Close();
		if (Version.isEmpty())
			Progress.ShowProgress(tr("Updated DynData successfully"));
		else if (bFromTE)
			Progress.ShowProgress(tr("Updated DynData successfully, TaskExplorer release of %1").arg(Version));
		else
			Progress.ShowProgress(tr("Updated DynData successfully, from System Informer %1").arg(Version));
		QTimer::singleShot(3000, [&] {Progress.close(); });
	};

	QScopedPointer<QNetworkReply> DlReply;
	auto Download = [&](const QString& sUrl, const QString& Source, const QString& Version) {

		QUrl DlUrl(sUrl);

		QString FileName = Folder + "\\" + DlUrl.fileName();

		if (QFile::exists(FileName)) {
//#ifdef _DEBUG
//			Progress.OnProgressMessage(tr("Latest SI build already downloaded"));
//			ApplyUpdate(FileName);
//			return;
//#else
			QFile::remove(FileName);
//#endif
		}

		QNetworkRequest DlRequest(DlUrl);
		DlRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

		DlReply.reset(Manager.get(DlRequest));

		QObject::connect(DlReply.data(), &QNetworkReply::downloadProgress, &Manager, [&](qint64 bytes, qint64 bytesTotal) {
			if (bytesTotal != 0)
				Progress.ShowProgress(tr("Downloading DynData"), 100 * bytes / bytesTotal);
		});

		QObject::connect(DlReply.data(), &QNetworkReply::finished, &Manager, [&, FileName, Source, Version]() {

			if (DlReply->error() != QNetworkReply::NoError) {
				SourceRefused(Source, DlReply->errorString());
				return;
			}

			QFile File(FileName);
			if (!File.open(QIODevice::WriteOnly)) {
				FailWithMessage(tr("Failed to open file for writing."));
				return;
			}
			File.write(DlReply->readAll());
			File.close();

			Progress.ShowProgress(tr("Successfully downloaded DynData"));
			ApplyUpdate(FileName, Source, Version);
		});
	};

	QScopedPointer<QNetworkReply> Reply;

	//
	// SI is asked across a list of hosts, see CheckSI. The index into it, the
	// last reason a host gave, and the worker that walks it - kept in this scope
	// (like TryNextSource) so the async continuations outlive each call.
	//
	QStringList SiUrls;
	int SiUrlIndex = 0;
	QString SiLastReason;
	std::function<void()> TrySiHost;

	//
	// System Informer's canary channel. The reply names a build and points at
	// the whole build archive (bin_url), which is where the two files are found.
	//
	// Asked across the same list of hosts System Informer's own updater fails
	// over across, because any single host can end up behind an auth gate:
	// systeminformer.dev (the old single default) and systeminformer.sourceforge.io
	// both do now - they 302 to a Cloudflare Access login whose HTML is not the
	// JSON we expect, which is exactly what surfaced as "unrecognized reply". A
	// host that cannot be reached, redirects away, or answers without a bin_url
	// hands on to the next; only once the list is exhausted does SI refuse, with
	// the last reason given. The path is /update.php - the old /update is gone.
	//
	TrySiHost = [&]() {

		if (SiUrlIndex >= SiUrls.count()) {
			SourceRefused("SI", SiLastReason.isEmpty() ? tr("unrecognized reply") : SiLastReason);
			return;
		}

		// Named for the same reason as in CheckTE below.
		QUrl Url(SiUrls[SiUrlIndex++]);

		QNetworkRequest Request(Url);
		Request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

		Reply.reset(Manager.get(Request));

		QObject::connect(Reply.data(), &QNetworkReply::finished, &Manager, [&]() {

			//
			// Queued when moving on, for the same reason SourceRefused is:
			// resetting Reply for the next host would delete the reply this
			// handler is standing in. Bound to Manager so it cannot outlive the
			// attempt.
			//
			if (Reply->error() != QNetworkReply::NoError) {
				SiLastReason = Reply->errorString();
				QTimer::singleShot(0, &Manager, [&]() { TrySiHost(); });
				return;
			}

			QByteArray Json = Reply->readAll();
			QVariantMap Data = QJsonDocument::fromJson(Json).toVariant().toMap();
			QString BinUrl = Data["bin_url"].toString();
			if (BinUrl.isEmpty()) {
				SiLastReason = tr("unrecognized reply");
				QTimer::singleShot(0, &Manager, [&]() { TrySiHost(); });
				return;
			}

			//
			// Nothing to fetch when the build on offer is the one the installed
			// DynData already came from: the kernel it does not cover will not
			// be covered by the same file a second time, and the download is
			// ~10 MB to arrive at the same two files.
			//
			// Only when the reply actually names a version. If it does not
			// there is nothing to compare and the download goes ahead, which is
			// what happened before this check existed.
			//
			QString SiVersion = Data["version"].toString();
			if (!SiVersion.isEmpty() && !IsSiVersionNewer(SiVersion, theConf->GetString(SETTING_DYNDATA_SI_VERSION)))
			{
				SourceRefused("SI", tr("no build newer than %1").arg(SiVersion));
				return;
			}

			Download(BinUrl, "SI", SiVersion);
		});
	};

	auto CheckSI = [&](){

		Progress.ShowProgress(tr("Checking System Informer for DynData"));

		//
		// A configured URL wins if one is set (OptionsKSI/SIUpdateUrl, no UI,
		// for overriding by hand); otherwise the failover list. These are the
		// hosts that answer update.php today - systeminformer.io was verified
		// live; systeminformer.dev and .sourceforge.io are behind the gate and
		// deliberately left out.
		//
		// Each host is tried on 443, then on 8443 - the same order SI's own
		// QueryUpdateDataWithFailover walks it (servers outer, ports inner).
		//
		SiUrls.clear();
		SiUrlIndex = 0;
		SiLastReason.clear();

		QString sUrl = theConf->GetString("OptionsKSI/SIUpdateUrl");
		if (!sUrl.isEmpty())
			SiUrls << sUrl;
		else
		{
			static const char* const Hosts[] = {
				"systeminformer.io",
				"systeminformer.com",
				"system-informer.com",
			};
			for (const char* Host : Hosts)
			{
				SiUrls << QString("https://%1/update.php?channel=canary").arg(Host);
				SiUrls << QString("https://%1:8443/update.php?channel=canary").arg(Host);
			}
		}

		TrySiHost();
	};

	//
	// TaskExplorer's own release service, which answers one reply covering
	// everything this build might want. The "dyndata" entry of it is an
	// out-of-band DynData release: a zip of the two files and the date they were
	// built from.
	//
	auto CheckTE = [&](){

		Progress.ShowProgress(tr("Checking TaskExplorer for DynData"));

		// Named, not inlined: QNetworkRequest Request(MakeUpdateUrl()) parses as
		// the declaration of a function taking a QUrl.
		QUrl Url = COnlineUpdater::MakeUpdateUrl();

		QNetworkRequest Request(Url);
		Request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

		Reply.reset(Manager.get(Request));

		QObject::connect(Reply.data(), &QNetworkReply::finished, &Manager, [&]() {

			if (Reply->error() != QNetworkReply::NoError) {
				SourceRefused("TE", Reply->errorString());
				return;
			}

			QByteArray Json = Reply->readAll();
			QVariantMap Data = QJsonDocument::fromJson(Json).toVariant().toMap();
			QVariantMap DynData = Data["dyndata"].toMap();

			QString DlUrl = DynData["downloadUrl"].toString();
			QString BuildTime = DynData["buildTime"].toString();

			if (DlUrl.isEmpty()) {
				SourceRefused("TE", tr("no DynData release offered"));
				return;
			}

			if (!BuildTime.isEmpty() && !IsTeBuildNewer(BuildTime, theConf->GetString(SETTING_DYNDATA_TE_BUILD)))
			{
				SourceRefused("TE", tr("no release newer than %1").arg(BuildTime));
				return;
			}

			Download(DlUrl, "TE", BuildTime);
		});
	};

	//
	// Work down the list. Reached again from SourceRefused, so an unreachable or
	// unmoved source is passed over rather than ending the attempt; a name in
	// the setting that is neither is skipped rather than being fatal.
	//
	TryNextSource = [&]() {
		while (NextSource < Sources.count())
		{
			const QString Source = Sources[NextSource++];
			if (Source.compare("SI", Qt::CaseInsensitive) == 0) {
				CheckSI();
				return;
			}
			if (Source.compare("TE", Qt::CaseInsensitive) == 0) {
				CheckTE();
				return;
			}
		}

		//
		// Everything refused. The reasons are listed rather than summarised:
		// "nothing newer" and "could not be reached" want different things done
		// about them, and which source said which matters.
		//
		QString Message = tr("No new DynData available, try again later.");
		if (!Refusals.isEmpty())
			Message += "\n" + Refusals.join("\n");
		FailWithMessage(Message);
	};

	TryNextSource();

	Progress.exec();

	return Status;
}
#endif // WIN32
