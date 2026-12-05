#!/bin/sh
#
# Installs what the portable Linux build needs into an AlmaLinux 8 root. Run as
# root inside it: by Dockerfile.portable (build-portable.sh), and by the x86_64
# job of .github/workflows/linux.yml, which runs in an almalinux:8 container.
# One list for both, so the two cannot drift apart.
#
# AlmaLinux 8 because of its age: glibc 2.28, what Qt 6.8 LTS's own x86-64
# libraries need - the lowest floor that Qt permits. See README-portable.md.
#
#   gcc-toolset-14   GCC 14; links the parts of the C++ runtime newer than the
#                    system's libstdc++ into the binaries, so none is bundled
#   libX11           window enumeration in API/Linux/X11Helper
#   libglvnd/mesa    the GL headers Qt6::Gui's CMake files ask for
#   elfutils         libdw and libelf, for the helper's stack unwinding (bundled)
#   mingw            TaskHelper64.exe and TaskHelper32.exe, the Wine bridge;
#                    -static for linking the compiler's runtime into them (EPEL)
#   patchelf         deploy-linux.sh removes the unused libpcre and libgnutls
#                    entries of this glib's libgthread, which would otherwise
#                    stop the bundle on Debian and Ubuntu
#   openssl3-libs    OpenSSL 3 from EPEL, bundled as the Windows build bundles
#                    it: AlmaLinux 8 itself has 1.1, Fedora 45 only OpenSSL 4
#   fontconfig ... libzstd
#                    what Qt's own libraries link against: the linker resolves
#                    those even for code that never calls them
#   xcb-util*, xcb-util-cursor, libxkbcommon(-x11)
#                    copied into the bundle by deploy-linux.sh: many
#                    distributions lack them and Qt 6 will not start without
#
set -eu

dnf -y install epel-release dnf-plugins-core
dnf config-manager --set-enabled powertools
dnf -y install \
	gcc-toolset-14 make cmake ninja-build patchelf file \
	libX11-devel libxcb-devel \
	libglvnd-devel mesa-libGL-devel mesa-libEGL-devel \
	elfutils-devel elfutils-libelf-devel \
	mingw64-gcc-c++ mingw32-gcc-c++ \
	mingw64-winpthreads-static mingw32-winpthreads-static \
	openssl3-libs \
	fontconfig freetype glib2 dbus-libs krb5-libs libX11 zlib libzstd \
	xcb-util xcb-util-image xcb-util-keysyms xcb-util-renderutil \
	xcb-util-wm xcb-util-cursor libxkbcommon libxkbcommon-x11
dnf clean all
