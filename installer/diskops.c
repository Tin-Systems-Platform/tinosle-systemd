#define _GNU_SOURCE
#include "diskops.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <ext2fs/ext2fs.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#define GPT_ENTRY_COUNT 128
#define GPT_ENTRY_SIZE 128
#define SECTOR_FALLBACK 512
#define GPT_SIG "EFI PART"
typedef struct __attribute__((packed)) {
  uint8_t signature[8];
  uint32_t revision, header_size, header_crc, reserved;
  uint64_t current_lba, backup_lba, first_usable, last_usable;
  uint8_t disk_guid[16];
  uint64_t entries_lba;
  uint32_t entries_count, entry_size, entries_crc;
} gpt_header_t;
typedef struct __attribute__((packed)) {
  uint8_t type_guid[16], unique_guid[16];
  uint64_t first_lba, last_lba, attributes;
  uint16_t name[36];
} gpt_entry_t;
static const uint8_t linux_guid[16] = {0xaf, 0x3d, 0xc6, 0x0f, 0x83, 0x84,
                                       0x72, 0x47, 0x8e, 0x79, 0x3d, 0x69,
                                       0xd8, 0x47, 0x7d, 0xe4};
static const uint8_t esp_guid[16] = {0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8,
                                     0xd2, 0x11, 0xba, 0x4b, 0x00, 0xa0,
                                     0xc9, 0x3e, 0xc9, 0x3b};
typedef struct {
  int fd;
  uint64_t bytes, sectors;
  uint32_t sector_size;
  gpt_header_t h;
  gpt_entry_t entries[GPT_ENTRY_COUNT];
} disk_ctx_t;
static int gpt_is_used(const gpt_entry_t *e);
static uint32_t crc32_bytes(const void *data, size_t len) {
  const uint8_t *p = data;
  uint32_t crc = 0xffffffffU;
  for (size_t i = 0; i < len; i++) {
    crc ^= p[i];
    for (int b = 0; b < 8; b++)
      crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0);
  }
  return ~crc;
}
static int read_text(const char *path, char *out, size_t cap) {
  FILE *f = fopen(path, "r");
  if (!f)
    return -1;
  int ok = fgets(out, (int)cap, f) != NULL;
  fclose(f);
  if (!ok)
    return -1;
  out[strcspn(out, "\r\n")] = 0;
  return 0;
}
static uint32_t sector_size(int fd) {
  int n = 0;
  if (ioctl(fd, BLKSSZGET, &n) == 0 && n >= 512)
    return (uint32_t)n;
  return SECTOR_FALLBACK;
}
static int open_disk(const char *path, disk_ctx_t *d, int write) {
  memset(d, 0, sizeof(*d));
  d->fd = open(path, write ? O_RDWR | O_CLOEXEC : O_RDONLY | O_CLOEXEC);
  if (d->fd < 0)
    return -1;
  d->sector_size = sector_size(d->fd);
  if (ioctl(d->fd, BLKGETSIZE64, &d->bytes) < 0 ||
      d->bytes / d->sector_size < 100) {
    close(d->fd);
    return -1;
  }
  d->sectors = d->bytes / d->sector_size;
  if (pread(d->fd, &d->h, sizeof(d->h), d->sector_size) !=
          (ssize_t)sizeof(d->h) ||
      memcmp(d->h.signature, GPT_SIG, 8) || d->h.header_size != sizeof(d->h) ||
      d->h.entry_size != GPT_ENTRY_SIZE || !d->h.entries_count ||
      d->h.entries_count > GPT_ENTRY_COUNT || d->h.current_lba != 1 ||
      d->h.backup_lba >= d->sectors || d->h.entries_lba >= d->sectors ||
      d->h.first_usable > d->h.last_usable || d->h.last_usable >= d->sectors) {
    close(d->fd);
    return -2;
  }
  uint32_t saved = d->h.header_crc;
  d->h.header_crc = 0;
  uint32_t got = crc32_bytes(&d->h, d->h.header_size);
  d->h.header_crc = saved;
  if (got != saved) {
    close(d->fd);
    return -2;
  }
  size_t bytes = (size_t)d->h.entries_count * d->h.entry_size;
  if ((bytes + d->sector_size - 1) / d->sector_size >
          d->sectors - d->h.entries_lba ||
      pread(d->fd, d->entries, bytes,
            (off_t)(d->h.entries_lba * d->sector_size)) != (ssize_t)bytes ||
      crc32_bytes(d->entries, bytes) != d->h.entries_crc) {
    close(d->fd);
    return -2;
  }
  for (unsigned i = 0; i < d->h.entries_count; i++)
    if (gpt_is_used(&d->entries[i]) &&
        (d->entries[i].first_lba < d->h.first_usable ||
         d->entries[i].last_lba > d->h.last_usable ||
         d->entries[i].first_lba > d->entries[i].last_lba)) {
      close(d->fd);
      return -2;
    }
  return 0;
}
static void close_disk(disk_ctx_t *d) {
  if (d->fd >= 0)
    close(d->fd);
}
static int write_gpt(disk_ctx_t *d) {
  size_t bytes = (size_t)d->h.entries_count * d->h.entry_size;
  d->h.entries_crc = crc32_bytes(d->entries, bytes);
  d->h.current_lba = 1;
  d->h.backup_lba = d->sectors - 1;
  d->h.entries_lba = 2;
  d->h.header_crc = 0;
  d->h.header_crc = crc32_bytes(&d->h, d->h.header_size);
  gpt_header_t backup = d->h;
  backup.current_lba = d->sectors - 1;
  backup.backup_lba = 1;
  backup.entries_lba =
      d->sectors - 1 - (bytes + d->sector_size - 1) / d->sector_size;
  backup.header_crc = 0;
  backup.header_crc = crc32_bytes(&backup, backup.header_size);
  if (pwrite(d->fd, d->entries, bytes,
             (off_t)(backup.entries_lba * d->sector_size)) != (ssize_t)bytes ||
      pwrite(d->fd, &backup, sizeof(backup),
             (off_t)(backup.current_lba * d->sector_size)) !=
          (ssize_t)sizeof(backup) ||
      fsync(d->fd) < 0)
    return -1;
  if (pwrite(d->fd, d->entries, bytes,
             (off_t)(d->h.entries_lba * d->sector_size)) != (ssize_t)bytes ||
      pwrite(d->fd, &d->h, sizeof(d->h), (off_t)d->sector_size) !=
          (ssize_t)sizeof(d->h) ||
      fsync(d->fd) < 0)
    return -1;
  return ioctl(d->fd, BLKRRPART, 0);
}
static int gpt_is_used(const gpt_entry_t *e) {
  static const uint8_t zero[16] = {0};
  return memcmp(e->type_guid, zero, 16) != 0;
}
static void make_guid(uint8_t out[16]) {
  int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (fd >= 0) {
    (void)read(fd, out, 16);
    close(fd);
  } else
    memset(out, 0x5a, 16);
  out[6] = (out[6] & 0x0f) | 0x40;
  out[8] = (out[8] & 0x3f) | 0x80;
}
static int make_partition_path(const char *disk, unsigned n, char *out,
                               size_t cap) {
  size_t len = strlen(disk);
  return snprintf(out, cap, "%s%s%u", disk,
                  (len && isdigit((unsigned char)disk[len - 1])) ? "p" : "",
                  n) >= (int)cap
             ? -1
             : 0;
}
static int sys_name(const char *dev, char *name, size_t cap) {
  const char *base = strrchr(dev, '/');
  base = base ? base + 1 : dev;
  if (!*base || strlen(base) >= cap)
    return -1;
  strcpy(name, base);
  return 0;
}
static int partition_number(const char *path) {
  char name[128], sys[PATH_MAX], buf[32];
  if (sys_name(path, name, sizeof(name)) < 0)
    return -1;
  snprintf(sys, sizeof(sys), "/sys/class/block/%s/partition", name);
  if (read_text(sys, buf, sizeof(buf)) < 0)
    return -1;
  char *end = NULL;
  long n = strtol(buf, &end, 10);
  return end && !*end && n > 0 && n <= GPT_ENTRY_COUNT ? (int)n : -1;
}
static int disk_for_partition(const char *partition, char *disk, size_t cap) {
  char name[128], link[PATH_MAX], resolved[PATH_MAX];
  if (sys_name(partition, name, sizeof(name)) < 0)
    return -1;
  snprintf(link, sizeof(link), "/sys/class/block/%s", name);
  if (!realpath(link, resolved))
    return -1;
  char *last = strrchr(resolved, '/');
  if (!last)
    return -1;
  *last = 0;
  last = strrchr(resolved, '/');
  if (!last)
    return -1;
  if (snprintf(disk, cap, "/dev/%s", last + 1) >= (int)cap)
    return -1;
  return 0;
}
int diskops_is_mounted(const char *partition) {
  FILE *f = fopen("/proc/self/mounts", "r");
  if (!f)
    return -1;
  char dev[256], mnt[256], type[64], line[1024];
  int found = 0;
  while (fgets(line, sizeof(line), f))
    if (sscanf(line, "%255s %255s %63s", dev, mnt, type) == 3 &&
        !strcmp(dev, partition)) {
      found = 1;
      break;
    }
  fclose(f);
  return found;
}
static int device_is_active_swap(const char *device) {
  FILE *f = fopen("/proc/swaps", "r");
  if (!f)
    return -1;
  char path[256], type[64], line[512];
  unsigned long long size, used;
  int found = 0;
  (void)fgets(line, sizeof(line), f);
  while (fgets(line, sizeof(line), f))
    if (sscanf(line, "%255s %63s %llu %llu", path, type, &size, &used) == 4 &&
        !strcmp(path, device)) {
      found = 1;
      break;
    }
  fclose(f);
  return found;
}
static int disk_has_mounted_partitions(const char *disk) {
  FILE *f = fopen("/proc/self/mounts", "r");
  if (!f)
    return -1;
  char src[256], mnt[256], type[64], line[1024];
  int found = 0;
  while (fgets(line, sizeof(line), f))
    if (sscanf(line, "%255s %255s %63s", src, mnt, type) == 3 &&
        !strncmp(src, "/dev/", 5)) {
      if (!strcmp(src, disk)) {
        found = 1;
        break;
      }
      char parent[PATH_MAX];
      if (disk_for_partition(src, parent, sizeof(parent)) == 0 &&
          !strcmp(parent, disk)) {
        found = 1;
        break;
      }
    }
  fclose(f);
  if (found)
    return 1;
  f = fopen("/proc/swaps", "r");
  if (!f)
    return -1;
  char swapline[512];
  unsigned long long size, used;
  (void)fgets(swapline, sizeof(swapline), f);
  while (fgets(swapline, sizeof(swapline), f))
    if (sscanf(swapline, "%255s %63s %llu %llu", src, type, &size, &used) ==
        4) {
      if (!strcmp(src, disk)) {
        found = 1;
        break;
      }
      char parent[PATH_MAX];
      if (disk_for_partition(src, parent, sizeof(parent)) == 0 &&
          !strcmp(parent, disk)) {
        found = 1;
        break;
      }
    }
  fclose(f);
  return found;
}
static int get_fs_info(const char *path, char *fs, size_t fcap, char *label,
                       size_t lcap) {
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return -1;
  uint8_t sb[1024];
  ssize_t n = pread(fd, sb, sizeof(sb), 1024);
  close(fd);
  if (n != (ssize_t)sizeof(sb))
    return -1;
  uint16_t magic;
  memcpy(&magic, sb + 56, 2);
  if (magic == 0xef53) {
    uint32_t incompat;
    memcpy(&incompat, sb + 96, 4);
    uint32_t compat;
    memcpy(&compat, sb + 92, 4);
    snprintf(fs, fcap,
             (incompat &
              (EXT3_FEATURE_INCOMPAT_EXTENTS | EXT4_FEATURE_INCOMPAT_64BIT))
                 ? "ext4"
             : (compat & EXT3_FEATURE_COMPAT_HAS_JOURNAL) ? "ext3"
                                                          : "ext2");
    size_t len = 16;
    if (len >= lcap)
      len = lcap - 1;
    memcpy(label, sb + 120, len);
    label[len] = 0;
    return 0;
  }
  if (!memcmp(sb + 82, "FAT", 3) || !memcmp(sb + 54, "FAT", 3)) {
    snprintf(fs, fcap, "vfat");
    snprintf(label, lcap, "-");
    return 0;
  }
  if (!memcmp(sb + 3, "NTFS    ", 8)) {
    snprintf(fs, fcap, "ntfs");
    snprintf(label, lcap, "-");
    return 0;
  }
  if (!memcmp(sb + 3, "EXFAT   ", 8)) {
    snprintf(fs, fcap, "exfat");
    snprintf(label, lcap, "-");
    return 0;
  }
  uint8_t btrfs[8];
  fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd >= 0) {
    n = pread(fd, btrfs, sizeof(btrfs), 65536 + 0x40);
    close(fd);
    if (n == 8 && !memcmp(btrfs, "_BHRfS_M", 8)) {
      snprintf(fs, fcap, "btrfs");
      snprintf(label, lcap, "-");
      return 0;
    }
  }
  if (!memcmp(sb + 3, "XFSB", 4)) {
    snprintf(fs, fcap, "xfs");
    snprintf(label, lcap, "-");
    return 0;
  }
  if (!memcmp(sb, "LUKS\xba\xbe", 6)) {
    snprintf(fs, fcap, "crypto_LUKS");
    snprintf(label, lcap, "-");
    return 0;
  }
  fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd >= 0) {
    uint64_t bytes;
    char swap[10];
    if (ioctl(fd, BLKGETSIZE64, &bytes) == 0 && bytes >= 10 &&
        pread(fd, swap, 10, (off_t)(bytes - 10)) == 10 &&
        !memcmp(swap, "SWAPSPACE2", 10)) {
      close(fd);
      snprintf(fs, fcap, "swap");
      snprintf(label, lcap, "-");
      return 0;
    }
    close(fd);
  }
  snprintf(fs, fcap, "-");
  snprintf(label, lcap, "-");
  return 0;
}
int diskops_list_disks(disk_t *out, int cap) {
  DIR *dir = opendir("/sys/block");
  if (!dir)
    return -1;
  int n = 0;
  struct dirent *e;
  while ((e = readdir(dir)) && n < cap) {
    const char *name = e->d_name;
    if (name[0] == '.' || !strncmp(name, "loop", 4) ||
        !strncmp(name, "ram", 3) || !strncmp(name, "zram", 4))
      continue;
    char path[PATH_MAX], num[64], model[96] = "";
    snprintf(path, sizeof(path), "/sys/block/%s/size", name);
    if (read_text(path, num, sizeof(num)) < 0)
      continue;
    unsigned long long sectors = strtoull(num, NULL, 10);
    if (!sectors)
      continue;
    snprintf(out[n].path, sizeof(out[n].path), "/dev/%s", name);
    double gib = (double)sectors * 512.0 / (1024.0 * 1024.0 * 1024.0);
    snprintf(out[n].size, sizeof(out[n].size), "%.1fG", gib);
    snprintf(path, sizeof(path), "/sys/block/%s/device/model", name);
    if (read_text(path, model, sizeof(model)) == 0)
      snprintf(out[n].model, sizeof(out[n].model), "%s", model);
    else
      snprintf(out[n].model, sizeof(out[n].model), "Linux block device");
    n++;
  }
  closedir(dir);
  return n;
}
int diskops_list_partitions(const char *disk, partition_t *out, int cap) {
  disk_ctx_t d;
  int rc = open_disk(disk, &d, 0);
  if (rc < 0) {
    int fd = open(disk, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
      return -1;
    uint8_t mbr[512];
    if (pread(fd, mbr, sizeof(mbr), 0) != (ssize_t)sizeof(mbr) ||
        mbr[510] != 0x55 || mbr[511] != 0xaa) {
      close(fd);
      return -1;
    }
    close(fd);
    int count = 0;
    for (int i = 0; i < 4 && count < cap; i++) {
      uint8_t *e = mbr + 446 + i * 16;
      if (!e[4])
        continue;
      uint32_t start, size;
      memcpy(&start, e + 8, 4);
      memcpy(&size, e + 12, 4);
      if (!size)
        continue;
      make_partition_path(disk, (unsigned)i + 1, out[count].path,
                          sizeof(out[count].path));
      snprintf(out[count].size, sizeof(out[count].size), "%llu",
               (unsigned long long)size * 512ULL);
      snprintf(out[count].type, sizeof(out[count].type), "part");
      char label[32];
      get_fs_info(out[count].path, out[count].fstype, sizeof(out[count].fstype),
                  label, sizeof(label));
      out[count].mountpoint[0] = 0;
      if (diskops_is_mounted(out[count].path) > 0)
        snprintf(out[count].mountpoint, sizeof(out[count].mountpoint),
                 "mounted");
      (void)start;
      count++;
    }
    return count;
  }
  int n = 0;
  for (unsigned i = 0; i < d.h.entries_count && n < cap; i++)
    if (gpt_is_used(&d.entries[i])) {
      if (make_partition_path(disk, i + 1, out[n].path, sizeof(out[n].path)) <
          0)
        continue;
      unsigned long long bytes =
          (d.entries[i].last_lba - d.entries[i].first_lba + 1) * d.sector_size;
      snprintf(out[n].size, sizeof(out[n].size), "%llu", bytes);
      snprintf(out[n].type, sizeof(out[n].type), "part");
      char label[32];
      get_fs_info(out[n].path, out[n].fstype, sizeof(out[n].fstype), label,
                  sizeof(label));
      out[n].mountpoint[0] = 0;
      if (diskops_is_mounted(out[n].path) > 0)
        snprintf(out[n].mountpoint, sizeof(out[n].mountpoint), "mounted");
      n++;
    }
  close_disk(&d);
  return n;
}
static int fill_entry(gpt_entry_t *e, const uint8_t *guid, uint64_t start,
                      uint64_t end, const char *label) {
  memcpy(e->type_guid, guid, 16);
  make_guid(e->unique_guid);
  e->first_lba = start;
  e->last_lba = end;
  for (size_t i = 0; i < 36 && label[i]; i++)
    e->name[i] = (uint16_t)(unsigned char)label[i];
  return 0;
}
int diskops_make_gpt(const char *disk, unsigned long long esp_mib,
                     partition_t *esp, partition_t *root) {
  if (disk_has_mounted_partitions(disk) != 0)
    return -1;
  disk_ctx_t d;
  memset(&d, 0, sizeof(d));
  d.fd = open(disk, O_RDWR | O_CLOEXEC);
  if (d.fd < 0)
    return -1;
  d.sector_size = sector_size(d.fd);
  if (ioctl(d.fd, BLKGETSIZE64, &d.bytes) < 0) {
    close_disk(&d);
    return -1;
  }
  d.sectors = d.bytes / d.sector_size;
  if (d.sectors < 100000) {
    close_disk(&d);
    return -1;
  }
  memset(&d.h, 0, sizeof(d.h));
  memcpy(d.h.signature, GPT_SIG, 8);
  d.h.revision = 0x00010000;
  d.h.header_size = sizeof(d.h);
  d.h.entries_count = GPT_ENTRY_COUNT;
  d.h.entry_size = GPT_ENTRY_SIZE;
  d.h.first_usable = 34;
  d.h.last_usable = d.sectors - 34;
  d.h.current_lba = 1;
  d.h.backup_lba = d.sectors - 1;
  d.h.entries_lba = 2;
  make_guid(d.h.disk_guid);
  unsigned long long esp_sectors =
      (esp_mib * 1024ULL * 1024ULL) / d.sector_size;
  uint64_t root_start = ((d.h.first_usable + 2047) / 2048) * 2048;
  uint64_t esp_start = root_start, esp_end = esp_start + esp_sectors - 1;
  uint64_t root_lba = ((esp_end + 1 + 2047) / 2048) * 2048;
  uint64_t root_end = d.h.last_usable;
  if (esp_mib < 128 || root_lba >= root_end) {
    close_disk(&d);
    return -1;
  }
  fill_entry(&d.entries[0], esp_guid, esp_start, esp_end, "TINOS_EFI");
  fill_entry(&d.entries[1], linux_guid, root_lba, root_end, "TINOS_ROOT");
  uint8_t mbr[512] = {0};
  mbr[446 + 4] = 0xee;
  mbr[446 + 8] = 1;
  uint64_t mbrsectors = d.bytes / 512 - 1;
  uint32_t mbrsz =
      mbrsectors > 0xffffffffU ? 0xffffffffU : (uint32_t)mbrsectors;
  memcpy(mbr + 446 + 12, &mbrsz, 4);
  mbr[510] = 0x55;
  mbr[511] = 0xaa;
  if (pwrite(d.fd, mbr, sizeof(mbr), 0) != (ssize_t)sizeof(mbr) ||
      write_gpt(&d) < 0) {
    close_disk(&d);
    return -1;
  }
  uint32_t sector = d.sector_size;
  close_disk(&d);
  sleep(1);
  if (make_partition_path(disk, 1, esp->path, sizeof(esp->path)) < 0 ||
      make_partition_path(disk, 2, root->path, sizeof(root->path)) < 0)
    return -1;
  snprintf(esp->size, sizeof(esp->size), "%llu", esp_mib * 1024ULL * 1024ULL);
  snprintf(root->size, sizeof(root->size), "%llu",
           (unsigned long long)((root_end - root_lba + 1) * sector));
  return 0;
}
int diskops_append_linux(const char *disk, unsigned long long size_mib) {
  if (!size_mib || size_mib > 1048576ULL)
    return -1;
  disk_ctx_t d;
  int rc = open_disk(disk, &d, 1);
  if (rc < 0)
    return -1;
  int slot = -1;
  uint64_t end = d.h.first_usable - 1;
  for (unsigned i = 0; i < d.h.entries_count; i++)
    if (gpt_is_used(&d.entries[i])) {
      if (d.entries[i].last_lba > end)
        end = d.entries[i].last_lba;
    } else if (slot < 0)
      slot = (int)i;
  uint64_t start = ((end + 1 + 2047) / 2048) * 2048;
  uint64_t sectors = (size_mib * 1024ULL * 1024ULL) / d.sector_size;
  if (slot < 0 || size_mib == 0 || start + sectors > d.h.last_usable) {
    close_disk(&d);
    return -1;
  }
  fill_entry(&d.entries[slot], linux_guid, start, start + sectors - 1,
             "TINOS_DATA");
  rc = write_gpt(&d);
  close_disk(&d);
  return rc;
}
int diskops_resize_empty(const char *partition, unsigned long long size_mib) {
  if (!size_mib || size_mib > 1048576ULL)
    return -1;
  char disk[PATH_MAX];
  if (disk_for_partition(partition, disk, sizeof(disk)) < 0)
    return -1;
  int number = partition_number(partition);
  if (number < 1)
    return -1;
  char fs[24], label[32];
  if (get_fs_info(partition, fs, sizeof(fs), label, sizeof(label)) < 0 ||
      strcmp(fs, "-"))
    return -2;
  int pfd = open(partition, O_RDONLY | O_CLOEXEC);
  if (pfd < 0)
    return -1;
  uint8_t probe[65536];
  ssize_t pn = pread(pfd, probe, sizeof(probe), 0);
  close(pfd);
  if (pn <= 0)
    return -1;
  for (ssize_t i = 0; i < pn; i++)
    if (probe[i])
      return -2;
  if (diskops_is_mounted(partition) != 0 ||
      device_is_active_swap(partition) != 0)
    return -1;
  disk_ctx_t d;
  int rc = open_disk(disk, &d, 1);
  if (rc < 0)
    return -1;
  int idx = number - 1;
  if ((uint32_t)idx >= d.h.entries_count || !gpt_is_used(&d.entries[idx])) {
    close_disk(&d);
    return -1;
  }
  uint64_t start = d.entries[idx].first_lba;
  uint64_t sectors = (size_mib * 1024ULL * 1024ULL) / d.sector_size;
  if (sectors < 2048 || sectors > UINT64_MAX - start) {
    close_disk(&d);
    return -1;
  }
  uint64_t end = start + sectors - 1;
  if (end > d.h.last_usable) {
    close_disk(&d);
    return -1;
  }
  for (unsigned i = 0; i < d.h.entries_count; i++)
    if ((int)i != idx && gpt_is_used(&d.entries[i]) &&
        start <= d.entries[i].last_lba && end >= d.entries[i].first_lba) {
      close_disk(&d);
      return -1;
    }
  d.entries[idx].last_lba = end;
  rc = write_gpt(&d);
  close_disk(&d);
  return rc;
}
int diskops_format_ext4(const char *partition, const char *label) {
  if (diskops_is_mounted(partition) != 0 ||
      device_is_active_swap(partition) != 0 || !label || !*label ||
      strlen(label) > 16)
    return -1;
  for (const unsigned char *p = (const unsigned char *)label; *p; p++)
    if (!isalnum(*p) && *p != '_' && *p != '-' && *p != '.')
      return -1;
  struct ext2_super_block param;
  memset(&param, 0, sizeof(param));
  param.s_log_block_size = 2;
  param.s_log_cluster_size = 2;
  param.s_blocks_per_group = 32768;
  param.s_clusters_per_group = 32768;
  param.s_inodes_per_group = 8192;
  param.s_inode_size = 256;
  int fd = open(partition, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return -1;
  uint64_t bytes = 0;
  int ok = ioctl(fd, BLKGETSIZE64, &bytes) == 0;
  close(fd);
  if (!ok || bytes / 4096 < 1024 || bytes / 4096 > 0xffffffffULL)
    return -1;
  ext2fs_blocks_count_set(&param, bytes / 4096);
  param.s_feature_compat =
      EXT2_FEATURE_COMPAT_EXT_ATTR | EXT2_FEATURE_COMPAT_DIR_INDEX;
  param.s_feature_incompat =
      EXT2_FEATURE_INCOMPAT_FILETYPE | EXT3_FEATURE_INCOMPAT_EXTENTS;
  param.s_feature_ro_compat =
      EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER | EXT2_FEATURE_RO_COMPAT_LARGE_FILE;
  snprintf((char *)param.s_volume_name, sizeof(param.s_volume_name), "%s",
           label);
  ext2_filsys fs = NULL;
  errcode_t err = ext2fs_initialize(partition, 0, &param, unix_io_manager, &fs);
  if (err)
    return -1;
  err = ext2fs_mkdir(fs, EXT2_ROOT_INO, EXT2_ROOT_INO, 0);
  if (!err)
    err = ext2fs_mkdir(fs, EXT2_ROOT_INO, 0, "lost+found");
  if (!err)
    err = ext2fs_close(fs);
  else
    ext2fs_close_free(&fs);
  return err ? -1 : 0;
}
int diskops_uuid(const char *partition, char *out, size_t cap) {
  if (cap < 37)
    return -1;
  int fd = open(partition, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return -1;
  uint8_t uuid[16];
  ssize_t n = pread(fd, uuid, sizeof(uuid), 1024 + 104);
  close(fd);
  if (n != (ssize_t)sizeof(uuid))
    return -1;
  snprintf(
      out, cap,
      "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
      uuid[0], uuid[1], uuid[2], uuid[3], uuid[4], uuid[5], uuid[6], uuid[7],
      uuid[8], uuid[9], uuid[10], uuid[11], uuid[12], uuid[13], uuid[14],
      uuid[15]);
  return 0;
}
int diskops_format_fat32(const char *partition, const char *label) {
  if (diskops_is_mounted(partition) != 0 ||
      device_is_active_swap(partition) != 0 || !label || strlen(label) > 11)
    return -1;
  for (const unsigned char *p = (const unsigned char *)label; *p; p++)
    if (!isalnum(*p) && *p != '_' && *p != '-')
      return -1;
  int fd = open(partition, O_RDWR | O_CLOEXEC);
  if (fd < 0)
    return -1;
  uint32_t bps = sector_size(fd);
  uint64_t bytes = 0;
  if (ioctl(fd, BLKGETSIZE64, &bytes) < 0 || bytes / bps < 70000 ||
      bytes / bps > UINT32_MAX) {
    close(fd);
    return -1;
  }
  uint32_t total = (uint32_t)(bytes / bps), spc = 1, reserved = 32, fats = 2,
           fatsecs = 0;
  uint64_t clusters = 0;
  for (int tries = 0; tries < 8; tries++) {
    fatsecs = 1;
    for (int j = 0; j < 8; j++) {
      uint64_t data = total - reserved - (uint64_t)fats * fatsecs;
      clusters = data / spc;
      uint32_t need = (uint32_t)(((clusters + 2) * 4 + bps - 1) / bps);
      if (need == fatsecs) {
        break;
      }
      fatsecs = need;
    }
    if (clusters >= 65525) {
      break;
    }
    spc *= 2;
  }
  if (clusters < 65525 || spc > 128) {
    close(fd);
    return -1;
  }
  uint8_t boot[4096] = {0};
  boot[0] = 0xeb;
  boot[1] = 0x58;
  boot[2] = 0x90;
  memcpy(boot + 3, "TINOS   ", 8);
  memcpy(boot + 11, &bps, 2);
  boot[13] = (uint8_t)spc;
  uint16_t rsv = (uint16_t)reserved;
  memcpy(boot + 14, &rsv, 2);
  boot[16] = (uint8_t)fats;
  boot[21] = 0xf8;
  boot[24] = 63;
  boot[26] = 255;
  uint32_t tot = total;
  memcpy(boot + 32, &tot, 4);
  memcpy(boot + 36, &fatsecs, 4);
  uint32_t root = 2;
  memcpy(boot + 44, &root, 4);
  uint16_t fsinfo = 1, backup = 6;
  memcpy(boot + 48, &fsinfo, 2);
  memcpy(boot + 50, &backup, 2);
  boot[64] = 0x80;
  boot[66] = 0x29;
  uint32_t serial = (uint32_t)getpid() ^ (uint32_t)bytes;
  memcpy(boot + 67, &serial, 4);
  memset(boot + 71, ' ', 11);
  memcpy(boot + 71, label, strlen(label));
  memcpy(boot + 82, "FAT32   ", 8);
  boot[510] = 0x55;
  boot[511] = 0xaa;
  uint8_t info[4096] = {0};
  uint32_t sig = 0x41615252, fsig = 0x61417272,
           freec = (uint32_t)(clusters - 1), next = 3;
  memcpy(info, &sig, 4);
  memcpy(info + 484, &fsig, 4);
  memcpy(info + 488, &freec, 4);
  memcpy(info + 492, &next, 4);
  info[510] = 0x55;
  info[511] = 0xaa;
  int ok = pwrite(fd, boot, bps, 0) == (ssize_t)bps &&
           pwrite(fd, info, bps, bps) == (ssize_t)bps &&
           pwrite(fd, boot, bps, (off_t)backup * bps) == (ssize_t)bps &&
           pwrite(fd, info, bps, (off_t)(backup + 1) * bps) == (ssize_t)bps;
  uint8_t *fat = calloc(1, (size_t)fatsecs * bps);
  if (!fat) {
    close(fd);
    return -1;
  }
  uint32_t reserved_entries[3] = {0x0ffffff8, 0xffffffff, 0x0fffffff};
  memcpy(fat, reserved_entries, sizeof(reserved_entries));
  off_t fat_at = (off_t)reserved * bps;
  for (uint32_t i = 0; i < fats && ok; i++)
    ok = pwrite(fd, fat, (size_t)fatsecs * bps,
                fat_at + (off_t)i * fatsecs * bps) ==
         (ssize_t)((size_t)fatsecs * bps);
  free(fat);
  uint8_t rootdir[4096] = {0};
  off_t root_at = (off_t)(reserved + (uint64_t)fats * fatsecs) * bps;
  if (ok)
    ok = pwrite(fd, rootdir, (size_t)spc * bps, root_at) ==
         (ssize_t)((size_t)spc * bps);
  if (ok)
    ok = fsync(fd) == 0;
  close(fd);
  return ok ? 0 : -1;
}
