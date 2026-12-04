# Tinos Linux installer

The installer is a native C terminal program. Run `installer` from the Tinos
command prompt, or start `/usr/sbin/tinos-installer` as root. The menu accepts
the arrow keys (and `j`/`k`) and Enter. Before writing, it displays the disk
sizes and existing partition layout, then requires typing `ERASE` followed by
the exact selected device path.

The first version uses a fixed GPT layout: a 512 MiB FAT32 EFI System
Partition and an ext4 root partition. It formats and mounts both partitions,
unpacks a separate root filesystem archive, places the Limine EFI application
and kernel on the EFI partition, and writes a Limine configuration that boots
the installed ext4 root by UUID. Progress and command failures are logged to
`/var/log/tinos-installer.log`; any failed operation is reported and mounted
filesystems are unmounted during cleanup.

## Runtime requirements

The live root filesystem must provide `lsblk`, `sfdisk`,
`mkfs.vfat`, `mkfs.ext4`, `mount`, `umount`, `mkdir`, `tar`, `cp`, and `blkid`.
It also needs a Limine x86-64 UEFI application and a UEFI-bootable Limine ISO
image. Those disk utilities and UEFI Limine files are not currently staged by
the Tinos build scripts, so the installer reports missing tools/assets rather
than attempting a partial installation. The installed kernel must have its
storage controller and ext4 support built in because the installed system
boots directly from its root partition without an initramfs.

`finalize-rootfs.sh` creates `build/tinos-rootfs.tar`. `buildIso.sh` places that
archive and the boot files under `/install` in the ISO. Override the Limine
locations with `LIMINE_DATA`, `LIMINE_EFI_BINARY`, and `LIMINE_EFI_CD_IMAGE`
when building the ISO. At runtime, the installer mounts `/dev/sr0` read-only
at `/run/install-media` to access the payload; the `TINOS_*` environment
variables can override individual payload paths.
