#!/usr/bin/env bash
set -euo pipefail

mkdir -p iso/boot

# Linux kernel
cp build/kernel/src/linux/arch/x86/boot/bzImage \
   iso/boot/vmlinuz

# Initramfs
cp initramfs.cpio.gz \
   iso/boot/initramfs.cpio.gz

# Limine configuration
cp limine.conf iso/limine.conf

# Limine BIOS files
cp /usr/local/share/limine/limine-bios.sys iso/boot/
cp /usr/local/share/limine/limine-bios-cd.bin iso/boot/

# Build ISO
xorriso -as mkisofs \
    -b boot/limine-bios-cd.bin \
    -no-emul-boot \
    -boot-load-size 4 \
    -boot-info-table \
    -o tinosle-systemd.iso iso