CC = clang

USERSPACE_C_SOURCES = $(shell find userspace -type f -name '*.c')

.PHONY: buildUserspace buildInstaller buildSystemd buildRootfs

buildUserspace:
	@mkdir -p build/userspace
	@echo " CC $@"
	@$(CC) $(CCFLAGS) $(USERSPACE_C_SOURCES) -o build/userspace/init

buildInstaller:
	@mkdir -p build/installer
	@echo " CC installer"
	@$(CC) -std=c11 -O2 -Wall -Wextra installer/main.c installer/engine.c installer/diskops.c -lext2fs -lcom_err -le2p -luuid -o build/installer/tinos-installer

buildSystemd:
	@./scripts/build-systemd.sh

buildRootfs:
	@./buildrootfs.sh

iso:
	@./buildIso.sh
