#include "extram.h"

#include <stdint.h>
#include <stdio.h>
#include <psprecomp/mem.h>
#include <psprecomp/cpu.h>
#include <psprecomp/hle.h>
#include <psprecomp/dispatch.h>

/* The game's own memory (one pool of 13.3 MB; the allocator at 0x08EE2170) can run full: Detailed characters and NPCs
   take more of it than the game planned for, and in a busy lobby the 294 KB for a save no longer fitted. The game then
   stops for good ("Memory Exhaust!"). A request that no free piece of the pool can hold now gets a piece of our own
   memory. The 16 bytes before it start with its address there, for giving it back. Hooks on the allocator's three
   functions: from the bottom, from the top (pool, size, alignment), and give back (pool, address). */
#define POOL 0x08EE2170u
static int pool_fits(uint32_t size, uint32_t align, int top) {   /* the same sums as the game's two functions */
    size = (size + align - 1) & ~(align - 1);
    int n = 0;
    for (uint32_t f = psp_read32(psp_read32(POOL + 4) + 4); f && n < 100000; f = psp_read32(f + 4), n++) {
        const uint32_t have = psp_read32(f + 8);
        if (top) { const uint32_t at = ((f + have - 1) & ~(align - 1)) - size - 16; if (at >= f && at < f + have) return 1; continue; }
        const uint32_t need = ((f + align + 15) & ~(align - 1)) + size - f;
        if (need == have || (have > size + 16 && need < have - 16)) return 1;
    }
    return 0;
}
static void pool_get(void (*original)(void), int top) {
    const uint32_t size = psp_cpu.r[5], align = psp_cpu.r[6];
    const int ours = psp_cpu.r[4] == POOL && psp_read32(POOL + 4) && size && size < 0x02000000u && align && align <= 0x10000u && !(align & (align - 1)) && !pool_fits(size, align, top);
    const uint32_t a = ours ? extram_alloc(size + align + 16) : 0;
    if (!a) { original(); return; }
    const uint32_t p = (a + 16 + align - 1) & ~(align - 1);
    psp_write32(p - 16, a);
    psp_cpu.r[2] = p;
    static uint32_t said;
    if (size > said) { said = size; fprintf(stderr, "memory: the game's own is full, %u KB come from ours (0x%08X)\n", (size + 1023) / 1024, p); }
}
static void hook_pool_low(void (*original)(void)) { pool_get(original, 0); }
static void hook_pool_top(void (*original)(void)) { pool_get(original, 1); }
static void hook_pool_free(void (*original)(void)) {
    const uint32_t p = psp_cpu.r[5];
    if (psp_cpu.r[4] == POOL && p >= PSP_HOST_RAM_BASE) extram_free(psp_read32(p - 16)); else original();
}
void pool_init(void) {
    psp_hook_set(0x08D5C170u, hook_pool_low);
    psp_hook_set(0x08D5C2C8u, hook_pool_top);
    psp_hook_set(0x08D5C438u, hook_pool_free);
}
