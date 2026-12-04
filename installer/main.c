#define _GNU_SOURCE
#include "engine.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#define BLUE "\033[44;37m"
static void clear(void) { fputs("\033[44;37m\033[2J\033[H", stdout); }
static void pause_key(void) {
  fputs("\nPress Enter to continue...", stdout);
  fflush(stdout);
  while (getchar() != '\n' && !feof(stdin)) {
  }
}
static int select_menu(const char *const *items, int count) {
  struct termios oldt, newt;
  int raw = tcgetattr(STDIN_FILENO, &oldt) == 0, cur = 0, done = 0;
  if (raw) {
    newt = oldt;
    newt.c_lflag &= (tcflag_t) ~(ICANON | ECHO);
    newt.c_cc[VMIN] = 1;
    newt.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &newt);
  }
  while (!done) {
    for (int i = 0; i < count; i++)
      printf("  %s %s\n", i == cur ? ">" : " ", items[i]);
    int c = getchar();
    if (c == 27) {
      int b = getchar();
      if (b == '[') {
        int d = getchar();
        if (d == 'A' && cur > 0)
          cur--;
        else if (d == 'B' && cur < count - 1)
          cur++;
      }
    } else if ((c == 'k' || c == 'K') && cur > 0)
      cur--;
    else if ((c == 'j' || c == 'J') && cur < count - 1)
      cur++;
    else if (c == '\n' || c == '\r')
      done = 1;
    else if (c == 'q' || c == 'Q') {
      cur = -1;
      done = 1;
    }
    if (!done)
      printf("\033[%dA\033[J", count);
  }
  if (raw)
    tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
  return cur;
}
static void frame(const char *title) {
  clear();
  printf("\033[47;30m+---------------------------------------------------------"
         "---------------------+\n| %-76s "
         "|\n+-----------------------------------------------------------------"
         "-------------+\n" BLUE,
         title);
}
static int ask(const char *prompt, char *out, size_t cap) {
  printf("\n%s", prompt);
  fflush(stdout);
  if (!fgets(out, (int)cap, stdin))
    return 0;
  out[strcspn(out, "\r\n")] = 0;
  return 1;
}
static void show_layout(const char *disk) {
  partition_t parts[PART_MAX];
  int n = engine_partitions(disk, parts, PART_MAX);
  if (n < 0) {
    puts("    Partition table is unreadable or is not GPT.");
    return;
  }
  if (n == 0) {
    puts("    No partitions.");
    return;
  }
  for (int i = 0; i < n; i++)
    printf("    %-18s %8llu MiB  %-8s %s\n", parts[i].path,
           strtoull(parts[i].size, NULL, 10) / (1024ULL * 1024ULL),
           parts[i].fstype,
           parts[i].mountpoint[0] ? parts[i].mountpoint : "(not mounted)");
}
static int get_disks(disk_t *disks) {
  int n = engine_disks(disks, DISK_MAX);
  if (n <= 0)
    puts("No block disks were found under /sys/block.");
  else
    for (int i = 0; i < n; i++) {
      printf("\n  DISK %-16s Size %-9s %s\n", disks[i].path, disks[i].size,
             disks[i].model);
      show_layout(disks[i].path);
    }
  return n;
}
static int ask_size(const char *prompt, unsigned long long *size) {
  char input[40];
  if (!ask(prompt, input, sizeof(input)))
    return 0;
  if (!*input || input[0] == '-' || input[0] == '+')
    return 0;
  char *end = NULL;
  unsigned long long n = strtoull(input, &end, 10);
  if (!end || *end || n == 0)
    return 0;
  *size = n;
  return 1;
}
static int choose_partition(const char *disk, partition_t *parts, int *count) {
  *count = engine_partitions(disk, parts, PART_MAX);
  if (*count <= 0) {
    puts("No partitions found on this disk.");
    return -1;
  }
  const char *items[PART_MAX];
  static char labels[PART_MAX][256];
  for (int i = 0; i < *count; i++) {
    unsigned long long bytes = strtoull(parts[i].size, NULL, 10);
    snprintf(labels[i], sizeof(labels[i]), "%-18s %8llu MiB  %-8s %s",
             parts[i].path, bytes / (1024ULL * 1024ULL), parts[i].fstype,
             parts[i].mountpoint[0] ? parts[i].mountpoint : "(not mounted)");
    items[i] = labels[i];
  }
  puts("\n  Select a partition:");
  return select_menu(items, *count);
}
static void partition_tools(void) {
  disk_t disks[DISK_MAX];
  frame("PARTITION AND FILESYSTEM TOOLS");
  int n = get_disks(disks);
  if (n <= 0) {
    pause_key();
    return;
  }
  const char *items[DISK_MAX];
  static char labels[DISK_MAX][256];
  for (int i = 0; i < n; i++) {
    snprintf(labels[i], sizeof(labels[i]), "%-16s %-9s %s", disks[i].path,
             disks[i].size, disks[i].model);
    items[i] = labels[i];
  }
  puts("\n  Choose a disk to manage:");
  int d = select_menu(items, n);
  if (d < 0)
    return;
  const char *disk = disks[d].path;
  for (;;) {
    frame("DISK PARTITION TOOLS");
    printf("\n  Selected disk: %s (%s)\n\n", disk, disks[d].size);
    const char *ops[] = {"Create partition in trailing free space",
                         "Resize an unformatted partition",
                         "Format a partition as EXT4", "Back"};
    int op = select_menu(ops, 4);
    if (op < 0 || op == 3)
      return;
    if (op == 0) {
      unsigned long long mib;
      puts("\n  A new Linux partition will be appended in available trailing "
           "space.");
      if (!ask_size("  Partition size in MiB (0 cancels): ", &mib)) {
        puts("  Invalid size; no change made.");
        pause_key();
        continue;
      }
      char confirm[192], answer[32];
      snprintf(confirm, sizeof(confirm),
               "  Type CREATE to add a %llu MiB partition to %s: ", mib, disk);
      if (!ask(confirm, answer, sizeof(answer)) || strcmp(answer, "CREATE")) {
        puts("  Cancelled; partition table was not changed.");
        pause_key();
        continue;
      }
      int rc = engine_create_partition(disk, mib);
      puts(
          rc == 0
              ? "  Partition created."
              : "  Could not create partition. See installer log for details.");
      pause_key();
    } else {
      partition_t parts[PART_MAX];
      int count = 0;
      frame("PARTITION SELECTION");
      printf("\n  Disk: %s\n", disk);
      int p = choose_partition(disk, parts, &count);
      if (p < 0) {
        pause_key();
        continue;
      }
      const char *part = parts[p].path;
      if (op == 1) {
        if (strcmp(parts[p].fstype, "-")) {
          puts("\n  Built-in resize currently supports unformatted partitions "
               "only; filesystem resize needs a separate safe EXT4 resize "
               "implementation.");
          pause_key();
          continue;
        }
        unsigned long long mib;
        if (!ask_size("  New partition size in MiB: ", &mib)) {
          puts("  Invalid size; no change made.");
          pause_key();
          continue;
        }
        char confirm[192], answer[32];
        snprintf(confirm, sizeof(confirm),
                 "  Type RESIZE to change %s to %llu MiB: ", part, mib);
        if (!ask(confirm, answer, sizeof(answer)) || strcmp(answer, "RESIZE")) {
          puts("  Cancelled; partition was not changed.");
          pause_key();
          continue;
        }
        int rc = engine_resize_partition(part, mib);
        puts(rc == 0 ? "  Partition boundary changed."
                     : "  Resize failed or was refused. Review installer log "
                       "before retrying.");
        pause_key();
      } else {
        char label[32] = "TINOS";
        if (!ask("  EXT4 label (up to 16 letters/numbers/._-; Enter for "
                 "TINOS): ",
                 label, sizeof(label))) {
          continue;
        }
        if (!*label)
          snprintf(label, sizeof(label), "TINOS");
        char confirm[192], answer[32];
        snprintf(confirm, sizeof(confirm),
                 "  Formatting destroys all data on %s. Type FORMAT: ", part);
        if (!ask(confirm, answer, sizeof(answer)) || strcmp(answer, "FORMAT")) {
          puts("  Cancelled; partition was not formatted.");
          pause_key();
          continue;
        }
        int rc = engine_format_ext4(part, label);
        puts(rc == 0
                 ? "  EXT4 filesystem created."
                 : "  Formatting failed or was refused. Review installer log.");
        pause_key();
      }
    }
  }
}
int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  signal(SIGPIPE, SIG_IGN);
  if (geteuid() != 0) {
    fprintf(stderr, "Tinos Installer must be started as root.\n");
    return 1;
  }
  for (;;) {
    frame("TINOS LINUX SYSTEM INSTALLER  0.1");
    puts("\n  Welcome to Tinos Linux. This installer uses a classic text "
         "interface.\n");
    const char *menu[] = {"Install Tinos Linux",
                          "Partition and filesystem tools",
                          "View detected disks and partitions", "Exit"};
    int choice = select_menu(menu, 4);
    if (choice < 0 || choice == 3)
      return 0;
    if (choice == 1) {
      partition_tools();
      continue;
    }
    disk_t disks[DISK_MAX];
    int count = engine_disks(disks, DISK_MAX);
    frame("DISK SUMMARY");
    if (count <= 0)
      puts("No block disks were found under /sys/block.");
    else
      get_disks(disks);
    if (choice == 2 || count <= 0) {
      pause_key();
      continue;
    }
    puts("\n  The automatic layout erases the entire selected disk:");
    puts("    GPT partition table, 512 MiB EFI System Partition (FAT32), ext4 "
         "root.");
    puts("  Existing data and partitions on that disk will be destroyed.\n");
    const char *disk_items[DISK_MAX];
    static char labels[DISK_MAX][256];
    for (int i = 0; i < count; i++) {
      snprintf(labels[i], sizeof(labels[i]), "%-16s %-9s %s", disks[i].path,
               disks[i].size, disks[i].model);
      disk_items[i] = labels[i];
    }
    int idx = select_menu(disk_items, count);
    if (idx < 0)
      continue;
    const char *disk = disks[idx].path;
    char confirm[160];
    snprintf(confirm, sizeof(confirm), "  To erase %s, type ERASE: ", disk);
    char answer[32];
    if (!ask(confirm, answer, sizeof(answer)) || strcmp(answer, "ERASE")) {
      puts("\n  Cancelled; disk was not changed.");
      pause_key();
      continue;
    }
    const char *source = getenv("TINOS_ROOTFS_ARCHIVE");
    if (!source)
      source = "/run/install/tinos-rootfs.tar";
    const char *efi = getenv("TINOS_LIMINE_EFI");
    if (!efi)
      efi = "/run/install/BOOTX64.EFI";
    const char *kernel = getenv("TINOS_KERNEL");
    if (!kernel)
      kernel = "/run/install/vmlinuz";
    const char *initrd = getenv("TINOS_INITRAMFS");
    if (!initrd)
      initrd = "/run/install/initramfs.cpio.gz";
    frame("INSTALLATION IN PROGRESS");
    puts("  Formatting disk, copying Tinos Linux, and setting up UEFI "
         "Limine...\n");
    printf("  Progress is recorded in %s\n", engine_log_path());
    int rc = engine_install(disk, source, efi, kernel, initrd);
    frame(rc ? "INSTALLATION FAILED" : "INSTALLATION COMPLETE");
    if (!rc)
      puts("  Tinos Linux is installed. Remove the live media and reboot.");
    else
      printf("  Installation stopped with error %d. The target may be "
             "incomplete.\n  Review %s before retrying.\n",
             rc, engine_log_path());
    pause_key();
  }
}
