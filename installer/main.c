#define _GNU_SOURCE
#include "engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <termios.h>

#define BLUE "\033[44;37m"
#define NORMAL "\033[0m"
#define BOLD "\033[1m"

static void clear(void) { fputs("\033[44;37m\033[2J\033[H", stdout); }
static void pause_key(void) { fputs("\nPress Enter to continue...", stdout); fflush(stdout); while (getchar() != '\n' && !feof(stdin)) {} }
static int select_menu(const char *const *items, int count) {
    struct termios oldt, newt; int raw=tcgetattr(STDIN_FILENO,&oldt)==0, cur=0, done=0;
    if (raw) { newt=oldt; newt.c_lflag &= (tcflag_t)~(ICANON|ECHO); newt.c_cc[VMIN]=1; newt.c_cc[VTIME]=0; tcsetattr(STDIN_FILENO,TCSANOW,&newt); }
    while (!done) {
        for (int i=0;i<count;i++) printf("  %s %s\n",i==cur?">":" ",items[i]);
        int c=getchar();
        if (c==27) { int b=getchar(); if (b=='[') { int d=getchar(); if (d=='A'&&cur>0) cur--; else if (d=='B'&&cur<count-1) cur++; } }
        else if ((c=='k'||c=='K')&&cur>0) cur--;
        else if ((c=='j'||c=='J')&&cur<count-1) cur++;
        else if (c=='\n'||c=='\r') done=1;
        else if (c=='q'||c=='Q') { cur=-1; done=1; }
        if (!done) printf("\033[%dA\033[J",count);
    }
    if (raw) tcsetattr(STDIN_FILENO,TCSANOW,&oldt);
    return cur;
}
static void frame(const char *title) {
    clear(); printf("\033[47;30m+------------------------------------------------------------------------------+\n| %-76s |\n+------------------------------------------------------------------------------+\n" BLUE, title);
}
static int ask(const char *prompt, char *out, size_t cap) {
    printf("\n%s", prompt); fflush(stdout);
    if (!fgets(out, (int)cap, stdin)) return 0;
    out[strcspn(out, "\r\n")] = 0; return 1;
}
static void show_layout(const char *disk) {
    pid_t p = fork();
    if (p == 0) { execlp("lsblk", "lsblk", "-lnpo", "NAME,SIZE,FSTYPE,TYPE,MOUNTPOINT", disk, (char *)NULL); _exit(127); }
    if (p > 0) { int status; while (waitpid(p, &status, 0) < 0) {} }
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (geteuid() != 0) { fprintf(stderr, "Tinos Installer must be started as root.\n"); return 1; }
    for (;;) {
        frame("TINOS LINUX SYSTEM INSTALLER  0.1");
        puts("\n  Welcome to Tinos Linux. This installer uses a classic text interface.\n");
        const char *menu[]={"Install Tinos Linux","View detected disks and partitions","Exit"};
        int choice=select_menu(menu,3);
        if (choice<0||choice==2) return 0;
        disk_t disks[DISK_MAX]; int count = engine_disks(disks, DISK_MAX);
        frame("DISK SUMMARY");
        if (count <= 0) puts("No disks found, or lsblk is missing. Check the live image.");
        else for (int i=0; i<count; i++) {
            printf("  %d) %-16s %-9s %s\n", i+1, disks[i].path, disks[i].size, disks[i].model);
            show_layout(disks[i].path);
        }
        if (choice==1 || count <= 0) { pause_key(); continue; }
        puts("\n  The automatic layout erases the entire selected disk:");
        puts("    GPT partition table, 512 MiB EFI System Partition (FAT32), ext4 root.");
        puts("  Existing data and partitions on that disk will be destroyed.\n");
        const char *disk_items[DISK_MAX]; static char labels[DISK_MAX][256];
        for (int i=0;i<count;i++) { snprintf(labels[i],sizeof(labels[i]),"%-16s %-9s %s",disks[i].path,disks[i].size,disks[i].model); disk_items[i]=labels[i]; }
        int idx=select_menu(disk_items,count); if (idx<0) continue;
        const char *disk = disks[idx].path;
        char confirm[160]; snprintf(confirm, sizeof(confirm), "  To erase %s, type ERASE: ", disk);
        char answer[32]; if (!ask(confirm, answer, sizeof(answer)) || strcmp(answer, "ERASE")) { puts("\n  Cancelled; disk was not changed."); pause_key(); continue; }
        const char *source = getenv("TINOS_ROOTFS_ARCHIVE"); if (!source) source="/run/install/tinos-rootfs.tar";
        const char *efi = getenv("TINOS_LIMINE_EFI"); if (!efi) efi="/run/install/BOOTX64.EFI";
        const char *kernel = getenv("TINOS_KERNEL"); if (!kernel) kernel="/run/install/vmlinuz";
        const char *initrd = getenv("TINOS_INITRAMFS"); if (!initrd) initrd="/run/install/initramfs.cpio.gz";
        frame("INSTALLATION IN PROGRESS");
        puts("  Formatting disk, copying Tinos Linux, and setting up UEFI Limine...\n");
        printf("  Progress is recorded in %s\n", engine_log_path());
        int rc = engine_install(disk, source, efi, kernel, initrd);
        frame(rc ? "INSTALLATION FAILED" : "INSTALLATION COMPLETE");
        if (!rc) puts("  Tinos Linux is installed. Remove the live media and reboot.");
        else printf("  Installation stopped with error %d. The target may be incomplete.\n  Review %s before retrying.\n", rc, engine_log_path());
        pause_key();
    }
}
