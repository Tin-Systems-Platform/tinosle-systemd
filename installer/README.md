# Tinos Linux installer

The installer is a native C terminal program. Run `installer` from the Tinos
command prompt, or start `/usr/sbin/tinos-installer` as root. The menu accepts
arrow keys (or `j`/`k`) and Enter. Disk writes require a typed confirmation.

Disk detection reads Linux sysfs, partition layouts come from the built-in GPT
and MBR readers, and new partition tables are written by the installer. The
automatic install layout is GPT with a 512 MiB FAT32 EFI System Partition and
an EXT4 root partition. FAT32 formatting, mounting, boot-file copying, and
rootfs tar extraction run in process. EXT4 creation uses the `libext2fs` C
library directly; it does not call `mkfs.ext4`.

The partition tools can append a Linux partition in trailing free space and
format a selected unmounted partition as EXT4. Partition-boundary resize is
currently allowed only for a blank, unformatted partition. The installer
refuses to resize an EXT4 partition until it has an in-process filesystem
resize implementation; changing an EXT4 partition boundary alone could damage
its data. MBR layouts can be displayed, while partition creation and resize
currently require GPT.

Progress and failures are logged to `/var/log/tinos-installer.log`. Failed
installs report that the target may be incomplete and unmount filesystems that
the installer mounted.

## Build and runtime requirements

The build host needs the `libext2fs` development headers and library, plus its
link dependencies. `buildrootfs.sh` runs
`scripts/install-libext2fs.sh` to stage the installer’s runtime shared
libraries, including libext2fs and its dependencies, into the target rootfs.
The live kernel must include ext4, FAT, ISO9660, and drivers for the target
storage controller.

No disk utility commands are required at runtime. The installer uses Linux
block-device ioctls and system calls, and mounts the ISO at `/run/install-media`
to read its separate `/install` payload. `finalize-rootfs.sh` creates
`build/tinos-rootfs.tar`; `buildIso.sh` packages it with the Limine EFI
application and kernel.
