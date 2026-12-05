# Portable Linux builds

The goal is one binary that runs across a wide range of distributions, rather
than a separate build per distro and per distro version. Two independent things
decide whether that works.

## 1. Libraries the target may not have — solved by bundling

Handled automatically by `deploy-linux.sh`, which runs as a post-build step, so
`Bin/linux-x86_64` is always a self-contained directory:

```
TaskExplorer            RPATH $ORIGIN/lib
TaskHelper              RPATH $ORIGIN/lib
TaskHelper64.exe        the Wine bridge, run under wine inside a prefix
TaskHelper32.exe        the same for 32-bit prefixes and processes
qt.conf                 points Qt at ./plugins
lib/                    Qt, ICU, elfutils, OpenSSL 3, xcb-util, … (libstdc++
                        only when the compiler is not RHEL's gcc-toolset)
plugins/platforms/      libqxcb.so
plugins/imageformats/   …
```

`$ORIGIN` is expanded by the loader to the directory holding the executable, so
the bundle works from wherever it is unpacked — no wrapper script, no
`LD_LIBRARY_PATH`.

The two `.exe` files are Windows programs and belong there: what Wine knows
about a process (its Windows pid, token, handles, windows) can only be asked from
inside the prefix, so the daemon runs one of them under `wine`. They are built by
the same CMake build with MinGW-w64 when it is installed (`g++-mingw-w64-x86-64`
and `g++-mingw-w64-i686` on Debian/Ubuntu); without it the build still succeeds
and only the Wine details are missing. `-DTE_WINE_HELPER=ON` turns a missing
compiler into a configure error, `OFF` skips them. They are statically linked and
have no glibc dependency, so they do not affect the floor discussed below.

Two details that are easy to get wrong:

- **The layout mirrors Qt's own on purpose.** Qt's libraries are built with
  `RUNPATH $ORIGIN` and its plugins with `$ORIGIN/../../lib`. Keeping `lib/` and
  `plugins/` as siblings means every relative path already resolves, so nothing
  has to be rewritten after copying and `patchelf` is not needed.

- **`DT_RPATH`, not `DT_RUNPATH`** (`-Wl,--disable-new-dtags`). `DT_RUNPATH`
  applies only to the object carrying it, while `DT_RPATH` is inherited down the
  dependency chain. Several bundled libraries depend on other bundled libraries
  and carry no search path of their own — `libdw`→`libelf`,
  `libxkbcommon-x11`→`libxkbcommon`, `libxcb-image`→`libxcb-util`. With
  `DT_RUNPATH` those resolve from the system instead, and the bundle turns out to
  be incomplete only on a machine that lacks them.

What is deliberately **not** bundled, because shipping our own copy is how you
get a binary that starts but renders nothing: glibc, the OpenGL/X11 client
stack, glib/gio, D-Bus, systemd, fontconfig, freetype.

OpenSSL 3 **is** bundled, as the Windows build bundles it: Qt's TLS backend
loads `libssl.so.3`, which AlmaLinux 8 does not have (1.1) and Fedora 45 does
not have either (OpenSSL 4 only). The CA certificates are still the system's.

The Wayland plugins are shipped too. On a Wayland desktop the window uses
Wayland by default (Options > Display server: automatic, X11 or Wayland, with a
fallback to X11 when a Wayland start fails - `TaskExplorer/DisplayBackend.h`).
The Windows tab is the same either way: `API/Linux/X11Helper` opens its own
connection to `$DISPLAY`, which under a Wayland desktop is XWayland, so it lists
the windows of programs running through X11/XWayland whichever backend
TaskExplorer's own window uses.

## 2. The glibc floor — only solved by the build host

This is the part bundling cannot fix. A binary's minimum glibc is fixed by the
glibc it was **compiled and linked against**. Copying a newer library into the
bundle does not lower it — it *raises* it, because the floor is the highest
requirement across every shipped object, not just the executables.

The build reports this on every run:

```
deploy-linux: glibc floor - Qt needs 2.34, this bundle needs 2.38
deploy-linux: the following raise it above Qt's own requirement:
deploy-linux:     libstdc++.so.6 needs glibc 2.38
deploy-linux:     libdw.so.1 needs glibc 2.38
deploy-linux: this build will not start on a system older than glibc 2.38.
```

A build on a current distribution is fine for development, but it is not
shippable: the bundled `libstdc++` and `libdw` pull the floor up to the build
host's own glibc.

### Building portably

```sh
Installer/build-portable.sh /opt/Qt/6.8.3/gcc_64
```

This builds inside AlmaLinux 8 (glibc 2.28) with GCC 14 from `gcc-toolset-14`,
and mounts the host's Qt 6.8, which needs no installing because Qt's official
x86-64 binaries of 6.8 are themselves built for glibc 2.28. OpenSSL 3 comes
from EPEL (`openssl3-libs`, 3.5). Output goes to `Bin/linux-x86_64` as usual, and
the floor is **glibc 2.28**. Needs `podman` or `docker`.

The package list is `Installer/portable-setup.sh`, used by the image and by the
x86_64 job of `.github/workflows/linux.yml`, which runs in an `almalinux:8`
container - so CI produces the same bundle.

- **Why 2.28, and why Qt 6.8.** It is Qt 6.8 LTS's own requirement, so it is
  the lowest floor achievable without building Qt:

  ```sh
  objdump -T /opt/Qt/6.8.3/gcc_64/lib/libQt6Core.so.6 | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1
  ```

  Qt 6.9 and later are built on RHEL 9 and need 2.34, which would drop RHEL 8,
  Debian 11 and Ubuntu 20.04.
- **No libstdc++ in the bundle.** RHEL's toolsets link the parts of the C++
  runtime that are newer than the system's into the binaries
  (`libstdc++_nonshared.a`), so they need only GLIBCXX 3.4.25 (RHEL 8's own
  libstdc++). `deploy-linux.sh` recognises the toolset and leaves libstdc++ out.
- **Enforced.** The script sets `TE_MAX_GLIBC=2.28` and `TE_MAX_GLIBCXX=3.4.25`;
  the bundle step fails if anything shipped needs more - a Qt that is too new,
  or a library from the wrong place.
- **Old-library traps handled by `deploy-linux.sh`:** AlmaLinux 8's
  `libgthread` lists `libpcre.so.1` and `libgnutls.so.30` without using them
  (it is an empty stub); the entries are removed with `patchelf`, otherwise
  nothing starts on Debian or Ubuntu. elfutils' `libbz2` is bundled under the
  name it was linked against (`libbz2.so.1` here, `libbz2.so.1.0` on Debian).
- The Wine bridge builds with AlmaLinux 8's older MinGW (5.x) too:
  `TaskHelper/stdafx.h` includes `wincrypt.h` before `iphlpapi.h`, and the
  resource script gets a stand-in `winres.h` when the toolchain has none.

A floor of 2.28 covers AlmaLinux/RHEL/Rocky 8 and later, Debian 10 and later,
Ubuntu 20.04 and later, openSUSE Leap 15 and later, and rolling distributions.
Not supported: older glibc, and musl (Alpine).

### aarch64 needs an older Qt than x86_64

Qt builds its official Linux packages on a deliberately old base so the result
runs widely — but only for x86_64. Measured from the published archives:

| Qt | arch | built on | `moc` needs | `libQt6Core` needs |
|---|---|---|---|---|
| 6.8.3 | x86_64 | RHEL 8.10 | 2.28 | 2.28 |
| 6.11.1 | x86_64 | RHEL 9.6 | 2.34 | 2.34 |
| 6.7.3 | aarch64 | Debian 11.6 | 2.28 | 2.30 |
| 6.8.0 and later | aarch64 | Ubuntu 24.04 | **2.38** | 2.35 |

Every aarch64 release from 6.8.0 onward is built on Ubuntu 24.04, so its `moc`
will not start on anything older than glibc 2.38:

```
moc: /lib/aarch64-linux-gnu/libc.so.6: version `GLIBC_2.38' not found
```

Note it is only the *host tools* that are too new — the libraries themselves need
2.35. But a code generator that cannot run is fatal, so the CI pins **Qt 6.7.3
for aarch64** and 6.8.3 for x86_64. 6.7.3 is the newest official aarch64 build
usable on an older host, and is above this project's Qt 6.5 minimum.

The alternative would be building on `ubuntu-24.04-arm`, which makes the tools
work but raises the whole bundle's floor to that image's glibc — losing Raspberry
Pi OS Bookworm and Debian 12, which is what the low floor was for.

### A trap worth knowing about

Since glibc 2.38, `strtol`/`strtoul` and friends are redirected to
`__isoc23_strtol` etc. in C++ mode — unconditionally, no `-std` flag avoids it.
A single call raises the floor of the whole binary to 2.38. `TaskHelper` hit
exactly this; it now uses a local `ParseUInt` instead. If the reported floor
jumps to 2.38 after adding code, this is the first thing to check:

```sh
objdump -T Bin/linux-x86_64/TaskHelper | grep __isoc23
```

## Status

Verified in December 2026: the container build was run (podman, AlmaLinux 8),
and the result started and ran on AlmaLinux 8, Debian 11, Ubuntu 20.04 and
22.04, openSUSE Leap 15.6 and 16, Fedora 45 (GNOME, Wayland) and Arch (KDE,
Wayland), with no library missing and the system's libstdc++ in use; HTTPS with
certificate checking worked through the bundled OpenSSL on each.

The x86_64 CI job builds the same way, in an `almalinux:8` container with
`portable-setup.sh`; the aarch64 job stays on `ubuntu-22.04-arm` with Qt 6.7.3
(see above).
