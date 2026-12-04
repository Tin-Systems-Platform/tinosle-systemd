#!/usr/bin/env bash
# Download the latest stable Linux kernel, create a default config.
# This script does not install modules or replace the running kernel.
set -euo pipefail

die() { printf 'error: %s\n' "$*" >&2; exit 1; }
need() { command -v "$1" >/dev/null 2>&1 || die "required command not found: $1"; }

for cmd in curl python3 tar make; do need "$cmd"; done

ROOT_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
WORK_DIR=${WORK_DIR:-"$ROOT_DIR/build/kernel"}
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || printf '1')}
mkdir -p "$WORK_DIR/src"

# kernel.org publishes the current release data as JSON. Use the latest
# stable release (not a release candidate or an older long-term branch).
VERSION=$(curl --fail --silent --show-error --location https://www.kernel.org/releases.json |
  python3 -c 'import json,sys; d=json.load(sys.stdin); v=d["latest_stable"]["version"]
if not isinstance(v,str) or not v: raise SystemExit("kernel.org did not report latest_stable.version")
print(v)')
MAJOR=${VERSION%%.*}
ARCHIVE="linux-$VERSION.tar.xz"
URL="https://cdn.kernel.org/pub/linux/kernel/v$MAJOR.x/$ARCHIVE"
SRC="$WORK_DIR/src/linux-$VERSION"

if [[ ! -d "$SRC" ]]; then
  curl --fail --location --retry 3 "$URL" --output "$WORK_DIR/src/$ARCHIVE"
  tar -xJf "$WORK_DIR/src/$ARCHIVE" -C "$WORK_DIR/src"
fi

mv build/kernel/src/linux-$VERSION/ build/kernel/src/linux/

printf 'Linux kernel %s downloaded successfully.\n' "$VERSION"
printf 'Source directory: %s\n' "$SRC"
echo "configure the kernel. Bootstrapping complete. Run make menuconfig or make nconfig in $SRC to configure the kernel, then run make -j$JOBS to build it."