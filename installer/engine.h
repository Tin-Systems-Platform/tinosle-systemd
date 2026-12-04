#ifndef TINOS_INSTALLER_ENGINE_H
#define TINOS_INSTALLER_ENGINE_H

#define DISK_MAX 32
typedef struct { char path[128], size[32], model[96]; } disk_t;

int engine_disks(disk_t *out, int cap);
int engine_has(const char *program);
int engine_install(const char *disk, const char *source, const char *efi_file,
                   const char *kernel, const char *initramfs);
const char *engine_log_path(void);

#endif
