CC = clang

USERSPACE_C_SOURCES = $(shell find userspace -type f -name '*.c')

.PHONY: buildUserspace buildSystemd buildRootfs

buildUserspace:
	@mkdir -p build/userspace
	@echo " CC $@"
	@$(CC) $(CCFLAGS) $(USERSPACE_C_SOURCES) -o build/userspace/init

buildSystemd:
	@./scripts/build-systemd.sh

buildRootfs:
	@./buildrootfs.sh

iso:
	@./buildIso.sh