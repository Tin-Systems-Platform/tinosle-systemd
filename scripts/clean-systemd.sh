#!/bin/env bash
set -euo pipefail

echo "Removing systemd build directories"
rm -rf build/systemd/build
echo "Systemd build directories removed"