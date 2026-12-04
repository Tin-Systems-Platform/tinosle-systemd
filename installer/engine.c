#define _GNU_SOURCE
#include "engine.h"
#include "diskops.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
static const char *logfile = "/var/log/tinos-installer.log";
const char *engine_log_path(void) { return logfile; }
static void logmsg(const char *s) {
  FILE *f = fopen(logfile, "a");
  if (f) {
    fprintf(f, "%s\n", s);
    fclose(f);
  }
}
int engine_disks(disk_t *out, int cap) { return diskops_list_disks(out, cap); }
int engine_partitions(const char *disk, partition_t *out, int cap) {
  return diskops_list_partitions(disk, out, cap);
}
int engine_create_partition(const char *disk, unsigned long long mib) {
  int rc = diskops_append_linux(disk, mib);
  logmsg(rc ? "ERROR: custom partition creation failed"
            : "Linux partition created");
  return rc;
}
int engine_resize_partition(const char *partition, unsigned long long mib) {
  int rc = diskops_resize_empty(partition, mib);
  logmsg(rc ? "ERROR: custom resize refused or failed"
            : "Unformatted partition resized");
  return rc;
}
int engine_format_ext4(const char *partition, const char *label) {
  int rc = diskops_format_ext4(partition, label);
  logmsg(rc ? "ERROR: in-process EXT4 format failed"
            : "EXT4 filesystem created");
  return rc;
}
static int mkdir_parents(const char *path, mode_t mode) {
  char tmp[PATH_MAX];
  if (strlen(path) >= sizeof(tmp))
    return -1;
  strcpy(tmp, path);
  for (char *p = tmp + 1; *p; p++)
    if (*p == '/') {
      *p = 0;
      if (mkdir(tmp, mode) < 0 && errno != EEXIST)
        return -1;
      *p = '/';
    }
  if (mkdir(tmp, mode) < 0 && errno != EEXIST)
    return -1;
  return 0;
}
static int copy_file(const char *src, const char *dst) {
  int in = open(src, O_RDONLY | O_CLOEXEC);
  if (in < 0)
    return -1;
  int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (out < 0) {
    close(in);
    return -1;
  }
  char buf[65536];
  int ok = 1;
  ssize_t n;
  while ((n = read(in, buf, sizeof(buf))) > 0) {
    ssize_t off = 0;
    while (off < n) {
      ssize_t w = write(out, buf + off, (size_t)(n - off));
      if (w < 0 && errno == EINTR)
        continue;
      if (w <= 0) {
        ok = 0;
        break;
      }
      off += w;
    }
    if (!ok)
      break;
  }
  if (n < 0)
    ok = 0;
  if (fsync(out) < 0)
    ok = 0;
  close(in);
  close(out);
  return ok ? 0 : -1;
}
static unsigned long long tar_octal(const char *s, size_t n) {
  char b[32];
  if (n >= sizeof(b))
    return 0;
  memcpy(b, s, n);
  b[n] = 0;
  return strtoull(b, NULL, 8);
}
static int safe_tar_name(char *name) {
  if (!*name || name[0] == '/')
    return 0;
  for (char *p = name; *p;) {
    while (*p == '/')
      p++;
    char *start = p;
    while (*p && *p != '/')
      p++;
    if ((p - start) == 2 && start[0] == '.' && start[1] == '.')
      return 0;
  }
  return 1;
}
static int extract_tar(const char *archive, const char *target) {
  int fd = open(archive, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return -1;
  uint8_t block[512];
  int rc = 0;
  char pending_name[PATH_MAX] = {0}, pending_link[PATH_MAX] = {0};
  for (;;) {
    ssize_t n = read(fd, block, 512);
    if (n == 0)
      break;
    if (n != 512) {
      rc = -1;
      break;
    }
    int zero = 1;
    for (int i = 0; i < 512; i++)
      if (block[i]) {
        zero = 0;
        break;
      }
    if (zero)
      break;
    unsigned long long recorded = tar_octal((char *)block + 148, 8);
    unsigned long sum = 0;
    for (int i = 0; i < 512; i++)
      sum += (i >= 148 && i < 156) ? ' ' : block[i];
    if (recorded && sum != recorded) {
      rc = -1;
      break;
    }
    char name[PATH_MAX] = {0}, prefix[156] = {0}, link[PATH_MAX] = {0};
    memcpy(name, block, 100);
    memcpy(prefix, block + 345, 155);
    memcpy(link, block + 157, 100);
    if (prefix[0]) {
      char joined[PATH_MAX];
      if (snprintf(joined, sizeof(joined), "%s/%s", prefix, name) >=
          (int)sizeof(joined)) {
        rc = -1;
        break;
      }
      snprintf(name, sizeof(name), "%s", joined);
    }
    unsigned long long size = tar_octal((char *)block + 124, 12);
    mode_t mode = (mode_t)tar_octal((char *)block + 100, 8);
    char type = (char)block[156];
    if (type == 'L' || type == 'K') {
      if (size >= PATH_MAX) {
        rc = -1;
        break;
      }
      char *dest = type == 'L' ? pending_name : pending_link;
      size_t used = 0;
      while (used < size) {
        size_t want = size - used > 512 ? 512 : (size_t)(size - used);
        if (read(fd, block, want) != (ssize_t)want) {
          rc = -1;
          break;
        }
        memcpy(dest + used, block, want);
        used += want;
      }
      if (rc)
        break;
      dest[used] = 0;
      size_t pad = (512 - (size % 512)) % 512;
      if (pad && read(fd, block, pad) != (ssize_t)pad) {
        rc = -1;
        break;
      }
      continue;
    }
    if (pending_name[0]) {
      snprintf(name, sizeof(name), "%s", pending_name);
      pending_name[0] = 0;
    }
    if (pending_link[0]) {
      snprintf(link, sizeof(link), "%s", pending_link);
      pending_link[0] = 0;
    }
    while (name[0] == '.' && name[1] == '/')
      memmove(name, name + 2, strlen(name + 2) + 1);
    if (!*name || !strcmp(name, ".")) {
      unsigned long long skip = (size + 511) / 512;
      while (skip--) {
        if (read(fd, block, 512) != 512) {
          rc = -1;
          break;
        }
      }
      if (rc)
        break;
      continue;
    }
    if (!safe_tar_name(name)) {
      rc = -1;
      break;
    }
    char path[PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/%s", target, name) >=
        (int)sizeof(path)) {
      rc = -1;
      break;
    }
    if (type == '5') {
      if (mkdir_parents(path, 0755) < 0) {
        rc = -1;
        break;
      }
      unsigned long long skip = (size + 511) / 512;
      while (skip--) {
        if (read(fd, block, 512) != 512) {
          rc = -1;
          break;
        }
      }
      if (rc)
        break;
      continue;
    }
    char parent[PATH_MAX];
    snprintf(parent, sizeof(parent), "%s", path);
    char *slash = strrchr(parent, '/');
    if (slash) {
      *slash = 0;
      if (mkdir_parents(parent, 0755) < 0) {
        rc = -1;
        break;
      }
    }
    if (type == 0 || type == '0') {
      int out = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
                     mode ? mode : 0644);
      if (out < 0) {
        rc = -1;
        break;
      }
      unsigned long long left = size;
      while (left) {
        size_t want = left > sizeof(block) ? sizeof(block) : (size_t)left;
        ssize_t got = read(fd, block, want);
        if (got <= 0) {
          rc = -1;
          break;
        }
        ssize_t off = 0;
        while (off < got) {
          ssize_t w = write(out, block + off, (size_t)(got - off));
          if (w < 0 && errno == EINTR)
            continue;
          if (w <= 0) {
            rc = -1;
            break;
          }
          off += w;
        }
        left -= (unsigned long long)got;
        if (rc)
          break;
      }
      if (!rc && fchmod(out, mode & 07777) < 0)
        rc = -1;
      close(out);
      if (rc)
        break;
      size_t pad = (512 - (size % 512)) % 512;
      if (pad && read(fd, block, pad) != (ssize_t)pad) {
        rc = -1;
        break;
      }
    } else if (type == '2') {
      if (symlink(link, path) < 0 && errno != EEXIST) {
        rc = -1;
        break;
      }
    } else if (type == '1') {
      char from[PATH_MAX];
      while (link[0] == '.' && link[1] == '/')
        memmove(link, link + 2, strlen(link + 2) + 1);
      if (!safe_tar_name(link) ||
          snprintf(from, sizeof(from), "%s/%s", target, link) >=
              (int)sizeof(from) ||
          linkat(AT_FDCWD, from, AT_FDCWD, path, 0) < 0) {
        rc = -1;
        break;
      }
    }
    if (type != '0' && type != 0) {
      unsigned long long skip = (size + 511) / 512;
      while (skip--) {
        if (read(fd, block, 512) != 512) {
          rc = -1;
          break;
        }
      }
      if (rc)
        break;
    }
  }
  close(fd);
  return rc;
}
static int write_config(const char *path, const char *text) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0)
    return -1;
  size_t len = strlen(text), off = 0;
  while (off < len) {
    ssize_t n = write(fd, text + off, len - off);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0) {
      close(fd);
      return -1;
    }
    off += (size_t)n;
  }
  int rc = fsync(fd);
  close(fd);
  return rc;
}
static void cleanup(const char *target, const char *esp, int root_mounted,
                    int esp_mounted) {
  if (esp_mounted)
    umount2(esp, 0);
  if (root_mounted)
    umount2(target, 0);
}
int engine_install(const char *disk, const char *source, const char *efi_file,
                   const char *kernel, const char *initramfs) {
  (void)initramfs;
  if (geteuid() != 0) {
    logmsg("ERROR: installer requires root");
    return 1;
  }
  if (access(source, R_OK) || access(efi_file, R_OK) || access(kernel, R_OK)) {
    if (mkdir_parents("/run/install-media", 0755) == 0)
      (void)mount("/dev/sr0", "/run/install-media", "iso9660", MS_RDONLY, NULL);
    source = "/run/install-media/install/tinos-rootfs.tar";
    efi_file = "/run/install-media/install/BOOTX64.EFI";
    kernel = "/run/install-media/install/vmlinuz";
  }
  if (access(source, R_OK) || access(efi_file, R_OK) || access(kernel, R_OK)) {
    logmsg("ERROR: installation media payload unavailable");
    return 2;
  }
  partition_t esp = {0}, root = {0};
  puts("  [1/5] Creating GPT partitions with the built-in partition engine...");
  logmsg("Creating GPT partition layout");
  if (diskops_make_gpt(disk, 512, &esp, &root) < 0) {
    logmsg("ERROR: could not write GPT partition table");
    return 3;
  }
  puts("  [2/5] Formatting EFI FAT32 and root EXT4 in process...");
  logmsg("Formatting EFI and root filesystems in process");
  if (diskops_format_fat32(esp.path, "TINOS_EFI") < 0 ||
      diskops_format_ext4(root.path, "TINOS") < 0) {
    logmsg("ERROR: in-process filesystem format failed");
    return 4;
  }
  const char *target = "/mnt/tinos-installer";
  if (mkdir_parents(target, 0755) < 0)
    return 5;
  if (mount(root.path, target, "ext4", 0, NULL) < 0) {
    logmsg("ERROR: could not mount target root");
    return 6;
  }
  int root_mounted = 1, esp_mounted = 0, rc = 0;
  char efi_dir[PATH_MAX];
  snprintf(efi_dir, sizeof(efi_dir), "%s/boot/efi", target);
  puts("  [3/5] Mounting root and extracting the separate rootfs archive...");
  logmsg("Extracting installation rootfs archive");
  if (extract_tar(source, target) < 0) {
    logmsg("ERROR: rootfs extraction failed");
    rc = 7;
    goto done;
  }
  if (mkdir_parents(efi_dir, 0755) < 0 ||
      mount(esp.path, efi_dir, "vfat", 0, "utf8,umask=0077") < 0) {
    logmsg("ERROR: could not mount EFI partition");
    rc = 8;
    goto done;
  }
  esp_mounted = 1;
  char bootdir[PATH_MAX], efi_boot[PATH_MAX], dest[PATH_MAX];
  snprintf(bootdir, sizeof(bootdir), "%s/boot", target);
  snprintf(efi_boot, sizeof(efi_boot), "%s/EFI/BOOT", efi_dir);
  if (mkdir_parents(bootdir, 0755) < 0 || mkdir_parents(efi_boot, 0755) < 0) {
    rc = 9;
    goto done;
  }
  puts("  [4/5] Copying Limine EFI and kernel files...");
  snprintf(dest, sizeof(dest), "%s/EFI/BOOT/BOOTX64.EFI", efi_dir);
  if (copy_file(efi_file, dest) < 0) {
    rc = 10;
    goto done;
  }
  snprintf(dest, sizeof(dest), "%s/vmlinuz", bootdir);
  if (copy_file(kernel, dest) < 0) {
    rc = 11;
    goto done;
  }
  char esp_boot[PATH_MAX];
  snprintf(esp_boot, sizeof(esp_boot), "%s/boot", efi_dir);
  if (mkdir_parents(esp_boot, 0755) < 0) {
    rc = 12;
    goto done;
  }
  snprintf(dest, sizeof(dest), "%s/vmlinuz", esp_boot);
  if (copy_file(kernel, dest) < 0) {
    rc = 13;
    goto done;
  }
  char uuid[64], conf[512], path[PATH_MAX];
  if (diskops_uuid(root.path, uuid, sizeof(uuid)) < 0) {
    rc = 14;
    goto done;
  }
  snprintf(conf, sizeof(conf),
           "timeout: 5\n/Tinos Linux\n    protocol: linux\n    path: "
           "boot():/boot/vmlinuz\n    cmdline: root=UUID=%s rootwait ro "
           "init=/sbin/init loglevel=3\n    textmode: yes\n",
           uuid);
  puts("  [5/5] Writing Limine configuration...");
  snprintf(path, sizeof(path), "%s/limine.conf", efi_dir);
  if (write_config(path, conf) < 0) {
    rc = 15;
    goto done;
  }
  snprintf(path, sizeof(path), "%s/EFI/BOOT/limine.conf", efi_dir);
  if (write_config(path, conf) < 0) {
    rc = 16;
    goto done;
  }
  snprintf(path, sizeof(path), "%s/limine.conf", target);
  if (write_config(path, conf) < 0) {
    rc = 17;
    goto done;
  }
  logmsg("Installation completed successfully");
done:
  cleanup(target, efi_dir, root_mounted, esp_mounted);
  if (rc)
    logmsg("ERROR: install failed; target may be incomplete");
  return rc;
}
