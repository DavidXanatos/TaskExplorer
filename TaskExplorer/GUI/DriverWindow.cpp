#include "stdafx.h"
#include "TaskStrings.h"
#include "DriverWindow.h"
#include "../../MiscHelpers/Common/Settings.h"
#include "../API/SystemAPI.h"
#include "TaskExplorer.h"

CDriverWindow::CDriverWindow(QWidget *parent)
	: QMainWindow(parent)
{
	QWidget* centralWidget = new QWidget();
	ui.setupUi(centralWidget);
	this->setCentralWidget(centralWidget);
	this->setWindowTitle("Task Explorer - Driver Options");

	connect(ui.btnGetDynData, SIGNAL(clicked(bool)), this, SLOT(GetDynData()));

	connect(ui.buttonBox, SIGNAL(accepted()), this, SLOT(accept()));
	connect(ui.buttonBox, SIGNAL(rejected()), this, SLOT(reject()));

	ui.chkUseDriver->setChecked(theConf->GetBool("OptionsKSI/KsiEnable", true));
	ui.deviceName->setText(theConf->GetString("OptionsKSI/DeviceName", "KTaskExplorer"));

	//
	// Where DynData comes from, and whether it is fetched unasked. Both are
	// read by CTaskExplorer::UpdateDynData and its offer; the names live on
	// CTaskExplorer so the two sides cannot spell them differently.
	//
	ui.chkDynDataAuto->setChecked(theConf->GetBool(CTaskExplorer::SETTING_DYNDATA_AUTO, false));
	ui.chkDynDataNoPrompt->setChecked(theConf->GetBool(CTaskExplorer::SETTING_DYNDATA_NO_PROMPT, false));

	ui.cmbDynDataSource->addItem(tr("System Informer canary builds"), "SI");
	ui.cmbDynDataSource->addItem(tr("TaskExplorer releases"), "TE");
	int SourceIndex = ui.cmbDynDataSource->findData(theConf->GetString(CTaskExplorer::SETTING_DYNDATA_SOURCE, "SI"));
	ui.cmbDynDataSource->setCurrentIndex(SourceIndex != -1 ? SourceIndex : 0);

	Refresh();

	if(theSystem->IsTestSigning())
		ui.signingPolicy->setText(tr("Test Signing Enabled"));
	else if(theSystem->IsCKSEnabled())
		ui.signingPolicy->setText(tr("Signature Required (CKS Enabled)"));
	else
		ui.signingPolicy->setText(tr("Signature Required"));
	
	restoreGeometry(theConf->GetBlob("DriverWindow/Window_Geometry"));

	m_TimerId = startTimer(250);
}

CDriverWindow::~CDriverWindow()
{
	theConf->SetBlob("DriverWindow/Window_Geometry", saveGeometry());

	if(m_TimerId != -1)
		killTimer(m_TimerId);
}

void CDriverWindow::closeEvent(QCloseEvent *e)
{
	this->deleteLater();
}

void CDriverWindow::accept()
{
	theConf->SetValue("OptionsKSI/KsiEnable", ui.chkUseDriver->isChecked());
	//theConf->SetValue("OptionsKSI/DeviceName", ui.deviceName->text());

	theConf->SetValue(CTaskExplorer::SETTING_DYNDATA_AUTO, ui.chkDynDataAuto->isChecked());
	theConf->SetValue(CTaskExplorer::SETTING_DYNDATA_NO_PROMPT, ui.chkDynDataNoPrompt->isChecked());
	theConf->SetValue(CTaskExplorer::SETTING_DYNDATA_SOURCE, ui.cmbDynDataSource->currentData());

	this->close();
}

void CDriverWindow::reject()
{
	this->close();
}

void CDriverWindow::timerEvent(QTimerEvent *e)
{
	if (e->timerId() != m_TimerId) 
	{
		QMainWindow::timerEvent(e);
		return;
	}

	Refresh();
}

void CDriverWindow::Refresh()
{
	if (CServicePtr pService = theSystem->GetService(ui.deviceName->text()))
	{
		ui.driverStatus->setText(::GetServiceStateString(pService));
		ui.driverStatus->setToolTip(pService->GetFileName());
	}
	else
	{
		ui.driverStatus->setText(tr("Not installed"));
		ui.driverStatus->setToolTip("");
	}

	CSystemAPI::SKernelDriver Driver = theSystem->GetKernelDriver();
	if (Driver.Connected)
	{
		ui.connection->setText(tr("Connected"));

		ui.dyn_data->setText(Driver.DynDataLoaded ? tr("DynData loaded") : tr("DynData NOT loaded"));

		ui.verification->setText(CTaskExplorer::GetKernelLevelString(Driver.Level));
		ui.verification->setToolTip(CTaskExplorer::GetKernelWeaknessStrings(Driver.Weaknesses).join("\n"));
	}
	else
	{
		ui.connection->setText(tr("Disconnected"));

		ui.dyn_data->setText(tr("N/A"));

		ui.verification->setText(tr("N/A"));
		ui.verification->setToolTip("");
	}
}

void CDriverWindow::GetDynData()
{
	QString AppDir = QCoreApplication::applicationDirPath().replace("/", "\\");

	STATUS Status = CTaskExplorer::UpdateDynData(AppDir);
	if (Status)
		Status = theSystem->LoadDynData(AppDir);

	//
	// A TE_Message failure has already been shown, as a sentence, in
	// UpdateDynData's own progress dialog; CheckErrors would put the same
	// sentence in a second box. LoadDynData's native statuses still go through
	// it, nothing has reported those.
	//
	if (!Status && Status.GetMsgCode() != TE_Message)
		CTaskExplorer::CheckErrors(QList<STATUS>() << Status);

	//
	// The driver answers more than it did a moment ago, and the main window's
	// title badge is built from that - it says "Limited KTE" while the offsets
	// are missing. Nothing polls it, so the window is told: ignoring the
	// dialog at startup and updating from here left the title claiming a
	// limitation that no longer applied until the next restart.
	//
	// Told whether or not this succeeded. A failed activation can still have
	// moved the state - KsiActivateDynData only sets its flag on success, but
	// the files on disk have been replaced either way - and asking the window
	// to rebuild a string costs nothing.
	//
	// This window's own fields come from the 250 ms timer, so only the main
	// window has to be told.
	if (theGUI)
	{
		theGUI->UpdateDriverState();

		//
		// And offered a restart, where the offsets arriving is not enough on
		// its own: the driver settled this process's level when it started.
		// Only on success - there is nothing to restart for otherwise.
		//
		if (Status)
			theGUI->OfferRestartForDriver();
	}
}
