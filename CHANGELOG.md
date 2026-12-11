# Changelog
All notable changes to this project will be documented in this file.
This project adheres to [Semantic Versioning](http://semver.org/).




goto parent/service/... by pid and so on 

add RpcView functionality !

todo: improve gpu performance counters

todo: debug log add clear / add: trace log cleanup options

add custom symbol loading option

todo: fix PhGetJobBasicUiRestrictions fails for system jobs liek created by sandboxie

todo: open job objects as system





todo: improve installer (make it update dyndata instantly)
todo: add updater and new dynData update method 

todo: custom security dialog
todo: add more stats from si stats
todo: add NPU columns to processes
todo: add GPU and NPU to per process stats



todo fix enable/disable privileges error 0xffffffff


## [Unreleased]

### Added
- added Scheduled Tasks & Autostart tab to the system overview (Windows), the Task Scheduler entries, the registry Run/RunOnce keys and the Startup folders, each with its program icon, the counterpart of the Linux Timers & Autostart tab

### Changed
- the Timers & Autostart (Linux) and Scheduled Tasks & Autostart (Windows) tabs now share one base view, so both platforms show the same columns and behave the same way

### Fixed
- fixed packaged (UWP/MSIX) apps showing a generic or missing icon, their real tile logo is now loaded from the package


## [2.2.0] - 2026-12-05

### Added
- added D-Bus tab to the system overview
- added Limits tab to the process view (Linux), shows the resource limits of a process and allows changing them
- added Signals tab to the process view (Linux), shows which signals are handled, ignored, blocked and pending
- added "Send signal" menu with the full signal list to the process list (Linux)
- added nice level and I/O priority entries to the Priority menus for Linux processes and threads
- added "Scheduling" menu to change the scheduling policy (other, batch, idle, FIFO, round robin) of processes and threads (Linux)
- added the scheduling policy and realtime priority to the Task Server protocol, the Base priority column now shows e.g. "FIFO (50)"
- added "PSS (slow)" process column, the proportional set size from smaps_rollup (Linux)
- added "Traced by" process column, the debugger or tracer attached to a process (Linux)
- added "Wait channel" thread column, the kernel function a thread is waiting in (Linux)
- added the kernel part of a thread's stack to the stack view (Linux)
- added "Locks" handle column, the file locks held through a descriptor (Linux)
- added "Shell in Container" to the Miscellaneous menu, opens a shell inside the namespaces of a containerised process (Linux)
- added Journal tab to the system overview, a filterable view of the systemd journal with live follow (Linux)
- added "Show in Journal" to the Miscellaneous menu, "View Log" of a service now opens the Journal tab (Linux)
- added Mounts sub tab to the System tab, the mount table of any mount namespace and which processes use a mount (Linux)
- added Kernel Parameters sub tab to the System tab, browse and edit /proc/sys and compare with the sysctl.d configuration (Linux)
- added Devices sub tab to the System tab, the PCI and USB devices with their driver and power state (Linux)
- added Timers & Autostart tab to the system overview, systemd timers, cron jobs and XDG autostart entries (Linux)
- added eBPF sub tab to the System tab, the loaded eBPF programs and maps, who holds them and where they are attached (Linux)
- added Firewall sub tab to the System tab, the nftables rule set of any network namespace as a tree (Linux)
- added Polkit tab to the system overview, the polkit actions with their defaults and what the current user is allowed (Linux)
- added "Trace System Calls..." to the Miscellaneous menu, a live strace like view of a process with summary, no strace needed (Linux)
- added "Profile..." to the Miscellaneous menu, samples a process and shows its hottest functions with callers and callees, no perf needed (Linux)

### Changed
- setting the nice level or I/O priority of a Linux process now applies to all its threads, not only the main thread
- the system tab and process tab panels can now be made much narrower, a page that does not fit is cut off instead of holding the panel open
- tree views no longer refuse to get smaller than their preferred size

### Fixed
- fixed the thread State column always showing "Unknown" on Linux
- fixed the namespace information being empty when the init process could not be read (Linux)
- fixed the kernel stack being lost when the user stack of a remote thread could not be traced
- fixed the disk names in the Disk tab showing as "Disk 4294967295" on Linux, they now show the model and device, e.g. "Corsair MP400 (nvme0n1)"
- fixed disks on Linux showing the mount points of other disks of the same kind, mount points on encrypted, LVM and RAID volumes are now shown on the disks they are on


## [2.1.1] - 2026-12-05

### Added
- added an option to query Wine prefixes for Windows details (Linux), the setting had no checkbox before
- added the Wine prefix and runner of a Wine process to the Details tab
- added Windows icons for processes running under Wine, read from the resources of their exe


### Changed
- on Linux the graph bar now has 1 row by default
- the default process name display is now "Binary name (Description)"
- the "Append *32 to WoW64 processes" option is now called "Append *32 to 32-bit processes", on Linux it marks i386 programs and 32-bit Windows programs under Wine
- the image type of a process under Wine is now read from its PE image
- the Certificate tab in the settings is now disabled when the TaskRemote module is not present

### Fixed
- fixed the Wine helper not starting in prefixes run by a launcher's own Wine build (q4wine, Lutris, Bottles, Proton), it is now started with the wine that runs the prefix instead of the one in PATH
- fixed the check boxes in the column header menus being cut off at the left edge on Linux
- fixed Windows programs started by their Unix path (wine /path/to/program.exe) being shown as wine-preloader




## [2.1.0] - 2026-11-28

### Added
- added building the Wine helpers (TaskHelper64.exe / TaskHelper32.exe) as part of the Linux build using MinGW, they no longer need to be taken from a Windows build
- added NPU monitoring and an NPU usage graph for the graph bar, off by default, add the plot to turn it on

### Changed
- updated the GPU support code compute only adapters are now found correctly
- the TCP/IP traffic graph now splits into internet and LAN, up and down, 4 lines instead of 2 (needs ETW)
- removed the "Show LAN only TCP/IP Traffic" option, the traffic graph is the split now
- removed the "Disable KTaskExplorer driver" checkbox from the dyndata message box, the driver works without dyndata and only reports less
- the dyndata update offer is no longer shown at start but when the main window is first opened, so an autorun to tray stays quiet
- after a successful dyndata update TE now offers to restart, the driver can only recognize the UI as secure from the next start on
- dyndata can now also come from an out of band TaskExplorer release, the other source is used as fallback
  - the release is identified by a build timestamp down to the second, so more than one release per day works
- added dyndata options to the driver window, auto update when needed, never offer, and which source to check first
- the dyndata update offer has a "don't ask in the future" checkbox again, yes remembers auto update, no remembers to stay quiet
- updated PHlib to version 4.0.26255

### Fixed
- fixed GPU usage of additional adapters showing at least the usage of the first one
- fixed win ver display on dyndata error message
- fixed token windows opened for a linked, thread, handle or original token not showing user, sid, owner, group and session
- fixed main window title still showing the driver as limited after updating dyndata from the driver window
- fixed isuse with linked and sandboxed tokens introduced in 2.0




## [2.0.1] - 2026-10-12

### Added
- added more process informations on linux

### Fixed
- fixed kthreadd grouping
- fixed icon sizing
- fixed race condition breaking machien row updates
- fixed idle process was counted to system users cpu usage
- fixed run as TI while driver protection is active
- fixed issue with graph columns




## [2.0.0] - 2026-09-09

### Added
- added native Linux support with x64 and ARM64 builds
- added remote system monitoring using TaskServer and TaskRemote, including cross-platform Windows/Linux connections and monitoring of multiple machines
  - note: remote monitoring requires a supporter certificate available in our store at xanasoft.com
- added secure remote authentication, credential storage and local network server discovery
- added Wine integration on Linux, including Windows process names, handles, windows, tokens and Windows PIDs
- added optional Window Agents for enumerating and controlling windows in other Windows user sessions
- added machine selection and cluster mode controls to the toolbar
- added windows mini dump helper

### Changed
- significantly reworked the internal architecture to support multiple local and remote systems through a common interface
- added a custom permissions editor replacing the Windows securable object editor
- updated PHlib to version 4.0.26241




## [1.8.0] - 2026-05-02

### Changed
- updated PHlib to version 4.0.26115
 
### Fixed
- fixed crash issue on start up affecting soeme systems
- fixed job object name display issue
- fixed click "SYSTEM_IDLE_PROCESS_ID" will crash. [#116](https://github.com/DavidXanatos/TaskExplorer/issues/116)
- fixed terminated process status was not always transmitted
- fixed missing cpu usage and other thread stats over th wire
- fixed regression ini being placed in app dir when ran as administrator




## [1.7.1] - 2025-12-23

### Added
- added sandboxie style online updater

### Changed
- improved "Reset all Panels" behavioure
- improved KSI Driver's proces protection behavioure
  - Protection is now more strict then KSystemInformers one, if you fail to achive securtiy level high with this build please let me know

### Fixed
- fixed crash issue in CWinProcess::GetArchString()
- fixed after dyndata download new dyn data wasnt applied untill restart




## [1.7.0] - 2025-12-09

### Added
- added TaskHelper.exe used as worker and service instead of using TaskExplorer.exe itself
- improved KSI Driver's proces protection, it no longer required DynData
  - this change allows to use a lare portion of the driver functionality without up to date DynData
- added DPI scaling options to settings
- added original pages column to memory view
- added thread colums: actual base priority, RPC usage, COM flags, LXSS TID
- added process columns: CPU Afinity, LXSS PID
- added module columns: enclave base address, enclave size, enclave type
- added window finder, drag finder to a window to open its process
- added open process to service view

### Changed
- Changed settings tabs from timple tabs to side tabs with icons
- switched to Qt 6.8.3 with [Windows 7 compatibility patches](https://github.com/crystalidea/qt6windows7)
- updated QWT library to 6.3
- updated run as mechanisms
- added more security info to handle view and moved it to own section
- double click in handle/module/memory search window now opens the process the handle/module/memory belongs to

### Fixed
- fixed crash on handle view
- fixed token privilege coloring
- fixed driver process protection on arm64 systems caused crash
- fixed m_SocketList corruption

### Removed
- removed support for 32-bit Windows




## [1.6.6] - 2025-11-24

### Changed
- updated PHlib to version 3.2.25324
- improved process map handling

### Fixed
- fixed token info not proeprly listed, broken in 1.6.5
- fixed issue with Environment enumeration




## [1.6.5] - 2025-07-05

### Changed
- updated PHlib to version 3.2.25180.1655
- switched to VS2022 toolset
- updated Qt to 5.15.16



## [1.6.4] - 2025-05-04

### Fixed
- fixed failure to update dyndata
- fixed crash when dyndata update failed



## [1.6.3] - 2025-05-03

### Added
- added Turkish language (offhub)

### Changed
- improved berformance with very big processes
- updated dyndata for latest windows

### Fixed
- fixed some typos in the UI
- fixed issue with stack traces introduced 1.6.1
- fixed issue with run as Trusted Installer or as this user

### Removed
- removed duplicate CPU Affinity column from Persistence Options



## [1.6.2] - 2025-03-02

### Added
- added driver DynData updater, on start when the current DynData is not compatible with the windows kernel TE will offer an option to update the DynData
  - Note: the updater extracts the DynData from regular SystemInformer canary update packages.
- added preparations (not enabled) to use the old driver on windows 7

### Changed
- moved translations to translations.7z

### Fixed
- incompatibility witn windows 7 introduced in 1.16.1
- fixed crash in module search window
- fixed performance issue with codepage detection



## [1.6.1] - 2025-02-23

### Added
- added ARM64 driver

### Changed
- updated code to be qt6 compatible
- greately improved dark mode
- improved driver statis information on startup
- updated MiscHelpers.dll, improved finder

### Fixed
- fixed Closing System Info closes also the TaskExplorer [#34](https://github.com/DavidXanatos/TaskExplorer/issues/34)
- fixed handle leak in thread stack panel
- fixed bad performance on windows 10
- fixed issue where two instances were started when "Skip UAC" was enabled



## [1.6.0] - 2025-01-27

### Added
- Added permissions button to the Process security tab
- Added options to confugire No-[Write|Read|Execute]-Up policy
- Added more columns to the memory panel: Signing level, Original protection, Region type, Priority
- added more info to token panel
- added more columns to service tab
- added more columns to module tab
- added more columns to threads tab
- added more columns to process tree
- added options to change thread/process priority boost
- added options to change process efficiency mode
- added option to freeze processes
- added more dump options
- added heaps info tab
- added modified pages info to module panel

### Changed
- updated PHlib to version 3.2.25011
- updated Integrity levels
- now all PIDs/TIDs ate displayed booth in decimal and hex 1234 [0x4D2]
- reordered the process and thread menus
- moved TaskExplorer data folder from C:\\Users\\[User]\\AppData\\Local\\TaskExplorer to C:\\Users\\[User]\\AppData\\Local\\Xanasoft\\TaskExplorer
  - Note: the folder will be moved automatically, when downgrading to an older version you would need to move it back manually.

### Fixed
- fixed issues with processes started from a voluem without a drive letter
- fixed service delete confirmation prompt was missing
- fixed issue listing net assemblies



## [1.5.6] - 2024-09-22

### Changed
- TE is no longer listing mounted VHD/VHDX files as disks, we only care for real hardware
- updated PHlib to version 3.1.24258

### Fixed
- fixed dnscache related memory leak




## [1.5.5] - 2024-03-05

### Changed
- updated PHlib to version 3.0.7579

### Fixed
- fixed issue with thread stack traces


## [1.5.4] - 2023-12-17

### Changed
- updated PHlib to version 3.0.7412


## [1.5.3] - 2023-10-20

### Changed
- updated PHlib to version 3.0.7270



## [1.5.2] - 2023-05-02

### Fixed
- added fix for BSOD on windows 10 LTSC 2019



## [1.5.1] - 2022-12-19

### Added
- re added kernel debug log dumping
- added more handle information
- added option to block processes from starting using the driver

### Fixed
- fixed issue with opening job objects



## [1.5.0] - 2022-12-10

### Changed
- updated PHlib to version 3.0.5553 with new KSystemInformer driver
- updated DotNET counter code

### Fixed
- fixed issues with GPU usage not being displayed proeprly
- fixed memory leak in RPC Endpoint View

### Removed
- removed aility to unprotect protected processes
- removed kernel debug log dumping (will be re added later)




## [1.4.2a] - 2022-09-30

### Changed
- Made Qt6 Compatible
- updated QWT library to v6.2




## [1.4.1] - 2022-03-26

### Fixed
- fixed singleapp not working
- the xprocesshacker.sys driver is now signed with a new certificate and shoudl load on win 11

### Changed
- updated PHlib to version 3.0.4706



## [1.4.0] - 2021-10-05

### Added
- added sandboxie tab with a lot of sandboxie related details
- added option to freeze and unfreeze entire jobs
- added "Original Impersonation Token" menu command to inspect the impersonation token of sandboxed thread
- added rpc view listing all rpc endpoints on the system
- added windows 11 detection

### Changed
- replaced all icons
- updated PHlib to version 3.0.4365

### Fixed
- fixed issue resolving kernel symbols introduced with 1.3



## [1.3.0] - 2021-04-12

### Changed
- changed memory search window layout
- on debug log start stop the lists are now reset
- updated MiscHelpers
- updated PHlib to version 3.0.3972
- updated QWT to version 6.1.6
- updated to use Visual studio 2019

### Fixed
- fixed issues with hex string memory search
- fixed issue with updating token privileges
- fixed issues with disabled items in dark mode
- fixed race condition in etw initialization


## [1.2.9] - 2020-10-11

### Added
- added highest thread CPU percentage to the CPU column

### Changed
- tree graph background in dark mode is also dark now
- updated PHlib to version 3.0.3476
- merged ASLR, DEP, CFG, CET columns into a joined mitigations column



## [1.2.8] - 2020-07-04

### Added
- "Original Token" button to inspect the original process token of sandboxed processes 
-- SbieDrv driver 5.42 or higher required
- added command line option to start multiple instances
- added driver file obfuscation and driver installation dialog

### Changed
- reorganized settings pages
- improved sandboxie support implementation

### Fixed
- fixed excessive CPU usage in new process filter
- fixed outdated data shown in token panel when no token could be obtained



## [1.2.7] - 2020-06-13

### Added
- Custom run dialog with the ability to inject a DLL when starting  process
- Added process filter to proces tree to improve usability

### Changed
- description in the process column now shows for svchost.exe instances a list of hosted services
- esc key now clsoes the finder bar in lists
- app id column now displays teh container id if its an app

### Fixed
- run dialogs now execute on return press
- error with comctl32
- user connect/login window now hides teh password
- fixed pid in process info window
- modern apps are now properly atributed to the their users



## [1.2.6] - 2020-06-02

### Added
- Support for translations using the QtLinguist tool



## [1.2.5] - 2020-06-01

### Added
- Added debug view tab to see the debug output of individual process, when debug monitor is enabled
- Added kernel debug log option to xprocesshacker3 driver

### Changed
- Sandboxie support needs to be enabled in the settings, as having it always on interfears with updating sandboxie
- moved services tab to the general tab as a sub tab
- moved environment tab to the general tab as a sub tab
- merged system info tab kernel objects and main system tab
- moved a lot of usefull generic code to MiscHelpers.dll

### Fixed
- fixed tab menu checks
- fixed issue with system and task info window tabs
- fixed issue process name label forcing panel size
- fixed soem more minor ui glitches



## [1.2.1] - 2020-04-27

### Added
- the TCP/IP traffic graph now show additional plots with LAN traffic based on ETW data
- services can now be stoped from the process tree contect menu

### Changed
- statis column now sorts not alphabetically but by list color
- reorganized the tool bar a bit and added a few shortcuts
- switched back to the custom installer due to "compatybility" issues

### Fixed
- cpu affinity was not properly loaded from file
- fixed more tray opening issues
- fixed issue displaying .NET assembly informations
- fixed issues with list coloring when not allcolors were enabled


## [1.2.0] - 2020-04-20

### Added
- Option to configure process name display
- Pressing the refresh toolbar button now also clears the persistence when in hold mode
- Persistent Process Presets
-- CPU, IO, Memory Priorities and CPU Affinity can be set persitence actoss process starts
-- Processes are identifyed by path wildcard paths can be used
-- The mechanism can also kill undesired processes swiftly
- add pe file viewer
- Sandboxie support, sandboxed prosesses are marked in yellow and the box thay belong to is provided in the tooltip

### Changed
- more options on main window close
-- Exit confirmation dialog can now be disabled
- by default symbols are not auto downloaded, upon selecting a thread the user will be prompted whether to download them of the internet
- updated PHlib to version 3.0.3014
- updated some default collors
- switched to Inno Setup as instller

### Fixed
- fixed when opening from tray window sometimes being empty


## [1.1.0] - 2020-01-23

### Added
- added Dark Theme Support
- added ETW monitoring of the processProvider
-- allows to capture all process cration events henc elisting of very short lived processes
-- using ETW data to set image path and command line when the process closed before we could inspect it
- added option to keep processes listed indefinetly as long as thay have still running children.
- added functionality to find some types of hidden processes, also usefull to find some already terminated processes
- added tool bar button to switch between the tree view and a list view more convinient as the last choose list sort column is remembered

### Changed
- the handle tab is now present twice once as it was and once providing only an open file list

### Fixed
- handle types are now sorted properly i.e. "[All]" is first
- fixed bug where in the unifyed list view switching to tree view was not possible
- fixed issue with some values not being initialized in CWinMainModule
- fixed High DPI scaling issues


## [1.0.2] - 2019-12-24

### Added
- settign for reverse DNS to disable it when desired
- when flushing dns cache the dns cache retention is reset as well

### Changed
- most "unknown" values now shows teh numeric value encountered
- updated PHlib to version 3.0.2812
- handle types are now sorted alphabetically

### Fixed
- an issue with the DNS cache monitoring
- fixed issue with etw event tracking for UDP traffic
- fixed issue with thread service tag not being resolved properly


## [1.0.1] - 2019-11-15

### Changed
- improved file handle info retrival
- ewt monitoring button is now disabled when running without admin rights

### Fixed
- memory leak occuring when updating per process handle list
- fixed issue with service to process association



## [1.0] - 2019-10-18

### Added
- xprocesshacker.sys can not unprotect and re protect protected processes (light)
- using ETW Events to monitor what domains individual processes querry 
--	enabled more accurate remote hostname column display

### Changed
- cleaned up PH directory
- improved process display for the case when multiple processes are selected
- now using https://github.com/microsoft/krabsetw to monitor ETW events
- reworked socket process association
- when opening finder the search term ist selected such it can be replaced quickly

### Fixed
- no longer trying to do reverse dns on adresses that returned no results



## [0.9.75] - 2019-09-29

### Added
- priority columns now show text instead of numbers (except base priority)
- added cert display to process security sub tab
- ctrl+e now expands all process tree items
- added driver config window
- added verbose error's dialog
- added more status informations
- ad empty ini file to zip release

### Changed
- reduced cpu usage of models
- reduced cpu usage of rate counters
- moved firewall status resolution to separate threa
- reworked thread enumeration to save cpu usage
- service and socket tabs are not longer updated when thay are not visible
- gpu per proces stat update is now performed on a as needed basis
- massivly reduced treeview cpu usage by adaping configuration

### Fixed
- fixed an issue when on successfuly changing priority still an error was reported
- when starting using UAC bypass the process ended up with lower priority,
-- fixed by now always settign higher priority on startup
- fixed bug with gpu usage column display
- fixed issue "bring in front" was always disable din the process tree
- fixed issue where thread start adresses were resolved multiple times unnececerly
- fixed crash issue when logging out users
- fixed service window not closing when ok was pressed
- fixed issue with service to process association
- fixed crash bug in reverse dns lookups on win 7


## [0.9.50] - 2019-09-24

### Added
- critical status added to processes state string
- critical processes / threads have an own list color
- trying to terminate a critical process or thread wil now display an additional confirmation mesage
- ctrl+c now copys the selected rows
- formating for copying panels can be set in settings
- added additional mitigation informations
- added additional informations to geneal process info
-- details sub tab
-- security sub tab
-- app subtab
- added job id to job tab
- added app infos to process general tab

### Changed
- resolving symbols for pool limits is only triggered once the kernel objects tab gets opened
- all priority settings have now an own groupe in the process tree
- no longer keeping a handle open to all threads when thay were not used recently
- mitigation informtions are not more verbose

### Fixed
- all unselected tabs are no longer unnececerly updated at startup
- issue with private bytes displaying the wrong value
- fixed crash bug in task menu action handling
- fixed a minor issue with sid resolving



## [0.9.25] - 2019-09-15

### Added
- added remote host names resolution for the socket's tabs
- added dns cache viever with 60 min persistence 
-- the dns cache feature correlates the cached data with open sockets and provides a remote host name more reliable than reverse dns lookups
- better formating when copying panels
- added column reset option to all lists
- added f5 full refresh options
- added security explorer
- all sub windows now save their geometry
- addes Working Set Watch fature to count page faults
- added a few more pool informations
- added running object table view to kernel objects
- added Wait Chain Traversal feature to detect deadlocks
- added option to open thread tokens

### Changed
- when a new process is seen in an ETW or FW event it is now created and some masic infos are loaded
- copy cell now can copy multiple cels
- when enabling/disablign columns a refresh is triggered right away to fill in the data (in caseuse has set a ver slow refresh rate)
- improved menu layout

### Fixed
- fixed on copy cell did not work properly with multiple items selected
- fixed on cppy panel and row copying empty(hiden) columns
- fixed process tree horizontal scroll bar position reset on selection in tree
- fixed NtQueryInformationFile deadlock in windows 7 when querying \Device\VolMgrControl
- fixed issue where some deltas caused a overflow when the counter reset


## [0.9.0b] - 2019-09-10

### fixed
- fixed crash isue on windows 7 systems when opening permissions tab


## [0.9.0] - 2019-09-09

### Added
- added windows firewall monitor to show blockes connection atempts
- added network column to processes, showing if a process is or was using network sockets
- added toolbar button to set persistence to 1h
- added toolbar menu to quickly change item persistence
- added kernel object tab to system panel, including the pool table and otehr informations
- added nt object browser sub tab
- added atom table view to the kernel objects tab

### Changed
- The system info Drivers tab is now moved to a sub tab of the new kernel objects tab
- the stack trace section of the thread window can now be colapsed

### Fixed
- fixed issue disabling network adapter graphs did not work
- fixed driver view module info was not loaded



## [0.8.5] - 2019-09-01

### Added
- multi graph widget (optional individual CPU plots and individual GPU Node plots)
- plot background/text/grid colirs can now be changed
- added close (WM_CLOSE) and quit command (WM_QUIT)
- added option for rates/deltas and cpu/gpu usage to show an empty string instead of '0'
- added option to highlicht the x top resource users per column
- reduced GUI cpu load by 20% by improved issuing of cell updates in the process tree model
- added window title and status columns
- added toolbar option to quickly adjust the refresh rate
- added options to tray menu

### Changed
- system plots now set the proper length
- all tool bar drop down buttons have now a default action
- now the xprocesshacker.sys is used by default

### Fixed
- fixed issues with changing graph length
- fixed bad color contrast of selected items
- fixed a crash (race condition) when closing
- fixed issues with cycle based cpu usage calculation
- fixed major issue with process stat display
- fixed isue with PrivateBytesDelta column
- fixed issue with asynchroniouse username resolution
- fixed cpu time columns showing a wrong value
- fixed broken protection columns DEP and ASLR 
- fixed broken file info columns size and modification time



## [0.8.0] - 2019-08-26

### Added
- added listing of unloaded DLLs (shown in gray in modules tab)
- added "Services referencing" feature to modules tab -> column
- added optional CPU cycle based CPU usage calculation
- show merged informations when more than one process is selected
- added search (highlight) feature to the stack trace list
- added Dangerous Flags from process hacker to the token tab
- added job limits informations tab to the job tab
- added search functionality to all remaining list/tree views

### Changed
- optimized cpu uage all models are now aware of hidden columns and dont query them
- improved tree and list model performance by mor than an order of magnitude
- some values, like per process gpu sats, are not longer queried when thair columns are hidden
- reworked the token handling to optimize performance and properly hanle situations when a Token gets replaced
- moved Sid Resolving to a dedicated worker thread

### Fixes
- issue with .NET tab not getting cleared when an other process was selected
- fixed issue not all open file references being shopwed when a handle value was reused
- fixed error in global memory search
- fixed issue in token panel with the integrity combo box



## [0.7.5] - 2019-08-19
### Added
- tooltips to process tree
- added tool-bar
- bring to front on tray single click
- added bring in front command to the process tree
- disks which don't support performance queries now will get an own read/write rates graph called "unsupported" in the disk plot using ETW data
- added option to simulate UDP pseudo connections using ETW data.
- added hard fault count and delta
- added process uptime informations
- added peak handles and threads columns
- added computer menu (lock, shutdown, reboot, etc...)
- added users menu (enum users, status, log off, etc...)
- added some menu icons

### Changed
- ETW is now disabled by default, its really only needed for socket data rates
- when minimized or hiden no more ui updates to save cpu
- better number formating, long numbers are now split in groups of 3
- now using SYSTEM_PROCESS_INFORMATION_EXTENSION for process disk rates when possible, this is much more reliable than ETW
- reduced cpu usage when updating thread info (more data are now loaded only on demand)
- reduced cpu usage of window enumeration by using NtUserBuildHwndList (on windows 10) instead of FindWindowEx and by caching more data
- reduced cpu usage by using SystemFullProcessInformation to enum processes when possible (elevation required), instead of using additional calls to get the same data
- reorganized task menus for better usability

### Fixed
- fixed issue when attaching a debugger
- fixed resize issue when collapsing the side panel
- fixed crash issue with text copy in service and driver views
- fixed issue in socket listing



## [0.7] - 2019-08-09
### Added
- added a custom drivers as some AV software does not like kprocesshacker.sys, just unpack one of the following and it will be used instead
-- self-signed xprocesshacker.sys driver in xprocesshacker_test-sign.zip
-- signed with a leaked cert in xprocesshacker_hack-sign.zip PW: leaked
- added GDI objects tab
- added CPU Info tab
- added Memory/RAM Info tab including page file info
- added Disk/IO Info tab
- added Network Info tab also containing RAS infos
- added GPU Info tab
- added open path option to process tree
- added free memory commands to tools menu
- added crash dump creation

### Changed
- improved disk usag graph to show percentage of disk utilization instead of just data rate
- double click on thray now toggles show/hife of the window
- moved "Show Kernel Services" from view menu to services sub menu
- reworked system info tab

### Fixed
- fixed column issue in process picker and job tab
- fixed total/kernel/user cpu columns showing the wrong values
- fixed potential rais condition when initialising LibPH
- fixed issue with settings dialog
- fixed race condition when deleting theAPI
- fixed crash issue on 32 bit platforms
- fixed issue causing the elevation status not being resolved



## [0.6] - 2019-07-31
### Added
- .NET stack tracking support
- .NET Tab with assemblies and performance infos
- panel search can now instead of only filtering also just highlight the results
- when encountering an access denided we now try to start an elevated worker and retry
- added option to edit service dependencies
- forked QTabBar and QTabWidget to provide a windows like multiRow operation mode

### Changed
- taskexplorer can now be started as elevated worker or 32 bit worker not just as a service
- improved stack trace display handling
- improved service info window

### Fixed
- memory view being unnececerly refreshed
- fixed dpi scaling issue



## [0.5] - 2019-07-22
### Added
- added search filter to all panels by pressinf Ctrl+F
- find open file/handles/dll's
- find strings in program memory
- extended QHexEditor with the ability to search for unicode (UTF-16) strings
- added context menu to qhexeditor
- terminate tasks and close handles/sockets/windows using the del key
- added status bar infos
- add system info window in case one closed the system info panel
- disable system info tab settings when panel is collapsed

### Changed 
- reworked tree graph's for better performance

### Fixed
- fixed an issue where reused handles woule be colored as to be removed permanently
- fixed column order getting messed up in process tree when adding/removing columns
- QHexEditor does not longer allow to replace a string with a different length string when its not in insert mode
- fixed crash bug in CWinToken::InitStaticData
- fixed a many of small bugs preventing compilation of the UI on Linux



## [0.4] - 2019-07-15
### Added
- gpu usage statistics
- option to reset graph
- pause refresh + refresh now
- add option to fully refresh all services
- added option to inject a dll into any running process
- use profile directory to save settings
- option to customize graph bars from the graph bar context menu
- graph now have tool tips with detailed informations
- settings dialog with options and the ability to customize list colors

### Changed
- made most dialogs resizable
- select reasonable default columns

### Fixed
- a 32 bit version can not longer be started on a 64-bit system as it would not work correctly, however it tries to start a 64 bit version if avilable.
- fixed process service tab not working



## [0.3] - 2019-07-09
### Added
- tokens tab with advanced infos
- improved handle window
-- show job info window 
-- show token info window 
-- show task info window
-- open file lokation
-- open registry key
-- read/write section memory
-- type filter now enumerates all types
- added size info to section type handle

### Changed
- rewoked sid to username resolution now using a worker thread to improve performance
- CWinProcess does nto longer handle sid_user/token informations all is doem by CWinToken instead

### Fixed
- fixed issue with the first graph text not being displayed
- fixed an issue causing the client to wait for 10 sec on shutdown



## [0.2] - 2019-07-05
### Added
- memory tab, with options to dump the memory, free it or change access permissions
- advanced memory editor window
-- forked qhexedit2 https://github.com/DavidXanatos/qhexedit to ad missing functionality, edit, lock mode, etc...
-- added a QHexEditor class to qhexedit implementing a generic hex editor dialog with options and search capability

### Changed
- I/O stats does not longer show ETW values when the is not monitoring ETW events

### Fixed
- fixed Uptime column not being refreshed



## [0.1] - 2019-06-30
### Added
- service property window, including all pages form the extended services plugin
- cpu and memory usage in tray icon
- option to start elevanted without an UAC prompt
- auto run using windows registry
- build x86 binaries
- add option to create a process dump
- afility to run a program with the Token of an other program (run as this user)
- services tab showing services hosted by the selcted process
- add go to service key
- type filter to handles
- added missing handle actions
- add window properties details area

### Changed 
- paged memory usage is now extracted form pagefile informtions
- monitoring of ETW events can be disabled and re enabled in tool menu
- handle property detail are no a tree widget

### Fixed
- crash when querying samba datarate and getting null
- run as feature forks now
- fixed issue with CoInitialize



## [0.0.9] - 2019-06-24
### Added
- general system tab
- process and system stats
- job tab
- add process pid picker dialog
- add ras/vpn graph
- process and threads are listed for 5 sec after termination
- grid to all lists
- service column to process tree
- list colloring
- context menu to services view
- tools menu
- scm permissions
- processor affinity dialog
- organized columns menu for the process tree in sub menus
- added option to restart elevated
- added graphs to process tree, CPU, Memory, IO/DiskIO, Network
- linux style cpu usage i.e. 1 core = 100% so > 1 core -> > 100%
- create service dialog
- taskexplorer can now be started as service and listen for commands
- option to start programs as TrustedInstaller without using a service
- run as dialog

### Changed 
- graphs can now be resized with a splitter
- improved process tree sorting behavioure to be more like in process hacker
- samba stats now using NetStatisticsGet instead of speculating on ETW events
- improved global network traffic logging now using GetIfTable2 instead of ETW events
- improved MMapIO display now it works as expected and disk IO got its own graph
- all files list now works for non enevated users
- driver tab now uses NtQuerySystemInformation(SystemModuleInformation) to enumerate drivers

### Fixed
- memory leak when running without unelevated and vieving all files list


## [0.0.8] - 2019-06-17
### Added
- window graph 
- window column in process tree
- adde dtreee to window tab
- environment vartiable view
- context menu to environment vartiable 
- all thread model columns
- all process model columns
- context menu to sockets view
- context menu to handles view
- context menu to modules view
- CAbstractTask Class to abstract threads and processes
- linked split tree selection
- context menu to threads view
- context menu to process tree
- double click on a process opens the Info panel in a new window
- context menu to windows view
- permissions dialog to threads processes and handles
- saving window position spliter positions column selection and more
- added sys tray icon
- general task tab 


### Changed

### Fixed
- failed to remove old modules
- fixed windows tree not opening

## [0.0.7] - 2019-06-10
### Added
- network stats
- disk stats
- CPU Usage graph
- Memory Usage graph
- FileIO and DIskIO graph
- Network graph
- Samba graph
- GUI/USER Object graph
- Handles graph

### Changed
- reworked the process tree handling for better performance
- added abstract tree model
- added abstract list model

### Fixed
- endpoint swap of incomming udp packets
- fixed memory leak during all files enumeration

## [0.0.6] - 2019-06-08
### Added
- module view

## [0.0.5] - 2019-06-04
### Added
- service list
- driver list

## [0.0.4] - 2019-06-02
### Added
- Thread list / Stack trace
- added All Files view

## [0.0.3] - 2019-06-01
### Added
- File / Handle list
- Disk/Network stat event listener


## [0.0.2] - 2019-05-31
### Added
- Global and per process Listing of open sockets/connections

### Changed
- Improved Process Tree performance

## [0.0.1] - 2019-05-30
### Added
- ProcessHacker Library integration