/* qr_find: finds the kernel addresses Quick Resume needs, on any firmware. READ ONLY: it changes nothing.
 *
 * Quick Resume's programs carry fixed addresses for firmware 13.40. This program looks for the same
 * places by the shape of the code around them and writes a small report: every address as an offset from
 * the start of the kernel, how it was found and how many places matched. One match = found; none or
 * several = not found, and nothing is guessed. The report holds addresses and counts only, no kernel code.
 *
 * It READS KERNEL CODE. That only works in a start where the hypervisor has been opened (Byepervisor), and
 * only BEFORE the first rest mode: reading kernel code after a rest-mode wake stops the console. The
 * program checks that the code pages are marked writable and stops if they are not; it cannot see whether
 * the console has been through rest mode. Run it right after Byepervisor's wake.
 *
 * For the structure checks at the end, have ONE game running. Without a game they are skipped.
 * Best run before Quick Resume's starter; with the starter already run, the two code places are
 * recognised in their changed form.
 *
 * Report: <log folder>/qr_find_<firmware>.txt (M.2, else internal drive, else USB), and back over the
 * connection that sent the file.
 *
 * Host test (no console): cc -DQR_HOST -O2 -o qr_find_host qr_find.c && ./qr_find_host kernel.bin
 * where kernel.bin is a kernel copy that starts at the kernel's first byte. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef QR_HOST
static FILE *g_file;
static uint64_t TEXT = 0x84390000ull, DATA = 0x85040000ull;
static int kr(uint64_t a, void *b, size_t n) {
  memset(b, 0, n);
  if(a < TEXT || fseek(g_file, (long)(a - TEXT), SEEK_SET)) return -1;
  return fread(b, 1, n, g_file) ? 0 : -1;
}
#else
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <ps5/kernel.h>
static uint64_t TEXT, DATA;
static int kr(uint64_t a, void *b, size_t n) { return kernel_copyout((intptr_t)a, b, n); }
typedef struct { char useless[45]; char message[3075]; } notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
#endif

#define REF 0x84390000ull /* the reference base Quick Resume's sources use: reported = REF + offset in the kernel */
#define R(a) ((unsigned long long)((a) ? REF + ((a) - TEXT) : 0))
#define CH   0x4000u
#define KEEP 64u
#define MAXH 16

static char g_rep[24000];
static size_t g_len;
static void say(const char *fmt, ...) {
  char line[600];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(line, sizeof(line) - 1, fmt, ap);
  va_end(ap);
  if(n < 0) return;
  if((size_t)n > sizeof(line) - 2) n = (int)sizeof(line) - 2;
  line[n++] = '\n';
  fwrite(line, 1, (size_t)n, stdout);
  fflush(stdout);
  if(g_len + (size_t)n < sizeof(g_rep)) {
    memcpy(g_rep + g_len, line, (size_t)n);
    g_len += (size_t)n;
  }
}

static uint64_t k8(uint64_t a) {
  uint64_t v = 0;
  return kr(a, &v, 8) ? 0 : v;
}
static int32_t s32(const uint8_t *p) {
  int32_t v;
  memcpy(&v, p, 4);
  return v;
}
static uint32_t u32(const uint8_t *p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

/* ---- the code shapes. "??" = any byte. ---- */
enum { ENC, DEC, ENC2, DEC2, GAMES, POOL, CUR1, CUR2, ACM1, ACM2, RND, NPAT };
static struct pat {
  const char *name, *hex;
  uint8_t b[48], m[48];
  unsigned len, hits;
  uint64_t at[MAXH];
  uint8_t got[MAXH][48];
} P[NPAT] = {
  [ENC] = {.name = "number place, encrypt (original code)", .hex = "66 c7 85 ?? ?? ff ff 14 00 89 bd ?? ?? ff ff c7 85 ?? ?? ff ff 00 00 00 00"},
  [DEC] = {.name = "number place, decrypt (original code)", .hex = "66 c7 85 ?? ?? ff ff 15 00 89 bd ?? ?? ff ff c7 85 ?? ?? ff ff 00 00 00 00"},
  [ENC2] = {.name = "number place, encrypt (changed by Quick Resume)", .hex = "66 c7 85 ?? ?? ff ff 14 00 48 8b 05 ?? ?? ?? ?? 48 89 85 ?? ?? ff ff 66 90"},
  [DEC2] = {.name = "number place, decrypt (changed by Quick Resume)", .hex = "66 c7 85 ?? ?? ff ff 15 00 48 8b 05 ?? ?? ?? ?? 48 89 85 ?? ?? ff ff 66 90"},
  [GAMES] = {.name = "game list (unlink a game, give its buffer back)", .hex = "48 8b 00 48 89 05 ?? ?? ?? ?? ?? 8b ?? ?? ?? 00 00 e8 ?? ?? ?? ??"},
  [POOL] = {.name = "buffer pool (take the buffer)", .hex = "48 8b 1d ?? ?? ?? ?? 48 85 db 74 ?? be ?? ?? ?? ?? 48 89 df 48 c7 05 ?? ?? ?? ?? 00 00 00 00 e8"},
  [CUR1] = {.name = "current buffer (set at swap-in)", .hex = "49 8d 47 08 44 89 35 ?? ?? ?? ?? 4c 89 3d ?? ?? ?? ?? 48 89 05 ?? ?? ?? ??"},
  [CUR2] = {.name = "current buffer (set at launch)", .hex = "c7 05 ?? ?? ?? ?? 00 00 20 00 4c 89 35 ?? ?? ?? ??"},
  [ACM1] = {.name = "table (clear one row's list)", .hex = "48 8d 15 ?? ?? ?? ?? 48 69 c7 ?? ?? 00 00 c7 44 10 ?? 00 00 00 00 48 c7 84 10 ?? ?? 00 00 00 00 00 00"},
  [ACM2] = {.name = "table (copy one row's list)", .hex = "48 8d 35 ?? ?? ?? ?? 48 69 d0 ?? ?? 00 00 48 69 c9 ?? ?? 00 00 8b 7c 31 ?? 89 7c 32 ??"},
  [RND] = {.name = "stack-protector array (filled at start)", .hex = "48 0f c7 f1 48 89 0d ?? ?? ?? ??"},
};

static void parse(void) {
  for(int i = 0; i < NPAT; i++) {
    const char *s = P[i].hex;
    unsigned n = 0;
    while(*s && n < sizeof(P[i].b)) {
      if(*s == ' ') {
        s++;
        continue;
      }
      if(s[0] == '?') {
        P[i].m[n] = 0;
        P[i].b[n] = 0;
      } else {
        P[i].m[n] = 0xff;
        P[i].b[n] = (uint8_t)strtoul((char[]){s[0], s[1], 0}, NULL, 16);
      }
      n++;
      s += 2;
    }
    P[i].len = n;
  }
}

/* One pass over the kernel code. With canary != 0 it also counts everything that could be a reference to
 * each of the first 8 qwords of the stack-protector array (an upper bound: chance byte runs count too). */
static uint64_t g_cref[8];
static int pass(uint64_t canary, int patterns) {
  static uint8_t buf[KEEP + CH + 8];
  unsigned have = 0;
  int bad = 0;
  for(uint64_t a = TEXT; a < DATA; a += CH) {
    if(kr(a, buf + have, CH)) {
      bad++;
      have = 0;
      continue;
    }
    unsigned n = have + CH;
    uint64_t base = a - have; /* address of buf[0] */
    /* A position is handled once: when at least KEEP bytes follow it in the buffer (or at the very end). */
    unsigned stop = a + CH >= DATA ? n : n - KEEP;
    unsigned start = have ? 0 : 0;
    for(unsigned i = start; i < stop; i++) {
      if(patterns)
        for(int p = 0; p < NPAT; p++) {
          struct pat *q = &P[p];
          if(i + q->len > n || ((buf[i] ^ q->b[0]) & q->m[0])) continue;
          unsigned j = 1;
          while(j < q->len && !((buf[i + j] ^ q->b[j]) & q->m[j])) j++;
          if(j < q->len) continue;
          if(q->hits < MAXH) {
            q->at[q->hits] = base + i;
            memcpy(q->got[q->hits], buf + i, q->len);
          }
          q->hits++;
        }
      if(canary && i + 4 <= n) {
        uint64_t t = base + i + 4 + (uint64_t)(int64_t)s32(buf + i);
        for(int e = 0; e < 3; e++) {
          uint64_t tt = t + (uint64_t)(e == 0 ? 0 : e == 1 ? 1 : 4);
          if(tt >= canary && tt < canary + 64 && !((tt - canary) & 7)) g_cref[(tt - canary) >> 3]++;
        }
      }
    }
    /* keep the tail for shapes that cross a chunk border */
    if(stop < n) {
      memmove(buf, buf + stop, n - stop);
      have = n - stop;
    } else have = 0;
  }
  return bad;
}

static uint64_t rip(const struct pat *q, int h, unsigned dispat, unsigned after) { /* target of a rip-relative field */
  return q->at[h] + dispat + 4 + after + (uint64_t)(int64_t)s32(q->got[h] + dispat);
}

/* After the 16 replaced bytes the original code must not use rax before it is written again or a call is
 * made, because the change loads the number through rax. Known harmless forms only; anything else = 0. */
static int rax_free(uint64_t at) {
  uint8_t c[64];
  if(kr(at, c, sizeof(c))) return 0;
  for(unsigned i = 0; i + 8 < sizeof(c);) {
    uint8_t r = c[i], o = c[i + 1], m = c[i + 2];
    if(r == 0xe8) return 1;                                      /* call: rax is not an argument */
    if(r >= 0xb8 && r <= 0xbf) {                                 /* mov r32, imm32 */
      if(r == 0xb8) return 1;
      i += 5;
      continue;
    }
    if((r & 0xf0) == 0x40 && (o & 0xf8) == 0xb8) {               /* mov r32 (r8d..r15d or with rex), imm32 */
      i += 6;
      continue;
    }
    if((r & 0xf8) == 0x48 && (o == 0x89 || o == 0x8d || o == 0x8b)) {
      unsigned reg = ((m >> 3) & 7) | ((r & 4) ? 8 : 0), rm = (m & 7) | ((r & 1) ? 8 : 0), mod = m >> 6;
      if(mod == 3) {                                             /* register to register */
        unsigned src = o == 0x89 ? reg : rm, dst = o == 0x89 ? rm : reg;
        if(src == 0) return 0;
        if(dst == 0) return 1;
        i += 3;
        continue;
      }
      if((m & 7) == 5 && (mod == 1 || mod == 2)) {               /* [rbp + d8/d32] */
        if(o == 0x89 && reg == 0) return 0;                      /* stores rax */
        if(o != 0x89 && reg == 0) return 1;                      /* loads rax */
        i += mod == 1 ? 4 : 7;
        continue;
      }
    }
    return 0;
  }
  return 0;
}

#ifndef QR_HOST
static uint64_t g_dmap, g_cr3;
static int writable(uint64_t va) { /* present and writable at every level of this process's page table */
  uint64_t table = g_cr3;
  for(int s = 39; s >= 12; s -= 9) {
    uint64_t e = k8(g_dmap + table + ((va >> s) & 511) * 8);
    if((e & 3) != 3) return 0;
    if(s == 12 || (s < 39 && (e & 128))) return 1;
    table = e & 0x000ffffffffff000ull;
    if(table >= 0x500000000ull) return 0;
  }
  return 0;
}
#endif

static int one(int p) { return P[p].hits == 1; }
static const char *verdict(int ok) { return ok ? "FOUND" : "NOT FOUND"; }

int main(int argc, char **argv) {
  unsigned long fw = 0;
  (void)fw;
  (void)argc;
  (void)argv;
  parse();
#ifdef QR_HOST
  if(argc < 2 || !(g_file = fopen(argv[1], "rb"))) {
    fprintf(stderr, "usage: qr_find_host <kernel copy that starts at the kernel's first byte> [code size in hex]\n");
    return 2;
  }
  if(argc > 2) DATA = TEXT + strtoull(argv[2], NULL, 16);
  say("qr_find 2, host test on a kernel copy (code size 0x%llx)", (unsigned long long)(DATA - TEXT));
#else
  fw = kernel_get_fw_version();
  TEXT = (uint64_t)KERNEL_ADDRESS_TEXT_BASE;
  DATA = (uint64_t)KERNEL_ADDRESS_DATA_BASE;
  say("qr_find 2, firmware %02lx.%02lx (raw %08lx)", (fw >> 24) & 0xff, (fw >> 16) & 0xff, fw);
  if(!TEXT || !DATA || DATA <= TEXT || DATA - TEXT > 0x4000000ull || (TEXT >> 47) != 0x1ffff) {
    say("STOP: the payload SDK gave no usable kernel base for this firmware. Nothing was read.");
    return 1;
  }
  uint64_t vm = k8((uint64_t)kernel_get_proc(getpid()) + (uint64_t)KERNEL_OFFSET_PROC_P_VMSPACE);
  uint64_t pmap = vm + (uint64_t)KERNEL_OFFSET_VMSPACE_VM_PMAP;
  g_cr3 = k8(pmap + 40);
  g_dmap = k8(pmap + 32) - g_cr3;
  if((vm >> 47) != 0x1ffff || !g_cr3 || (g_cr3 & 0xfff) || g_cr3 >= 0x500000000ull || (g_dmap >> 47) != 0x1ffff) {
    say("STOP: this process's page table does not look as expected, so it cannot be checked whether kernel code may be read. Nothing was read.");
    return 1;
  }
  if(!writable(TEXT) || !writable(TEXT + (DATA - TEXT) / 2) || !writable(DATA - 0x1000)) {
    say("STOP: kernel code pages are not marked writable in this start. The hypervisor has not been opened (Byepervisor), and reading kernel code would stop the console. Nothing was read.");
    return 1;
  }
  say("kernel code pages are marked writable; code size 0x%llx", (unsigned long long)(DATA - TEXT));
#endif
  say("addresses below are written as 0x84390000 + offset in the kernel, the form Quick Resume's sources use");
  say("");

  int bad = pass(0, 1);
  if(bad) say("NOTE: %d of %llu blocks of kernel code could not be read", bad, (unsigned long long)((DATA - TEXT) / CH));
  say("-- shapes: how many places matched (1 = good) --");
  for(int p = 0; p < NPAT; p++) say("  %-52s %u", P[p].name, P[p].hits);
  say("");

  /* 1. the two number places */
  uint64_t site[2] = {0, 0};
  uint32_t frame[2] = {0, 0};
  int changed[2] = {0, 0}, raxok[2] = {0, 0}, ok_site[2] = {0, 0};
  uint64_t slot_now[2] = {0, 0};
  for(int i = 0; i < 2; i++) {
    int o = i ? DEC : ENC, c = i ? DEC2 : ENC2;
    if(P[o].hits + P[c].hits != 1) continue;
    struct pat *q = P[o].hits ? &P[o] : &P[c];
    changed[i] = !P[o].hits;
    site[i] = q->at[0] + 9;
    int32_t dcmd = s32(q->got[0] + 3);
    if(!changed[i]) {
      int32_t dnum = s32(q->got[0] + 11), dhi = s32(q->got[0] + 17);
      frame[i] = (uint32_t)dnum;
      ok_site[i] = dnum == dcmd + 8 && dhi == dnum + 4;
      raxok[i] = rax_free(site[i] + 16);
    } else {
      int32_t dnum = s32(q->got[0] + 19);
      frame[i] = (uint32_t)dnum;
      ok_site[i] = dnum == dcmd + 8;
      raxok[i] = 1;
      slot_now[i] = rip(q, 0, 12, 0);
    }
  }
  say("-- 1. the two number places (kernel CODE) --");
  for(int i = 0; i < 2; i++) {
    say("  %s: %s  0x%llx  frame field 0x%08x%s", i ? "decrypt" : "encrypt", verdict(site[i] && ok_site[i]), R(site[i]), frame[i],
        changed[i] ? "  (already changed by Quick Resume)" : "");
    if(site[i] && !changed[i]) say("     16 bytes to replace: as expected %s; rax free after them: %s", ok_site[i] ? "yes" : "NO", raxok[i] ? "yes" : "NOT CONFIRMED");
    if(changed[i]) say("     reads its number from 0x%llx", R(slot_now[i]));
  }

  /* 2. the stack-protector array and its spare entries */
  uint64_t can = 0;
  int rn = (int)(P[RND].hits > MAXH ? MAXH : P[RND].hits), contiguous = rn > 0;
  for(int h = 0; h < rn; h++) {
    uint64_t t = rip(&P[RND], h, 7, 0);
    if(!h) can = t;
    else if(t != can + 8ull * (unsigned)h) contiguous = 0;
  }
  /* the canary pointer loaded in the prologue of the two functions must be the array's first entry */
  int same = 0;
  for(int i = 0; i < 2 && can; i++) {
    uint8_t pre[0x48];
    uint64_t m = site[i] ? site[i] - 9 : 0;
    if(!m || kr(m - sizeof(pre), pre, sizeof(pre))) continue;
    for(int j = (int)sizeof(pre) - 7; j >= 0; j--)
      if((pre[j] & 0xfb) == 0x48 && pre[j + 1] == 0x8d && (pre[j + 2] & 0xc7) == 0x05) {
        same += m - sizeof(pre) + (unsigned)j + 7 + (uint64_t)(int64_t)s32(pre + j + 3) == can;
        break;
      }
  }
  say("");
  say("-- 2. stack-protector array (kernel data; two spare entries hold the numbers) --");
  say("  array: %s  0x%llx  entries filled at start: %d%s; the two functions load entry 0 from it: %s", verdict(can && contiguous && rn >= 3), R(can), rn,
      contiguous ? "" : " (NOT in one row)", same == 2 ? "yes" : "NOT CONFIRMED");
  uint64_t spare[2] = {0, 0};
  if(can && contiguous && rn >= 3 && rn <= 8) {
    (void)pass(can, 0);
    say("  possible references in all kernel code, per entry (the fill at start counts as 1):");
    for(int e = 0; e < rn; e++) say("    entry %d  0x%llx  %llu", e, R(can + 8ull * (unsigned)e), (unsigned long long)g_cref[e]);
    if(g_cref[rn - 2] == 1 && g_cref[rn - 1] == 1) {
      spare[0] = can + 8ull * (unsigned)(rn - 2);
      spare[1] = can + 8ull * (unsigned)(rn - 1);
    }
    say("  spare entries (only touched by the fill at start): %s  encrypt 0x%llx  decrypt 0x%llx", verdict(spare[0] != 0), R(spare[0]), R(spare[1]));
  } else if(can) say("  entries not counted: more than 8, or not in one row");

  /* 3. game list and buffer pool */
  uint64_t games = 0, pool1 = 0, pool2 = 0, buflen = 0, giveback = 0;
  uint32_t bufoff = 0;
  int okg = 0, okp = 0;
  if(one(GAMES)) {
    const uint8_t *g = P[GAMES].got[0];
    okg = (g[10] & 0xfa) == 0x48 && g[11] == 0x8b && (g[12] & 0xf8) == 0xb8; /* mov rdi, [reg + d32] */
    games = rip(&P[GAMES], 0, 6, 0);
    bufoff = u32(g + 13);
    giveback = P[GAMES].at[0] + 22 + (uint64_t)(int64_t)s32(g + 18);
    uint8_t f[0x40];
    if(giveback >= TEXT && giveback < DATA && !kr(giveback, f, sizeof(f)))
      for(unsigned j = 0; j + 8 <= sizeof(f); j++)
        if(f[j] == 0x48 && f[j + 1] == 0x89 && f[j + 2] == 0x3d && f[j + 7] == 0xc3) { /* mov [rip+x], rdi ; ret */
          pool1 = giveback + j + 7 + (uint64_t)(int64_t)s32(f + j + 3);
          break;
        }
  }
  if(one(POOL)) {
    pool2 = rip(&P[POOL], 0, 3, 0);
    okp = rip(&P[POOL], 0, 23, 4) == pool2;
    buflen = u32(P[POOL].got[0] + 13);
  }
  say("");
  say("-- 3. game list and buffer pool (kernel data) --");
  say("  game list head: %s  0x%llx   a game's buffer pointer is at +0x%x in its entry", verdict(games && okg), R(games), bufoff);
  say("  buffer pool:    %s  0x%llx   (by the take routine 0x%llx, by the give-back routine 0x%llx)   buffer size 0x%llx", verdict(pool2 && okp && pool1 == pool2), R(pool2), R(pool2), R(pool1),
      (unsigned long long)buflen);

  /* 4. current buffer */
  uint64_t cur1 = one(CUR1) ? rip(&P[CUR1], 0, 14, 0) : 0, cur2 = one(CUR2) ? rip(&P[CUR2], 0, 13, 0) : 0;
  say("");
  say("-- 4. current-buffer value (kernel data) --");
  say("  %s  0x%llx   (swap-in code says 0x%llx, launch code says 0x%llx)", verdict(cur1 && cur1 == cur2), R(cur1 ? cur1 : cur2), R(cur1), R(cur2));

  /* 5. the table */
  uint64_t acm1 = one(ACM1) ? rip(&P[ACM1], 0, 3, 0) : 0, acm2 = one(ACM2) ? rip(&P[ACM2], 0, 3, 0) : 0;
  uint32_t row = one(ACM1) ? u32(P[ACM1].got[0] + 10) : 0, cntoff = one(ACM1) ? P[ACM1].got[0][17] : 0, ptroff = one(ACM1) ? u32(P[ACM1].got[0] + 26) : 0;
  int rowsame = one(ACM2) && u32(P[ACM2].got[0] + 10) == row && P[ACM2].got[0][24] == cntoff;
  say("");
  say("-- 5. the table the guard corrects (kernel data) --");
  say("  %s  0x%llx   row size 0x%x, a list's count at +0x%x and pointer at +0x%x; second routine agrees: %s", verdict(acm1 && acm1 == acm2), R(acm1 ? acm1 : acm2), row, cntoff, ptroff,
      rowsame ? "yes" : "NO");

  /* 6. live structure checks: need one running game */
  say("");
  say("-- 6. structure checks on live data --");
  uint64_t cur = cur1 && cur1 == cur2 ? cur1 : 0, v = cur ? k8(cur) : 0, head = games && okg ? k8(games) : 0;
  int ngames = 0, bufat = 0, wave = -1;
  uint32_t stride = 0, first = 0, step = 0, count = 0;
  if(!cur || !games) say("  skipped: the current-buffer value or the game list was not found");
  else if((v >> 47) != 0x1ffff) say("  skipped: no game's buffer is current (value 0x%llx). Start ONE game and run this again for these checks.", (unsigned long long)v);
  else {
    /* The pool buffer (A53MM) is not the current buffer above (ACM's): they are two different buffers.
     * With one game and no Quick Resume, the game holds the pool's only buffer, so the pool is empty and
     * the game's entry has a kernel pointer where the code says the buffer pointer is. */
    for(uint64_t g = head; (g >> 47) == 0x1ffff && ngames < 8; g = k8(g)) ngames++;
    uint64_t theirs = (head >> 47) == 0x1ffff && bufoff ? k8(head + bufoff) : 0, inpool = pool2 ? k8(pool2) : 0;
    bufat = (theirs >> 47) == 0x1ffff;
    say("  games in the list: %d; first entry holds a kernel pointer at +0x%x: %s; pool is %s", ngames, bufoff, bufat ? "yes" : "NO",
        !pool2 ? "not found" : inpool ? "NOT empty (Quick Resume's second buffer, or no game holds it)" : "empty, as expected with one game");
    uint64_t lim = 0x1000000ull; /* the current buffer is ACM's; its size is not known here, 16 MB is a generous bound */
    if(acm1 && acm1 == acm2 && row && ptroff)
      for(int r = 0; r < 8 && wave < 0; r++) {
        uint64_t rb = acm1 + (uint64_t)row * (unsigned)r, p0 = k8(rb + ptroff);
        if(p0 < v || p0 >= v + lim) continue;
        wave = r;
        first = (uint32_t)(p0 - v);
        count = (uint32_t)k8(rb + cntoff);
        for(uint32_t s = 8; s < row; s += 8) {
          uint64_t q = k8(rb + ptroff + s);
          if(q > p0 && q < v + lim) {
            stride = s;
            step = (uint32_t)(q - p0);
            break;
          }
        }
      }
    if(wave < 0) say("  table: no row points into the current buffer");
    else say("  table: row %d points into the current buffer; lists every 0x%x bytes in the row; first list at buffer +0x%x, next +0x%x further; entries 0x%x", wave, stride, first, step, count);
  }

  /* summary and a line that can be pasted into a table of firmwares */
  int found = (site[0] && ok_site[0]) + (site[1] && ok_site[1]) + (spare[0] != 0) + (games && okg) + (pool2 && okp && pool1 == pool2) + (cur != 0) + (acm1 && acm1 == acm2);
  say("");
  say("-- summary: %d of 7 found --", found);
  say("  13.40 for comparison: encrypt 0x850396d4 decrypt 0x850397f5 spare 0x87c9c340 0x87c9c348 games 0x87de8438 (+0x3120) pool 0x87d51cb8 (0x88ffe8) current 0x87a464d8 table 0x87ecc090 (row 0x220, +0x78, +0x80; row 1, every 0x88, +0xb848, +0x800, 0x100)");
  say("  this firmware:        encrypt 0x%llx decrypt 0x%llx spare 0x%llx 0x%llx games 0x%llx (+0x%x) pool 0x%llx (0x%llx) current 0x%llx table 0x%llx (row 0x%x, +0x%x, +0x%x; row %d, every 0x%x, +0x%x, +0x%x, 0x%x)",
      R(site[0]), R(site[1]), R(spare[0]), R(spare[1]), R(games), bufoff, R(pool2), (unsigned long long)buflen, R(cur), R(acm1), row, cntoff, ptroff, wave, stride, first, step, count);
  say("  rax free at both number places: %s", raxok[0] && raxok[1] ? "yes" : "NOT CONFIRMED");
  say("DONE");

#ifndef QR_HOST
  static const char *dirs[] = {"/mnt/ext1/quickresume", "/data/quickresume", "/mnt/usb0/quickresume"};
  char path[120] = "";
  for(unsigned d = 0; d < 3; d++) {
    mkdir(dirs[d], 0777);
    snprintf(path, sizeof(path), "%s/qr_find_%02lx%02lx.txt", dirs[d], (fw >> 24) & 0xff, (fw >> 16) & 0xff);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if(fd < 0) {
      path[0] = 0;
      continue;
    }
    (void)write(fd, g_rep, g_len);
    fsync(fd);
    close(fd);
    break;
  }
  notify_request_t r;
  memset(&r, 0, sizeof(r));
  snprintf(r.message, sizeof(r.message), "Quick Resume finder: %d of 7 found.\n%s", found, path[0] ? path : "No report file could be written.");
  sceKernelSendNotificationRequest(0, &r, sizeof(r), 0);
#endif
  return 0;
}
