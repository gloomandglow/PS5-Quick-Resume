/* qr_patch: let SceShellCore start a game next to a frozen game.
 *
 * checkExistingApp() first looks for another GAME and answers "close it"
 * (0x80940010), even if that game is already frozen. The change makes a new game
 * skip that lookup, so the next one decides, as for media apps: a running app must
 * be paused first, an already paused app is left alone.
 *
 *   cmp eax, 0x10000   ; category of the new app
 *   jb  +0x12          ; 72 12 -> 90 90 (two nops): games skip the "close it" lookup
 *
 * Two bytes in memory, gone after a restart. Found by a 31-byte pattern that must
 * match exactly once in the program code, otherwise nothing is written.
 *
 * QR_MODE 0 = only look, 1 = apply, 2 = undo. Log: /mnt/ext1/quickresume/qr_patch.log */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/types.h>
#include <sys/proc.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/user.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>

#ifndef QR_MODE
#define QR_MODE 0
#endif

#define QR_DIR   "/mnt/ext1/quickresume" /* the M.2 SSD, to keep writes off the system drive */


static int g_log = -1;

static uint64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

static void say(const char *fmt, ...) {
  char msg[400], line[440];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  int n = snprintf(line, sizeof(line), "qr: [%llu] %s\n",
                   (unsigned long long)now_ms(), msg);
  klog_puts(line);
  if(n > 0) (void)write(1, line, (size_t)n); /* back over the connection that sent this file */
  if(g_log >= 0 && n > 0) {
    (void)write(g_log, line, (size_t)n);
    fsync(g_log);
  }
}

static uint8_t *query(int *mib, unsigned n, size_t *len) {
  *len = 0;
  if(sysctl(mib, n, NULL, len, NULL, 0)) return NULL;
  *len += *len / 3 + 65536;
  uint8_t *buf = malloc(*len);
  if(!buf) return NULL;
  if(sysctl(mib, n, buf, len, NULL, 0)) {
    free(buf);
    return NULL;
  }
  return buf;
}




static const uint8_t PATTERN[31] = {0x8b, 0x80, 0x18, 0x01, 0x00, 0x00, 0x3d, 0x00, 0x00, 0x01, 0x00, 0x72, 0x12, 0x3d, 0x00, 0xf0,
                                    0x01, 0x00, 0x74, 0x0b, 0x3d, 0x00, 0x03, 0x01, 0x00, 0x0f, 0x85, 0x82, 0x01, 0x00, 0x00};
#define AT 11
static const uint8_t OLD[2] = {0x72, 0x12}, NEW[2] = {0x90, 0x90};

/* The pattern with either the original or the changed two bytes. */
static int matches(const uint8_t *p) {
  return !memcmp(p, PATTERN, AT) && !memcmp(p + AT + 2, PATTERN + AT + 2, sizeof(PATTERN) - AT - 2) &&
         (!memcmp(p + AT, OLD, 2) || !memcmp(p + AT, NEW, 2));
}

int main(void) {
  static uint8_t pg[16384 + sizeof(PATTERN)];
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
  size_t len;
  pid_t pid = -1;
  mkdir(QR_DIR, 0777);
  g_log = open(QR_DIR "/qr_patch.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
  uint8_t *buf = query(mib, 4, &len);
  for(uint8_t *p = buf; buf && p + sizeof(int) <= buf + len;) {
    struct kinfo_proc *ki = (struct kinfo_proc *)p;
    if(ki->ki_structsize <= 0) break;
    p += ki->ki_structsize;
    if(!strcmp(ki->ki_comm, "SceShellCore")) pid = ki->ki_pid;
  }
  free(buf);
  say("start: mode=%d SceShellCore pid=%d", QR_MODE, pid);
  if(pid < 0) return 1;
  mib[2] = KERN_PROC_VMMAP;
  mib[3] = pid;
  if(!(buf = query(mib, 4, &len))) return 1;

  const size_t fixed = offsetof(struct kinfo_vmentry, kve_path), keep = sizeof(PATTERN) - 1;
  uint64_t found = 0, prev_end = 0;
  int hits = 0;
  size_t have = 0; /* bytes carried over from the previous page */
  for(size_t at = 0; at + fixed <= len;) {
    struct kinfo_vmentry *e = (struct kinfo_vmentry *)(buf + at);
    int sz = e->kve_structsize;
    if(sz < (int)fixed || at + (size_t)sz > len) break;
    at += (size_t)sz;
    if(e->kve_start >= 0x80000000ull || e->kve_type != 9 || !(e->kve_protection & 4)) continue;
    if(e->kve_start != prev_end) have = 0;
    prev_end = e->kve_end;
    for(uint64_t a = e->kve_start; a < e->kve_end; a += 16384) {
      if(kernel_proc_copyout(pid, (intptr_t)a, pg + have, 16384)) {
        have = 0;
        continue;
      }
      size_t n = have + 16384;
      for(size_t i = 0; i + sizeof(PATTERN) <= n; i++) {
        if(pg[i] == PATTERN[0] && matches(pg + i)) {
          hits++;
          found = a - have + i;
        }
      }
      memmove(pg, pg + n - keep, keep);
      have = keep;
    }
  }
  free(buf);
  if(hits != 1) {
    say("stop: pattern found %d times, must be exactly 1. Nothing written", hits);
    return 1;
  }
  uint64_t where = found + AT;
  uint8_t now[2] = {0}, back[2] = {0};
  if(kernel_proc_copyout(pid, (intptr_t)where, now, 2)) return 1;
  int changed = !memcmp(now, NEW, 2);
  say("found once, bytes at 0x%llx: %02x %02x = %s", (unsigned long long)where, now[0], now[1], changed ? "changed" : "original");
  if(QR_MODE == 0 || changed == (QR_MODE == 1)) {
    say("DONE: nothing to write");
    return 0;
  }
  if(where / 16384 != (where + 1) / 16384) {
    say("stop: the two bytes lie on different pages");
    return 1;
  }
  int rc = kernel_proc_copyin(pid, QR_MODE == 1 ? NEW : OLD, (intptr_t)where, 2);
  kernel_proc_copyout(pid, (intptr_t)where, back, 2);
  int ok = !rc && !memcmp(back, QR_MODE == 1 ? NEW : OLD, 2);
  say("%s -> rc=%d, bytes now %02x %02x: %s", QR_MODE == 1 ? "apply" : "undo", rc, back[0], back[1], ok ? "DONE" : "FAILED");
  return ok ? 0 : 1;
}
