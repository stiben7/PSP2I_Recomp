/* Multi Mode for the SDL builds (multi.h). The party and late-join code is main.c's, by zmbkilla. */
#include "multi.h"

#include <psprecomp/adhoc.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "adhoc_link.h"
#include "plugins.h"

static char g_addr[256];
static int  g_port = 27321;
static char g_name[32] = "PLAYER";
static int  g_psn_missions = 1;
static void (*g_save)(void);
static join_prompt g_jp;
static uint32_t g_wait_release;   /* buttons still down from the prompt: the game gets them after they are let go */

/* These builds have no plugins; a host's list is answered with "none of mine". */
int plugins_list(plugin_id *out, int max) { (void)out; (void)max; return 0; }
int plugins_restrict(const plugin_id *allowed, int n) { (void)allowed; (void)n; return 0; }

static void gamelog_note(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vfprintf(stderr, fmt, a);
    va_end(a);
    fputc('\n', stderr);
}

/* ---- settings ---- */

static const char *const OWNED[] = { "adhoc_address=", "adhoc_port=", "adhoc_name=", "adhoc_psn_missions=" };
int multi_ini_owns(const char *line) {
    for (size_t k = 0; k < sizeof OWNED / sizeof OWNED[0]; k++) if (!strncmp(line, OWNED[k], strlen(OWNED[k]))) return 1;
    return 0;
}

static void copy_line(char *out, size_t cap, const char *v) {
    snprintf(out, cap, "%s", v);
    out[strcspn(out, "\r\n")] = '\0';
}

int multi_ini_line(const char *line) {
    if (!multi_ini_owns(line)) return 0;
    const char *v = strchr(line, '=') + 1;
    if (!strncmp(line, "adhoc_address=", 14)) copy_line(g_addr, sizeof g_addr, v);
    else if (!strncmp(line, "adhoc_port=", 11)) { const int p = atoi(v); if (p > 0 && p < 65536) g_port = p; }
    else if (!strncmp(line, "adhoc_name=", 11)) { copy_line(g_name, sizeof g_name, v); if (!g_name[0]) snprintf(g_name, sizeof g_name, "PLAYER"); }
    else g_psn_missions = strncmp(v, "off", 3) != 0;
    return 1;
}

void multi_ini_write(FILE *f) {
    fprintf(f, "adhoc_address=%s\nadhoc_port=%d\nadhoc_name=%s\nadhoc_psn_missions=%s\n", g_addr, g_port, g_name,
            g_psn_missions ? "on" : "off");
}

int  multi_psn_missions(void) { return g_psn_missions; }
void multi_set_psn_missions(int on) { g_psn_missions = on; }

/* called on the link's own thread: the file is written from the game's thread (multi_frame) */
static char g_new_addr[256];
static int g_new_port;
static int g_new;
static void chosen(const char *addr, int port) {
    snprintf(g_new_addr, sizeof g_new_addr, "%s", addr ? addr : "");
    g_new_port = port;
    __atomic_store_n(&g_new, 1, __ATOMIC_RELEASE);
}

/* Which kind of network an address is on: 0 = none friends can use (this device itself, mobile data),
   1 = local, 2 = a VPN such as Tailscale (100.64.0.0/10) or ZeroTier. */
static int address_kind(const struct ifaddrs *i, uint32_t ip) {
    static const char *const VPN[] = { "tun", "utun", "zt", "feth", "wg", "tailscale", "ppp", "tap" };
    static const char *const CELL[] = { "rmnet", "ccmni", "v4-", "clat", "pdp_ip", "dummy", "docker", "veth" };
    if (!(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK) || ip >> 24 == 127 || ip >> 16 == 0xA9FE) return 0;
    for (size_t k = 0; k < sizeof CELL / sizeof CELL[0]; k++) if (!strncmp(i->ifa_name, CELL[k], strlen(CELL[k]))) return 0;
    if (ip >> 22 == 0x64400000u >> 22) return 2;
    for (size_t k = 0; k < sizeof VPN / sizeof VPN[0]; k++) if (!strncmp(i->ifa_name, VPN[k], strlen(VPN[k]))) return 2;
    return 1;
}

static void addresses(int kind, char *out, size_t cap) {
    struct ifaddrs *all = NULL;
    out[0] = '\0';
    if (getifaddrs(&all) != 0) return;
    size_t n = 0;
    for (const struct ifaddrs *i = all; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        char ip[INET_ADDRSTRLEN];
        const struct sockaddr_in *a = (const struct sockaddr_in *)i->ifa_addr;
        if (address_kind(i, ntohl(a->sin_addr.s_addr)) != kind || !inet_ntop(AF_INET, &a->sin_addr, ip, sizeof ip)) continue;
        if (n + strlen(ip) + 5 >= cap) break;
        n += (size_t)snprintf(out + n, cap - n, "%s%s", n ? " or " : "", ip);
    }
    freeifaddrs(all);
}

const char *multi_my_address(void) {
    static char out[120];
    char vpn[48];
    addresses(1, out, 64);
    addresses(2, vpn, sizeof vpn);
    if (vpn[0]) snprintf(out + strlen(out), sizeof out - strlen(out), "%s%s", out[0] ? " or " : "", vpn);
    return out;
}

void multi_get_info(multi_info *o) {
    memset(o, 0, sizeof *o);
    addresses(1, o->local, sizeof o->local);
    addresses(2, o->vpn, sizeof o->vpn);
    char host[256];
    adhoc_link_get_address(host, sizeof host, &o->port);
    snprintf(o->host, sizeof o->host, "%.63s", host);
    int others = 0;
    o->room = adhoc_link_status(&others);
    o->players = o->room ? others + 1 : 0;
}

/* ---- players who join a room late ---- */

#define LATE_REFRESH_VB2 (40u * 60u)
#define LATE_POLL_VB     30u
static uint64_t g_late_refresh[2];
static int g_late_slot = -1;

#define MEMBER_NOTICE   0x08A71C1Cu
#define NOTICE_JOINED   14u
#define PLAY_SE         0x08D5EE58u
#define SE_JOINED       0x00390262u
#define MEMBER_TABLE    0x08ED5A28u
#define MEMBERS_SETTLE_US 10000000ull
static int g_late_notice_slot;
static struct { uint32_t table; uint64_t since; uint32_t sig[4]; } g_members;

static uint32_t member_sig(uint32_t table, uint32_t slot) {
    const uint32_t r = table + 44u + slot * 116u;
    if (psp_read8(r + 2) != 0x12 || !psp_read8(r + 8)) return 0;
    const uint32_t s = psp_read32(r + 4) ^ psp_read32(r + 8) * 31u ^ psp_read32(r + 12) * 131u;
    return s ? s : 1;
}

static void watch_members(void) {
    const uint32_t table = psp_read32(0x08ED59D4u) == 1 ? psp_read32(MEMBER_TABLE) : 0;
    const uint64_t t = psp_sched_now_us();
    if (table != g_members.table) {
        memset(&g_members, 0, sizeof g_members);
        g_members.table = table;
        g_members.since = t;
    }
    if (table < 0x08800000u || table >= 0x0A000000u) return;
    const int settled = t - g_members.since >= MEMBERS_SETTLE_US;
    for (uint32_t slot = 0; slot < 4; slot++) {
        const uint32_t sig = member_sig(table, slot);
        if (sig == g_members.sig[slot]) continue;
        if (sig && settled) {
            psp_sched_call_interrupt(MEMBER_NOTICE, NOTICE_JOINED, slot);
            const uint32_t se[5] = { SE_JOINED, 127, 1, 0, 0 };
            psp_sched_call_interrupt5(PLAY_SE, se);
            gamelog_note("[adhoc] member slot %u joined late: notice shown", slot);
        }
        g_members.sig[slot] = sig;
    }
}

static void adhoc_late_refresh(uint64_t vb) {
    watch_members();
    if (g_late_slot > 0 && vb % LATE_POLL_VB == 0) {
        const uint32_t room = psp_read32(0x08EE0FC0u);
        const uint32_t client = room ? psp_sched_call_interrupt(0x08D1A3F4u, room, (uint32_t)g_late_slot) : 0;
        if (client) {
            gamelog_note("[adhoc] the late player is in (slot %d, client 0x%08X)", g_late_slot, client);
            g_late_slot = -1;
            g_late_refresh[0] = vb + 60;
        }
    }
    for (int k = 0; k < 2; k++) {
        if (!g_late_refresh[k] || vb < g_late_refresh[k]) continue;
        g_late_refresh[k] = 0;
        const uint32_t room = psp_read32(0x08EE0FC0u);
        if (!room) continue;

        int sent = 0;
        for (uint32_t slot = 0; slot < 4; slot++) {
            if ((int)slot == g_late_notice_slot && slot > 0) continue;
            const uint32_t host = psp_sched_call_interrupt(0x08D1A3F4u, room, slot);
            if (!host) continue;

            static uint32_t buf;
            if (!buf) buf = psp_sysmem_alloc(704, 1);
            const uint32_t vt = psp_read32(host), send = vt ? psp_read32(vt + 44) : 0;
            if (!buf || !send) { gamelog_note("[adhoc] party refresh: cannot send (buffer 0x%08X, method 0x%08X)", buf, send); continue; }
            for (uint32_t b = 0; b < 704; b += 4) psp_write32(buf + b, 0);
            psp_sched_call_interrupt(0x08D1D0B0u, buf, 0);
            psp_sched_call_interrupt(0x08D1720Cu, room, buf);
            psp_write32(buf, 652);
            psp_write8(buf + 4, 0x10);
            psp_write8(buf + 5, 0x05);
            psp_write8(buf + 6, 3);
            psp_write8(buf + 28, (uint8_t)slot);
            psp_sched_call_interrupt(send, host, buf);
            sent++;
        }
        gamelog_note("[adhoc] party refresh: the party (C:10 S:05) sent to %d member(s) (room 0x%08X)", sent, room);
    }
}

#include "party_slots.h"

#define FN_IS_INFRA_MODE  0x08957690u
#define FN_SCRIPT_RETURN  0x08D341ACu
#define GAME_MODE_WORD    0x08ED59D4u
static void hook_is_infra_mode(void (*original)(void)) {
    const psp_fn_t ret = psp_lookup(FN_SCRIPT_RETURN);
    if (!g_psn_missions || psp_read32(GAME_MODE_WORD) != 1 || !ret) { original(); return; }
    psp_cpu.r[4] = 1;
    ret();
}

/* slot: where the player goes in the party (1 to 3); 0 = this player left */
static void adhoc_late_member(const uint8_t mac[6], int slot, const uint8_t *join, uint32_t joinlen) {
    if (slot > 0) {
        party_slot_join((uint32_t)slot, join, joinlen);
        g_late_slot = slot;
        g_late_notice_slot = g_late_slot;
        g_late_refresh[1] = psp_sched_vblank_count() + LATE_REFRESH_VB2;

        const uint32_t room = psp_read32(0x08EE0FC0u);
        if (room) {
            psp_sched_call_interrupt(0x08D15F94u, room, 0);
            gamelog_note("[adhoc] the host's member slots rebuilt (0x08D15F94, room 0x%08X)", room);
        }

    } else {
        party_slot_leave();
    }
    gamelog_note("[adhoc] player %02X:%02X:%02X:%02X:%02X:%02X %s the party lists (now %u / %u, party %u)",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], slot > 0 ? "added to" : "removed from",
                 psp_read32(0x08EDAD40u), psp_read32(0x08EE0FF4u), psp_read32(PARTY_COUNT));
}

/* ---- the prompt ---- */

static void answered(int r) {
    if (g_jp.mode == JP_PASSWORD) adhoc_link_password_answer(r == 1, jp_pass(&g_jp));
    else adhoc_link_prompt_answer(r == 1, jp_addr(&g_jp), jp_port(&g_jp), jp_pass(&g_jp));
    memset(g_jp.text[JP_PASS], 0, sizeof g_jp.text[JP_PASS]);
}

const join_prompt *multi_prompt(void) { return &g_jp; }
int multi_prompt_open(void) { return g_jp.open; }
void multi_test_prompt(int kind) {   /* a picture of the window without a room: 0 join, 1 host, 2 password */
    if (kind == 2) jp_open_password(&g_jp, 1); else jp_open(&g_jp, kind, kind ? "" : "192.168.1.20", 27321);
}

int multi_key(int ch) {
    if (!g_jp.open) return 0;
    const int r = jp_key(&g_jp, ch);
    if (r) answered(r);
    return 1;
}

void multi_tap_row(int row) {
    if (!g_jp.open) return;
    const int r = jp_tap(&g_jp, row);
    if (r) answered(r);
}

void multi_tap_key(int ch) {
    if (!g_jp.open) return;
    if (ch == MULTI_TAP_SHIFT) g_jp.osk_shift = !g_jp.osk_shift;
    else if (ch == MULTI_TAP_DONE) g_jp.osk = 0;
    else jp_key(&g_jp, ch == MULTI_TAP_DELETE ? '\b' : ch);
}

int multi_frame(uint32_t pad, uint32_t inputs) {
    adhoc_late_refresh(psp_sched_vblank_count());
    if (__atomic_exchange_n(&g_new, 0, __ATOMIC_ACQUIRE)) {
        snprintf(g_addr, sizeof g_addr, "%s", g_new_addr);
        if (g_new_port > 0 && g_new_port < 65536) g_port = g_new_port;
        if (g_save) g_save();
    }
    if (!g_jp.open) {
        char asked[256];
        int host = 0, port = 0, wrong = 0;
        if (adhoc_link_prompt_wanted(&host, asked, sizeof asked, &port)) {
            jp_open(&g_jp, host, asked, port);
            if (!host) adhoc_link_last_error(g_jp.error, sizeof g_jp.error);
        } else if (adhoc_link_password_wanted(&wrong)) jp_open_password(&g_jp, wrong);
        char lines[4][48];
        if (adhoc_link_plugins_wanted(lines, 4) > 0) adhoc_link_plugins_answer(1);
    }
    if (g_jp.open) {
        const int r = jp_update(&g_jp, inputs & ~(uint32_t)MI_TOGGLE, 0, pad);
        if (r) answered(r);
        g_wait_release = ~0u;
        return 1;
    }
    g_wait_release &= pad;
    return g_wait_release != 0;
}

void multi_init(void (*save)(void)) {
    g_save = save;
    psp_adhoc_set_link(adhoc_link_init(NULL, g_addr, g_port, g_name, chosen, gamelog_note));
    psp_adhoc_set_late_member(adhoc_late_member);
    psp_adhoc_set_join_gate(adhoc_link_join_gate);
    adhoc_link_use_prompt(1);
    psp_hook_set(FN_IS_INFRA_MODE, hook_is_infra_mode);
}
