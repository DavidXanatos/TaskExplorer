#include "stdafx.h"
#include "AutostartViewBase.h"
#include "../TaskExplorer.h"

#include <QToolButton>
#include <QLabel>
#include <QClipboard>
#include <QProcess>
#include <QStandardPaths>
#include <QDesktopServices>
#include <QUrl>

QByteArray CAutostartViewBase::RunQuery(const QString& Program, const QStringList& Args, QString* pError, int* pExitCode)
{
	const QString Path = QStandardPaths::findExecutable(Program);
	if (Path.isEmpty())
	{
		if (pError) *pError = tr("%1 was not found").arg(Program);
		return QByteArray();
	}

	QProcess Process;
	Process.start(Path, Args);
	if (!Process.waitForFinished(5000))
	{
		Process.kill();
		if (pError) *pError = tr("%1 did not answer").arg(Program);
		return QByteArray();
	}
	if (pExitCode) *pExitCode = Process.exitCode();
	if (pError && Process.exitCode() != 0)
		*pError = QString::fromLocal8Bit(Process.readAllStandardError()).trimmed();
	return Process.readAllStandardOutput();
}

QString CAutostartViewBase::FormatWhen(quint64 Usec)
{
	if (Usec == 0)
		return QString();

	const QDateTime When = QDateTime::fromMSecsSinceEpoch(Usec / 1000);
	qint64 Secs = QDateTime::currentDateTime().secsTo(When);
	const bool bFuture = Secs >= 0;
	Secs = qAbs(Secs);

	QString Span;
	if (Secs < 60)				Span = tr("%1 s").arg(Secs);
	else if (Secs < 3600)		Span = tr("%1 min").arg(Secs / 60);
	else if (Secs < 86400)		Span = tr("%1 h %2 min").arg(Secs / 3600).arg((Secs % 3600) / 60);
	else						Span = tr("%1 d %2 h").arg(Secs / 86400).arg((Secs % 86400) / 3600);

	return When.toString("yyyy-MM-dd hh:mm:ss") + " (" + (bFuture ? tr("in %1").arg(Span) : tr("%1 ago").arg(Span)) + ")";
}

void CAutostartViewBase::SetWhen(QTreeWidgetItem* pItem, int Column, quint64 Usec)
{
	pItem->setText(Column, FormatWhen(Usec));
	pItem->setData(Column, eRoleSort, Usec);
}

void CAutostartViewBase::SetDimmed(QTreeWidgetItem* pItem)
{
	for (int i = 0; i < eCount; i++)
		pItem->setForeground(i, QColor(Qt::gray));
}

CAutostartViewBase::CAutostartViewBase(QWidget* parent)
	: QWidget(parent)
{
	m_bLoaded = false;

	m_pMainLayout = new QVBoxLayout();
	m_pMainLayout->setContentsMargins(0, 0, 0, 0);
	setLayout(m_pMainLayout);

	m_pToolBar = new QWidget();
	QHBoxLayout* pToolLayout = new QHBoxLayout(m_pToolBar);
	pToolLayout->setContentsMargins(3, 3, 3, 0);

	m_pRefreshBtn = new QToolButton();
	m_pRefreshBtn->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));
	m_pRefreshBtn->setToolTip(tr("Reload"));
	m_pRefreshBtn->setAutoRaise(true);
	pToolLayout->addWidget(m_pRefreshBtn);

	m_pStatus = new QLabel();
	m_pStatus->setWordWrap(true);
	pToolLayout->addWidget(m_pStatus, 1);

	m_pMainLayout->addWidget(m_pToolBar);

	m_pTree = new CPanelWidgetEx();
	QTreeWidget* pTree = m_pTree->GetTree();
	pTree->setItemDelegate(theGUI->GetItemDelegate());
	pTree->setHeaderLabels(tr("Name|Schedule|Next run|Last run|Runs|Status|Source").split("|"));
	pTree->setSortingEnabled(false);	// the order within a group is the meaningful one
	m_pMainLayout->addWidget(m_pTree);

	m_pOpenFile = new QAction(tr("Open file"), this);
	connect(m_pOpenFile, SIGNAL(triggered()), this, SLOT(OnOpenFile()));
	m_pTree->AddAction(m_pOpenFile);

	m_pCopyCommand = new QAction(tr("Copy command"), this);
	connect(m_pCopyCommand, SIGNAL(triggered()), this, SLOT(OnCopyCommand()));
	m_pTree->AddAction(m_pCopyCommand);

	QAction* pSeparator = new QAction(this);
	pSeparator->setSeparator(true);
	m_pTree->AddAction(pSeparator);

	connect(m_pTree->GetMenu(), &QMenu::aboutToShow, this, [this]() {
		QTreeWidgetItem* pItem = m_pTree->GetTree()->currentItem();
		m_pOpenFile->setEnabled(pItem && !pItem->data(eName, eRoleFile).toString().isEmpty());
		m_pCopyCommand->setEnabled(pItem && !pItem->data(eName, eRoleCommand).toString().isEmpty());
	});

	connect(m_pRefreshBtn, SIGNAL(clicked()), this, SLOT(Reload()));

	setObjectName(parent ? parent->objectName() : QString("SystemPanel"));
	pTree->header()->restoreState(theConf->GetBlob(objectName() + "/AutostartView_Columns"));
}

CAutostartViewBase::~CAutostartViewBase()
{
	theConf->SetBlob(objectName() + "/AutostartView_Columns", m_pTree->GetTree()->header()->saveState());
}

void CAutostartViewBase::Refresh()
{
	if (!m_bLoaded)
		Reload();
}

void CAutostartViewBase::Reload()
{
	m_bLoaded = true;
	m_Errors.clear();

	QTreeWidget* pTree = m_pTree->GetTree();
	QSet<QString> Collapsed;
	for (int i = 0; i < pTree->topLevelItemCount(); i++)
	{
		if (!pTree->topLevelItem(i)->isExpanded())
			Collapsed.insert(pTree->topLevelItem(i)->data(eName, eRoleGroupKey).toString());
	}

	pTree->setUpdatesEnabled(false);
	pTree->clear();

	LoadEntries();

	int Entries = 0;
	for (int i = 0; i < pTree->topLevelItemCount(); i++)
	{
		QTreeWidgetItem* pGroup = pTree->topLevelItem(i);
		Entries += pGroup->childCount();
		pGroup->setText(eName, pGroup->text(eName) + QString(" (%1)").arg(pGroup->childCount()));
		pGroup->setExpanded(!Collapsed.contains(pGroup->data(eName, eRoleGroupKey).toString()));
	}
	pTree->setUpdatesEnabled(true);

	QString Status = tr("%1 entries").arg(Entries);
	if (!m_Errors.isEmpty())
		Status += " - " + m_Errors.join("; ");
	m_pStatus->setText(Status);
}

QTreeWidgetItem* CAutostartViewBase::AddGroup(const QString& Name)
{
	QTreeWidgetItem* pGroup = new QTreeWidgetItem();
	pGroup->setText(eName, Name);
	pGroup->setData(eName, eRoleGroupKey, Name);
	QFont Font = pGroup->font(eName);
	Font.setBold(true);
	pGroup->setFont(eName, Font);
	m_pTree->GetTree()->addTopLevelItem(pGroup);
	return pGroup;
}

void CAutostartViewBase::OnOpenFile()
{
	QTreeWidgetItem* pItem = m_pTree->GetTree()->currentItem();
	if (pItem)
		QDesktopServices::openUrl(QUrl::fromLocalFile(pItem->data(eName, eRoleFile).toString()));
}

void CAutostartViewBase::OnCopyCommand()
{
	QTreeWidgetItem* pItem = m_pTree->GetTree()->currentItem();
	if (pItem)
		QApplication::clipboard()->setText(pItem->data(eName, eRoleCommand).toString());
}
