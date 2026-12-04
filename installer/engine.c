#define _GNU_SOURCE
#include "engine.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *logfile = "/var/log/tinos-installer.log";
const char *engine_log_path(void) { return logfile; }

static void logmsg(const char *s) {
    FILE *f = fopen(logfile, "a");
    if (f) { fprintf(f, "%s\n", s); fclose(f); }
}

int engine_has(const char *program) {
    char *path = getenv("PATH");
    if (!path) path = "/usr/sbin:/usr/bin:/sbin:/bin";
    char copy[4096]; snprintf(copy, sizeof(copy), "%s", path);
    for (char *save = NULL, *d = strtok_r(copy, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
        char p[PATH_MAX]; snprintf(p, sizeof(p), "%s/%s", d, program);
        if (access(p, X_OK) == 0) return 1;
    }
    return 0;
}

int engine_disks(disk_t *out, int cap) {
    FILE *p = popen("lsblk -dn -o PATH,SIZE,TYPE,MODEL", "r");
    if (!p) return -1;
    int n = 0; char line[512];
    while (n < cap && fgets(line, sizeof(line), p)) {
        char path[128], size[32], model[96] = "", type[24];
        if (sscanf(line, "%127s %31s %23s %95[^\n]", path, size, type, model) < 3) continue;
        if (strcmp(type, "disk") || strncmp(path, "/dev/", 5) != 0) continue;
        snprintf(out[n].path, sizeof(out[n].path), "%s", path);
        snprintf(out[n].size, sizeof(out[n].size), "%s", size);
        snprintf(out[n].model, sizeof(out[n].model), "%s", model);
        n++;
    }
    int status = pclose(p);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? n : -1;
}

static int run(char *const argv[], const char *input) {
    char msg[512] = "RUN";
    for (int i = 0; argv[i] && strlen(msg) < sizeof(msg) - 140; i++) {
        strncat(msg, " ", sizeof(msg) - strlen(msg) - 1);
        strncat(msg, argv[i], sizeof(msg) - strlen(msg) - 1);
    }
    logmsg(msg);
    int fd[2];
    if (input && pipe(fd) < 0) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (input) { close(fd[1]); dup2(fd[0], STDIN_FILENO); close(fd[0]); }
        execvp(argv[0], argv);
        _exit(127);
    }
    if (input) { close(fd[0]); size_t len = strlen(input); (void)write(fd[1], input, len); close(fd[1]); }
    int status = 0; pid_t waited;
    do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
    if (waited < 0) { logmsg("ERROR: could not wait for command"); return -1; }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        snprintf(msg, sizeof(msg), "ERROR: command failed: %s (status %d)", argv[0], WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        logmsg(msg); return -1;
    }
    return 0;
}

static int write_file(const char *path, const char *data) {
    FILE *f = fopen(path, "w"); if (!f) return -1;
    int ok = fputs(data, f) >= 0;
    if (fclose(f) != 0) ok = 0;
    return ok ? 0 : -1;
}

static void cleanup(const char *target, int mounted) {
    if (mounted) {
        char efi[PATH_MAX]; snprintf(efi, sizeof(efi), "%s/boot/efi", target);
        char *u[] = {"umount", efi, NULL}; run(u, NULL);
        char *r[] = {"umount", (char *)target, NULL}; run(r, NULL);
    }
}

int engine_install(const char *disk, const char *source, const char *efi_file,
                   const char *kernel, const char *initramfs) {
    if (geteuid() != 0) { logmsg("ERROR: installer requires root"); return 1; }
    const char *tools[] = {"sfdisk", "mkfs.ext4", "mkfs.vfat", "mount", "umount", "tar", "cp", "mkdir", "blkid", "lsblk", NULL};
    for (int i = 0; tools[i]; i++) if (!engine_has(tools[i])) {
        char msg[256]; snprintf(msg, sizeof(msg), "ERROR: required utility missing: %s", tools[i]); logmsg(msg); return 2;
    }
    if (access(source, R_OK) || access(efi_file, R_OK) || access(kernel, R_OK)) {
        /* The live system boots from the ISO initramfs. Mount its separate
           install payload so this never mistakes the running root for target. */
        char *md[] = {"mkdir", "-p", "/run/install-media", NULL};
        char *m1[] = {"mount", "-o", "ro", "/dev/sr0", "/run/install-media", NULL};
        if (run(md, NULL) == 0) (void)run(m1, NULL);
        source = "/run/install-media/install/tinos-rootfs.tar";
        efi_file = "/run/install-media/install/BOOTX64.EFI";
        kernel = "/run/install-media/install/vmlinuz";
    }
    if (access(source, R_OK) || access(efi_file, R_OK) || access(kernel, R_OK)) {
        logmsg("ERROR: installation media payload is unavailable"); return 3;
    }
    char *parts[] = {"sfdisk", "--wipe", "always", "--wipe-partitions", "always", (char *)disk, NULL};
    puts("  [1/5] Writing GPT partition table...");
    if (run(parts, "label: gpt\n,512M,U\n,,L\n") < 0) return 4;
    /* sfdisk rereads the partition table after writing it. */
    char esp[PATH_MAX], rootdev[PATH_MAX];
    size_t dl = strlen(disk);
    snprintf(esp, sizeof(esp), "%s%s1", disk, (dl && disk[dl-1] >= '0' && disk[dl-1] <= '9') ? "p" : "");
    snprintf(rootdev, sizeof(rootdev), "%s%s2", disk, (dl && disk[dl-1] >= '0' && disk[dl-1] <= '9') ? "p" : "");
    char *mkesp[] = {"mkfs.vfat", "-F", "32", "-n", "TINOS_EFI", esp, NULL};
    char *mkroot[] = {"mkfs.ext4", "-F", "-L", "TINOS", rootdev, NULL};
    puts("  [2/5] Formatting EFI and ext4 partitions...");
    if (run(mkesp, NULL) < 0 || run(mkroot, NULL) < 0) return 6;
    const char *target = "/mnt/tinos-installer";
    char *mkdirv[] = {"mkdir", "-p", (char *)target, NULL}; if (run(mkdirv, NULL) < 0) return 7;
    char *mountv[] = {"mount", rootdev, (char *)target, NULL}; if (run(mountv, NULL) < 0) return 8;
    int mounted = 1, rc = 0;
    puts("  [3/5] Mounting target and unpacking Tinos Linux...");
    char *tarv[] = {"tar", "-xpf", (char *)source, "-C", (char *)target, NULL};
    if (run(tarv, NULL) < 0) { rc = 9; goto done; }
    char efi_dir[PATH_MAX], efi_dest[PATH_MAX], bootdir[PATH_MAX], kernel_dest[PATH_MAX];
    snprintf(efi_dir, sizeof(efi_dir), "%s/boot/efi", target);
    char *md[] = {"mkdir", "-p", efi_dir, NULL}; if (run(md, NULL) < 0) { rc=10; goto done; }
    char *me[] = {"mount", esp, efi_dir, NULL}; if (run(me, NULL) < 0) { rc=11; goto done; }
    puts("  [4/5] Installing Limine and boot files on the EFI partition...");
    snprintf(efi_dest, sizeof(efi_dest), "%s/EFI/BOOT", efi_dir);
    snprintf(bootdir, sizeof(bootdir), "%s/boot", target);
    char *dirs[] = {"mkdir", "-p", efi_dest, bootdir, NULL}; if (run(dirs, NULL) < 0) { rc=12; goto done; }
    snprintf(efi_dest, sizeof(efi_dest), "%s/EFI/BOOT/BOOTX64.EFI", efi_dir);
    char *ce[] = {"cp", (char *)efi_file, efi_dest, NULL}; if (run(ce, NULL) < 0) { rc=13; goto done; }
    snprintf(kernel_dest, sizeof(kernel_dest), "%s/vmlinuz", bootdir);
    char *ck[] = {"cp", (char *)kernel, kernel_dest, NULL}; if (run(ck, NULL) < 0) { rc=14; goto done; }
    (void)initramfs; /* Installed systems boot directly from their ext4 root. */
    char efi_boot_dir[PATH_MAX];
    snprintf(efi_boot_dir, sizeof(efi_boot_dir), "%s/boot", efi_dir);
    char *eb[] = {"mkdir", "-p", efi_boot_dir, NULL}; if (run(eb, NULL) < 0) { rc=15; goto done; }
    char efi_kernel[PATH_MAX]; snprintf(efi_kernel, sizeof(efi_kernel), "%s/vmlinuz", efi_boot_dir);
    char *ek[] = {"cp", (char *)kernel, efi_kernel, NULL}; if (run(ek, NULL) < 0) { rc=15; goto done; }
    char uuid[128] = ""; char cmd[PATH_MAX + 64];
    snprintf(cmd, sizeof(cmd), "blkid -s UUID -o value %s", rootdev);
    FILE *bf = popen(cmd, "r"); if (bf) { (void)fgets(uuid, sizeof(uuid), bf); pclose(bf); }
    uuid[strcspn(uuid, "\r\n")] = 0;
    char conf[1024];
    snprintf(conf, sizeof(conf), "timeout: 5\n/Tinos Linux\n    protocol: linux\n    path: boot():/boot/vmlinuz\n    cmdline: root=UUID=%s rootwait ro init=/sbin/init loglevel=3\n    textmode: yes\n", uuid);
    char confpath[PATH_MAX]; snprintf(confpath, sizeof(confpath), "%s/EFI/BOOT/limine.conf", efi_dir);
    if (!*uuid || write_file(confpath, conf) < 0) { rc=16; goto done; }
    snprintf(confpath, sizeof(confpath), "%s/limine.conf", target);
    if (write_file(confpath, conf) < 0) { rc=17; goto done; }
    snprintf(confpath, sizeof(confpath), "%s/limine.conf", efi_dir);
    if (write_file(confpath, conf) < 0) { rc=18; goto done; }
    puts("  [5/5] Writing Limine configuration...");
    logmsg("Installation completed successfully");
done:
    cleanup(target, mounted);
    if (rc) logmsg("ERROR: installation stopped; target may be incomplete, see installer log");
    return rc;
}
