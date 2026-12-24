/* qr_acv: shows what ACM/ACV keeps once per console for "wave 0" (system programs) and "wave 1"
 * (the game). Looks only, firmware 13.40. See docs/HOW_IT_WORKS.md.
 *
 * Wave table 87ecc090 + wave*0x220: four lists, count at +0x78 + k*0x88, pointer at +0x80 + k*0x88,
 * pointing into the ACM buffer of the game that was LAUNCHED last (acmInterface_ApplicationLaunch).
 * Globals 87a464c8 (size), 87a464d8 (kernel address of the current game's buffer), 87a464e8.
 * ACV wave record 8783ae90 + wave*0xa160: +0 vmid, +0x88 use count, +0x8c state.
 * Every pointer is checked in the page table before it is followed; nothing is written. */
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
static uint32_t r4(uint64_t a) { return (uint32_t)kread8(a); }

static uint64_t g_phys; /* physical address behind the last address that mapped() found */
static int mapped(uint64_t va) {
  uint64_t table = g_cr3;
  g_phys = 0;
  if((va >> 47) != 0x1ffff) return 0;
  for(int s = 39; s >= 12; s -= 9) {
    uint64_t e = kread8(g_dmap + table + ((va >> s) & 511) * 8);
    if(!(e & 1)) return 0;
    if(s == 12 || (s < 39 && (e & 128))) {
      g_phys = (e & 0x000ffffffffff000ull & ~((1ull << s) - 1)) | (va & ((1ull << s) - 1));
      return 1;
    }
    table = e & 0x000ffffffffff000ull;
    if(table >= 0x500000000ull) return 0;
  }
  return 0;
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
  uint64_t kva = kread8(K(0x87a464d8ull));
  int km = kva && mapped(kva);
  printf("current game buffer: size 0x%x, kernel address 0x%llx (%s, physical 0x%llx), ring 0x%llx, game flag %d\n", r4(K(0x87a464c8ull)),
         (unsigned long long)kva, !kva ? "none" : km ? "mapped" : "NOT MAPPED", (unsigned long long)g_phys,
         (unsigned long long)kread8(K(0x87a464e8ull)), (int)r4(K(0x868cf4a0ull)));
  for(int w = 0; w < 2; w++) {
    uint64_t t = K(0x87ecc090ull) + 0x220ull * (uint64_t)w, a = K(0x8783ae90ull) + 0xa160ull * (uint64_t)w;
    printf("wave %d: vmid %d, use count %u, state %u, table word 0x%x\n", w, (int)r4(a), r4(a + 0x88), r4(a + 0x8c), r4(K(0x87ecc058ull) + 4ull * (uint64_t)w));
    for(int k = 0; k < 4; k++) {
      uint64_t p = kread8(t + 0x80 + 0x88ull * (uint64_t)k);
      uint32_t n = r4(t + 0x78 + 0x88ull * (uint64_t)k);
      const char *where = !p ? "none" : !mapped(p + 8ull * n - 1) || !mapped(p) ? "NOT MAPPED" : "mapped";
      printf("  list %d: %u entries at 0x%llx (%s, physical 0x%llx)", k, n, (unsigned long long)p, where, (unsigned long long)g_phys);
      if(w == 1 && kva && p) printf(", %s the current game's buffer (offset 0x%llx)", p >= kva && p < kva + 0x200000 ? "inside" : "OUTSIDE", (unsigned long long)(p - kva));
      printf("\n");
    }
  }
  printf("DONE\n");
  return 0;
}
