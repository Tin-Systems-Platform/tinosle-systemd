#!/usr/bin/env bash
set -euo pipefail

die() { printf 'error: %s\n' "$*" >&2; exit 1; }

ROOT_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
ROOTFS_DIR=${ROOTFS_DIR:-"$ROOT_DIR/rootfs"}
INSTALLER=${INSTALLER:-"$ROOT_DIR/build/installer/tinos-installer"}
case "$ROOTFS_DIR" in
    /*) ;;
    *) ROOTFS_DIR="$PWD/$ROOTFS_DIR" ;;
esac

command -v ldd >/dev/null 2>&1 || die "required command not found: ldd"
command -v install >/dev/null 2>&1 || die "required command not found: install"
[[ -x "$INSTALLER" ]] || die "installer executable not found: $INSTALLER"

if ! dependencies=$(ldd "$INSTALLER"); then
    die "could not inspect installer dependencies: $INSTALLER"
fi
if grep -q 'not found' <<< "$dependencies"; then
    die "installer has unresolved shared-library dependencies"
fi

mapfile -t libraries < <(
    awk '/=> \// { print $3 } /^[[:space:]]*\// { print $1 }' <<< "$dependencies" |
        sort -u
)
if ((${#libraries[@]} == 0)); then
    die "no shared-library dependencies found for $INSTALLER"
fi

printf 'Staging installer runtime libraries into %s\n' "$ROOTFS_DIR"
for library in "${libraries[@]}"; do
    [[ -f "$library" ]] || die "shared library not found: $library"
    name=$(basename "$library")

    if [[ "$name" == ld-linux* ]]; then
        destination="$ROOTFS_DIR$library"
        existing_libraries=("$destination")
    else
        destination="$ROOTFS_DIR/usr/lib/$name"
        existing_libraries=(
            "$ROOTFS_DIR/usr/lib/$name"
            "$ROOTFS_DIR/usr/lib64/$name"
            "$ROOTFS_DIR/lib64/$name"
            "$ROOTFS_DIR/lib/$name"
        )
    fi

    already_installed=0
    for existing_library in "${existing_libraries[@]}"; do
        if [[ -e "$existing_library" ]]; then
            already_installed=1
            break
        fi
    done
    ((already_installed == 0)) || continue

    install -Dm755 "$library" "$destination"
    printf '  installed %s\n' "$name"
done

printf 'Installer runtime libraries staged in %s\n' "$ROOTFS_DIR"
