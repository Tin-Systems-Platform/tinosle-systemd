
#!/usr/bin/env bash
# Download, configure, and build the latest stable GNU C Library.
# Requires previously exported Linux kernel UAPI headers.
# This script does not install glibc or alter the host system.
set -euo pipefail

die() { printf 'error: %s\n' "$*" >&2; exit 1; }
need() { command -v "$1" >/dev/null 2>&1 || die "required command not found: $1"; }

for cmd in curl python3 tar make; do need "$cmd"; done

ROOT_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
WORK_DIR=${WORK_DIR:-"$ROOT_DIR/build/glibc"}
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || printf '1')}
PREFIX=${PREFIX:-"/usr"}

# Linux UAPI headers exported using make headers_install.
KERNEL_HEADERS=${KERNEL_HEADERS:-"$ROOT_DIR/build/kernel/headers/include"}

if [[ ! -f "$KERNEL_HEADERS/linux/version.h" ]]; then
    KERNEL_SRC="$ROOT_DIR/build/kernel/src/linux"

    [[ -d "$KERNEL_SRC" ]] ||
        die "Linux kernel source not found: $KERNEL_SRC"

    mkdir -p "$KERNEL_HEADERS"

    make -C "$KERNEL_SRC" \
        headers_install \
        INSTALL_HDR_PATH="$(dirname "$KERNEL_HEADERS")"
fi

mkdir -p "$WORK_DIR/src" "$WORK_DIR/build"

# Find the latest stable GNU C Library release.
VERSION=$(curl --fail --silent --show-error --location https://ftp.gnu.org/gnu/glibc/ |
  python3 -c 'import re,sys; from html.parser import HTMLParser
class P(HTMLParser):
 def __init__(self): super().__init__(); self.names=[]
 def handle_starttag(self,t,a):
  if t == "a": self.names.extend(v for k,v in a if k == "href")
p=P(); p.feed(sys.stdin.read()); vs=set()
for n in p.names:
 m=re.fullmatch(r"glibc-(\d+(?:\.\d+)+)\.tar\.(?:xz|bz2|gz)",n)
 if m: vs.add(tuple(map(int,m.group(1).split("."))))
if not vs: raise SystemExit("could not find a stable glibc release in GNU download listing")
print(".".join(map(str,max(vs))))')

ARCHIVE="glibc-$VERSION.tar.xz"
URL="https://ftp.gnu.org/gnu/glibc/$ARCHIVE"
SRC="$WORK_DIR/src/glibc-$VERSION"
BUILD="$WORK_DIR/build/glibc-$VERSION"

if [[ ! -d "$SRC" ]]; then
  curl --fail --location --retry 3 "$URL" --output "$WORK_DIR/src/$ARCHIVE"
  tar -xJf "$WORK_DIR/src/$ARCHIVE" -C "$WORK_DIR/src"
fi

mkdir -p "$BUILD"

printf 'Configuring glibc %s\n' "$VERSION"
printf 'Build directory: %s\n' "$BUILD"
printf 'Install prefix (not installed): %s\n' "$PREFIX"
printf 'Kernel headers: %s\n' "$KERNEL_HEADERS"

cd "$BUILD"

"$SRC/configure" \
  --prefix="$PREFIX" \
  --with-headers="$KERNEL_HEADERS" \
  --disable-werror

make -j"$JOBS"

printf '\nBuild complete.\n'
printf 'Build directory: %s\n' "$BUILD"
printf 'Install prefix (not installed): %s\n' "$PREFIX"
