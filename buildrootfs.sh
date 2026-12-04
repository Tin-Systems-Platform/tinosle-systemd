#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
ROOTFS_DIR=${ROOTFS_DIR:-"$ROOT_DIR/rootfs"}
case "$ROOTFS_DIR" in
    /*) ;;
    *) ROOTFS_DIR="$PWD/$ROOTFS_DIR" ;;
esac
export ROOTFS_DIR

echo "Building root filesystem in $ROOTFS_DIR"

make -C "$ROOT_DIR" buildInstaller
install -Dm755 "$ROOT_DIR/build/installer/tinos-installer" "$ROOTFS_DIR/usr/sbin/tinos-installer"

mkdir -p "$ROOTFS_DIR/bin" "$ROOTFS_DIR/usr/include" "$ROOTFS_DIR/sbin"


if [[ -d "$ROOT_DIR/userland/bin" ]]; then
    cp -a "$ROOT_DIR/userland/bin/." "$ROOTFS_DIR/bin/"
fi

GLIBC_BUILD_DIRS=("$ROOT_DIR"/build/glibc/build/glibc-*)
if ((${#GLIBC_BUILD_DIRS[@]} == 0)) || [[ ! -d "${GLIBC_BUILD_DIRS[0]}" ]]; then
    printf 'error: glibc build directory not found under %s\n' "$ROOT_DIR/build/glibc/build" >&2
    exit 1
fi
GLIBC_BUILD_DIR=${GLIBC_BUILD_DIRS[-1]}
GLIBC_PREFIX=$(sed -n 's/^prefix = //p' "$GLIBC_BUILD_DIR/config.make" | head -n 1)
if [[ "$GLIBC_PREFIX" != /usr ]]; then
    printf 'error: glibc is configured with prefix %s; rebuild it with PREFIX=/usr\n' \
        "${GLIBC_PREFIX:-<unknown>}" >&2
    exit 1
fi

echo "Installing glibc into the root filesystem"
make -C "$GLIBC_BUILD_DIR" install DESTDIR="$ROOTFS_DIR"

KERNEL_HEADERS="$ROOT_DIR/build/kernel/headers/include"
if [[ ! -d "$KERNEL_HEADERS" ]]; then
    printf 'error: installed kernel headers not found: %s\n' "$KERNEL_HEADERS" >&2
    exit 1
fi

echo "Copying kernel headers to the root filesystem"
cp -a "$KERNEL_HEADERS/." "$ROOTFS_DIR/usr/include/"

echo "Fetching and building systemd and its dependencies"
"$ROOT_DIR/scripts/build-systemd.sh"

"$ROOT_DIR/scripts/install-libext2fs.sh"

if [[ ! -x "$ROOTFS_DIR/usr/lib/systemd/systemd" ]]; then
    printf 'error: systemd executable was not installed under %s\n' "$ROOTFS_DIR/usr/lib/systemd" >&2
    exit 1
fi
ln -sfn ../usr/lib/systemd/systemd "$ROOTFS_DIR/sbin/init"

mkdir -p \
    "$ROOTFS_DIR/etc/systemd/system" \
    "$ROOTFS_DIR/usr/lib/systemd/system" \
    "$ROOTFS_DIR/run/systemd" \
    "$ROOTFS_DIR/var"

cp -a "$ROOT_DIR/sysd-confs/hostname" "$ROOTFS_DIR/etc/hostname"
cp -a "$ROOT_DIR/sysd-confs/os-release" "$ROOTFS_DIR/etc/os-release"
cp -a "$ROOT_DIR/sysd-confs/systemd/system/"* "$ROOTFS_DIR/etc/systemd/system/"

echo "Root filesystem build complete: $ROOTFS_DIR"
