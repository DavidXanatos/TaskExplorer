#!/bin/bash
#
# Bundles Qt and the few other libraries TaskExplorer cannot rely on finding,
# so that one build runs on any reasonably current distribution rather than
# needing to be rebuilt per distro and per distro version.
#
# Usage: deploy-linux.sh <app-dir> <qt-prefix> <binary> [binary...]
#
# Layout produced, which is deliberately the same one Qt itself uses:
#
#     TaskExplorer                 RUNPATH $ORIGIN/lib
#     TaskHelper                   RUNPATH $ORIGIN/lib
#     qt.conf                      points Qt at ./plugins
#     lib/libQt6*.so.6 ...
#     plugins/platforms/libqxcb.so
#     plugins/imageformats/...
#
# Mirroring Qt's layout is what makes this work without patchelf: Qt's own
# libraries are built with RUNPATH $ORIGIN and its plugins with
# $ORIGIN/../../lib, so once lib/ and plugins/ are siblings every relative path
# already resolves. Nothing has to be rewritten after copying.
#
# What is bundled, and what is deliberately not:
#
#   Bundled - Qt, Qt's own ICU build (version-specific, no distro has .73),
#   the GCC runtime (libstdc++/libgcc_s/libatomic - Qt 6.11 needs
#   GLIBCXX_3.4.29, newer than several supported distributions provide; not
#   when built with RHEL's gcc-toolset, see below), elfutils (libdw/libelf - the
#   helper links them and they are not installed everywhere) with the libbz2
#   they were linked against, under whichever name the build host gives it
#   (Debian: libbz2.so.1.0, Fedora and AlmaLinux: libbz2.so.1; neither name
#   exists everywhere), libgthread (Qt's libraries need it, it is an
#   empty compatibility stub since glib 2.32, and openSUSE Leap 16 does not
#   install it by default), and the xcb-util family plus libxcb-cursor, libxcb-xkb and
#   libxcb-shape, which Qt 6 requires and which many distributions do not
#   install by default (openSUSE Leap 15 lacks the last two, Ubuntu 22.04
#   libxcb-xkb). libxcb-cursor is the single most common reason a Qt 6 binary
#   refuses to start.
#
#   Not bundled - glibc, the OpenGL/X11 client stack, glib/gio, D-Bus,
#   systemd, fontconfig and freetype: all of these are coupled to the running
#   system's drivers, buses or configuration, and shipping our own copy is how
#   you get a binary that starts but renders nothing.
#
#   OpenSSL 3 (libssl.so.3, libcrypto.so.3) is bundled, as the Windows build
#   bundles it: Qt's TLS backend needs 3.x, and Fedora 45 ships only OpenSSL 4
#   (libssl.so.4) unless openssl3-libs is installed.
#
set -eu

APPDIR="${1:?app dir required}"
QTDIR="${2:?qt prefix required}"
shift 2
BINARIES="$*"

QTLIB="$QTDIR/lib"
QTPLUGINS="$QTDIR/plugins"

if [ ! -d "$QTLIB" ]; then
	echo "deploy-linux: no Qt libraries at $QTLIB" >&2
	exit 1
fi

mkdir -p "$APPDIR/lib"

#
# Plugin set.
#
# Qt loads these by dlopen, so nothing in the link map reveals them and they
# have to be listed. A plugin whose own dependencies are missing simply fails
# to load, which is why the optional ones below are cheap to include.
#
PLUGINS="
platforms/libqxcb.so
platforms/libqwayland-generic.so
platforms/libqwayland-egl.so
wayland-shell-integration/libxdg-shell.so
wayland-decoration-client/libbradient.so
wayland-graphics-integration-client/libqt-plugin-wayland-egl.so
xcbglintegrations/libqxcb-glx-integration.so
xcbglintegrations/libqxcb-egl-integration.so
imageformats/libqsvg.so
imageformats/libqico.so
imageformats/libqjpeg.so
imageformats/libqgif.so
iconengines/libqsvgicon.so
tls/libqopensslbackend.so
tls/libqcertonlybackend.so
platformthemes/libqxdgdesktopportal.so
platforminputcontexts/libcomposeplatforminputcontextplugin.so
platforminputcontexts/libqibusplatforminputcontextplugin.so
networkinformation/libqglib.so
networkinformation/libqnetworkmanager.so
"
#
# Wayland is bundled: on a Wayland desktop the window uses it, unless Options >
# Display server says X11, and a start with Wayland that fails falls back to X11
# (TaskExplorer/DisplayBackend.h). The window enumeration in API/Linux/X11Helper
# is X11 either way - its own connection to $DISPLAY, XWayland under a Wayland
# desktop.
#

#
# Libraries to bundle even though they are not Qt's, keyed by SONAME.
#
# Each is here for a specific reason; see the header comment. Resolved by SONAME
# against this system rather than by hardcoded path, so this works on any build
# host regardless of where its distribution keeps them.
#
EXTRA_SONAMES="
libstdc++.so.6
libgcc_s.so.1
libatomic.so.1
libdw.so.1
libelf.so.1
libbz2.so.1.0
libbz2.so.1
libgthread-2.0.so.0
libssl.so.3
libcrypto.so.3
libxcb-cursor.so.0
libxcb-icccm.so.4
libxcb-image.so.0
libxcb-keysyms.so.1
libxcb-render-util.so.0
libxcb-util.so.1
libxcb-xkb.so.1
libxcb-shape.so.0
libxkbcommon.so.0
libxkbcommon-x11.so.0
"

copied=0
skipped=0

# Copies one file, dereferencing symlinks and naming the result after the
# SONAME the loader will actually ask for.
copy_lib()
{
	src="$1"
	dst="$APPDIR/lib/$2"

	if [ -f "$dst" ] && [ ! "$src" -nt "$dst" ]; then
		skipped=$((skipped + 1))
		return 0
	fi

	cp -L "$src" "$dst"
	chmod 644 "$dst"
	copied=$((copied + 1))
}

#
# The SONAMEs an object declares it needs.
#
# Deliberately objdump and not ldd. ldd reports what the loader *would resolve
# today*, which depends on what is already in lib/ and on what the build machine
# happens to have installed - so a host with a distro Qt alongside the real one
# silently satisfies, say, libQt6Widgets from /usr/lib, the file never gets
# bundled, and the result only fails on someone else's machine. Asking for the
# declared names instead makes this independent of both.
#
needed_sonames()
{
	objdump -p "$1" 2>/dev/null | awk '/NEEDED/ { print $2 }'
}

#
# Transitive closure of everything the given objects need that Qt provides.
#
# A worklist rather than one pass, because the Qt libraries need each other -
# and libQt6XcbQpa is reached only through the xcb platform plugin, never from
# an executable.
#
QT_DONE=""
bundle_qt_closure()
{
	queue=""
	for f in "$@"; do
		[ -f "$f" ] || continue
		queue="$queue $(needed_sonames "$f")"
	done

	while [ -n "$(printf '%s' "$queue" | tr -d ' ')" ]; do
		soname=$(printf '%s' "$queue" | tr ' ' '\n' | grep -v '^$' | head -1)
		queue=$(printf '%s' "$queue" | tr ' ' '\n' | grep -v '^$' | tail -n +2 | tr '\n' ' ')

		case " $QT_DONE " in
			*" $soname "*) continue ;;
		esac
		QT_DONE="$QT_DONE $soname"

		# Only bundle it if Qt is the one providing it.
		[ -f "$QTLIB/$soname" ] || continue

		copy_lib "$QTLIB/$soname" "$soname"
		queue="$queue $(needed_sonames "$QTLIB/$soname")"
	done
}

#
# Resolves a SONAME to a path on this system, for the libraries we ship that are
# not Qt's. Uses the linker cache rather than ldd for the same reason as above.
#
resolve_system_soname()
{
	soname="$1"

	# The GCC runtime is best asked of the compiler that built this.
	case "$soname" in
		libstdc++.so.6|libgcc_s.so.1|libatomic.so.1)
			path=$(${CC:-gcc} -print-file-name="$soname" 2>/dev/null || true)
			if [ -n "$path" ] && [ "$path" != "$soname" ] && [ -f "$path" ]; then
				printf '%s' "$path"
				return 0
			fi
			;;
	esac

	#
	# The linker cache lists every architecture it knows about, so an entry has to
	# be matched against this one - otherwise a multiarch x86_64 host happily
	# returns the i386 copy. The tag ldconfig prints is not the same string as
	# uname reports, hence the translation; anything unrecognised falls through to
	# taking the first match, which is right on a single-architecture system.
	#
	case "$(uname -m)" in
		x86_64)          tag="x86-64" ;;
		aarch64|arm64)   tag="AArch64" ;;
		armv7l|armv6l)   tag="hard-float" ;;
		*)               tag="" ;;
	esac

	ldconfig -p 2>/dev/null | awk -v s="$soname" -v tag="$tag" '
		$1 != s          { next }
		tag != "" && index($0, tag) { print $NF; found = 1; exit }
		!first           { first = $NF }
		END              { if (!found && first) print first }' | head -1
}

echo "deploy-linux: bundling Qt from $QTDIR"

# ---- Qt libraries needed by the executables ----
bundle_qt_closure $BINARIES

# ---- plugins, and the Qt libraries they pull in ----
for rel in $PLUGINS; do
	src="$QTPLUGINS/$rel"
	if [ ! -f "$src" ]; then
		echo "deploy-linux: optional plugin not present, skipping: $rel"
		continue
	fi

	dstdir="$APPDIR/plugins/$(dirname "$rel")"
	mkdir -p "$dstdir"

	dst="$dstdir/$(basename "$rel")"
	if [ ! -f "$dst" ] || [ "$src" -nt "$dst" ]; then
		cp -L "$src" "$dst"
		chmod 755 "$dst"
		copied=$((copied + 1))
	else
		skipped=$((skipped + 1))
	fi

	bundle_qt_closure "$src"
done

# ---- the non-Qt libraries we ship on purpose ----
#
# The GCC runtime (libstdc++, libgcc_s, libatomic) is bundled when the compiler's
# own is newer than the target may have. Not when the compiler is one of RHEL's
# toolsets (gcc-toolset, devtoolset): those link the newer parts of the runtime
# into the binaries (libstdc++_nonshared.a), so the system's libstdc++ is enough
# on every distribution at least as old as the build host - and a bundled old
# copy, loaded ahead of a newer system's own, would break what needs the newer
# one (Mesa's drivers do). The portable build uses gcc-toolset on AlmaLinux 8.
#
GCC_RUNTIME_STATIC=0
nonshared=$(${CC:-gcc} -print-file-name=libstdc++_nonshared.a 2>/dev/null || true)
if [ -n "$nonshared" ] && [ "$nonshared" != "libstdc++_nonshared.a" ] && [ -f "$nonshared" ]; then
	GCC_RUNTIME_STATIC=1
	echo "deploy-linux: the toolchain links the newer GCC runtime statically; the system's libstdc++ is used"
fi

for soname in $EXTRA_SONAMES; do
	case "$soname" in
		libstdc++.so.6|libgcc_s.so.1|libatomic.so.1)
			[ "$GCC_RUNTIME_STATIC" = 1 ] && continue ;;
		libbz2.so.*)
			# Only the name the bundled elfutils were linked against (libdw on
			# Debian, libelf and libdw on AlmaLinux).
			for f in "$APPDIR/lib/libdw.so.1" "$APPDIR/lib/libelf.so.1"; do
				[ -f "$f" ] && ${OBJDUMP:-objdump} -p "$f" 2>/dev/null
			done | awk '/NEEDED/ {print $2}' | grep -qxF "$soname" || continue ;;
	esac
	path=$(resolve_system_soname "$soname")

	if [ -z "$path" ] || [ ! -f "$path" ]; then
		echo "deploy-linux: could not locate $soname, not bundled"
		continue
	fi

	copy_lib "$path" "$soname"
done

#
# libgthread from older glib (2.56, AlmaLinux 8's - the portable build) lists
# libraries among what it needs that it calls nothing in - the library is an
# empty stub: libpcre.so.1, Fedora's name (Debian and Ubuntu say
# libpcre.so.3), and libgnutls. A name missing on the target stops every
# program at start. When the stub really uses nothing but glib, those entries
# are removed and glib, libpthread and libc are what it needs.
#
gthread="$APPDIR/lib/libgthread-2.0.so.0"
if [ -f "$gthread" ]; then
	extra=$(${OBJDUMP:-objdump} -p "$gthread" 2>/dev/null | awk '/NEEDED/ {print $2}' \
		| grep -vxE 'libglib-2\.0\.so\.0|libpthread\.so\.0|libc\.so\.6' || true)
	# Its undefined, non-weak symbols: glib's g_* only, and libc's (versioned @GLIBC).
	foreign=$(${NM:-nm} -D --undefined-only "$gthread" 2>/dev/null | awk '$1 == "U" {print $2}' | grep -vE '^g_|@GLIBC_' || true)
	if [ -n "$extra" ]; then
		if [ -n "$foreign" ]; then
			echo "deploy-linux: warning: libgthread uses more than glib ($foreign); it needs" $extra
		elif command -v patchelf >/dev/null 2>&1; then
			chmod u+w "$gthread"
			for needed in $extra; do patchelf --remove-needed "$needed" "$gthread"; done
			echo "deploy-linux: libgthread: unused" $extra "removed from its needs"
		else
			echo "deploy-linux: warning: libgthread needs" $extra "- unused, but missing on many distributions; install patchelf"
		fi
	fi
fi

#
# qt.conf, so Qt looks for plugins next to the application instead of in the
# absolute paths compiled into it - which point at this build machine's Qt.
#
# Without this the app would silently fall back to a system Qt's plugins if any
# happened to be installed, or find none at all and abort with "could not load
# the Qt platform plugin xcb".
#
QTCONF="$APPDIR/qt.conf"
if [ ! -f "$QTCONF" ]; then
	cat > "$QTCONF" <<-EOF
	[Paths]
	Prefix = .
	Plugins = plugins
	Libraries = lib
	EOF
	echo "deploy-linux: wrote qt.conf"
fi

#
# Report the bundle's effective glibc floor.
#
# This is the number that decides which distributions the build actually runs
# on, and it is the *highest* requirement across every shipped object - not just
# the executables. That is easy to get wrong: bundling the build host's
# libstdc++ or libdw to help portability can quietly raise the floor above what
# Qt itself needs, and the result then refuses to start on precisely the older
# systems the bundling was meant to support. Copying a newer library in can
# never lower the floor; only building on an older host can.
#
# So this is printed on every build rather than left to be discovered later.
#
glibc_floor_of()
{
	objdump -T "$1" 2>/dev/null | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -uV | tail -1
}

QT_FLOOR=$(
	for f in "$QTLIB"/libQt6*.so.6; do
		[ -f "$f" ] || continue
		glibc_floor_of "$f"
	done | sort -uV | tail -1
)

BUNDLE_FLOOR=""
OFFENDERS=""

for f in $BINARIES "$APPDIR"/*.so "$APPDIR"/lib/*.so* "$APPDIR"/plugins/*/*.so; do
	[ -f "$f" ] || continue

	v=$(glibc_floor_of "$f")
	[ -n "$v" ] || continue

	if [ -z "$BUNDLE_FLOOR" ] || [ "$(printf '%s\n%s\n' "$BUNDLE_FLOOR" "$v" | sort -V | tail -1)" = "$v" ]; then
		BUNDLE_FLOOR="$v"
	fi

	# Anything asking for more than Qt does is what limits the build.
	if [ -n "$QT_FLOOR" ] && [ "$v" != "$QT_FLOOR" ] \
	   && [ "$(printf '%s\n%s\n' "$QT_FLOOR" "$v" | sort -V | tail -1)" = "$v" ]; then
		OFFENDERS="$OFFENDERS $(basename "$f")=$v"
	fi
done

echo "deploy-linux: glibc floor - Qt needs $QT_FLOOR, this bundle needs $BUNDLE_FLOOR"

if [ -n "$OFFENDERS" ]; then
	echo "deploy-linux: the following raise it above Qt's own requirement:"
	for o in $OFFENDERS; do
		echo "deploy-linux:     ${o%%=*} needs glibc ${o##*=}"
	done
	echo "deploy-linux: this build will not start on a system older than glibc $BUNDLE_FLOOR."
	echo "deploy-linux: to reach $QT_FLOOR, build on a host with that glibc - see Installer/README-portable.md"
fi

#
# The limits (TE_MAX_GLIBC, TE_MAX_GLIBCXX - the portable build sets them):
# a bundle that needs more than its targets have is refused here, rather than
# discovered on a user's machine as "version `GLIBC_2.xx' not found". The
# libstdc++ floor matters as much: the system's libstdc++ is what a toolset
# build uses, so it must be at least as new as anything shipped asks for.
#
glibcxx_floor_of()
{
	objdump -T "$1" 2>/dev/null | grep -o 'GLIBCXX_[0-9.]*' | sed 's/GLIBCXX_//' | sort -uV | tail -1
}

version_gt()	# $1 > $2
{
	[ "$1" != "$2" ] && [ "$(printf '%s\n%s\n' "$1" "$2" | sort -V | tail -1)" = "$1" ]
}

CXX_FLOOR=""
CXX_WORST=""
GLIBC_WORST=""
for f in $BINARIES "$APPDIR"/*.so "$APPDIR"/lib/*.so* "$APPDIR"/plugins/*/*.so; do
	[ -f "$f" ] || continue
	case "$(basename "$f")" in libstdc++.so*|libgcc_s.so*|libatomic.so*) continue ;; esac	# they define these, not need them
	v=$(glibcxx_floor_of "$f")
	if [ -n "$v" ] && { [ -z "$CXX_FLOOR" ] || version_gt "$v" "$CXX_FLOOR"; }; then
		CXX_FLOOR="$v"; CXX_WORST=$(basename "$f")
	fi
	v=$(glibc_floor_of "$f")
	[ -n "$v" ] && [ "$v" = "$BUNDLE_FLOOR" ] && [ -z "$GLIBC_WORST" ] && GLIBC_WORST=$(basename "$f")
done
echo "deploy-linux: libstdc++ floor GLIBCXX ${CXX_FLOOR:-none}${CXX_WORST:+ (highest: $CXX_WORST)}"

LIMIT_FAILED=0
if [ -n "${TE_MAX_GLIBC:-}" ] && [ -n "$BUNDLE_FLOOR" ] && version_gt "$BUNDLE_FLOOR" "${TE_MAX_GLIBC}"; then
	echo "deploy-linux: ERROR: $GLIBC_WORST needs glibc $BUNDLE_FLOOR, above the limit ${TE_MAX_GLIBC}" >&2
	LIMIT_FAILED=1
fi
if [ -n "${TE_MAX_GLIBCXX:-}" ] && [ -n "$CXX_FLOOR" ] && version_gt "$CXX_FLOOR" "${TE_MAX_GLIBCXX}"; then
	echo "deploy-linux: ERROR: $CXX_WORST needs GLIBCXX $CXX_FLOOR, above the limit ${TE_MAX_GLIBCXX}" >&2
	LIMIT_FAILED=1
fi
[ "$LIMIT_FAILED" = 0 ] || exit 1

echo "deploy-linux: $copied copied, $skipped already current"
