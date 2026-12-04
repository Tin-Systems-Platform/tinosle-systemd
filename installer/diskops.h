#ifndef TINOS_DISKOPS_H
#define TINOS_DISKOPS_H
#include "engine.h"
#include <stddef.h>
int diskops_list_disks(disk_t *out, int cap);
int diskops_list_partitions(const char *disk, partition_t *out, int cap);
int diskops_make_gpt(const char *disk, unsigned long long esp_mib,
                     partition_t *esp, partition_t *root);
int diskops_append_linux(const char *disk, unsigned long long size_mib);
int diskops_resize_empty(const char *partition, unsigned long long size_mib);
int diskops_format_ext4(const char *partition, const char *label);
int diskops_format_fat32(const char *partition, const char *label);
int diskops_uuid(const char *partition, char *out, size_t cap);
int diskops_is_mounted(const char *partition);
#endif
