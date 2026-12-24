/* qr_buf: a second graphics work area (A53MM app buffer) for a second PS5 game.
 *
 * Every PS5 game needs one 8.9 MB buffer. The kernel makes one at start-up and keeps a
 * pointer to it in a pool with room for one. A frozen game still holds it, so the next game
 * finds the pool empty and the kernel stops the console (a53mm.c:371, app_buf != NULL).
 *
 * Without QR_HOLD it only LOOKS (firmware 13.40): it allocates the memory for itself, checks that
 * it is physically in one piece, reads the pool and the list of games, and frees the memory.
 *
 * With QR_HOLD it also writes ONE pointer into the pool, and only when the pool is empty and one
 * game holds the kernel's own buffer. It then keeps running, because the memory must stay ours as
 * long as the kernel may use it. To stop it, create STOP_FILE: it takes the pointer out again, and
 * waits while a game still uses the buffer. Create LOOK_FILE to make it report once. A restart of the console also removes everything. */
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <ps5/kernel.h>

#define BASE 0x84390000ull
#define K(a) ((intptr_t)((uint64_t)KERNEL_ADDRESS_TEXT_BASE + ((a) - BASE)))
#define K_POOL  K(0x87d51cb8ull) /* app_bufs[0] */
#define K_GAMES K(0x87de8438ull) /* first game context: +0 next, +8 process, +0x3120 its buffer */
#define K_STATE K(0x87de8430ull)
#define BUF_LEN 0x88ffe8ull
#define LEN     0xa00000ull      /* rounded up to whole 2 MB blocks */
#define PG      0x4000ull

int sceKernelAllocateMainDirectMemory(size_t len, size_t align, int type, off_t *out);
int sceKernelAllocateDirectMemory(off_t from, off_t to, size_t len, size_t align, int type, off_t *out);
int sceKernelMapDirectMemory(void **addr, size_t len, int prot, int flags, off_t start, size_t align);
int sceKernelReleaseDirectMemory(off_t start, size_t len);
size_t sceKernelGetDirectMemorySize(void);

static uint64_t g_dmap, g_cr3;

static uint64_t kread8(uint64_t a) {
  uint64_t v = 0;
  return kernel_copyout((intptr_t)a, &v, 8) ? 0 : v;
}

static int kptr(uint64_t a) { return (a >> 47) == 0x1ffff; }

/* Physical address of a virtual one in this process (user or kernel half), 0 = not mapped. */
static uint64_t phys(uint64_t va) {
  uint64_t table = g_cr3;
  for(int s = 39; s >= 12; s -= 9) {
    uint64_t e = kread8(g_dmap + table + ((va >> s) & 511) * 8);
    if(!(e & 1)) return 0;
    if(s == 12 || (s < 39 && (e & 128))) {
      uint64_t mask = (1ull << s) - 1;
      return (e & 0x000ffffffffff000ull & ~mask) | (va & mask);
    }
    table = e & 0x000ffffffffff000ull;
    if(table >= 0x500000000ull) return 0;
  }
  return 0;
}

/* 0 = physically in one piece. */
static int one_piece(const char *what, uint8_t *p) {
  uint64_t first = phys((uint64_t)p), breaks = 0, missing = 0, prev = first;
  for(uint64_t o = PG; o < LEN; o += PG) {
    uint64_t f = phys((uint64_t)p + o);
    if(!f) missing++;
    if(f != prev + PG) breaks++;
    prev = f;
  }
  printf("%s: address %p, physical 0x%llx, breaks %llu, missing %llu -> %s\n", what, (void *)p, (unsigned long long)first,
         (unsigned long long)breaks, (unsigned long long)missing, first && !breaks && !missing ? "IN ONE PIECE" : "not usable");
  if(!first || breaks || missing) return 1;
  /* The kernel would use it through its direct map: is that the same memory? */
  uint64_t mark = 0x5152425546ull ^ first, seen = 0;
  memcpy(p + LEN - 8, &mark, 8);
  seen = kread8(g_dmap + first + LEN - 8);
  printf("  through the kernel's direct map 0x%llx: %s\n", (unsigned long long)(g_dmap + first), seen == mark ? "SAME MEMORY" : "different");
  return seen != mark;
}

#ifdef QR_HOLD
#define DIR_      "/mnt/ext1/quickresume" /* the M.2 SSD, to keep writes off the system drive */
#define STOP_FILE DIR_ "/buf_stop"
#define LOOK_FILE DIR_ "/buf_look"

static int g_log = -1;
static void say(const char *fmt, ...) {
  char msg[300], line[340];
  struct timespec t;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  clock_gettime(CLOCK_MONOTONIC, &t);
  int n = snprintf(line, sizeof(line), "buf: [%lld.%03ld] %s\n", (long long)t.tv_sec, t.tv_nsec / 1000000, msg);
  (void)write(1, line, (size_t)n);
  if(g_log >= 0) {
    (void)write(g_log, line, (size_t)n);
    fsync(g_log);
  }
}

/* How many games there are, and how many of them hold this buffer. */
static int holders(uint64_t buf, int *games) {
  int hold = 0;
  *games = 0;
  for(uint64_t g = kread8((uint64_t)K_GAMES); kptr(g) && *games < 8; g = kread8(g)) {
    (*games)++;
    hold += kread8(g + 0x3120) == buf;
  }
  return hold;
}

static int hold(void) {
  off_t at = 0;
  void *p = NULL;
  int games;
  signal(SIGPIPE, SIG_IGN); /* the PC may hang up, we must not end */
  signal(SIGHUP, SIG_IGN);
  signal(SIGTERM, SIG_IGN);
  signal(SIGINT, SIG_IGN);
  mkdir(DIR_, 0777);
  unlink(STOP_FILE);
  g_log = open(DIR_ "/qr_buf.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);

  uint64_t first = kread8((uint64_t)K_GAMES), theirs = kptr(first) ? kread8(first + 0x3120) : 0;
  holders(0, &games);
#ifdef QR_WAIT
  /* v5: may be sent before any game. Waits until exactly one game has held the kernel's buffer, with
   * an empty pool, for 15 s without a break, then goes on as before. STOP_FILE ends the wait. */
  say("WAITING for the first game (games now %d)", games);
  printf("WAITING for the first game. Log: " DIR_ "/qr_buf.log\n");
  for(int ok = 0; ok < 15; sleep(1)) {
    uint64_t f = kread8((uint64_t)K_GAMES), t = kptr(f) ? kread8(f + 0x3120) : 0;
    holders(0, &games);
    if(!access(STOP_FILE, F_OK)) {
      unlink(STOP_FILE);
      say("stopped while waiting, nothing changed");
      return 0;
    }
    if(kread8((uint64_t)K_POOL) || games != 1 || !kptr(t) || t != theirs) {
      if(ok) say("wait: not steady (games %d), starting over", games);
      ok = 0;
      theirs = t;
      continue;
    }
    if(!ok) say("wait: one game with buffer 0x%llx, checking it stays for 15 s", (unsigned long long)t);
    ok++;
  }
  first = kread8((uint64_t)K_GAMES);
  theirs = kptr(first) ? kread8(first + 0x3120) : 0;
  holders(0, &games);
#endif
  if(kread8((uint64_t)K_POOL) || games != 1 || !kptr(theirs)) {
    say("STOP: need exactly one running game that holds the kernel's buffer, and an empty pool (games %d)", games);
    return 1;
  }
  /* v4: on some boots the kernel's own buffer lies in the same region as the direct map, so the
   * address alone does not say it is ours (false stop on 2026-12-24 02:25). With QR_FRESH the
   * caller states that no hold program has run since the console started. */
  say("game's buffer 0x%llx, direct map 0x%llx", (unsigned long long)theirs, (unsigned long long)g_dmap);
#ifndef QR_FRESH
  if((theirs >> 40) == (g_dmap >> 40)) {
    say("STOP: the game already holds a buffer of ours");
    return 1;
  }
#endif
  if(sceKernelAllocateMainDirectMemory(LEN, 0x200000, 0, &at) ||
     sceKernelMapDirectMemory(&p, LEN, PROT_READ | PROT_WRITE, 0, at, 0x200000)) {
    say("STOP: no memory");
    return 1;
  }
  memset(p, 0, LEN);
  if(one_piece("our buffer", p)) return 1;
  uint64_t ours = g_dmap + phys((uint64_t)p);
  /* The kernel will write through this address. Try it on our own memory, first and last bytes. */
  uint64_t v = 0x5152575249544531ull;
  int bad = kernel_copyin(&v, (intptr_t)ours, 8) || kernel_copyin(&v, (intptr_t)(ours + BUF_LEN - 8), 8) ||
            memcmp(p, &v, 8) || memcmp((uint8_t *)p + BUF_LEN - 8, &v, 8);
  say("kernel can write our buffer at 0x%llx: %s", (unsigned long long)ours, bad ? "NO" : "yes");
  if(bad) return 1;
  memset(p, 0, LEN);

  if(kread8((uint64_t)K_POOL)) {
    say("STOP: the pool filled up in the meantime");
    return 1;
  }
  int rc = kernel_copyin(&ours, K_POOL, 8);
  uint64_t pool = kread8((uint64_t)K_POOL);
  say("pool written -> %d, reads back 0x%llx: %s", rc, (unsigned long long)pool, pool == ours ? "OK" : "WRONG");
  printf("HOLDING. Log: " DIR_ "/qr_buf.log\n");
  fflush(stdout);

  /* From here the kernel is NOT read while games start, freeze, wake or close: the list of
   * games is read without the kernel's lock, and a read at the wrong moment could stop the console.
   * It is read once when LOOK_FILE appears, and after STOP_FILE (then every 2 s until we can go). */
  int stopping = 0;
  for(;; sleep(1)) {
    int look = !access(LOOK_FILE, F_OK);
    if(look) unlink(LOOK_FILE);
    if(!stopping && !access(STOP_FILE, F_OK)) {
      stopping = 1;
      say("asked to stop");
    }
    if(!look && !stopping) continue;
    pool = kread8((uint64_t)K_POOL);
    int n = holders(ours, &games);
    say("pool: %s, games %d, our buffer in use by %d", !pool ? "empty" : pool == ours ? "ours" : pool == theirs ? "the kernel's" : "UNKNOWN",
        games, n);
    if(!stopping) continue;
    if(n) { /* a game uses our buffer: stay */
      sleep(1);
      continue;
    }
    if(pool == ours) { /* give the kernel its own buffer back, unless a game still holds it */
      uint64_t back = holders(theirs, &games) ? 0 : theirs;
      kernel_copyin(&back, K_POOL, 8);
      say("our pointer is out, pool now 0x%llx", (unsigned long long)kread8((uint64_t)K_POOL));
      sleep(1);
      if(holders(ours, &games)) continue;
    }
    break;
  }
  munmap(p, LEN);
  sceKernelReleaseDirectMemory(at, LEN);
  unlink(STOP_FILE);
  say("DONE, memory given back");
  return 0;
}
#endif

int main(void) {
  uint32_t fw = kernel_get_fw_version();
  if(fw >> 16 != 0x1340) {
    printf("STOP: firmware %08x, only made for 13.40\n", fw);
    return 1;
  }
  uint64_t vm = kread8((uint64_t)kernel_get_proc(getpid()) + (uint64_t)KERNEL_OFFSET_PROC_P_VMSPACE);
  if(!kptr(vm)) return 1;
  uint64_t pmap = vm + (uint64_t)KERNEL_OFFSET_VMSPACE_VM_PMAP;
  g_cr3 = kread8(pmap + 40);
  g_dmap = kread8(pmap + 32) - g_cr3;
  if(!g_cr3 || (g_cr3 & 0xfff) || g_cr3 >= 0x500000000ull || !kptr(g_dmap) || (g_dmap & 0x3fffffff)) {
    printf("STOP: page table does not look right\n");
    return 1;
  }

#ifdef QR_HOLD
  setvbuf(stdout, NULL, _IONBF, 0);
  return hold();
#endif
  uint64_t pool = kread8((uint64_t)K_POOL), g = kread8((uint64_t)K_GAMES);
  printf("pool: 0x%llx (%s), graphics state 0x%x\n", (unsigned long long)pool, pool ? "buffer available" : "EMPTY",
         kernel_getint(K_STATE));
  if(pool) printf("  the kernel's own buffer: physical 0x%llx\n", (unsigned long long)phys(pool));
  for(int n = 0; kptr(g) && n < 8; n++, g = kread8(g)) {
    uint64_t pr = kread8(g + 8), b = kread8(g + 0x3120);
    int pid = -1;
    if(kptr(pr)) kernel_copyout((intptr_t)(pr + 0xbc), &pid, 4);
    printf("  game pid %d holds buffer 0x%llx, physical 0x%llx\n", pid, (unsigned long long)b,
           (unsigned long long)(kptr(b) ? phys(b) : 0));
  }

  printf("need %llu bytes in one piece; direct memory here: %llu MB\n", (unsigned long long)BUF_LEN,
         (unsigned long long)(sceKernelGetDirectMemorySize() >> 20));
  int found = 0;
  for(int way = 0; way < 2 && !found; way++) {
    off_t at = 0;
    void *p = NULL;
    int rc = way ? sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), LEN, 0x200000, 0, &at)
                 : sceKernelAllocateMainDirectMemory(LEN, 0x200000, 0, &at);
    printf("way %d: allocate -> 0x%08x\n", way + 1, (unsigned)rc);
    if(rc) continue;
    rc = sceKernelMapDirectMemory(&p, LEN, PROT_READ | PROT_WRITE, 0, at, 0x200000);
    printf("way %d: map -> 0x%08x\n", way + 1, (unsigned)rc);
    if(!rc) {
      memset(p, 0, LEN);
      found = !one_piece("way 1/2 direct memory", p);
      munmap(p, LEN);
    }
    sceKernelReleaseDirectMemory(at, LEN);
  }
  if(!found) { /* ordinary memory: usually scattered, but large blocks can end up side by side */
    void *p = mmap(NULL, LEN, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_ALIGNED(21), -1, 0);
    printf("way 3: ordinary memory -> %p\n", p);
    if(p != MAP_FAILED) {
      memset(p, 0, LEN);
      found = !one_piece("way 3 ordinary memory", p);
      munmap(p, LEN);
    }
  }
  printf("RESULT: %s\nDONE\n", found ? "usable memory found" : "no usable memory this way");
  return 0;
}
