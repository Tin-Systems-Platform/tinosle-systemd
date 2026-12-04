#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR=$(cd -- "$(dirname -- "$0")" && pwd)
cd "$ROOT_DIR"
LIMINE_DATA=${LIMINE_DATA:-$(limine --print-datadir 2>/dev/null || printf '/usr/local/share/limine')}
EFI_APP=${LIMINE_EFI_BINARY:-$LIMINE_DATA/BOOTX64.EFI}
EFI_CD=${LIMINE_EFI_CD_IMAGE:-$LIMINE_DATA/limine-uefi-cd.bin}
for file in "$EFI_APP" "$EFI_CD" "$ROOT_DIR/build/tinos-rootfs.tar"; do
    if [[ ! -r "$file" ]]; then
        printf 'error: required installer/UEFI asset missing: %s\n' "$file" >&2
        printf 'Set LIMINE_EFI_BINARY and LIMINE_EFI_CD_IMAGE, and run finalize-rootfs.sh first.\n' >&2
        exit 1
    fi
done

mkdir -p iso/boot iso/install

# Linux kernel
cp build/kernel/src/linux/arch/x86/boot/bzImage \
   iso/boot/vmlinuz

# Initramfs
cp initramfs.cpio.gz \
   iso/boot/initramfs.cpio.gz

# Limine configuration
cp limine.conf iso/limine.conf

# Installation payload is separate from the live initramfs.
cp build/tinos-rootfs.tar iso/install/tinos-rootfs.tar
cp "$EFI_APP" iso/install/BOOTX64.EFI
cp build/kernel/src/linux/arch/x86/boot/bzImage iso/install/vmlinuz
cp initramfs.cpio.gz iso/install/initramfs.cpio.gz

# Limine BIOS files
cp "$LIMINE_DATA/limine-bios.sys" iso/boot/
cp "$LIMINE_DATA/limine-bios-cd.bin" iso/boot/
cp "$EFI_CD" iso/boot/limine-uefi-cd.bin

# Build ISO
xorriso -as mkisofs \
    -b boot/limine-bios-cd.bin \
    -no-emul-boot \
    -boot-load-size 4 \
    -boot-info-table \
    -eltorito-alt-boot \
    -e boot/limine-uefi-cd.bin \
    -no-emul-boot \
    -efi-boot-part \
    --efi-boot-image \
    -o tinosle-systemd.iso iso
