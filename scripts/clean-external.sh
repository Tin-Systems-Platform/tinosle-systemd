#!/bin/sh
set -euo pipefail

echo "Cleaning external build directories"

rm -rf build

echo "External build directories cleaned"

echo "Cleaning root fs"

rm -rf rootfs

echo "Root fs cleaned"