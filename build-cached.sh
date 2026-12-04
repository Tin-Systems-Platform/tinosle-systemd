#!/bin/env bash
set -euo pipefail

# Build TinosLE systemd ISO image without needing to rebuild the kernel, glibc or systemd. 
# This is useful for testing changes to the ISO build process itself.

make

make buildInstaller

./buildrootfs.sh

./finalize-rootfs.sh

./buildIso.sh # or make iso