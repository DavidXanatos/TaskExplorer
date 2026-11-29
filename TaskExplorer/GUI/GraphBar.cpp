#include "stdafx.h"
#include "GraphBar.h"
#include "TaskExplorer.h"
#include "../../MiscHelpers/Common/ItemChooser.h"
#include "../API/SystemAPI.h"
#include "../API/Cluster.h"

//
// How many rows of plots the bar starts with. Two on Windows, where the default
// set is large enough to need them; one on Linux, where it is not and a second
// row is height taken from the process list for nothing.
//
#ifdef WIN32
static const int c_DefaultGraphRows = 2;
#else
static const int c_DefaultGraphRows = 1;
#endif

CGraphBar::CGraphBar()
{
	m_Rows = 0;

	this->setMinimumHeight(50);
	//this->setMaximumHeight(200);

	m_pMainLayout = new QGridLayout();
	this->setLayout(m_pMainLayout);

	m_pMainLayout->setContentsMargins(1,1,1,1);
	m_pMainLayout->setSpacing(2);

	QPalette pal = palette();
	pal.setColor(QPalette::Window, Qt::gray);
	this->setAutoFillBackground(true);
	this->setPalette(pal);


	m_pMenu = new QMenu();
	m_pResetPlot = m_pMenu->addAction(tr("Reset Plot"), this, SLOT(ClearGraphs()));
	m_pResetAll = m_pMenu->addAction(tr("Reset All Plots"), this, SLOT(ClearGraphs()));
	m_pCustomize = m_pMenu->addAction(tr("Customize Plots"), this, SLOT(CustomizeGraphs()));
	// Restores the layout, as opposed to the two entries above which only clear
	// the plotted history.
	m_pRestoreDefaults = m_pMenu->addAction(tr("Restore Default Plots"), this, SLOT(RestoreDefaultGraphs()));

	m_pLastTipGraph = NULL;


	int Rows = theConf->GetInt("Options/GraphRows", c_DefaultGraphRows);
	QList<EGraph> Graphs;
	QStringList GraphList = theConf->GetStringList("Options/Graphs");
	if (GraphList.isEmpty())
		Graphs = GetDefaultGraphs();
	else
	{
		foreach(const QString& Graph, GraphList)
			Graphs.append((EGraph)Graph.toInt());
	}

	m_PlotLimit = theGUI->GetGraphLimit();
	connect(theGUI, SIGNAL(ReloadPlots()), this, SLOT(ReConfigurePlots()));

	//
	// The bar reports whichever machine the window is about, and that changes
	// when one is selected, connected or dropped. Points already plotted were
	// measured somewhere else - but only where the machine really did change,
	// which is what OnViewSystemChanged decides.
	//
	m_pPlotted = CCluster::GetActiveSystem();
	connect(theGUI, SIGNAL(ViewSystemChanged()), this, SLOT(OnViewSystemChanged()));
	connect(theGUI, SIGNAL(ActiveSystemChanged()), this, SLOT(OnViewSystemChanged()));

	AddGraphs(Graphs, Rows);
}

CGraphBar::~CGraphBar()
{
	SaveGraphs();
}

void CGraphBar::SaveGraphs()
{
	QStringList GraphList;
	foreach(const SGraph& Graph, m_Graphs)
		GraphList.append(QString::number(Graph.Type));
	theConf->SetValue("Options/GraphRows", m_Rows);
	theConf->SetValue("Options/Graphs", GraphList);
}

//
// The plots shown when nothing has been configured, and what "Restore Default
// Plots" goes back to.
//
// Defined in one place rather than inline in the constructor: a saved
// configuration is only consulted when it exists, so without a way to get back
// here a layout chosen on one platform - or carried over from an older build -
// would be permanent.
//
QList<CGraphBar::EGraph> CGraphBar::GetDefaultGraphs()
{
	QList<EGraph> Graphs;

	Graphs.append(eGpuMemPlot);
	Graphs.append(eMemoryPlot);
	//
	// The GDI/User object and window-object plots only mean something where the
	// system accounts for those objects; elsewhere they would be two
	// permanently empty boxes, so the slot goes to the pressure plot instead.
	//
	if (CCluster::GetActiveSystem()->GetOsType() == CSystemAPI::eOsWindows)
	{
		Graphs.append(eObjectPlot);
		Graphs.append(eWindowsPlot);
	}
	else
		Graphs.append(ePressurePlot);
	Graphs.append(eHandledPlot);
	Graphs.append(eDiskIoPlot);
	Graphs.append(eMMapIoPlot);
	Graphs.append(eFileIoPlot);
	//Graphs.append(eSambaPlot);
	// The Samba and RAS counters come from Windows-specific providers, so on
	// Linux these three would sit at zero for ever.
#ifdef WIN32	// no Samba counters outside Windows
	Graphs.append(eClientPlot);
	Graphs.append(eServerPlot);
#endif
	Graphs.append(eRasPlot);
	Graphs.append(eNetworkPlot);
	Graphs.append(eGpuPlot);
	Graphs.append(eCpuPlot);

	return Graphs;
}

void CGraphBar::RestoreDefaultGraphs()
{
	DeleteGraphs();
	AddGraphs(GetDefaultGraphs(), c_DefaultGraphRows);

	//
	// Written out now rather than left to the destructor. The layout is
	// otherwise only saved on a clean shutdown, so restoring the defaults and
	// then having the process killed would silently lose the change - which is
	// exactly the state this action exists to get out of.
	//
	SaveGraphs();
}

void CGraphBar::AddGraphs(QList<EGraph> Graphs, int Rows)
{
	m_Rows = Rows;

	int Count = Graphs.count();
	int Columns = Count / Rows + (Count % Rows ? 1 : 0);

	for (int row = 0; row < Rows; row++)
	{
		for (int column = 0; column < Columns; column++)
		{
			int index = row * Columns + column;
			if (index >= Graphs.count())
				break;

			AddGraph(Graphs.at(index), row, column);
		}
	}

	emit Resized(m_Rows * 40);
}

void CGraphBar::ReConfigurePlots()
{
	m_PlotLimit = theGUI->GetGraphLimit();
	QColor Back = theGUI->GetColor(CTaskExplorer::eGraphBack);
	if (theGUI->GetTheme()->IsDarkTheme())
		Back = Qt::black;
	QColor Front = theGUI->GetColor(CTaskExplorer::eGraphFront);

	foreach(const SGraph& Graph, m_Graphs) {
		Graph.pPlot->SetLimit(m_PlotLimit);
		Graph.pPlot->SetColors(Back);
		Graph.pPlot->SetTextColor(Front);
	}
}

void CGraphBar::SetDarkMode(bool bDark)
{
	QPalette pal = palette();
	pal.setColor(QPalette::Window, bDark ? Qt::darkGray : Qt::gray);
	this->setPalette(pal);

	QColor Back = theGUI->GetColor(CTaskExplorer::eGraphBack);
	if (theGUI->GetTheme()->IsDarkTheme())
		Back = Qt::black;

	foreach(const SGraph& Graph, m_Graphs)
		Graph.pPlot->SetColors(Back);
}

void CGraphBar::AddGraph(EGraph Graph, int row, int column)
{
	QColor Back = theGUI->GetColor(CTaskExplorer::eGraphBack);
	QColor Front = theGUI->GetColor(CTaskExplorer::eGraphFront);

	CIncrementalPlot* pPlot = new CIncrementalPlot(Back);

	pPlot->SetLimit(m_PlotLimit);
	pPlot->SetTextColor(Front);

	switch (Graph)
	{
	case eMemoryPlot:
		pPlot->AddPlot("Commited", Qt::green, Qt::SolidLine, true);
		pPlot->AddPlot("Swapped", Qt::red, Qt::SolidLine, true);
		pPlot->AddPlot("Cache", Qt::blue, Qt::SolidLine, true);
		pPlot->AddPlot("Physical", Qt::yellow, Qt::SolidLine, true);
		pPlot->AddPlot("Limit", Qt::white, Qt::SolidLine);
		break;
	case eGpuMemPlot:
	{
		pPlot->SetRagne(100);
		pPlot->AddPlot("Dedicated", Qt::green, Qt::SolidLine, true);
		pPlot->AddPlot("Shared", Qt::red, Qt::SolidLine, true);
		break;
	}
	case eObjectPlot:
		pPlot->AddPlot("Gdi", Qt::green, Qt::SolidLine);
		pPlot->AddPlot("User", Qt::red, Qt::SolidLine);
		break;
	case eWindowsPlot:
		pPlot->AddPlot("Wnd", Qt::green, Qt::SolidLine);
		break;
	case ePressurePlot:
		//
		// All three are percentages of a 10 second window, so they share one
		// fixed 0..100 scale rather than autoscaling - the absolute level is
		// the point, and a rescaling axis would make 0.5% look alarming.
		//
		pPlot->SetRagne(100);
		pPlot->AddPlot("CPU", Qt::green, Qt::SolidLine);
		pPlot->AddPlot("Memory", Qt::red, Qt::SolidLine);
		pPlot->AddPlot("IO", Qt::blue, Qt::SolidLine);
		break;
	case eHandledPlot:
		pPlot->AddPlot("Handles", Qt::green, Qt::SolidLine);
		break;
	case eDiskIoPlot:
		pPlot->AddPlot("Read", Qt::green, Qt::SolidLine);
		pPlot->AddPlot("Write", Qt::red, Qt::SolidLine);
		break;
	case eMMapIoPlot:
		pPlot->AddPlot("Read", Qt::green, Qt::SolidLine);
		pPlot->AddPlot("Write", Qt::red, Qt::SolidLine);
		break;
	case eFileIoPlot:
		pPlot->AddPlot("Read", Qt::green, Qt::SolidLine);
		pPlot->AddPlot("Write", Qt::red, Qt::SolidLine);
		// "Other" counts operations that are neither reads nor writes; Linux
		// keeps no such tally, so the line would be flat at zero for ever.
		pPlot->AddPlot("Other", Qt::blue, Qt::SolidLine);
		break;
#ifdef WIN32
	case eSambaPlot:
		pPlot->AddPlot("RecvTotal", Qt::green, Qt::SolidLine);
		pPlot->AddPlot("SentTotal", Qt::red, Qt::SolidLine);
		pPlot->AddPlot("RecvServer", Qt::green, Qt::DashLine);
		pPlot->AddPlot("SentServer", Qt::red, Qt::DashLine);
		pPlot->AddPlot("RecvClient", Qt::green, Qt::DotLine);
		pPlot->AddPlot("SentClient", Qt::red, Qt::DotLine);
		break;
#endif
#ifdef WIN32
	case eClientPlot:
		pPlot->AddPlot("RecvClient", Qt::green, Qt::SolidLine);
		pPlot->AddPlot("SentClient", Qt::red, Qt::SolidLine);
		break;
#endif
#ifdef WIN32
	case eServerPlot:
		pPlot->AddPlot("RecvServer", Qt::green, Qt::SolidLine);
		pPlot->AddPlot("SentServer", Qt::red, Qt::SolidLine);
		break;
#endif
	case eRasPlot:
		pPlot->AddPlot("Recv", Qt::green, Qt::SolidLine);
		pPlot->AddPlot("Send", Qt::red, Qt::SolidLine);
		break;
	case eNetworkPlot:
		pPlot->AddPlot("Recv", Qt::green, Qt::SolidLine);
		pPlot->AddPlot("Send", Qt::red, Qt::SolidLine);
		pPlot->AddPlot("RecvL", Qt::blue, Qt::SolidLine);
		pPlot->AddPlot("SendL", Qt::yellow, Qt::SolidLine);
		break;
	case eGpuPlot:
	case eNpuPlot:
		pPlot->SetRagne(100);
		break;
	case eCpuPlot:
		pPlot->SetRagne(100);
		pPlot->AddPlot("User", Qt::green, Qt::SolidLine, true);
		pPlot->AddPlot("Kernel", Qt::red, Qt::SolidLine, true);
		pPlot->AddPlot("DPC", Qt::blue, Qt::SolidLine, true);
		break;
	}

	FixPlotScale(pPlot);

	SGraph GraphData;
	GraphData.Type = Graph;
	GraphData.pPlot = pPlot;
	m_Graphs.append(GraphData);
	
	m_pMainLayout->addWidget(pPlot, row, column);

	pPlot->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(pPlot, SIGNAL(customContextMenuRequested(const QPoint&)), this, SLOT(OnMenu(const QPoint &)));

	//connect(pPlot, SIGNAL(Entered()), this, SLOT(OnEntered()));
	//connect(pPlot, SIGNAL(Moveed(QMouseEvent*)), this, SLOT(OnMoveed(QMouseEvent*)));
	//connect(pPlot, SIGNAL(Exited()), this, SLOT(OnExited()));

	connect(pPlot, SIGNAL(ToolTipRequested(QEvent*)), this, SLOT(OnToolTipRequested(QEvent*)));
}

void CGraphBar::DeleteGraphs()
{
	foreach(const SGraph& Graph, m_Graphs)
		delete Graph.pPlot;
	m_Graphs.clear();
}

void CGraphBar::FixPlotScale(CIncrementalPlot* pPlot)
{
	// add a dummy curve that always stays at 0 in order to force autoscale to keep the lower bound always at 0
	pPlot->AddPlot("end", Qt::transparent, Qt::NoPen);
	pPlot->AddPlotPoint("end", 0.1);
	pPlot->AddPlotPoint("end", 0.0);
}


void CGraphBar::UpdateGraphs()
{
	SSysStats SysStats = CCluster::GetActiveSystem()->GetStats();
	CGpuMonitor* pGpuMonitor = CCluster::GetActiveSystem()->GetGpuMonitor();
	CDiskMonitor* pDiskMonitor = CCluster::GetActiveSystem()->GetDiskMonitor();
	CNetMonitor* pNetMonitor = CCluster::GetActiveSystem()->GetNetMonitor();

	for(QList<SGraph>::iterator I = m_Graphs.begin(); I != m_Graphs.end(); ++I)
	{
		CIncrementalPlot* pPlot = I->pPlot;
		QString Text;
		QStringList Texts;
		switch (I->Type)
		{
		case eMemoryPlot:
		{
			CSystemPtr pSystem = CCluster::GetActiveSystem();

			const quint64 Installed = pSystem->GetInstalledMemory();
			const quint64 Commited  = pSystem->GetCommitedMemory();
			const quint64 Cache     = pSystem->GetCacheMemory();
			const quint64 Swapped   = pSystem->GetPhysicalUsed() + pSystem->GetSwapedOutMemory();

			//
			// What "physical used" already accounts for differs by system.
			//
			// On Linux it is MemTotal - MemAvailable, which already excludes
			// the reclaimable page cache that GetCacheMemory() reports;
			// subtracting it again goes negative, and since these are unsigned
			// that wraps and pegs the series at full scale. On Windows
			// PhysicalUsed excludes the standby list and CacheMemory is the
			// much smaller resident kernel cache, so the subtraction is right.
			//
			const bool IsWindows = (pSystem->GetOsType() == CSystemAPI::eOsWindows);
			const quint64 Physical = (IsWindows && pSystem->GetPhysicalUsed() > Cache)
				? pSystem->GetPhysicalUsed() - Cache
				: pSystem->GetPhysicalUsed();

			Text = tr("Memory=%1%").arg(Installed ? (int)(100 * pSystem->GetPhysicalUsed() / Installed) : 0);

			//
			// The scale has to cover every series drawn, which the commit limit
			// alone does not.
			//
			// On Windows it would: the commit limit is RAM plus the page file,
			// so it sits above the installed memory that the "Limit" line marks.
			// Linux's CommitLimit is a different quantity - the *overcommit*
			// limit, swap plus vm.overcommit_ratio percent of RAM, which at the
			// default 50 comes to roughly half of MemTotal. Using it as the
			// ceiling put the Limit line at ~190% of full scale and the filled
			// Cache curve above 100%, so the graph painted solid to the top and
			// showed nothing. It is not even a bound: in the default heuristic
			// mode the kernel does not enforce it, and Committed_AS passes it
			// routinely.
			//
			// Taking the largest of what is actually plotted is right on both:
			// on Windows the commit limit still wins and nothing changes, and
			// on Linux the axis lands on installed memory, which is what the
			// Limit line is for.
			//
			quint64 Range = pSystem->GetMemoryLimit();
			Range = qMax(Range, Installed);
			Range = qMax(Range, Commited);
			Range = qMax(Range, qMax(Cache, Swapped));
			if (Range)
				pPlot->SetRagne((double)Range);

			pPlot->AddPlotPoint("Commited", Commited);
			pPlot->AddPlotPoint("Swapped", Swapped);
			pPlot->AddPlotPoint("Cache", Cache);
			pPlot->AddPlotPoint("Physical", Physical);
			pPlot->AddPlotPoint("Limit", Installed);
			break;
		}
		case eGpuMemPlot:
		{
			//
			// A machine this process is not collecting from has no device
			// monitors - the wire carries the aggregate counters, not the
			// per-adapter detail these read - so the plot stays empty rather
			// than showing the wrong machine's. See CSystemAPI's constructor.
			//
			if (!pGpuMonitor)
				break;

			CGpuMonitor::SGpuMemory GpuMemory = pGpuMonitor->GetGpuMemory();
			
			Text = tr("Gpu Memory");

			Texts.append(FormatSize(GpuMemory.DedicatedUsage, 0));
			pPlot->AddPlotPoint("Dedicated", GpuMemory.DedicatedLimit ? 100 * GpuMemory.DedicatedUsage / GpuMemory.DedicatedLimit : 0);

			Texts.append(FormatSize(GpuMemory.SharedUsage, 0));
			pPlot->AddPlotPoint("Shared", GpuMemory.SharedLimit ? 100 * GpuMemory.SharedUsage / GpuMemory.SharedLimit : 0);
			break;
		}
		case eObjectPlot:
			Text = tr("Objects<%1").arg(FormatUnit(pPlot->GetRangeMax()));
			
			Texts.append(FormatUnit(CCluster::GetActiveSystem()->GetTotalGuiObjects(), 1));
			pPlot->AddPlotPoint("Gdi", CCluster::GetActiveSystem()->GetTotalGuiObjects());

			Texts.append(FormatUnit(CCluster::GetActiveSystem()->GetTotalUserObjects(), 1));
			pPlot->AddPlotPoint("User", CCluster::GetActiveSystem()->GetTotalUserObjects());
			break;

		case eWindowsPlot:
			Text = tr("Windows<%1").arg(FormatUnit(pPlot->GetRangeMax()));

			Texts.append(FormatUnit(CCluster::GetActiveSystem()->GetTotalWndObjects(), 1));
			pPlot->AddPlotPoint("Wnd", CCluster::GetActiveSystem()->GetTotalWndObjects());
			break;
		case ePressurePlot:
		{
			//
			// The "some" avg10 figure: the share of the last 10 seconds in
			// which at least one task was stalled waiting for the resource.
			// That is the number that correlates with a machine feeling slow.
			//
			const CSystemAPI::SPressure Cpu = CCluster::GetActiveSystem()->GetCpuPressure();
			const CSystemAPI::SPressure Memory = CCluster::GetActiveSystem()->GetMemoryPressure();
			const CSystemAPI::SPressure Io = CCluster::GetActiveSystem()->GetIoPressure();

			Text = tr("Pressure=%1%").arg(qMax(qMax(Cpu.SomeAvg10, Memory.SomeAvg10), Io.SomeAvg10), 0, 'f', 1);

			Texts.append(QString("%1%").arg(Cpu.SomeAvg10, 0, 'f', 1));
			pPlot->AddPlotPoint("CPU", Cpu.SomeAvg10);

			Texts.append(QString("%1%").arg(Memory.SomeAvg10, 0, 'f', 1));
			pPlot->AddPlotPoint("Memory", Memory.SomeAvg10);

			Texts.append(QString("%1%").arg(Io.SomeAvg10, 0, 'f', 1));
			pPlot->AddPlotPoint("IO", Io.SomeAvg10);
			break;
		}
		case eHandledPlot:
			Text = tr("Handles<%1").arg(FormatUnit(pPlot->GetRangeMax()));

			pPlot->AddPlotPoint("Handles", CCluster::GetActiveSystem()->GetTotalHandles());

			break;

		case eDiskIoPlot:
		{
			if (!pDiskMonitor)
				break;

			CDiskMonitor::SDataRates DiskRates = pDiskMonitor->GetAllDiskDataRates();
			int DiskUsage = theConf->GetInt("Options/DiskUsageMode", 2);

			int DiskPlotCount = I->Params["DiskPlotCount"].toInt();
			if(DiskUsage != 0 && DiskRates.DiskCount > 0 && (DiskRates.Supported == DiskRates.DiskCount || DiskUsage == 1))
			{
				QMap<QString, CDiskMonitor::SDiskInfo> DiskList = pDiskMonitor->GetDiskList();

				if (DiskPlotCount != DiskRates.Supported)
				{
					DiskPlotCount = 0;
					pPlot->Clear();

					pPlot->SetRagne(100);
					QVector<QColor> Colors = theGUI->GetPlotColors();
					foreach(const CDiskMonitor::SDiskInfo& Disk, DiskList)
					{
						if (!Disk.DeviceSupported)
							continue;

						pPlot->AddPlot("Disk_" + QString::number(DiskPlotCount), Colors[DiskPlotCount % Colors.size()], Qt::SolidLine, true);
						DiskPlotCount++;
					}
					I->Params["DiskPlotCount"] = DiskPlotCount;
				}

				int MaxDiskUsage = 0;
				int i = 0;
				foreach(const CDiskMonitor::SDiskInfo& Disk, DiskList)
				{
					if (!Disk.DeviceSupported)
						continue;

					int DiskUsage = Disk.ActiveTime;
					Texts.append(tr("%1%").arg(DiskUsage));
					pPlot->AddPlotPoint("Disk_" + QString::number(i), DiskUsage);
					if (DiskUsage > MaxDiskUsage)
						MaxDiskUsage = DiskUsage;
					i++;
				}
				Text = tr("Disk=%1%").arg(MaxDiskUsage);
			}
			else
			{
				if (DiskPlotCount != 0)
				{
					I->Params["DiskPlotCount"] = 0;
					pPlot->Clear();
					pPlot->AddPlot("Read", Qt::green, Qt::SolidLine);
					pPlot->AddPlot("Write", Qt::red, Qt::SolidLine);
				}

				Text = tr("DiskIO<%1").arg(FormatSize(pPlot->GetRangeMax(), 0));

				quint64 ReadRate = 0;
				quint64 WriteRate = 0;
				if (CCluster::GetActiveSystem()->HasCapability(CSystemAPI::eCapEtw))
				{
					ReadRate = SysStats.Disk.ReadRate.Get();
					WriteRate = SysStats.Disk.WriteRate.Get();
				}
				else
				{
					ReadRate = DiskRates.ReadRate;
					WriteRate = DiskRates.WriteRate;
				}

				Texts.append(FormatSize(SysStats.Disk.ReadRate.Get(), 0));
				pPlot->AddPlotPoint("Read", SysStats.Disk.ReadRate.Get());

				Texts.append(FormatSize(SysStats.Disk.WriteRate.Get(), 0));
				pPlot->AddPlotPoint("Write", SysStats.Disk.WriteRate.Get());
			}
			break;
		}
		case eMMapIoPlot:
			Text = tr("MMapIO<%1").arg(FormatSize(pPlot->GetRangeMax(), 0));

			Texts.append(FormatSize(SysStats.MMapIo.ReadRate.Get(), 0));
			pPlot->AddPlotPoint("Read", SysStats.MMapIo.ReadRate.Get());

			Texts.append(FormatSize(SysStats.MMapIo.WriteRate.Get(), 0));
			pPlot->AddPlotPoint("Write", SysStats.MMapIo.WriteRate.Get());

			break;

		case eFileIoPlot:
			Text = tr("FileIO<%1").arg(FormatSize(pPlot->GetRangeMax(), 0));

			Texts.append(FormatSize(SysStats.Io.ReadRate.Get(), 0));
			pPlot->AddPlotPoint("Read", SysStats.Io.ReadRate.Get());

			Texts.append(FormatSize(SysStats.Io.WriteRate.Get(), 0));
			pPlot->AddPlotPoint("Write", SysStats.Io.WriteRate.Get());
			Texts.append(FormatSize(SysStats.Io.OtherRate.Get(), 0));
			pPlot->AddPlotPoint("Other", SysStats.Io.OtherRate.Get());
			break;
#ifdef WIN32	// the values, likewise
		case eSambaPlot:
			Text = tr("Samba<%1").arg(FormatSize(pPlot->GetRangeMax(), 0));
			
			Texts.append(FormatSize(SysStats.SambaClient.ReceiveRate.Get() + SysStats.SambaServer.ReceiveRate.Get(), 0));
			Texts.append(FormatSize(SysStats.SambaClient.SendRate.Get() + SysStats.SambaServer.SendRate.Get(), 0));

			pPlot->AddPlotPoint("RecvTotal", SysStats.SambaClient.ReceiveRate.Get() + SysStats.SambaServer.ReceiveRate.Get());
			pPlot->AddPlotPoint("SentTotal", SysStats.SambaClient.SendRate.Get() + SysStats.SambaServer.SendRate.Get());
			pPlot->AddPlotPoint("RecvServer", SysStats.SambaServer.ReceiveRate.Get());
			pPlot->AddPlotPoint("SentServer", SysStats.SambaServer.SendRate.Get());
			pPlot->AddPlotPoint("RecvClient", SysStats.SambaClient.ReceiveRate.Get());
			pPlot->AddPlotPoint("SentClient", SysStats.SambaClient.SendRate.Get() );

			break;
#endif

#ifdef WIN32	// likewise
		case eClientPlot:
			Text = tr("Client<%1").arg(FormatSize(pPlot->GetRangeMax(), 0));

			Texts.append(FormatSize(SysStats.SambaClient.ReceiveRate.Get(), 0));
			pPlot->AddPlotPoint("RecvClient", SysStats.SambaClient.ReceiveRate.Get());

			Texts.append(FormatSize(SysStats.SambaClient.SendRate.Get(), 0));
			pPlot->AddPlotPoint("SentClient", SysStats.SambaClient.SendRate.Get() );

#endif
			break;

#ifdef WIN32	// likewise
		case eServerPlot:
			Text = tr("Server<%1").arg(FormatSize(pPlot->GetRangeMax(), 0));
	
			Texts.append(FormatSize(SysStats.SambaServer.ReceiveRate.Get(), 0));
			pPlot->AddPlotPoint("RecvServer", SysStats.SambaServer.ReceiveRate.Get());

			Texts.append(FormatSize(SysStats.SambaServer.SendRate.Get(), 0));
			pPlot->AddPlotPoint("SentServer", SysStats.SambaServer.SendRate.Get() );

#endif
			break;
		case eRasPlot:
		{
			if (!pNetMonitor)
				break;

			CNetMonitor::SDataRates RasRates = pNetMonitor->GetTotalDataRate(CNetMonitor::eRas);

			Text = tr("RAS/VPN<%1").arg(FormatSize(pPlot->GetRangeMax(), 0));

			Texts.append(FormatSize(RasRates.ReceiveRate, 0));
			pPlot->AddPlotPoint("Recv", RasRates.ReceiveRate);

			Texts.append(FormatSize(RasRates.SendRate, 0));
			pPlot->AddPlotPoint("Send", RasRates.SendRate);

			break;
		}
		case eNetworkPlot:
		{
			if (!pNetMonitor)
				break;

			CNetMonitor::SDataRates NetRates = pNetMonitor->GetTotalDataRate(CNetMonitor::eNet);

			Text = tr("TCP/IP<%1").arg(FormatSize(pPlot->GetRangeMax(), 0));

			Texts.append(FormatSize(NetRates.ReceiveRate, 0));
			pPlot->AddPlotPoint("Recv", NetRates.ReceiveRate);

			Texts.append(FormatSize(NetRates.SendRate, 0));
			pPlot->AddPlotPoint("Send", NetRates.SendRate);
			if (CCluster::GetActiveSystem()->HasCapability(CSystemAPI::eCapEtw) && theConf->GetBool("Options/ShowLanPlot", false))
			{
				Texts.append(FormatSize(SysStats.Lan.ReceiveRate.Get(), 0));
				pPlot->AddPlotPoint("RecvL", SysStats.Lan.ReceiveRate.Get());

				Texts.append(FormatSize(SysStats.Lan.SendRate.Get(), 0));
				pPlot->AddPlotPoint("SendL", SysStats.Lan.SendRate.Get());
			}
			else 
			{
				pPlot->AddPlotPoint("RecvL", 0);
				pPlot->AddPlotPoint("SendL", 0);
			}
			break;
		}
		case eGpuPlot:
		{
			if (!pGpuMonitor)
				break;

			QMap<QString, CGpuMonitor::SGpuInfo> GpuList = pGpuMonitor->GetAllGpuList();

			int GpuPlotCount = I->Params["GpuPlotCount"].toInt();
			if (GpuPlotCount != GpuList.size())
			{
				GpuPlotCount = 0;
				pPlot->Clear();

				pPlot->SetRagne(100);
				QVector<QColor> Colors = theGUI->GetPlotColors();
				foreach(const CGpuMonitor::SGpuInfo &GpuInfo, GpuList)
				{
					pPlot->AddPlot("Gpu_" + QString::number(GpuPlotCount), Colors[GpuPlotCount % Colors.size()], Qt::SolidLine, true);
					GpuPlotCount++;
				}
				I->Params["GpuPlotCount"] = GpuPlotCount;
			}

			int MaxGpuUsage = 0;
			int i = 0;
			foreach(const CGpuMonitor::SGpuInfo &GpuInfo, GpuList)
			{
				int GpuUsage = 100 * GpuInfo.TimeUsage;
				Texts.append(tr("%1%").arg(GpuUsage));
				pPlot->AddPlotPoint("Gpu_" + QString::number(i), GpuUsage);
				if (GpuUsage > MaxGpuUsage)
					MaxGpuUsage = GpuUsage;
				i++;
			}
			Text = tr("GPU=%1%").arg(MaxGpuUsage);
			break;
		}
		case eNpuPlot:
		{
			if (!pGpuMonitor)
				break;

			//
			// Reading the list is also what keeps the monitor collecting it,
			// so this is called whether or not there is anything in it yet -
			// the first tick after the plot is added comes back empty, because
			// asking is what starts the enumeration.
			//
			QMap<QString, CGpuMonitor::SGpuInfo> NpuList = pGpuMonitor->GetAllNpuList();

			int NpuPlotCount = I->Params["NpuPlotCount"].toInt();
			if (NpuPlotCount != NpuList.size())
			{
				NpuPlotCount = 0;
				pPlot->Clear();

				pPlot->SetRagne(100);
				QVector<QColor> Colors = theGUI->GetPlotColors();
				foreach(const CGpuMonitor::SGpuInfo &NpuInfo, NpuList)
				{
					pPlot->AddPlot("Npu_" + QString::number(NpuPlotCount), Colors[NpuPlotCount % Colors.size()], Qt::SolidLine, true);
					NpuPlotCount++;
				}
				I->Params["NpuPlotCount"] = NpuPlotCount;
			}

			int MaxNpuUsage = 0;
			int i = 0;
			foreach(const CGpuMonitor::SGpuInfo &NpuInfo, NpuList)
			{
				int NpuUsage = 100 * NpuInfo.TimeUsage;
				Texts.append(tr("%1%").arg(NpuUsage));
				pPlot->AddPlotPoint("Npu_" + QString::number(i), NpuUsage);
				if (NpuUsage > MaxNpuUsage)
					MaxNpuUsage = NpuUsage;
				i++;
			}
			Text = tr("NPU=%1%").arg(MaxNpuUsage);
			break;
		}
		case eCpuPlot:
			Text = tr("CPU=%1%").arg(int(100*CCluster::GetActiveSystem()->GetCpuUsage()));
			
			Texts.append(tr("%1%").arg(int(100*CCluster::GetActiveSystem()->GetCpuUserUsage())));
			pPlot->AddPlotPoint("User", CCluster::GetActiveSystem()->GetCpuUsage()*100);

			Texts.append(tr("%1%").arg(int(100*CCluster::GetActiveSystem()->GetCpuKernelUsage())));
			pPlot->AddPlotPoint("Kernel", CCluster::GetActiveSystem()->GetCpuKernelUsage()*100 + CCluster::GetActiveSystem()->GetCpuDPCUsage()*100);

			Texts.append(tr("%1%").arg(int(100*CCluster::GetActiveSystem()->GetCpuDPCUsage())));
			pPlot->AddPlotPoint("DPC", CCluster::GetActiveSystem()->GetCpuDPCUsage()*100);

			break;
		}
		pPlot->SetText(Text);
		pPlot->SetTexts(Texts);
	}
}


void CGraphBar::OnMenu(const QPoint& Point)
{
	m_pCurPlot = qobject_cast<CIncrementalPlot*>(sender());
	m_pMenu->popup(QCursor::pos());	
}

//
// Whether a view change is a change of machine for the graphs.
//
// It often is not. The process tree, the system tabs and the panels all
// follow the selected machine and every one of them clears when it moves;
// the graph bar follows CCluster::GetActiveSystem, which is not always the
// same thing. Resetting on the signal rather than on the fact threw away the
// history of a machine that was still the one being plotted.
//
void CGraphBar::OnViewSystemChanged()
{
	const CSystemPtr pActive = CCluster::GetActiveSystem();
	if (m_pPlotted.lock() == pActive)
		return;

	m_pPlotted = pActive;
	ClearGraphs();
}

void CGraphBar::ClearGraphs()
{
	if (sender() == m_pResetPlot)
	{
		if (m_pCurPlot)
		{
			m_pCurPlot->Reset();
			FixPlotScale(m_pCurPlot);
		}
	}
	else
	{
		foreach(const SGraph& Graph, m_Graphs)
		{
			Graph.pPlot->Reset();
			FixPlotScale(Graph.pPlot);
		}
	}
}

void CGraphBar::CustomizeGraphs()
{
	QWidget* pWidget = new QWidget();
	QHBoxLayout* pLayout = new QHBoxLayout();
	pWidget->setLayout(pLayout);
	pLayout->addWidget(new QLabel(tr("Graph Rows")));
	QSpinBox* pRows = new QSpinBox();
	pLayout->addWidget(pRows);
	pLayout->addItem(new QSpacerItem(10, 10, QSizePolicy::Expanding, QSizePolicy::Minimum));

	pRows->setMaximum(1);
	pRows->setMaximum(4);
	pRows->setValue(m_Rows);

	CItemChooser ItemChooser(tr("Select graphs that will be displayed in the graph bar."));
	ItemChooser.setWindowTitle(tr("Graph Chooser"));
	ItemChooser.AddWidget(pWidget);

	ItemChooser.AddItem(tr("GPU Memory"), eGpuMemPlot);
	ItemChooser.AddItem(tr("System Memory"), eMemoryPlot);
	//
	// Only offer a plot the target can actually fill; otherwise the user can
	// add a box that stays empty.
	//
	if (CCluster::GetActiveSystem()->GetOsType() == CSystemAPI::eOsWindows)
	{
		ItemChooser.AddItem(tr("Object Usage"), eObjectPlot);
		ItemChooser.AddItem(tr("Window Usage"), eWindowsPlot);
	}
	else
		ItemChooser.AddItem(tr("Pressure (PSI)"), ePressurePlot);
	ItemChooser.AddItem(tr("Handle Usage"), eHandledPlot);
	ItemChooser.AddItem(tr("Disk I/O"), eDiskIoPlot);
	ItemChooser.AddItem(tr("Memory Mapped I/O"), eMMapIoPlot);
	ItemChooser.AddItem(tr("File I/O"), eFileIoPlot);
	// Samba and RAS/VPN counters come from Windows-specific providers.
	if (CCluster::GetActiveSystem()->GetOsType() == CSystemAPI::eOsWindows)
	{
		ItemChooser.AddItem(tr("Samba Combined U/D"), eSambaPlot);
		ItemChooser.AddItem(tr("Samba Client U/D"), eClientPlot);
		ItemChooser.AddItem(tr("Samba Server U/D"), eServerPlot);
		ItemChooser.AddItem(tr("RAS / VPN"), eRasPlot);
	}
	ItemChooser.AddItem(tr("Network U/D"), eNetworkPlot);
	ItemChooser.AddItem(tr("GPU Usage"), eGpuPlot);
	//
	// Only where the machine actually has a neural processor - otherwise this
	// is a box that can never fill. Choosing it is also what starts the
	// collection; there is no separate switch for that.
	//
	if (CGpuMonitor* pGpuMonitor = CCluster::GetActiveSystem()->GetGpuMonitor())
	{
		if (pGpuMonitor->HasNpuSupport())
			ItemChooser.AddItem(tr("NPU Usage"), eNpuPlot);
	}
	ItemChooser.AddItem(tr("CPU Usage"), eCpuPlot);

	QVariantList ChoosenItems;
	foreach(const SGraph& Graph, m_Graphs)
		ChoosenItems.append(Graph.Type);
	ItemChooser.ChooseItems(ChoosenItems);

	if (!ItemChooser.exec())
		return;

	DeleteGraphs();

	QList<EGraph> Graphs;
	foreach(const QVariant& Data, ItemChooser.GetChoosenItems())
		Graphs.append((EGraph)Data.toInt());
	AddGraphs(Graphs, pRows->value());
}

/*void CGraphBar::OnEntered()
{
}

void CGraphBar::OnMoveed(QMouseEvent* event)
{
	
}

void CGraphBar::OnExited()
{
}*/

void CGraphBar::OnToolTipRequested(QEvent* event)
{
	if (m_pLastTipGraph != sender());
	{
		QToolTip::hideText();
		m_pLastTipGraph = (QWidget*)sender();
	}

	QHelpEvent *helpEvent = static_cast<QHelpEvent *>(event);

	EGraph Type = eCount;
	QVariantMap Params;
	foreach(const SGraph& Graph, m_Graphs)
	{
		if (Graph.pPlot == m_pLastTipGraph)
		{
			Type = Graph.Type;
			Params = Graph.Params;
			break;
		}
	}
	if (Type == eCount)
		return;

	SSysStats SysStats = CCluster::GetActiveSystem()->GetStats();
	CGpuMonitor* pGpuMonitor = CCluster::GetActiveSystem()->GetGpuMonitor();
	CDiskMonitor* pDiskMonitor = CCluster::GetActiveSystem()->GetDiskMonitor();
	CNetMonitor* pNetMonitor = CCluster::GetActiveSystem()->GetNetMonitor();

	QStringList TextLines;
	switch (Type)
	{
	case eMemoryPlot:
		TextLines.append(tr("System Memory Usage:"));
		TextLines.append(tr("    Commited memory: %1").arg(FormatSize(CCluster::GetActiveSystem()->GetCommitedMemory())));
		TextLines.append(tr("    Swapped memory: %1").arg(FormatSize(CCluster::GetActiveSystem()->GetSwapedOutMemory())));
		TextLines.append(tr("    Cache memory: %1").arg(FormatSize(CCluster::GetActiveSystem()->GetCacheMemory())));
		TextLines.append(tr("    Physical memory used: %1/%2").arg(FormatSize(CCluster::GetActiveSystem()->GetPhysicalUsed())).arg(FormatSize(CCluster::GetActiveSystem()->GetInstalledMemory())));
		break;
	case eGpuMemPlot:
	{
		//
		// No device monitor on a machine this process does not collect from.
		//
		if (!pGpuMonitor)
			break;

		QMap<QString, CGpuMonitor::SGpuInfo> GpuList = pGpuMonitor->GetAllGpuList();

		foreach(const CGpuMonitor::SGpuInfo &GpuInfo, GpuList)
		{
			TextLines.append(tr("%1 Memory Usage:").arg(GpuInfo.Description));
			TextLines.append(tr("    Dedicated memory: %1/%2").arg(FormatSize(GpuInfo.Memory.DedicatedUsage)).arg(FormatSize(GpuInfo.Memory.DedicatedLimit)));
			TextLines.append(tr("    Shared memory: %1/%2").arg(FormatSize(GpuInfo.Memory.SharedUsage)).arg(FormatSize(GpuInfo.Memory.SharedLimit)));

		}
		break;
	}
	case eObjectPlot:
		TextLines.append(tr("Object Usage:"));
		TextLines.append(tr("    Gdi objects: %1").arg(CCluster::GetActiveSystem()->GetTotalGuiObjects()));
		TextLines.append(tr("    User objects: %1").arg(CCluster::GetActiveSystem()->GetTotalUserObjects()));
		break;

	case eWindowsPlot:
		TextLines.append(tr("Window Usage:"));
		TextLines.append(tr("    Window objects: %1").arg(CCluster::GetActiveSystem()->GetTotalWndObjects()));
		break;
	case ePressurePlot:
	{
		const CSystemAPI::SPressure Cpu = CCluster::GetActiveSystem()->GetCpuPressure();
		const CSystemAPI::SPressure Memory = CCluster::GetActiveSystem()->GetMemoryPressure();
		const CSystemAPI::SPressure Io = CCluster::GetActiveSystem()->GetIoPressure();

		if (!Cpu.Valid && !Memory.Valid && !Io.Valid)
		{
			TextLines.append(tr("Pressure Stall Information:"));
			TextLines.append(tr("    Not available - the kernel was built without CONFIG_PSI, or booted with psi=0."));
			break;
		}

		//
		// "some" is the share of time at least one task was stalled; "full" the
		// share where every task was, i.e. throughput lost outright. Both are
		// shown because they answer different questions - some says "this feels
		// slow", full says "this is not getting work done".
		//
		TextLines.append(tr("Pressure Stall Information (some / full, 10s avg):"));
		TextLines.append(tr("    CPU: %1% / %2%").arg(Cpu.SomeAvg10, 0, 'f', 2).arg(Cpu.FullAvg10, 0, 'f', 2));
		TextLines.append(tr("    Memory: %1% / %2%").arg(Memory.SomeAvg10, 0, 'f', 2).arg(Memory.FullAvg10, 0, 'f', 2));
		TextLines.append(tr("    I/O: %1% / %2%").arg(Io.SomeAvg10, 0, 'f', 2).arg(Io.FullAvg10, 0, 'f', 2));
		TextLines.append(tr("    60s avg: cpu %1%, memory %2%, I/O %3%")
			.arg(Cpu.SomeAvg60, 0, 'f', 2).arg(Memory.SomeAvg60, 0, 'f', 2).arg(Io.SomeAvg60, 0, 'f', 2));
		break;
	}
	case eHandledPlot:
		TextLines.append(tr("Handle Usage:"));
		TextLines.append(tr("    Handles: %1").arg(CCluster::GetActiveSystem()->GetTotalHandles()));
		break;

	case eDiskIoPlot:
		if(pDiskMonitor && Params["DiskPlotCount"].toInt() > 0)
		{
			QMap<QString, CDiskMonitor::SDiskInfo> DiskList = pDiskMonitor->GetDiskList();

			TextLines.append(tr("Disk Usage:"));
			foreach(const CDiskMonitor::SDiskInfo& Disk, DiskList)
				TextLines.append(tr("    %1 usage: %2%").arg(Disk.DeviceName).arg(int(Disk.ActiveTime)));
		}
		else
		{
			TextLines.append(tr("Disk I/O:"));
			TextLines.append(tr("    Read rate: %1").arg(FormatSize(SysStats.Disk.ReadRate.Get())));
			TextLines.append(tr("    Write rate: %1").arg(FormatSize(SysStats.Disk.WriteRate.Get())));
		}
		break;

	case eMMapIoPlot:
		TextLines.append(tr("Memory mapped I/O:"));
		TextLines.append(tr("    Read rate: %1").arg(FormatSize(SysStats.MMapIo.ReadRate.Get())));
		TextLines.append(tr("    Write rate: %1").arg(FormatSize(SysStats.MMapIo.WriteRate.Get())));
		break;

	case eFileIoPlot:
		TextLines.append(tr("File I/O:"));
		TextLines.append(tr("    Read rate: %1").arg(FormatSize(SysStats.Io.ReadRate.Get())));
		TextLines.append(tr("    Write rate: %1").arg(FormatSize(SysStats.Io.WriteRate.Get())));
		TextLines.append(tr("    Other rate: %1").arg(FormatSize(SysStats.Io.OtherRate.Get())));
		break;
#ifdef WIN32	// the tooltip, likewise
	case eSambaPlot:
		TextLines.append(tr("Samba client:"));
		TextLines.append(tr("    Receive rate: %1").arg(FormatSize(SysStats.SambaClient.ReceiveRate.Get())));
		TextLines.append(tr("    Send rate: %1").arg(FormatSize(SysStats.SambaClient.SendRate.Get())));
		TextLines.append(tr("Samba server:"));
		TextLines.append(tr("    Receive rate: %1").arg(FormatSize(SysStats.SambaServer.ReceiveRate.Get())));
		TextLines.append(tr("    Send rate: %1").arg(FormatSize(SysStats.SambaServer.SendRate.Get())));
#endif
		break;

#ifdef WIN32	// likewise
	case eClientPlot:
		TextLines.append(tr("Samba client:"));
		TextLines.append(tr("    Receive rate: %1").arg(FormatSize(SysStats.SambaClient.ReceiveRate.Get())));
		TextLines.append(tr("    Send rate: %1").arg(FormatSize(SysStats.SambaClient.SendRate.Get())));
#endif
		break;

#ifdef WIN32	// likewise
	case eServerPlot:
		TextLines.append(tr("Samba server:"));
		TextLines.append(tr("    Receive rate: %1").arg(FormatSize(SysStats.SambaServer.ReceiveRate.Get())));
		TextLines.append(tr("    Send rate: %1").arg(FormatSize(SysStats.SambaServer.SendRate.Get())));
#endif
        break;
	case eRasPlot:
	{
		if (!pNetMonitor)
			break;

		CNetMonitor::SDataRates RasRates = pNetMonitor->GetTotalDataRate(CNetMonitor::eRas);

		TextLines.append(tr("RAS & VPN Traffic:"));
		TextLines.append(tr("    Receive rate: %1").arg(FormatSize(RasRates.ReceiveRate)));
		TextLines.append(tr("    Send rate: %1").arg(FormatSize(RasRates.SendRate)));
		break;
	}
	case eNetworkPlot:
	{
		if (!pNetMonitor)
			break;

		CNetMonitor::SDataRates NetRates = pNetMonitor->GetTotalDataRate(CNetMonitor::eNet);

		TextLines.append(tr("TCP/IP Traffic:"));
		TextLines.append(tr("    Receive rate: %1").arg(FormatSize(NetRates.ReceiveRate)));
		TextLines.append(tr("    Send rate: %1").arg(FormatSize(NetRates.SendRate)));
		if (CCluster::GetActiveSystem()->HasCapability(CSystemAPI::eCapEtw) && theConf->GetBool("Options/ShowLanPlot", false))
		{
			TextLines.append(tr("    LAN Receive rate: %1").arg(FormatSize(SysStats.Lan.ReceiveRate.Get())));
			TextLines.append(tr("    LAN Send rate: %1").arg(FormatSize(SysStats.Lan.SendRate.Get())));
		}
		break;
	}
	case eGpuPlot:
	{
		if (!pGpuMonitor)
			break;

		QMap<QString, CGpuMonitor::SGpuInfo> GpuList = pGpuMonitor->GetAllGpuList();

		TextLines.append(tr("GPU Usage:"));
		foreach(const CGpuMonitor::SGpuInfo &GpuInfo, GpuList)
			TextLines.append(tr("    %1 usage: %2%").arg(GpuInfo.Description).arg(int(100*GpuInfo.TimeUsage)));
		break;
	}
	case eNpuPlot:
	{
		if (!pGpuMonitor)
			break;

		QMap<QString, CGpuMonitor::SGpuInfo> NpuList = pGpuMonitor->GetAllNpuList();

		TextLines.append(tr("NPU Usage:"));
		if (NpuList.isEmpty())
		{
			//
			// Either the machine has no neural processor, or the plot was only
			// just added and the first enumeration has not come back yet.
			//
			TextLines.append(pGpuMonitor->HasNpuSupport()
				? tr("    Waiting for the first sample.")
				: tr("    No NPU found."));
			break;
		}
		foreach(const CGpuMonitor::SGpuInfo &NpuInfo, NpuList)
		{
			TextLines.append(tr("    %1 usage: %2%").arg(NpuInfo.Description).arg(int(100*NpuInfo.TimeUsage)));
			TextLines.append(tr("        Dedicated memory: %1/%2").arg(FormatSize(NpuInfo.Memory.DedicatedUsage)).arg(FormatSize(NpuInfo.Memory.DedicatedLimit)));
			TextLines.append(tr("        Shared memory: %1/%2").arg(FormatSize(NpuInfo.Memory.SharedUsage)).arg(FormatSize(NpuInfo.Memory.SharedLimit)));
		}
		break;
	}
	case eCpuPlot:
		TextLines.append(tr("CPU Usage:"));
		TextLines.append(tr("    User usage: %1%").arg(int(100*CCluster::GetActiveSystem()->GetCpuUserUsage())));
		TextLines.append(tr("    Kernel usage: %1%").arg(int(100*CCluster::GetActiveSystem()->GetCpuKernelUsage())));
		TextLines.append(tr("    DPC/IRQ usage: %1%").arg(int(100*CCluster::GetActiveSystem()->GetCpuDPCUsage())));
		break;
	}
	
	QToolTip::showText(helpEvent->globalPos(), TextLines.join("\n"));
}
