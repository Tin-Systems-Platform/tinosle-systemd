#!/bin/env bash
set -euo pipefail

echo "Building TinosLE systemd ISO image..."

./scripts/bootstrap-kernel.sh

cd build/kernel/src/linux
make defconfig
make menuconfig # optional, to customize the kernel configuration
make -j$(nproc)

cd ../../../..

./scripts/build-glibc.sh

make 

make buildInstaller

./buildrootfs.sh

./finalize-rootfs.sh

./buildIso.sh # or make iso
