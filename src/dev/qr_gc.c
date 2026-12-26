/* qr_gc: who does the graphics driver think "the game" is? Looks only, firmware 13.40.
 *
 * The gc driver keeps up to six per-process contexts and two single pointers (softc+0x41338 and
 * softc+0x41340) that its wake function reads for some contexts. This prints all of them, with
 * owner and flags, plus the vmid pools and the four save places for frozen game VMs.
 * Every pointer is checked in the page table before it is followed, so nothing unmapped is read. */
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#include <ps5/kernel.h>

#define BASE 0x84390000ull
#define K(a) ((uint64_t)KERNEL_ADDRESS_TEXT_BASE + ((a) - BASE))

static uint64_t g_dmap, g_cr3;

static uint64_t kread8(uint64_t a) {
  uint64_t v = 0;
  return kernel_copyout((intptr_t)a, &v, 8) ? 0 : v;
}

static int mapped(uint64_t va) {
  uint64_t table = g_cr3;
  if((va >> 47) != 0x1ffff) return 0;
  for(int s = 39; s >= 12; s -= 9) {
    uint64_t e = kread8(g_dmap + table + ((va >> s) & 511) * 8);
    if(!(e & 1)) return 0;
    if(s == 12 || (s < 39 && (e & 128))) return 1;
    table = e & 0x000ffffffffff000ull;
    if(table >= 0x500000000ull) return 0;
  }
  return 0;
}

static int ok(uint64_t p, uint64_t len) { return mapped(p) && mapped(p + len - 1); }

static uint32_t r4(uint64_t a) { return (uint32_t)kread8(a); }

static void ctx(const char *what, uint64_t c, uint64_t softc) {
  if(!c) {
    printf("%s: empty\n", what);
    return;
  }
  if(!ok(c, 0x5c0)) {
    printf("%s: 0x%llx NOT MAPPED (stale?)\n", what, (unsigned long long)c);
    return;
  }
  uint64_t f = kread8(c + 0x5b0);
  printf("%s: 0x%llx pid=%d state=%u softc_ok=%d flags 5b0=%u 5b3=%u 5b4=%u ddid=0x%llx/%u/%u q0=0x%llx q1=0x%llx\n", what,
         (unsigned long long)c, (int)r4(c + 0x2c), r4(c + 0x19c), kread8(c + 8) == softc, (unsigned)(f & 0xff),
         (unsigned)((f >> 24) & 0xff), (unsigned)((f >> 32) & 0xff), (unsigned long long)kread8(c + 0x588), r4(c + 0x590),
         r4(c + 0x594), (unsigned long long)kread8(c + 0x10), (unsigned long long)kread8(c + 0x18));
}

/* The work queue a context uses: where its list of pending work (IB list) lives. */
static void queue(const char *what, uint64_t q) {
  if(!q || !ok(q, 0xe0)) {
    printf("  %s: 0x%llx %s\n", what, (unsigned long long)q, q ? "NOT MAPPED" : "none");
    return;
  }
  uint64_t ring = kread8(q + 0x88), save = kread8(q + 0xc8), list = kread8(q + 0xd8);
  printf("  %s 0x%llx: id %u/%u/%u ring=0x%llx active=%u ctxsave=0x%llx in_frame=%u list=0x%llx\n", what, (unsigned long long)q,
         r4(q), r4(q + 4), r4(q + 8), (unsigned long long)ring, r4(q + 0xc0), (unsigned long long)save, r4(q + 0xd0) & 0xff,
         (unsigned long long)list);
  if(list && ok(list, 0x48)) {
    printf("    list:");
    for(int i = 0; i < 9; i++) printf(" %llx", (unsigned long long)kread8(list + 8 * (uint64_t)i));
    uint64_t sh = kread8(list + 0x28);
    if(sh && ok(sh, 8)) printf("\n    shared rptr/wptr at 0x%llx: 0x%x / 0x%x", (unsigned long long)sh, r4(sh), r4(sh + 4));
    else printf("\n    shared pointer 0x%llx is not a mapped kernel address", (unsigned long long)sh);
    printf("\n");
  }
  if(ring && ok(ring, 0x40)) {
    printf("    ring:");
    for(int i = 0; i < 8; i++) printf(" %llx", (unsigned long long)kread8(ring + 8 * (uint64_t)i));
    printf("\n");
  }
}

static void savearea(uint64_t c) { /* context+0x338: what the queue's ctxsave points to while this context owns it */
  printf("  save area at 0x%llx:", (unsigned long long)(c + 0x338));
  for(int i = 0; i < 7; i++) printf(" %llx", (unsigned long long)kread8(c + 0x338 + 8 * (uint64_t)i));
  printf("\n");
}

int main(void) {
  uint32_t fw = kernel_get_fw_version();
  if(fw >> 16 != 0x1340) {
    printf("STOP: firmware %08x, only made for 13.40\n", fw);
    return 1;
  }
  uint64_t vm = kread8((uint64_t)kernel_get_proc(getpid()) + (uint64_t)KERNEL_OFFSET_PROC_P_VMSPACE);
  uint64_t pmap = vm + (uint64_t)KERNEL_OFFSET_VMSPACE_VM_PMAP;
  g_cr3 = kread8(pmap + 40);
  g_dmap = kread8(pmap + 32) - g_cr3;
  if((vm >> 47) != 0x1ffff || !g_cr3 || (g_cr3 & 0xfff) || g_cr3 >= 0x500000000ull || (g_dmap >> 47) != 0x1ffff) {
    printf("STOP: page table does not look right\n");
    return 1;
  }
  uint64_t softc = kread8(K(0x877dab18ull));
  printf("gc softc 0x%llx (expected 0x%llx)\n", (unsigned long long)softc, (unsigned long long)K(0x87cc09a0ull));
  if(!ok(softc, 0x41400)) {
    printf("STOP: softc not mapped\nDONE\n");
    return 1;
  }
  for(int i = 0; i < 6; i++) {
    char w[24];
    snprintf(w, sizeof(w), "context %d", i);
    uint64_t c = kread8(softc + 0x411d8 + 8 * (uint64_t)i);
    ctx(w, c, softc);
    if(c && ok(c, 0x5c0)) {
      queue("q0", kread8(c + 0x10));
      queue("q1", kread8(c + 0x18));
      savearea(c);
    }
  }
  printf("mode word softc+0x412c0 = %u\n", r4(softc + 0x412c0));
  ctx("POINTER softc+0x41338", kread8(softc + 0x41338), softc);
  ctx("POINTER softc+0x41340", kread8(softc + 0x41340), softc);
  printf("vmid pools: general 0x%08x, game 0x%08x\n", r4(K(0x87f1a478ull)), r4(K(0x87f1a47cull)));
  for(int i = 0; i < 4; i++) {
    uint64_t s = K(0x87f1da90ull) + 0x120 * (uint64_t)i;
    printf("VM save place %d: in use=%u vmid=%llu pid=%d\n", i, r4(s + 0x100), (unsigned long long)kread8(s), (int)r4(s + 0x40));
  }
  printf("DONE\n");
  return 0;
}
