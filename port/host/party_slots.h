/* The host's party tables when a player joins or leaves a room that is already open (Multi Mode).
 *
 * The game keeps each player's connection in a fixed slot, and rebuilding the slots (0x08D15F94) copies entry n
 * of the party table into slot n. So an entry never moves while its player is in the room: moving one up when
 * someone left gave the next player a slot that was in use, and the game dropped whoever was in it. A player who
 * leaves keeps the entry until the next one takes it; only entries at the end go away at once.
 * psprecomp's hle/adhoc.c (party_rebuild) picks the slot by the same rule for the list the new player gets. */
#ifndef PARTY_SLOTS_H
#define PARTY_SLOTS_H

#define PARTY_COUNT   0x08EDAF30u
#define PARTY_COUNT2  0x08EDAF38u
#define PARTY_ENTRIES 0x08EDAF3Cu
#define PARTY_ENTRY   180u
#define PARTY_MACS1   0x08EDAD40u      /* a count, then 8 bytes for each player */
#define PARTY_MACS2   0x08EE0FF4u

static int party_here(uint32_t slot) {  /* asked of the link each time: nothing to go stale between rooms */
    uint8_t mac[6];
    for (uint32_t b = 0; b < 6; b++) mac[b] = psp_read8(PARTY_ENTRIES + slot * PARTY_ENTRY + 2 + b);
    return adhoc_link_has(mac);
}

static void party_set_count(uint32_t n) {
    psp_write32(PARTY_COUNT, n);
    psp_write32(PARTY_COUNT2, n);
}

/* The two address lists hold the players who are here, in slot order. */
static void party_macs_write(uint32_t count_at) {
    const uint32_t list = count_at + 4;
    uint32_t n = psp_read32(PARTY_COUNT), k = 1;
    if (n > 4) n = 4;
    for (uint32_t i = 1; i < n; i++) {
        if (!party_here(i)) continue;
        for (uint32_t b = 0; b < 8; b++) psp_write8(list + k * 8 + b, b < 6 ? psp_read8(PARTY_ENTRIES + i * PARTY_ENTRY + 2 + b) : 0);
        k++;
    }
    psp_write32(count_at, k);
}

static void party_slot_join(uint32_t slot, const uint8_t *join, uint32_t joinlen) {
    uint32_t n = psp_read32(PARTY_COUNT);
    if (joinlen != PARTY_ENTRY || slot < 1 || slot > 3) return;
    if (n > 4) n = 4;
    for (uint32_t b = 0; b < PARTY_ENTRY; b++) psp_write8(PARTY_ENTRIES + slot * PARTY_ENTRY + b, join[b]);
    if (slot + 1 > n) party_set_count(slot + 1);
    party_macs_write(PARTY_MACS1);
    party_macs_write(PARTY_MACS2);
}

static void party_slot_leave(void) {   /* the link has dropped the player already */
    uint32_t n = psp_read32(PARTY_COUNT);
    if (n > 4) n = 4;
    while (n > 1 && !party_here(n - 1)) {
        n--;
        for (uint32_t b = 0; b < PARTY_ENTRY; b++) psp_write8(PARTY_ENTRIES + n * PARTY_ENTRY + b, 0);
        party_set_count(n);
    }
    party_macs_write(PARTY_MACS1);
    party_macs_write(PARTY_MACS2);
}
#endif
