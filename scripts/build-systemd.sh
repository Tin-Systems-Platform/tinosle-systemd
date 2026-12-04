#!/usr/bin/env bash
# Fetch and build systemd with libcap and util-linux (libmount/libblkid).
# Build tools (Meson, Ninja, pkg-config, a C/C++ toolchain) must be installed
# on the host. All package files are installed only under ROOTFS_DIR.
set -euo pipefail

die() { printf 'error: %s\n' "$*" >&2; exit 1; }
need() { command -v "$1" >/dev/null 2>&1 || die "required command not found: $1"; }

for cmd in curl python3 tar make meson ninja pkg-config gperf cc c++ git; do need "$cmd"; done

ROOT_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
WORK_DIR=${WORK_DIR:-"$ROOT_DIR/build/systemd"}
ROOTFS_DIR=${ROOTFS_DIR:-"$ROOT_DIR/rootfs"}
case "$ROOTFS_DIR" in
    /*) ;;
    *) ROOTFS_DIR="$PWD/$ROOTFS_DIR" ;;
esac
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || printf '1')}
mkdir -p "$WORK_DIR/src" "$WORK_DIR/build" "$ROOTFS_DIR"

SYSTEMD_VERSION=${SYSTEMD_VERSION:-$(curl --fail --silent --show-error --location \
    https://api.github.com/repos/systemd/systemd/releases/latest |
    python3 -c 'import json,sys; v=json.load(sys.stdin).get("tag_name","").removeprefix("v")
if not v: raise SystemExit("could not determine the latest stable systemd release")
print(v)')}

LIBCAP_VERSION=${LIBCAP_VERSION:-$(curl --fail --silent --show-error --location \
    https://www.kernel.org/pub/linux/libs/security/linux-privs/libcap2/ |
    python3 -c 'import re,sys; from html.parser import HTMLParser
class P(HTMLParser):
 def __init__(self): super().__init__(); self.names=[]
 def handle_starttag(self,t,a):
  if t == "a": self.names.extend(v for k,v in a if k == "href")
p=P(); p.feed(sys.stdin.read()); vs=set()
for n in p.names:
 m=re.fullmatch(r"libcap-(\d+(?:\.\d+)*)\.tar\.(?:xz|gz|bz2)",n)
 if m: vs.add(tuple(map(int,m.group(1).split("."))))
if not vs: raise SystemExit("could not find a libcap release in kernel.org listing")
print(".".join(map(str,max(vs))))')}

UTIL_LINUX_VERSION=${UTIL_LINUX_VERSION:-$(curl --fail --silent --show-error --location \
    https://www.kernel.org/pub/linux/utils/util-linux/ |
    python3 -c 'import re,sys; from html.parser import HTMLParser
class P(HTMLParser):
 def __init__(self): super().__init__(); self.names=[]
 def handle_starttag(self,t,a):
  if t == "a": self.names.extend(v for k,v in a if k == "href")
p=P(); p.feed(sys.stdin.read()); vs=set()
for n in p.names:
 m=re.fullmatch(r"v(\d+(?:\.\d+)+)/",n)
 if m: vs.add(tuple(map(int,m.group(1).split("."))))
if not vs: raise SystemExit("could not find a util-linux release directory in kernel.org listing")
print(".".join(map(str,max(vs))) )')}

fetch_archive() {
    local name=$1 url=$2 archive=$3 source="$WORK_DIR/src/$1"
    if [[ ! -d "$source" ]]; then
        curl --fail --location --retry 3 "$url" --output "$WORK_DIR/src/$archive"
        tar -xf "$WORK_DIR/src/$archive" -C "$WORK_DIR/src"
    fi
}

fetch_archive "libcap-$LIBCAP_VERSION" \
    "https://www.kernel.org/pub/linux/libs/security/linux-privs/libcap2/libcap-$LIBCAP_VERSION.tar.xz" \
    "libcap-$LIBCAP_VERSION.tar.xz"
UTIL_LINUX_MAJOR=${UTIL_LINUX_VERSION%%.*}
UTIL_LINUX_MINOR=${UTIL_LINUX_VERSION#*.}
UTIL_LINUX_MINOR=${UTIL_LINUX_MINOR%%.*}
UTIL_LINUX_SERIES="$UTIL_LINUX_MAJOR.$UTIL_LINUX_MINOR"
fetch_archive "util-linux-$UTIL_LINUX_VERSION" \
    "https://www.kernel.org/pub/linux/utils/util-linux/v$UTIL_LINUX_SERIES/util-linux-$UTIL_LINUX_VERSION.tar.xz" \
    "util-linux-$UTIL_LINUX_VERSION.tar.xz"
fetch_archive "systemd-$SYSTEMD_VERSION" \
    "https://github.com/systemd/systemd/archive/refs/tags/v$SYSTEMD_VERSION.tar.gz" \
    "systemd-$SYSTEMD_VERSION.tar.gz"

LIBCAP_SRC="$WORK_DIR/src/libcap-$LIBCAP_VERSION"
UTIL_LINUX_SRC="$WORK_DIR/src/util-linux-$UTIL_LINUX_VERSION"
SYSTEMD_SRC="$WORK_DIR/src/systemd-$SYSTEMD_VERSION"
UTIL_LINUX_BUILD="$WORK_DIR/build/util-linux-$UTIL_LINUX_VERSION"
SYSTEMD_BUILD="$WORK_DIR/build/systemd-$SYSTEMD_VERSION"

# devtmpfs is a single kernel-maintained filesystem instance, so the kernel
# cannot apply tmpfs size limits to it during a later mount. Keep the patch in
# this repository and reapply it whenever systemd is fetched.
SYSTEMD_PATCH="$ROOT_DIR/patches/systemd/0001-dont-limit-devtmpfs-size.patch"
if ! grep -Fqx '#define TMPFS_LIMITS_DEV             ""' "$SYSTEMD_SRC/src/basic/mountpoint-util.h"; then
    git -c core.attributesFile=/dev/null apply --directory="$SYSTEMD_SRC" "$SYSTEMD_PATCH"
fi

LIB_DIR="$ROOTFS_DIR/usr/lib"
PKG_CONFIG_PATH="$LIB_DIR/pkgconfig:$ROOTFS_DIR/usr/share/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
PKG_CONFIG_SYSROOT_DIR="$ROOTFS_DIR"
# Keep staged package headers available without making staged glibc headers
# override the native headers used by this host build.
PKG_CONFIG_SYSTEM_INCLUDE_PATH="/usr/include:$ROOTFS_DIR/usr/include"
SYSTEMD_INCLUDE_FALLBACK="-idirafter$ROOTFS_DIR/usr/include"
HOST_LIBC_LINKER_SCRIPT=$(cc -print-file-name=libc.so)
HOST_LDFLAGS=${LDFLAGS:-}
if [[ "$HOST_LIBC_LINKER_SCRIPT" != libc.so && -f "$HOST_LIBC_LINKER_SCRIPT" ]]; then
    HOST_LDFLAGS="-L$(dirname "$HOST_LIBC_LINKER_SCRIPT")${HOST_LDFLAGS:+ $HOST_LDFLAGS}"
fi
export PKG_CONFIG_PATH PKG_CONFIG_SYSROOT_DIR PKG_CONFIG_SYSTEM_INCLUDE_PATH

printf 'Building libcap %s\n' "$LIBCAP_VERSION"
make -C "$LIBCAP_SRC" -j"$JOBS" prefix=/usr lib=lib
make -C "$LIBCAP_SRC" prefix=/usr lib=lib DESTDIR="$ROOTFS_DIR" install

printf 'Building util-linux %s libraries\n' "$UTIL_LINUX_VERSION"
mkdir -p "$UTIL_LINUX_BUILD"
if [[ ! -f "$UTIL_LINUX_BUILD/Makefile" ]] ||
    ! grep -Fqx "LDFLAGS = $HOST_LDFLAGS" "$UTIL_LINUX_BUILD/Makefile"; then
    (
        cd "$UTIL_LINUX_BUILD"
        LDFLAGS="$HOST_LDFLAGS" "$UTIL_LINUX_SRC/configure" \
            --prefix=/usr \
            --libdir=/usr/lib \
            --disable-all-programs \
            --enable-libmount \
            --enable-libblkid \
            --enable-libuuid \
            --without-ncurses \
            --without-python \
            --without-systemd
    )
fi
make -C "$UTIL_LINUX_BUILD" -j"$JOBS"
make -C "$UTIL_LINUX_BUILD" DESTDIR="$ROOTFS_DIR" install

for header in blkid/blkid.h libmount/libmount.h uuid/uuid.h; do
    [[ -f "$ROOTFS_DIR/usr/include/$header" ]] ||
        die "util-linux header was not installed: $ROOTFS_DIR/usr/include/$header"
done

printf 'Building systemd %s\n' "$SYSTEMD_VERSION"
if [[ ! -f "$SYSTEMD_BUILD/build.ninja" ]]; then
    LDFLAGS="$HOST_LDFLAGS" meson setup "$SYSTEMD_BUILD" "$SYSTEMD_SRC" \
        --prefix=/usr \
        --libdir=lib \
        --buildtype=release \
        -Dc_args="$SYSTEMD_INCLUDE_FALLBACK" \
        -Dcpp_args="$SYSTEMD_INCLUDE_FALLBACK" \
        -Dman=disabled \
        -Dhtml=disabled \
        -Dtests=false \
        -Dtranslations=false
else
    meson configure --clearcache "$SYSTEMD_BUILD"
    LDFLAGS="$HOST_LDFLAGS" meson setup --reconfigure "$SYSTEMD_BUILD" "$SYSTEMD_SRC" \
        --prefix=/usr \
        --libdir=lib \
        --buildtype=release \
        -Dc_args="$SYSTEMD_INCLUDE_FALLBACK" \
        -Dcpp_args="$SYSTEMD_INCLUDE_FALLBACK" \
        -Dman=disabled \
        -Dhtml=disabled \
        -Dtests=false \
        -Dtranslations=false
fi
ninja -C "$SYSTEMD_BUILD" -j"$JOBS"
DESTDIR="$ROOTFS_DIR" meson install -C "$SYSTEMD_BUILD"

printf '\nSystemd and its build dependencies are installed in %s\n' "$ROOTFS_DIR"
