#!/bin/env bash
set -euo pipefail

export ROOT_DIR="$(cd "$(dirname "$0")/" && pwd)"

echo "Preparing kernel build configuration"

./scripts/bootstrap-kernel.sh

cd "$ROOT_DIR/build/kernel/src/linux/"

make defconfig

echo "Kernel build configuration prepared. Additional kernel configuration can be done by running 'make menuconfig' in $ROOT_DIR/build/kernel/build/linux/"