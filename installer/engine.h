#ifndef TINOS_INSTALLER_ENGINE_H
#define TINOS_INSTALLER_ENGINE_H
#define DISK_MAX 32
#define PART_MAX 128
typedef struct {
  char path[128], size[32], model[96];
} disk_t;
typedef struct {
  char path[128], size[32], fstype[24], type[24], mountpoint[128];
} partition_t;
int engine_disks(disk_t *out, int cap);
int engine_partitions(const char *disk, partition_t *out, int cap);
int engine_create_partition(const char *disk, unsigned long long size_mib);
int engine_resize_partition(const char *partition, unsigned long long size_mib);
int engine_format_ext4(const char *partition, const char *label);
int engine_install(const char *disk, const char *source, const char *efi_file,
                   const char *kernel, const char *initramfs);
const char *engine_log_path(void);
#endif
