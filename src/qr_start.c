/* qr_start: ONE program that sets up two-game Quick Resume. It carries our four programs inside it
 * and hands them to elfldr on this console (127.0.0.1:9021), in order, with checks in between:
 *   qr_patch (ShellCore, 2 bytes), qr_buf (second buffer, waits for the first game),
 *   qr_menu (switcher helper, optional), qr_switchd (guard + numbers).
 * kstuff and ShadowMountPlus must run first. If they do not, and the user has put them into this
 * file with tools/qr_configure.py, they are loaded from here, in that order, before our four.
 * Firmware 13.40.
 *
 * RUN IT ONLY right after Byepervisor's wake, BEFORE ANY REST MODE and before a second game.
 * It refuses when: kernel code is not writable in this start (then two kept games cannot work),
 * the guard was already set up in this start, or more than one game is there.
 * It cannot see whether the console has been through rest mode since Byepervisor; if it has, the
 * guard's one read of kernel code stops the system (seen 2026-12-24 16:16 and 16:40).
 * It reads no kernel code itself. Log: /mnt/ext1/quickresume/qr_start.log
 * Settings (switcher helper, log folder, the two extra programs) are changed in the finished ELF
 * with tools/qr_configure.py; see g_cfg and g_room below. */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <time.h>
#include <unistd.h>

#include <ps5/kernel.h>

#define DIR_ "/mnt/ext1/quickresume"
#define BASE 0x84390000ull
#define K(a) ((uint64_t)KERNEL_ADDRESS_TEXT_BASE + ((a) - BASE))
#define ENC_AT  0x87c9c340ull
#define DEC_AT  0x87c9c348ull
#define K_GAMES 0x87de8438ull
#define CODE_A  0x850396d4ull
#define CODE_B  0x850397f5ull

#define BLOB(name, file) \
  __asm__(".section .rodata\n.balign 16\n.globl " #name "\n" #name ":\n.incbin \"" file "\"\n.globl " #name "_end\n" #name "_end:\n.previous\n"); \
  extern const uint8_t name[], name##_end[]
BLOB(b_patch, EMB "/patch.elf");
BLOB(b_buf, EMB "/buf.elf");
BLOB(b_menu, EMB "/menu.elf");

/* Settings that tools/qr_configure.py changes in the finished ELF, so nobody needs a compiler:
 *   MENU=1  start the switcher helper (qr_menu; it writes to the console's app database)
 *   MENU=0  leave it out: nothing is written to the app database
 * The folder for the logs and stop files is the text "/mnt/ext1/quickresume" inside every program;
 * the configurator replaces it with another text of the same length. */
#ifdef QR_NOMENU
#define QR_MENU_DEFAULT "0"
#else
#define QR_MENU_DEFAULT "1"
#endif
static volatile const char g_cfg[] = "QRCFG1:MENU=" QR_MENU_DEFAULT ";";
#define CFG_MENU (g_cfg[12] == '1')

/* Room for two more programs that the configurator can put in on the PC when the user has them:
 * kstuff and ShadowMountPlus (other people's work, so they are not shipped inside this starter).
 * Layout: "QRROOM1", one zero byte, length of kstuff (4 bytes), length of ShadowMountPlus (4 bytes),
 * then the two files one after the other. Lengths 0 = not put in. */
#define ROOM_SIZE (9u << 20)
static volatile uint8_t g_room[ROOM_SIZE] = {'Q', 'R', 'R', 'O', 'O', 'M', '1', 0, 0, 0, 0, 0, 0, 0, 0, 0};
static uint32_t room_len(int i) { /* read byte by byte through the volatile name: the values are put in after the build */
  uint32_t v = 0;
  for(int k = 3; k >= 0; k--) v = (v << 8) | g_room[8 + 4 * i + k];
  return v;
}
BLOB(b_guard, EMB "/guard.elf");

typedef struct { char useless[45]; char message[3075]; } notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);

static int g_log = -1;
static void say(int note, const char *fmt, ...) {
  char msg[400], line[460];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  int n = snprintf(line, sizeof(line), "start: %s\n", msg);
  (void)write(1, line, (size_t)n);
  if(g_log >= 0) {
    (void)write(g_log, line, (size_t)n);
    fsync(g_log);
  }
  if(note) {
    notify_request_t r;
    memset(&r, 0, sizeof(r));
    snprintf(r.message, sizeof(r.message), "Quick Resume: %s", msg);
    sceKernelSendNotificationRequest(0, &r, sizeof(r), 0);
  }
}

static uint64_t kread8(uint64_t a) {
  uint64_t v = 0;
  return kernel_copyout((intptr_t)a, &v, 8) ? 0 : v;
}
static int kptr(uint64_t a) { return (a >> 47) == 0x1ffff; }

static uint64_t g_dmap, g_cr3;
static int writable(uint64_t va) { /* page tables only (data); does not touch the page itself */
  uint64_t table = g_cr3;
  for(int s = 39; s >= 12; s -= 9) {
    uint64_t e = kread8(g_dmap + table + ((va >> s) & 511) * 8);
    if((e & 3) != 3) return 0;
    if(s == 12 || (s < 39 && (e & 128))) return 1;
    table = e & 0x000ffffffffff000ull;
    if(table >= 0x500000000ull) return 0;
  }
  return 0;
}

static int running(const char *name) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0}, found = 0;
  size_t len = 0;
  if(sysctl(mib, 4, NULL, &len, NULL, 0) || !len) return -1;
  len += len / 4;
  uint8_t *buf = malloc(len);
  if(!buf) return -1;
  if(sysctl(mib, 4, buf, &len, NULL, 0)) {
    free(buf);
    return -1;
  }
  for(uint8_t *p = buf; p < buf + len;) {
    struct kinfo_proc *ki = (struct kinfo_proc *)p;
    if(ki->ki_structsize <= 0) break;
    p += ki->ki_structsize;
    if(!strcmp(ki->ki_comm, name)) found = 1;
  }
  free(buf);
  return found;
}

static int games(void) {
  int n = 0;
  for(uint64_t g = kread8(K(K_GAMES)); kptr(g) && n < 8; g = kread8(g)) n++;
  return n;
}

static int send_elf(const char *what, const uint8_t *b, const uint8_t *end) {
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(9021);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  int s = socket(AF_INET, SOCK_STREAM, 0);
  if(s < 0 || connect(s, (struct sockaddr *)&a, sizeof(a))) {
    say(1, "%s: elfldr does not answer", what);
    if(s >= 0) close(s);
    return 1;
  }
  size_t left = (size_t)(end - b);
  while(left) {
    ssize_t w = write(s, b, left > 65536 ? 65536 : left);
    if(w <= 0) break;
    b += w;
    left -= (size_t)w;
  }
  shutdown(s, SHUT_WR);
  usleep(300000);
  close(s);
  say(0, "%s: sent%s", what, left ? " (NOT ALL BYTES)" : "");
  return left != 0;
}

/* Wait until a process with this name is there. 0 = it is. */
static int wait_for(const char *name, int sec) {
  for(int i = 0; i < sec * 2; i++, usleep(500000))
    if(running(name) == 1) return 0;
  return 1;
}

int main(void) {
  mkdir(DIR_, 0777);
  g_log = open(DIR_ "/qr_start.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if(kernel_get_fw_version() >> 16 != 0x1340) {
    say(1, "stopped, only made for firmware 13.40");
    return 1;
  }
  uint64_t e = kread8(K(ENC_AT)), d = kread8(K(DEC_AT));
  if(e <= 1 && d <= 1) {
    say(1, "already set up in this start, nothing done");
    return 0;
  }
  uint64_t vm = kread8((uint64_t)kernel_get_proc(getpid()) + (uint64_t)KERNEL_OFFSET_PROC_P_VMSPACE);
  uint64_t pmap = vm + (uint64_t)KERNEL_OFFSET_VMSPACE_VM_PMAP;
  g_cr3 = kread8(pmap + 40);
  g_dmap = kread8(pmap + 32) - g_cr3;
  if(!kptr(vm) || !g_cr3 || (g_cr3 & 0xfff) || g_cr3 >= 0x500000000ull || !kptr(g_dmap) || !writable(K(CODE_A)) || !writable(K(CODE_B))) {
    say(1, "stopped: not a Byepervisor start (kernel code not writable). Nothing loaded.");
    return 1;
  }
  int g = games();
  if(g > 1) {
    say(1, "stopped: %d games are there, close all but one first. Nothing loaded.", g);
    return 1;
  }
  int have_k = running("kstuff.elf"), have_s = running("shadowmountplus.elf");
  if(have_k < 0 || have_s < 0) {
    say(1, "stopped: cannot read the process list. Nothing loaded.");
    return 1;
  }
  uint32_t lk = room_len(0), ls = room_len(1);
  if(lk > ROOM_SIZE - 16 || ls > ROOM_SIZE - 16 - lk) lk = ls = 0; /* does not look right: treat as empty */
  const uint8_t *pk = (const uint8_t *)g_room + 16, *ps = pk + lk;
  if((!have_k && !lk) || (!have_s && !ls)) {
    say(1, "stopped: load %s first, then run this again. Nothing loaded.",
        !have_k && !lk && !have_s && !ls ? "kstuff and ShadowMountPlus" : !have_k && !lk ? "kstuff" : "ShadowMountPlus");
    return 1;
  }
  say(1, "setting up, about %d seconds. Do not start a %sgame yet.", !have_k || !have_s ? 40 : 15, !have_k || !have_s ? "" : "second ");

  if(have_k) say(0, "kstuff: already running%s", lk ? ", the one inside is not used" : "");
  else {
    if(send_elf("kstuff", pk, pk + lk) || wait_for("kstuff.elf", 20)) {
      say(1, "stopped: kstuff did not start");
      return 1;
    }
    sleep(6);
  }
  if(have_s) say(0, "ShadowMountPlus: already running%s", ls ? ", the one inside is not used" : "");
  else {
    if(send_elf("ShadowMountPlus", ps, ps + ls) || wait_for("shadowmountplus.elf", 20)) {
      say(1, "stopped: ShadowMountPlus did not start");
      return 1;
    }
    sleep(10);
  }
  if(send_elf("ShellCore change", b_patch, b_patch_end)) return 1;
  sleep(5);
  if(send_elf("second buffer (waits for the first game)", b_buf, b_buf_end)) return 1;
  sleep(3);
  if(!CFG_MENU) say(0, "set up without the switcher helper: the app database is not written");
  else {
    if(send_elf("menu helper", b_menu, b_menu_end)) say(0, "menu helper not started: the switcher list will not be kept, everything else works");
    sleep(2);
  }
  if(send_elf("guard", b_guard, b_guard_end)) return 1;
  for(int i = 0; i < 20; i++, usleep(500000)) {
    e = kread8(K(ENC_AT));
    d = kread8(K(DEC_AT));
    if(e <= 1 && d <= 1) break;
  }
  if(e <= 1 && d <= 1) say(1, "READY for two games. Start the first game and wait 30 seconds before the second.");
  else say(1, "NOT ready: the guard did not set up the numbers. Do not start a second game.");
  return !(e <= 1 && d <= 1);
}
