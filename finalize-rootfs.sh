#!/bin/env bash
set -euo pipefail

export ROOT_DIR="$(cd "$(dirname "$0")/" && pwd)"
export ROOTFS_DIR=${ROOTFS_DIR:-"$ROOT_DIR/rootfs"}

echo "Finalizing root filesystem"

install -Dm755 "$ROOT_DIR/build/userspace/init" "$ROOTFS_DIR/bin/userspace/userspace-init"

cp -a "$ROOT_DIR/sysd-confs/systemd/system/test.service" "$ROOTFS_DIR/etc/systemd/system/"
ln -sfn /usr/lib/systemd/system/multi-user.target "$ROOTFS_DIR/etc/systemd/system/default.target"
install -d "$ROOTFS_DIR/etc/systemd/system/multi-user.target.wants"
ln -sfn ../test.service "$ROOTFS_DIR/etc/systemd/system/multi-user.target.wants/test.service"

tar -cpf "$ROOT_DIR/build/tinos-rootfs.tar" -C "$ROOTFS_DIR" .
echo "Installable root filesystem archive created: $ROOT_DIR/build/tinos-rootfs.tar"

echo "Building rootfs into initramfs.cpio.gz"

cd "$ROOTFS_DIR"

rm -f init
ln -s sbin/init init

find . -print0 | cpio --null -o --format=newc | gzip -9 \
    > "$ROOT_DIR/initramfs.cpio.gz"

echo "Root filesystem finalized: $ROOTFS_DIR"
echo "initramfs.cpio.gz created: $ROOT_DIR/initramfs.cpio.gz"

echo "=== ROOTFS ==="
ls -la "$ROOTFS_DIR/init"
ls -la "$ROOTFS_DIR/sbin/init"
readlink "$ROOTFS_DIR/init"
readlink -e "$ROOTFS_DIR/init" || echo "BROKEN INIT SYMLINK"

echo "=== INITRAMFS ==="
gzip -dc "$ROOT_DIR/initramfs.cpio.gz" |
    cpio -itv 2>/dev/null |
    grep -E '^\S+.*(\./init|sbin/init|systemd)$'
