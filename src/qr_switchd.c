/* qr_switchd: the ACM table guard plus the security processor's slot numbers, for TWO games kept at once.
 * Needs a start in which kernel code is writable (Byepervisor, run by the owner); without that it
 * says so and does part 1 only.
 *
 * Part 1: keeps ACM's "wave 1" table pointing at the CURRENT game's buffer, so a game
 * that comes back from the SSD can start its wave. Firmware 13.40.
 *
 * Why: the table at 87ecc090 + 0x220 (four lists: count at +0x78 + k*0x88,
 * pointer at +0x80 + k*0x88) is set only when a game is LAUNCHED, to that game's buffer + 0xb848 +
 * k*0x800 with 0x100 entries each. The kernel's swap-in handler sets the global 87a464d8 to the
 * returning game's buffer but leaves the table on the game that was launched last.
 *
 * What it does: every millisecond it reads the global. When it holds a kernel address K and the
 * table is not K's, it writes the four counts and pointers for K. That is exactly what the launch
 * code would have written for that game. Kernel DATA only (4 x 12 bytes). It never writes while
 * the global is 0 (no game's memory is in).
 *
 * Part 2: the kernel encrypts a game's graphics page tables when the game is swapped out
 * (sceSblTmrEncAmmPt, 850396a0) and decrypts them when it comes back (sceSblTmrDecAmmPt, 850397d0),
 * always with number 0. The security processor keeps one state per number, so two swapped-out games
 * need two numbers (shown 2026-12-24 01:03 and 01:33). In a switch the kernel first encrypts the
 * game that leaves, then decrypts the game that returns. So while game with number s is the one
 * running, encrypt must send s and decrypt the other number.
 * The first game seen gets number 0, the second number 1 (told apart by their ACM buffer address,
 * which a game keeps for its whole life). A third game: numbers left as they are, logged.
 *
 * v2 (2026-12-24): after a rest-mode wake, READING kernel code from a payload stops the system
 * (seen 16:16 and 16:40), while the changed code keeps running and kernel data stays writable.
 * So the code is changed ONCE at start: both functions load their number from a kernel data qword
 * (mov rax,[rip+place] ; mov [rbp-X],rax ; nop2, 16 bytes each). After that this program never
 * reads or writes kernel code again; at each switch it writes the two data qwords.
 * START IT ONLY IN A FRESH BYEPERVISOR START, BEFORE ANY REST MODE. If the two number places
 * already hold 0/1 it takes the code as changed and does not read it.
 * v3 (2026-12-24): a number is freed when its game has been closed (checked against the A53MM game
 * list by process id, 3 s after a game's memory became current), so one of the two games can be
 * replaced by another without a restart.
 * v4 (2026-12-25): v3 decided every millisecond while a game was current, because the line that
 * marks a stay as decided was lost. It worked, but read the game list about 500 times a second and
 * wrote a log line each time (42 MB in 14 minutes). v4 decides once per stay again.
 * v6 (2026-12-25): part 3, one message to the menu helper per decision (see below). No database
 * code in this program (v5 had it on a thread; a fault there would have taken the guard down).
 * v7 (2026-12-25): tells the helper "run", "frozen" and "gone"; checks about every 2 s whether a
 * kept game has been closed (v4 to v6 noticed only at the next switch).
 * v8 (2026-12-25): tells the helper "clear" the moment a game's memory leaves (start of a switch).
 * Stop: create /mnt/ext1/quickresume/acvd_stop (both numbers set to 0 = original behaviour; code
 * left as it is). Log: /mnt/ext1/quickresume/qr_acvd.log */
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <ps5/kernel.h>

#define DIR_ "/mnt/ext1/quickresume"
#define BASE 0x84390000ull
#define K(a) ((uint64_t)KERNEL_ADDRESS_TEXT_BASE + ((a) - BASE))
#define TAB (K(0x87ecc090ull) + 0x220)
#define GLOBAL K(0x87a464d8ull)

static int g_log = -1;
static void say(const char *fmt, ...) {
  char msg[400], line[460];
  struct timespec t;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  clock_gettime(CLOCK_MONOTONIC, &t);
  int n = snprintf(line, sizeof(line), "acvd: [%lld.%03ld] %s\n", (long long)t.tv_sec, t.tv_nsec / 1000000, msg);
  (void)write(1, line, (size_t)n);
  if(g_log >= 0) {
    (void)write(g_log, line, (size_t)n);
    fsync(g_log);
  }
}

static uint64_t kread8(uint64_t a) {
  uint64_t v = 0;
  return kernel_copyout((intptr_t)a, &v, 8) ? 0 : v;
}

/* ---- part 2: the numbers. Kernel CODE is changed once; after that only kernel DATA is written ---- */
#define N 16
/* Two spare qwords: elements 6 and 7 of the stack-protector array at 87c9c310, of which compiled code
 * only reads element 0 (static analysis of a 13.40 dump; see docs/HOW_IT_WORKS.md). NEVER write 87c9c310 itself. */
#define ENC_AT 0x87c9c340ull
#define DEC_AT 0x87c9c348ull
static const struct { const char *name; uint64_t at; uint8_t disp; uint64_t data; } site[2] = {
  {"encrypt", 0x850396d4ull, 0x50, ENC_AT}, {"decrypt", 0x850397f5ull, 0x60, DEC_AT}};
static uint64_t g_dmap, g_cr3;

static int writable(uint64_t va) {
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
static void original(int i, uint8_t *o) { /* mov [rbp-X],edi ; mov dword [rbp-X+4],0 */
  const uint8_t t[N] = {0x89, 0xbd, site[i].disp, 0xfe, 0xff, 0xff, 0xc7, 0x85, (uint8_t)(site[i].disp + 4), 0xfe, 0xff, 0xff, 0, 0, 0, 0};
  memcpy(o, t, N);
}
static void fromdata(int i, uint8_t *o) { /* mov rax,[rip+data] ; mov [rbp-X],rax ; 2-byte nop */
  uint32_t rel = (uint32_t)(site[i].data - (site[i].at + 7));
  const uint8_t t[N] = {0x48, 0x8b, 0x05, (uint8_t)rel, (uint8_t)(rel >> 8), (uint8_t)(rel >> 16), (uint8_t)(rel >> 24),
                        0x48, 0x89, 0x85, site[i].disp, 0xfe, 0xff, 0xff, 0x66, 0x90};
  memcpy(o, t, N);
}
/* Reads kernel CODE. Only allowed before the first rest-mode wake. -1 unknown, 0 original, 1 takes its number from data. */
static int code_state(int i) {
  uint8_t now[N], want[N];
  if(kernel_copyout((intptr_t)K(site[i].at), now, N)) return -1;
  original(i, want);
  if(!memcmp(now, want, N)) return 0;
  fromdata(i, want);
  return !memcmp(now, want, N) ? 1 : -1;
}
static uint64_t g_wrote[2] = {~0ull, ~0ull};
/* Data only. Game with number s is running: encrypt must send s, decrypt the other. */
static int set_numbers(int s) {
  uint64_t v[2] = {(uint64_t)s, (uint64_t)(1 - s)};
  int bad = 0;
  for(int i = 0; i < 2; i++) {
    uint64_t now = kread8(K(site[i].data));
    if(g_wrote[i] != ~0ull && now != g_wrote[i])
      say("slots: WARNING %s number place held 0x%llx, I last wrote 0x%llx: SOMETHING ELSE WRITES THERE", site[i].name, (unsigned long long)now,
          (unsigned long long)g_wrote[i]);
    bad |= kernel_setlong((intptr_t)K(site[i].data), v[i]);
    g_wrote[i] = v[i];
  }
  return bad;
}
/* 0 = off, 1 = set up now, 2 = was already set up in this start (code not read). *run = number of the running game or -1. */
static int slots_setup(int *run) {
  *run = -1;
  uint64_t e = kread8(K(ENC_AT)), d = kread8(K(DEC_AT));
  say("slots: number places hold 0x%llx (encrypt) 0x%llx (decrypt)", (unsigned long long)e, (unsigned long long)d);
  if(e <= 1 && d <= 1) { /* random until we write them: so the code is already changed in this start. Do not read code. */
    g_wrote[0] = e;
    g_wrote[1] = d;
    if(e != d) *run = (int)e;
    return 2;
  }
  uint64_t vm = kread8((uint64_t)kernel_get_proc(getpid()) + (uint64_t)KERNEL_OFFSET_PROC_P_VMSPACE);
  uint64_t pmap = vm + (uint64_t)KERNEL_OFFSET_VMSPACE_VM_PMAP;
  g_cr3 = kread8(pmap + 40);
  g_dmap = kread8(pmap + 32) - g_cr3;
  if((vm >> 47) != 0x1ffff || !g_cr3 || (g_cr3 & 0xfff) || g_cr3 >= 0x500000000ull || (g_dmap >> 47) != 0x1ffff) return 0;
  for(int i = 0; i < 2; i++)
    if(!writable(K(site[i].at)) || !writable(K(site[i].at) + N - 1)) return 0;
  int st[2] = {code_state(0), code_state(1)};
  if(st[0] || st[1]) { /* only from untouched code; anything else (qr_tmr, qr_switchd_v1 changes) is refused */
    say("slots: kernel code is not the original (state %d %d): nothing changed", st[0], st[1]);
    return 0;
  }
  if(set_numbers(0)) return 0; /* data first: encrypt 0, decrypt 1 */
  if(kread8(K(ENC_AT)) != 0 || kread8(K(DEC_AT)) != 1) return 0;
  int rc[2];
  for(int i = 0; i < 2; i++) {
    uint8_t b[N];
    fromdata(i, b);
    rc[i] = kernel_copyin(b, (intptr_t)K(site[i].at), N);
  }
  st[0] = code_state(0);
  st[1] = code_state(1);
  say("slots: kernel code changed once (writes %d %d, state %d %d). From here on only the two number places are written.", rc[0], rc[1], st[0], st[1]);
  return st[0] == 1 && st[1] == 1 ? 1 : 0;
}

/* v3: who is alive. The A53MM game list (first context at 87de8438: +0 next, +8 process) holds every
 * game, running or frozen. Returns how many, with their process ids; -1 when it does not look right.
 * Read only at one quiet moment: 3 s after a game's memory became current. */
#define K_GAMES 0x87de8438ull
static int alive(int *pids) {
  int n = 0;
  for(uint64_t g = kread8(K(K_GAMES)); (g >> 47) == 0x1ffff; g = kread8(g)) {
    if(n == 4) return -1;
    uint64_t proc = kread8(g + 8);
    int pid = -1;
    if((proc >> 47) != 0x1ffff || kernel_copyout((intptr_t)(proc + (uint64_t)KERNEL_OFFSET_PROC_P_PID), &pid, 4) || pid < 2 || pid > 99999) return -1;
    pids[n++] = pid;
  }
  return n;
}
static int in(int pid, const int *pids, int n) {
  for(int i = 0; i < n; i++)
    if(pids[i] == pid) return 1;
  return 0;
}

/* ---- part 3 (v6): tell the menu helper (qr_menu, a separate program) which game is now running ----
 * One UDP message to 127.0.0.1:9135 with the process id, sent without waiting. Whether the helper
 * runs, answers or fails makes no difference to this program. */
static int g_menu = -1;
static void menu_tell(const char *what, int pid) {
  struct sockaddr_in a;
  char msg[32];
  if(pid < 2) return;
  if(g_menu < 0) g_menu = socket(AF_INET, SOCK_DGRAM, 0);
  if(g_menu < 0) return;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(9135);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  int n = snprintf(msg, sizeof(msg), "%s %d", what, pid);
  (void)sendto(g_menu, msg, (size_t)n, MSG_DONTWAIT, (struct sockaddr *)&a, sizeof(a));
}

static int table_is(uint64_t k) {
  for(int i = 0; i < 4; i++)
    if(kread8(TAB + 0x80 + 0x88ull * (uint64_t)i) != k + 0xb848 + 0x800ull * (uint64_t)i || (uint32_t)kread8(TAB + 0x78 + 0x88ull * (uint64_t)i) != 0x100) return 0;
  return 1;
}

int main(void) {
  signal(SIGPIPE, SIG_IGN); /* the PC hangs up after the first lines; keep running */
  signal(SIGHUP, SIG_IGN);
  signal(SIGTERM, SIG_IGN);
  signal(SIGINT, SIG_IGN);
  mkdir(DIR_, 0777);
  unlink(DIR_ "/acvd_stop");
  g_log = open(DIR_ "/qr_acvd.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if(kernel_get_fw_version() >> 16 != 0x1340) {
    say("STOP: only made for firmware 13.40");
    return 1;
  }
  uint64_t k = kread8(GLOBAL), p0 = kread8(TAB + 0x80);
  /* sanity: the global is 0 or a page-aligned kernel address, and the table looks like a launch left it */
  if((k && ((k >> 47) != 0x1ffff || (k & 0xfff))) || (p0 && ((p0 >> 47) != 0x1ffff || (p0 & 0xfff) != 0x848))) {
    say("STOP: kernel does not look as expected (global 0x%llx, list 0 at 0x%llx)", (unsigned long long)k, (unsigned long long)p0);
    return 1;
  }
  say("start: current game buffer 0x%llx, table list 0 at 0x%llx (%s)", (unsigned long long)k, (unsigned long long)p0,
      !k ? "no game's memory is in" : table_is(k) ? "matches" : "DOES NOT MATCH, will be set");
  int run = -1;
  int slots_on = slots_setup(&run);
  uint64_t game[2] = {0, 0}, stable = 0, since = 0, set_for = 0;
  int miss[2] = {0, 0}; /* v7: checks in a row in which a kept game was not in the game list */
  int gpid[2] = {0, 0}; /* process id of the game in each slot; 0 = not known (then the slot is never freed) */
  if(slots_on == 2 && run >= 0 && k) { /* started again in the same start: the running game has the encrypt number */
    game[run] = k;
    set_for = k;
  }
  say("slot numbers: %s", slots_on == 1 ? "ON, set up now" : slots_on == 2 ? "ON, were already set up in this start (kernel code not read)"
                                                             : "OFF (kernel code not writable in this start, not original, or a check failed)");
  printf("WATCHING%s. Log: " DIR_ "/qr_acvd.log\n", slots_on ? " WITH SLOTS" : "");
  uint64_t last = ~0ull;
  int fixes = 0;
  for(unsigned n = 0;; n++) {
    k = kread8(GLOBAL);
    if(k && (k >> 47) == 0x1ffff && !(k & 0xfff) && !table_is(k)) {
      uint32_t cnt = 0x100;
      int bad = 0;
      uint64_t was = kread8(TAB + 0x80);
      for(int i = 0; i < 4; i++) {
        bad |= kernel_copyin(&cnt, (intptr_t)(TAB + 0x78 + 0x88ull * (uint64_t)i), 4);
        bad |= kernel_setlong((intptr_t)(TAB + 0x80 + 0x88ull * (uint64_t)i), k + 0xb848 + 0x800ull * (uint64_t)i);
      }
      say("fix %d: game buffer 0x%llx is current, table list 0 was 0x%llx -> 0x%llx%s", ++fixes, (unsigned long long)k, (unsigned long long)was,
          (unsigned long long)kread8(TAB + 0x80), bad ? " (A WRITE FAILED)" : "");
    }
    if(k != last) {
      /* v8: a game's memory just left = a switch or a new game is starting. The menu takes the name
       * of the game that becomes active at about this time, and a "(Frozen)" still on it then stays
       * visible in the switcher. So ask the helper to take every mark off NOW; the right one is put
       * back at the decision, 3 s after the next game is in. */
      if(!k && last && last != ~0ull) menu_tell("clear", 2);
      say("current game buffer: 0x%llx", (unsigned long long)k);
      last = k;
    }
    if(slots_on) {
      struct timespec t;
      clock_gettime(CLOCK_MONOTONIC, &t);
      uint64_t ms = (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
      if(k != stable) {
        stable = k;
        since = ms;
        if(!k) set_for = 0; /* a game left: decide again for whatever comes, even at the same address */
      } else if(k && (k >> 47) == 0x1ffff && k != set_for && ms - since >= 3000) {
        set_for = k; /* decide once per stay (v3 lost this line: it then decided, read the game list and logged every millisecond) */
        /* v3: first free the number of a game that has been closed, so another game can take it. */
        int pids[4], np = alive(pids), newpid = 0;
        if(np < 1) say("slots: game list not readable (%d), numbers of closed games are not freed this time", np);
        else {
          for(int i = 0; i < 2; i++)
            if(game[i] && gpid[i] && !in(gpid[i], pids, np)) {
              say("slots: the game with number %d (pid %d, buffer 0x%llx) is gone, number %d is free", i, gpid[i], (unsigned long long)game[i], i);
              menu_tell("gone", gpid[i]);
              game[i] = 0;
              gpid[i] = 0;
            }
          int fresh = 0;
          for(int i = 0; i < np; i++)
            if(pids[i] != gpid[0] && pids[i] != gpid[1]) {
              newpid = pids[i];
              fresh++;
            }
          if(fresh != 1) newpid = 0; /* cannot tell which process is the new game */
        }
        int s = k == game[0] ? 0 : k == game[1] ? 1 : !game[0] ? 0 : !game[1] ? 1 : -1;
        if(s >= 0 && k != game[s]) {
          gpid[s] = newpid;
          say("slots: new game, pid %d, takes number %d (games alive: %d)", newpid, s, np);
        }
        if(s < 0) {
          say("slots: a THIRD game buffer 0x%llx (have 0x%llx, 0x%llx): numbers left as they are", (unsigned long long)k,
              (unsigned long long)game[0], (unsigned long long)game[1]);
        } else {
          game[s] = k;
          int bad = set_numbers(s);
          menu_tell("run", gpid[s]);                       /* the helper puts this game on top of the played list */
          if(game[1 - s]) menu_tell("frozen", gpid[1 - s]); /* v7: and marks the other kept game as frozen */
          say("slots: game 0x%llx has number %d and is running -> encrypt sends %llu, decrypt sends %llu%s", (unsigned long long)k, s,
              (unsigned long long)kread8(K(ENC_AT)), (unsigned long long)kread8(K(DEC_AT)), bad ? " (A WRITE FAILED)" : "");
        }
      }
    }
    /* v7: about every 2 s, while a game is kept, see whether a kept game has been closed, so its
     * number is free and its "(Frozen)" mark goes away at once and not only at the next switch. */
    if(slots_on && n % 1000 == 500 && (gpid[0] || gpid[1]) && k && k == set_for) { /* only in a quiet stay, never during a switch */
      int pids[4], np = alive(pids);
      for(int i = 0; i < 2; i++) {
        if(np < 0 || !game[i] || !gpid[i] || in(gpid[i], pids, np)) {
          miss[i] = 0;
          continue;
        }
        if(++miss[i] < 2) continue; /* must be missing in two checks in a row */
        say("slots: the game with number %d (pid %d) has been closed, number %d is free", i, gpid[i], i);
        menu_tell("gone", gpid[i]);
        game[i] = 0;
        gpid[i] = 0;
        miss[i] = 0;
      }
    }
    if(n % 1000 == 0 && !access(DIR_ "/acvd_stop", F_OK)) break;
    usleep(1000);
  }
  unlink(DIR_ "/acvd_stop");
  if(slots_on) { /* data only: both functions send 0 again, as the original code does. The code itself is left alone. */
    int bad = kernel_setlong((intptr_t)K(ENC_AT), 0) | kernel_setlong((intptr_t)K(DEC_AT), 0);
    say("slots: both numbers set to 0%s (kernel code left as it is)", bad ? " (A WRITE FAILED)" : "");
  }
  say("stopped after %d fixes", fixes);
  return 0;
}
