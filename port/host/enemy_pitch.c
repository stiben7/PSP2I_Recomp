/* PSU gives every sound a new pitch each time it starts: rand() % (2 * range) - range cents, with the range stored
   beside the sound (300 or 150 for most enemies, 200 for most bosses). The game has the same recordings but moves
   them by about 28 cents at most. The table has PSU's range for each enemy sound, and one after PSU's habits for the
   enemies PSU does not have; no file of PSU is needed. */
#include "enemy_pitch.h"
#include "psu_sfx.h"

#include <psprecomp/hle.h>

#include <math.h>
#include <stdint.h>
#include <time.h>

#include "enemy_pitch_table.h"

static int g_on;
static uint32_t g_seed;

static float stray(uint32_t addr, uint32_t size) {
    if (!addr || size < 16 || size > 0x200000u) return 1.0f;
    const uint64_t h = psu_sfx_hash(addr, size, NULL);
    int lo = 0, hi = (int)(sizeof ENEMY_PITCH / sizeof ENEMY_PITCH[0]);
    const int n = hi;
    while (lo < hi) { const int m = (lo + hi) / 2; if (ENEMY_PITCH[m].hash < h) lo = m + 1; else hi = m; }
    if (lo >= n || ENEMY_PITCH[lo].hash != h) return 1.0f;
    const int range = ENEMY_PITCH[lo].cents;
    g_seed = g_seed * 0x343FDu + 0x269EC3u;              /* the same generator as PSU's */
    return exp2f((float)((int)(g_seed >> 16 & 0x7FFF) % (2 * range) - range) / 1200.0f);
}

void enemy_pitch_enable(int on) {
    if (!g_seed) g_seed = (uint32_t)time(NULL);
    g_on = on != 0;
    psp_sas_set_stray(g_on ? stray : NULL);
}
int enemy_pitch_enabled(void) { return g_on; }
