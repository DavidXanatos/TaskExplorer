#
# TaskHelper - the privileged worker TaskExplorer spawns on demand.
#
# Deliberately has no Qt dependency: it is small, it may be launched through
# pkexec as root, and it must keep working in contexts where a Qt runtime is not
# usable. The wire protocol is shared with the GUI through the STL-only CVariant
# in TaskExplorer/Common, which compiles here because TaskHelper's own Qt-free
# stdafx.h comes first on the include path.
#
# The Windows helper (Main.cpp) is not built here; it is Windows-only and still
# built by TaskHelper.vcxproj. Its Wine bridge is, though - see the end of this
# file - because that is the one part of it a Linux install needs.
#

if(NOT UNIX OR APPLE)
    return()
endif()

add_executable(TaskHelper
    LinuxMain.cpp

    # Shared, STL-only serialisation. Same sources the GUI uses, so the two
    # cannot drift apart in wire format.
    ../MiscHelpers/Common/Variant.cpp
    ../MiscHelpers/Common/Buffer.cpp

    # The Qt-free platform shim Exception.h needs.
    ../MiscHelpers/Common/Compat.cpp
)

#
# This directory first, so that the "stdafx.h" included by Variant.cpp and
# Buffer.cpp resolves to TaskHelper's Qt-free one rather than TaskExplorer's
# Qt-heavy header.
#
#
# These sources are compiled into this binary rather than imported from
# CoreHelpers.dll, which is what the export macro in SerialExport.h needs to be
# told. Harmless on Linux, where nothing is decorated either way.
#
target_compile_definitions(TaskHelper PRIVATE COREHELPERS_STATIC)

target_include_directories(TaskHelper PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/TaskExplorer
)

#
# libdw (elfutils) for stack unwinding. A stable dependency: SONAME libdw.so.1
# with symbol versioning since 2007, so this does not fragment builds across
# distributions.
#
find_library(TE_LIBDW NAMES dw libdw REQUIRED)
find_library(TE_LIBELF NAMES elf libelf REQUIRED)
target_link_libraries(TaskHelper PRIVATE ${TE_LIBDW} ${TE_LIBELF})

set_target_properties(TaskHelper PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${TE_OUTPUT_DIR}"
)

#
# The Wine bridge: TaskHelper64.exe and TaskHelper32.exe.
#
# Windows programs in a Linux build, on purpose. What wineserver knows about a
# Wine process - its Windows pid, token, handles, windows - can only be asked
# from inside the prefix, so the daemon runs one of these under wine and talks
# to it over its standard streams (API/Linux/LinuxWineHelper.cpp). Without them
# beside the daemon the Wine columns and tabs stay empty.
#
# They used to have to be copied over from a Windows build. They are built here
# instead, by MinGW, from the same WineBridge.inl the Windows helper includes:
# WineMain.cpp is that file with a main around it and no phlib, which is the
# part of the Windows helper MinGW cannot build and Wine has no use for.
#
# Both, because a prefix is asked from the side that matches the process: a
# win32 prefix cannot load the 64-bit one at all.
#
# Not a second CMake project with a toolchain file: it is four sources, and
# this way one configure and one build produce a complete output directory.
#
#   TE_WINE_HELPER=AUTO  build each one whose compiler is installed (default)
#   TE_WINE_HELPER=ON    fail the configure if either compiler is missing
#   TE_WINE_HELPER=OFF   build neither
#
# Debian/Ubuntu: g++-mingw-w64-x86-64 g++-mingw-w64-i686
# Fedora/RHEL:   mingw64-gcc-c++ mingw32-gcc-c++ and the two
#                mingw{64,32}-winpthreads-static, for the static link
#
set(TE_WINE_HELPER "AUTO" CACHE STRING "Cross-compile the Wine bridge (TaskHelper32/64.exe) with MinGW: AUTO, ON or OFF")
set_property(CACHE TE_WINE_HELPER PROPERTY STRINGS AUTO ON OFF)

function(te_add_wine_helper BITS TRIPLE)
    find_program(TE_MINGW${BITS}_CXX NAMES ${TRIPLE}-g++
        DOC "MinGW C++ compiler for the ${BITS}-bit Wine bridge")
    find_program(TE_MINGW${BITS}_WINDRES NAMES ${TRIPLE}-windres
        DOC "MinGW resource compiler for the ${BITS}-bit Wine bridge")

    set(CXX "${TE_MINGW${BITS}_CXX}")
    set(WINDRES "${TE_MINGW${BITS}_WINDRES}")

    if(NOT CXX OR NOT WINDRES)
        if(TE_WINE_HELPER STREQUAL "ON")
            message(FATAL_ERROR
                "TE_WINE_HELPER=ON but ${TRIPLE}-g++ / ${TRIPLE}-windres were not found. "
                "Install MinGW-w64 (Debian/Ubuntu: g++-mingw-w64-x86-64 g++-mingw-w64-i686) "
                "or configure with -DTE_WINE_HELPER=AUTO.")
        endif()
        message(STATUS "TaskHelper: no ${TRIPLE}-g++, TaskHelper${BITS}.exe not built - "
            "Wine details for ${BITS}-bit prefixes need it beside the daemon")
        return()
    endif()

    set(OBJDIR "${CMAKE_CURRENT_BINARY_DIR}/wine${BITS}")
    set(EXE "${TE_OUTPUT_DIR}/TaskHelper${BITS}.exe")
    file(MAKE_DIRECTORY "${OBJDIR}")

    #
    # _WIN32_WINNT 6.1: everything the bridge calls exists there, and Wine has
    # not pretended to be older than that by default for a long time.
    #
    # -Wno-cpp: stdafx.h includes windows.h before winsock2.h, guarded the way
    # MSVC wants it, and MinGW's header says so with a #warning on every file.
    #
    set(FLAGS
        -std=c++17 -O2 -Wno-cpp
        -DWIN32 -D_WIN32_WINNT=0x0601 -DUNICODE -D_UNICODE -DNDEBUG
        -DCOREHELPERS_STATIC
        -I${CMAKE_CURRENT_SOURCE_DIR}
        -I${CMAKE_SOURCE_DIR}/TaskExplorer
    )

    set(SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/WineMain.cpp
        ${CMAKE_SOURCE_DIR}/MiscHelpers/Common/Variant.cpp
        ${CMAKE_SOURCE_DIR}/MiscHelpers/Common/Buffer.cpp
        ${CMAKE_SOURCE_DIR}/MiscHelpers/Common/Compat.cpp
    )

    set(OBJECTS)
    foreach(SOURCE ${SOURCES})
        get_filename_component(NAME "${SOURCE}" NAME_WE)
        set(OBJECT "${OBJDIR}/${NAME}.o")
        add_custom_command(
            OUTPUT "${OBJECT}"
            COMMAND "${CXX}" ${FLAGS} -MD -MF "${OBJECT}.d" -c "${SOURCE}" -o "${OBJECT}"
            DEPENDS "${SOURCE}"
            DEPFILE "${OBJECT}.d"
            COMMENT "Building TaskHelper${BITS}.exe object ${NAME}.o (MinGW)"
            VERBATIM)
        list(APPEND OBJECTS "${OBJECT}")
    endforeach()

    #
    # The same icon, manifest and version block the Windows helper carries.
    #
    # The script includes winres.h, as Visual Studio writes it. Older MinGW (mingw-w64
    # 5, on AlmaLinux 8 for the portable build) has only winresrc.h; this stand-in,
    # searched last, is what newer MinGW's winres.h is.
    #
    set(RESOURCE "${OBJDIR}/TaskHelper.res.o")
    file(WRITE "${OBJDIR}/compat/winres.h"
        "#ifndef _WINRES_H\n#define _WINRES_H\n#include <winresrc.h>\n#ifdef IDC_STATIC\n#undef IDC_STATIC\n#endif\n#define IDC_STATIC (-1)\n#endif\n")
    add_custom_command(
        OUTPUT "${RESOURCE}"
        COMMAND "${WINDRES}" -DNDEBUG
            -I "${CMAKE_CURRENT_SOURCE_DIR}/Resources"
            -I "${CMAKE_CURRENT_SOURCE_DIR}"
            --preprocessor-arg=-idirafter --preprocessor-arg=${OBJDIR}/compat
            "${CMAKE_CURRENT_SOURCE_DIR}/Resources/TaskHelper.rc"
            -O coff -o "${RESOURCE}"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/Resources/TaskHelper.rc"
            "${CMAKE_CURRENT_SOURCE_DIR}/Resources/resource.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/Resources/TaskHelper.ico"
            "${CMAKE_CURRENT_SOURCE_DIR}/Resources/TaskHelper.manifest"
            "${CMAKE_SOURCE_DIR}/TaskExplorer/version.h"
        COMMENT "Building TaskHelper${BITS}.exe resources (MinGW)"
        VERBATIM)

    #
    # -static: the compiler's runtime goes into the exe. A prefix has no
    # libstdc++-6.dll or libgcc_s to offer, and shipping those beside the
    # daemon as well would be three files where one will do.
    #
    add_custom_command(
        OUTPUT "${EXE}"
        COMMAND "${CXX}" -mconsole -static -s ${OBJECTS} "${RESOURCE}"
            -lntdll -ladvapi32 -luser32 -o "${EXE}"
        DEPENDS ${OBJECTS} "${RESOURCE}"
        COMMENT "Linking TaskHelper${BITS}.exe (MinGW)"
        VERBATIM)

    add_custom_target(TaskHelperWine${BITS} ALL DEPENDS "${EXE}")
    message(STATUS "TaskHelper: Wine bridge TaskHelper${BITS}.exe with ${CXX}")
endfunction()

if(NOT TE_WINE_HELPER STREQUAL "OFF")
    te_add_wine_helper(64 x86_64-w64-mingw32)
    te_add_wine_helper(32 i686-w64-mingw32)
endif()
