#include "stdafx.h"

//
// TaskHelper32/64.exe as a Linux build makes them: the Wine bridge and nothing
// else.
//
// The Windows helper (Main.cpp) is this plus a pipe server, a service and
// everything phlib does for them, and phlib builds with MSVC only. None of that
// is of any use inside a Wine prefix - the Linux daemon only ever starts the
// helper with a -wine-* mode - so this program is the bridge with a main around
// it, built by MinGW from the same WineBridge.inl the Windows helper includes.
// One source for both, so the two cannot answer differently.
//
// A helper from a Windows build still works in its place: the daemon looks for
// TaskHelper64.exe / TaskHelper32.exe beside itself and does not care who
// compiled them.
//

#include "WineNt.h"

#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <io.h>
#include <fcntl.h>
#include <map>
#include <vector>

#include "../MiscHelpers/Common/Types.h"
#include "../MiscHelpers/Common/VariantDefs.h"
#include "../MiscHelpers/Common/Buffer.h"
#include "../MiscHelpers/Common/Variant.h"

static ULONGLONG GetTickCount64Compat(VOID)
{
    return GetTickCount64();
}

#include "WineBridge.inl"

int main(int argc, char* argv[])
{
    for (int i = 1; i < argc; i++)
    {
        if (IsWineBridgeArg(argv[i]))
            return RunWineBridgeArg(argc, argv, i);
    }

    fprintf(stderr,
        "TaskHelper (Wine bridge): this build only runs inside a Wine prefix.\n"
        "  -wine-serve [idle-ms]             answer requests on stdin/stdout\n"
        "  -wine-list                        the process table, as one packet\n"
        "  -wine-handles <pid>               the handles of one process, readable\n"
        "  -wine-windows <pid>               the windows of one process, readable\n"
        "  -wine-window-action <hwnd> <n>    act on one window\n");
    return EXIT_FAILURE;
}
