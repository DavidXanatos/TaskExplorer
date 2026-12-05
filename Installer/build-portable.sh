#!/bin/bash
#
# Builds TaskExplorer in a container with an old glibc, so the result runs on a
# wide range of distributions instead of only on machines at least as new as this
# one.
#
# Usage: Installer/build-portable.sh [qt-prefix]
#
#   qt-prefix   the gcc_64 directory of a Qt 6.8 installation, e.g.
#               ~/Qt/6.8.3/gcc_64. Defaults to $QTDIR, then to the newest
#               6.8 found in ~/Qt or /opt/Qt.
#
# Qt 6.8 LTS, because its official x86_64 binaries are built on RHEL 8 and need
# glibc 2.28 - the floor this build aims at. Qt 6.9 and later need 2.34; with
# one of those the floor check fails the build rather than ship a bundle that
# would not start where it is meant to.
#
# Why the host's Qt is mounted rather than installed in the image: being built
# for glibc 2.28, it runs unchanged inside the image, moc/uic/rcc included, and
# there is no sense downloading a second copy.
#
# The build output lands in Bin/linux-x86_64 as usual, and the bundle is produced
# by the ordinary post-build step - except that it now picks up the *container's*
# libdw, OpenSSL 3 and xcb libraries, which is the whole point. The floors are
# enforced: anything shipped that needs more than glibc 2.28 or the libstdc++ of
# RHEL 8 (GLIBCXX 3.4.25) fails the build.
#
set -eu

SRCDIR=$(cd "$(dirname "$0")/.." && pwd)
IMAGE=taskexplorer-portable

QTPREFIX="${1:-${QTDIR:-}}"
if [ -z "$QTPREFIX" ]; then
	QTPREFIX=$(ls -d "$HOME"/Qt/6.8.*/gcc_64 /opt/Qt/6.8.*/gcc_64 2>/dev/null | sort -V | tail -1 || true)
fi

if [ -z "$QTPREFIX" ] || [ ! -d "$QTPREFIX/lib" ]; then
	echo "build-portable: no Qt found; pass the gcc_64 directory as the first argument" >&2
	exit 1
fi

if command -v podman > /dev/null 2>&1; then
	RUNTIME=podman
elif command -v docker > /dev/null 2>&1; then
	RUNTIME=docker
else
	echo "build-portable: needs podman or docker" >&2
	exit 1
fi

echo "build-portable: runtime $RUNTIME, Qt $QTPREFIX"

$RUNTIME build -t "$IMAGE" -f "$SRCDIR/Installer/Dockerfile.portable" "$SRCDIR/Installer"

#
# A separate build directory from the host's, because CMake caches absolute
# compiler paths and the two toolchains are not interchangeable. Sharing one
# would mean a reconfigure on every switch.
#
# label=disable: on SELinux hosts (Fedora, RHEL) the container may read the
# mounts without their being relabelled - :z would try to relabel the host's
# Qt, which fails for a root-owned /opt/Qt and is not ours to change anyway.
#
$RUNTIME run --rm --security-opt label=disable \
	-v "$SRCDIR":/src \
	-v "$QTPREFIX":"$QTPREFIX":ro \
	-e QTPREFIX="$QTPREFIX" \
	"$IMAGE" \
	bash -euc '
		. /opt/rh/gcc-toolset-14/enable
		cmake -S /src -B /src/build-portable -G Ninja \
			-DCMAKE_BUILD_TYPE=Release \
			-DCMAKE_PREFIX_PATH="$QTPREFIX" \
			-DTE_BUNDLE_QT=ON \
			-DTE_MAX_GLIBC=2.28 -DTE_MAX_GLIBCXX=3.4.25
		cmake --build /src/build-portable -j"$(nproc)"
	'

echo
echo "build-portable: done - $SRCDIR/Bin/linux-x86_64 runs on glibc 2.28 and later"
