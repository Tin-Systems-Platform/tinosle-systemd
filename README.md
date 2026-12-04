# TinosLE systemd
TinosLEsysd is a minimal Linux distribution that uses systemd as its init system. It uses a custom userspace and starts up with systemd as the init system. 

## NOTES
* This is a work in progress and is not yet stable.
* You shouldn't use this currently as there's so many cut corners and missing features that it is not usable for anything yet.

## Features
* custom userspace
* systemd as init system
* glibc as the C library

## Building
To build TinosLEsysd, you will need to have a Linux environment with the necessary build tools installed. You can use the provided Scripts to build the system. The build process will download and compile the necessary components, including the kernel, systemd, and other essential packages.

By executing the following commands you can build the whole system:

```bash
git clone https://github.com/Tin-Systems-Platform/tinosle-systemd.git
cd tinosle-systemd

./scripts/bootstrap-kernel.sh

cd build/kernel/src/linux
make defconfig
make menuconfig # optional, to customize the kernel configuration
make -j$(nproc)

cd ../../../..

./scripts/build-glibc.sh

./buildrootfs.sh

./finalize-rootfs.sh

./buildIso.sh # or make iso
```