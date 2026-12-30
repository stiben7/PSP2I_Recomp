/* Cheats in the PPSSPP / CWCheat text format.
 *
 * A cheat that writes data is a plain memory write, as in PPSSPP. A cheat that writes over the game's
 * instructions would do nothing here, because the game runs as compiled C: the functions the cheat file
 * touches (port/android/cheat_funcs.txt) carry a check, and while one of their instructions differs from
 * the original it is run from guest memory by the interpreter below instead. */
#include "cheats.h"

#include <ctype.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "psprecomp/cpu.h"
#include "psprecomp/dispatch.h"
#include "psprecomp/mem.h"
#include "psprecomp/recomp_rt.h"
#include "psprecomp/vfpu.h"
#include "decode.h"
#include "cheat_count.h"

#ifndef CHEAT_STEP
#define CHEAT_STEP(pc)         /* the test build counts steps and stops at the function's edge here */
#endif

void psp_syscall(uint32_t id);
void psp_unimplemented(uint32_t addr, const char *what);

/* ------------------------------------------------------------------ the changeable functions */

typedef struct { uint32_t lo, hi; int fn; } code_range;
static const code_range RANGE[] = {
#define R(lo, hi, fn) { lo, hi, fn },
#include "cheat_table.inc"
#undef R
};
#define NRANGE ((int)(sizeof RANGE / sizeof RANGE[0]))

uint8_t psp_cheat_on[CHEAT_FUNCS];

#define CODE_LO 0x08804000u
#define CODE_HI 0x08DFC18Cu      /* end of .fini; the import stubs follow */
#define STUB_HI 0x08DFCEBCu
#define CONST_HI 0x08E8E068u     /* end of .rodata */

static uint8_t *g_orig;          /* the program as loaded, CODE_LO to CONST_HI */

static int owner(uint32_t a) {
    int lo = 0, hi = NRANGE - 1;
    while (lo <= hi) {
        const int m = (lo + hi) / 2;
        if (a < RANGE[m].lo) hi = m - 1;
        else if (a >= RANGE[m].hi) lo = m + 1;
        else return RANGE[m].fn;
    }
    return -1;
}
static uint32_t orig32(uint32_t a) { uint32_t w; memcpy(&w, g_orig + (a - CODE_LO), 4); return w; }

/* ------------------------------------------------------------------ the interpreter */

/* instructions the port itself changes: for good (port/fixes.txt) or by a switch (port/switches.txt) */
static const struct { uint32_t addr, word; } FIX[] = {
#define F(a, w) { a, w },
#define S(b, a, w)
#include "cheat_words.inc"
#undef F
#undef S
};
static const struct { int sw; uint32_t addr, word; } SWITCHED[] = {
#define F(a, w)
#define S(b, a, w) { b, a, w },
#include "cheat_words.inc"
#undef F
#undef S
};

typedef struct { uint32_t addr, word; int8_t sw; a_insn in; } cached;
#define CACHE 4096
static cached g_cache[CACHE];

static void fetch(uint32_t a, a_insn *out) {
    uint32_t w = psp_read32(a);
    cached *c = &g_cache[(a >> 2) & (CACHE - 1)];
    if (c->addr != a || c->word != w) {
        c->addr = a; c->word = w; c->sw = -1;
        a_decode(w, a, &c->in);
        for (size_t i = 0; i < sizeof SWITCHED / sizeof SWITCHED[0]; i++)
            if (SWITCHED[i].addr == a && w == orig32(a)) c->sw = (int8_t)i;
    }
    if (c->sw >= 0 && psp_switch[SWITCHED[c->sw].sw]) a_decode(SWITCHED[c->sw].word, a, out);
    else *out = c->in;
}

#define RS psp_cpu.r[in->rs]
#define RT psp_cpu.r[in->rt]
#define WD(v) do { const uint32_t v_ = (v); if (in->rd) psp_cpu.r[in->rd] = v_; } while (0)
#define WT(v) do { const uint32_t v_ = (v); if (in->rt) psp_cpu.r[in->rt] = v_; } while (0)
#define FS psp_cpu.f[in->fs]
#define FT psp_cpu.f[in->ft]
#define FD psp_cpu.f[in->fd]
#define EA (RS + (uint32_t)in->imm)

static float half_to_float(uint16_t h) {
    const uint32_t s = (uint32_t)(h & 0x8000u) << 16;
    uint32_t e = (h >> 10) & 31u, m = h & 1023u;
    if (e == 0) {
        if (!m) return psp_bits_to_f32(s);
        e = 113;
        while (!(m & 1024u)) { m <<= 1; e--; }
        return psp_bits_to_f32(s | e << 23 | (m & 1023u) << 13);
    }
    if (e == 31) return psp_bits_to_f32(s | 0x7F800000u | m << 13);
    return psp_bits_to_f32(s | (e + 112u) << 23 | m << 13);
}

/* one instruction that is not a branch or jump; the meanings are the translator's (emit.c) */
static void exec(const a_insn *in) {
    switch (in->op) {
    case A_NOP: case A_CACHE: case A_PREF: case A_SYNC: case A_MTC0: case A_CTC0: case A_MTIC: return;
    case A_ADD: case A_ADDU: WD(RS + RT); return;
    case A_SUB: case A_SUBU: WD(RS - RT); return;
    case A_AND: WD(RS & RT); return;
    case A_OR:  WD(RS | RT); return;
    case A_XOR: WD(RS ^ RT); return;
    case A_NOR: WD(~(RS | RT)); return;
    case A_SLT: WD(psp_slt(RS, RT)); return;
    case A_SLTU: WD(psp_sltu(RS, RT)); return;
    case A_MAX: WD(psp_max(RS, RT)); return;
    case A_MIN: WD(psp_min(RS, RT)); return;
    case A_MOVZ: if (RT == 0) WD(RS); return;
    case A_MOVN: if (RT != 0) WD(RS); return;
    case A_ADDI: case A_ADDIU: WT(EA); return;
    case A_SLTI: WT(psp_slt(RS, (uint32_t)in->imm)); return;
    case A_SLTIU: WT(psp_sltu(RS, (uint32_t)in->imm)); return;
    case A_ANDI: WT(RS & (uint32_t)in->imm); return;
    case A_ORI: WT(RS | (uint32_t)in->imm); return;
    case A_XORI: WT(RS ^ (uint32_t)in->imm); return;
    case A_LUI: WT((uint32_t)in->imm << 16); return;
    case A_SLL: WD(psp_sll(RT, in->sa)); return;
    case A_SRL: WD(psp_srl(RT, in->sa)); return;
    case A_SRA: WD(psp_sra(RT, in->sa)); return;
    case A_ROTR: WD(psp_rotr(RT, in->sa)); return;
    case A_SLLV: WD(psp_sll(RT, RS)); return;
    case A_SRLV: WD(psp_srl(RT, RS)); return;
    case A_SRAV: WD(psp_sra(RT, RS)); return;
    case A_ROTRV: WD(psp_rotr(RT, RS)); return;
    case A_CLZ: WD(psp_clz(RS)); return;
    case A_CLO: WD(psp_clo(RS)); return;
    case A_SEB: WD(psp_seb(RT)); return;
    case A_SEH: WD(psp_seh(RT)); return;
    case A_WSBH: WD(psp_wsbh(RT)); return;
    case A_WSBW: WD(psp_wsbw(RT)); return;
    case A_BITREV: WD(psp_bitrev(RT)); return;
    case A_EXT: WT(psp_ext(RS, in->sa, in->rd + 1u)); return;
    case A_INS: WT(psp_ins(RT, RS, in->sa, in->rd - in->sa + 1u)); return;
    case A_MULT: psp_mult(RS, RT); return;
    case A_MULTU: psp_multu(RS, RT); return;
    case A_DIV: psp_div(RS, RT); return;
    case A_DIVU: psp_divu(RS, RT); return;
    case A_MADD: psp_madd(RS, RT); return;
    case A_MADDU: psp_maddu(RS, RT); return;
    case A_MSUB: psp_msub(RS, RT); return;
    case A_MSUBU: psp_msubu(RS, RT); return;
    case A_MFHI: WD(psp_cpu.hi); return;
    case A_MFLO: WD(psp_cpu.lo); return;
    case A_MTHI: psp_cpu.hi = RS; return;
    case A_MTLO: psp_cpu.lo = RS; return;

    case A_LB: WT((uint32_t)(int32_t)(int8_t)psp_read8(EA)); return;
    case A_LBU: WT(psp_read8(EA)); return;
    case A_LH: WT((uint32_t)(int32_t)(int16_t)psp_read16(EA)); return;
    case A_LHU: WT(psp_read16(EA)); return;
    case A_LW: case A_LL: WT(psp_read32(EA)); return;
    case A_LWL: WT(psp_lwl(RT, EA)); return;
    case A_LWR: WT(psp_lwr(RT, EA)); return;
    case A_SB: psp_write8(EA, (uint8_t)RT); return;
    case A_SH: psp_write16(EA, (uint16_t)RT); return;
    case A_SW: psp_write32(EA, RT); return;
    case A_SWL: psp_swl(RT, EA); return;
    case A_SWR: psp_swr(RT, EA); return;
    case A_SC: psp_write32(EA, RT); WT(1); return;

    case A_MFC0: case A_CFC0: case A_MFIC: WT(0); return;
    case A_MTC1: FS = psp_bits_to_f32(RT); return;
    case A_MFC1: WT(psp_f32_to_bits(FS)); return;
    case A_CTC1: psp_cpu.fcr31 = RT; return;
    case A_CFC1: WT(psp_cpu.fcr31); return;
    case A_LWC1: FT = psp_read_f32(EA); return;
    case A_SWC1: psp_write_f32(EA, FT); return;
    case A_ADD_S: FD = FS + FT; return;
    case A_SUB_S: FD = FS - FT; return;
    case A_MUL_S: FD = FS * FT; return;
    case A_DIV_S: FD = FS / FT; return;
    case A_MOV_S: FD = FS; return;
    case A_NEG_S: FD = -FS; return;
    case A_ABS_S: FD = psp_fabs(FS); return;
    case A_SQRT_S: FD = psp_fsqrt(FS); return;
    case A_CVT_S_W: FD = (float)(int32_t)psp_f32_to_bits(FS); return;
    case A_CVT_W_S: FD = psp_bits_to_f32(psp_f2w(FS, psp_cpu.fcr31)); return;
    case A_ROUND_W_S: FD = psp_bits_to_f32(psp_f2w(FS, 0)); return;
    case A_TRUNC_W_S: FD = psp_bits_to_f32(psp_f2w(FS, 1)); return;
    case A_CEIL_W_S: FD = psp_bits_to_f32(psp_f2w(FS, 2)); return;
    case A_FLOOR_W_S: FD = psp_bits_to_f32(psp_f2w(FS, 3)); return;
    case A_C_COND_S: psp_fpu_set_cond(psp_fcmp(in->fcond, FS, FT)); return;

    case A_LV_S: psp_lv_s(in->vt, RS + (uint32_t)(in->imm & ~3)); return;
    case A_LV_Q: psp_lv_q(in->vt, RS + (uint32_t)(in->imm & ~3)); return;
    case A_SV_S: psp_sv_s(in->vt, RS + (uint32_t)(in->imm & ~3)); return;
    case A_SV_Q: psp_sv_q(in->vt, RS + (uint32_t)(in->imm & ~3)); return;
    case A_VADD: psp_vadd(in->vd, in->vs, in->vt, in->vsize); return;
    case A_VSUB: psp_vsub(in->vd, in->vs, in->vt, in->vsize); return;
    case A_VMUL: psp_vmul(in->vd, in->vs, in->vt, in->vsize); return;
    case A_VDIV: psp_vdiv(in->vd, in->vs, in->vt, in->vsize); return;
    case A_VMIN: psp_vmin(in->vd, in->vs, in->vt, in->vsize); return;
    case A_VMAX: psp_vmax(in->vd, in->vs, in->vt, in->vsize); return;
    case A_VDOT: psp_vdot(in->vd, in->vs, in->vt, in->vsize); return;
    case A_VSCL: psp_vscl(in->vd, in->vs, in->vt, in->vsize); return;
    case A_VCRS: psp_vcrs(in->vd, in->vs, in->vt, in->vsize); return;
    case A_VCRSP: psp_vcrsp(in->vd, in->vs, in->vt, in->vsize); return;
    case A_VMOV: psp_vunary(PSP_VU_MOV, in->vd, in->vs, in->vsize); return;
    case A_VABS: psp_vunary(PSP_VU_ABS, in->vd, in->vs, in->vsize); return;
    case A_VNEG: psp_vunary(PSP_VU_NEG, in->vd, in->vs, in->vsize); return;
    case A_VZERO: psp_vunary(PSP_VU_ZERO, in->vd, in->vs, in->vsize); return;
    case A_VONE: psp_vunary(PSP_VU_ONE, in->vd, in->vs, in->vsize); return;
    case A_VRCP: psp_vunary(PSP_VU_RCP, in->vd, in->vs, in->vsize); return;
    case A_VRSQ: psp_vunary(PSP_VU_RSQ, in->vd, in->vs, in->vsize); return;
    case A_VSQRT: psp_vunary(PSP_VU_SQRT, in->vd, in->vs, in->vsize); return;
    case A_VSIN: psp_vunary(PSP_VU_SIN, in->vd, in->vs, in->vsize); return;
    case A_VCOS: psp_vunary(PSP_VU_COS, in->vd, in->vs, in->vsize); return;
    case A_VIDT: psp_vidt(in->vd, in->vsize); return;
    case A_VCST: psp_vcst(in->vd, (in->raw >> 16) & 31u, in->vsize); return;
    case A_VIIM: psp_vimm(in->vd, (float)in->imm); return;
    case A_VFIM: psp_vimm(in->vd, half_to_float((uint16_t)in->imm)); return;
    case A_MTV: psp_mtv(in->raw & 0xFF, RT); return;
    case A_MFV: WT(psp_mfv(in->raw & 0xFF)); return;
    case A_VPFXS: psp_vfpu_set_prefix(0, in->raw & 0xFFFFFF); return;
    case A_VPFXT: psp_vfpu_set_prefix(1, in->raw & 0xFFFFFF); return;
    case A_VPFXD: psp_vfpu_set_prefix(2, in->raw & 0xFFFFFF); return;
    case A_SYSCALL: psp_syscall((in->raw >> 6) & 0xFFFFF); return;
    default: { const uint32_t f = in->raw >> 26 ? 0 : in->raw & 63; if (f == 1 || (f >= 0x30 && f < 0x38)) return; }   /* movf, traps: cheats use them to do nothing */
        psp_unimplemented(in->addr, "in a cheat's function"); return;
    }
}

static int taken(const a_insn *in) {
    switch (in->op) {
    case A_BEQ: case A_BEQL: return RS == RT;
    case A_BNE: case A_BNEL: return RS != RT;
    case A_BLEZ: case A_BLEZL: return (int32_t)RS <= 0;
    case A_BGTZ: case A_BGTZL: return (int32_t)RS > 0;
    case A_BLTZ: case A_BLTZL: case A_BLTZAL: case A_BLTZALL: return (int32_t)RS < 0;
    case A_BGEZ: case A_BGEZL: case A_BGEZAL: case A_BGEZALL: return (int32_t)RS >= 0;
    case A_BC1T: case A_BC1TL: return psp_fpu_cond();
    case A_BC1F: case A_BC1FL: return !psp_fpu_cond();
    default: return 0;
    }
}

/* Whether code at t can be read as instructions. The space below the program is where cheats put theirs. */
static int runnable(uint32_t t) { return !(t & 3) && t >= 0x08800000u && t < CODE_HI; }

/* What the translated game must handle itself: the PSP's own functions and those the port hooks. */
#ifndef CHEAT_LEAVE
#define CHEAT_LEAVE(t) (!runnable(t) || psp_hook_hookable(t))
#endif

static void call(uint32_t t) {
    if (psp_lookup(t) || !runnable(t)) psp_dispatch(t);
    else psp_cheat_run(t);
}

void psp_cheat_run(uint32_t entry) {
    a_insn in, slot;
    uint32_t pc = entry;
    for (;;) {
        CHEAT_STEP(pc)
        fetch(pc, &in);
        if (!in.has_delay_slot) { exec(&in); pc += 4; if (runnable(pc)) continue; psp_dispatch(pc); return; }
        uint32_t next = pc + 8;
        fetch(pc + 4, &slot);
        if (in.is_branch) {
            const int t = taken(&in);
            const int link = in.op == A_BLTZAL || in.op == A_BGEZAL || in.op == A_BLTZALL || in.op == A_BGEZALL;
            if (link) psp_cpu.r[31] = next;
            if (t || !in.is_likely) exec(&slot);
            if (t && link) { call(in.target); if (psp_cpu.r[31] != next) return; }
            else if (t) next = in.target;
        } else if (in.op == A_JAL || in.op == A_JALR) {
            const uint32_t t = in.op == A_JAL ? in.target : psp_cpu.r[in.rs];
            const int rd = in.op == A_JAL ? 31 : in.rd;
            if (rd) psp_cpu.r[rd] = next;
            exec(&slot);
            call(t);
            if (psp_cpu.r[31] != next) return;   /* returned past this call: keep unwinding */
        } else {
            const uint32_t t = in.op == A_J ? in.target : psp_cpu.r[in.rs];
            exec(&slot);
            if (in.op == A_JR && in.rs == 31) return;
            next = t;
            if (CHEAT_LEAVE(t)) { psp_dispatch(t); return; }
        }
        pc = next;
    }
}

#ifndef CHEAT_TEST_ONLY
/* ------------------------------------------------------------------ the list */

typedef struct { uint32_t a, v; } codeline;
typedef struct {
    char *name, *hint, *family;   /* family: the shared name of variants, choice text = name past it */
    int l0, n;                    /* its lines */
    int head;                     /* the heading it is under, an index into g_head */
    int pack;                     /* -1: the cheat file; else the mod it belongs to */
    int on, ok, hidden;
    int lead;                     /* the first of its variants (itself if it has none) */
} cheat;
typedef struct { int kind, i, n; } row;    /* CR_HEAD: heading i; CR_CHEAT: cheats i to i + n - 1 */

static codeline *g_line; static int g_nline, g_cline;
static cheat *g_ch; static int g_nch, g_cch;
static char **g_head; static int g_nhead;
static row *g_row; static int g_nrow;
static int g_main, g_npack;
static uint8_t g_pack_on[256];
static char g_file[1200], g_base[1024];
static char **g_want; static int g_nwant;   /* names switched on in the ini, before the file is read */
static uint32_t g_touched[4096]; static int g_ntouched;
static int g_code_dirty;

static void *grow(void *p, int n, int *cap, size_t size) {
    if (n < *cap) return p;
    *cap = *cap ? *cap * 2 : 256;
    void *q = realloc(p, (size_t)*cap * size);
    if (!q) abort();
    return q;
}

static char *trimmed(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

/* The menu's font has no button symbols. */
static char *plain(const char *s) {
    static const struct { const char *from, *to; } T[] = {
        { "\xE2\x96\xB3", "Triangle" }, { "\xE2\x96\xB2", "Triangle" }, { "\xE2\x97\x8B", "Circle" }, { "\xE2\x97\xAF", "Circle" },
        { "\xE2\x96\xA1", "Square" }, { "\xE2\x96\xA0", "Square" }, { "\xEF\xBC\x8B", "+" }, { "\xE2\x86\x91", "" }, { "Wepon", "Weapon" }, { "Pallete", "Palette" },
        { "Allwats", "Always" }, { "Bureibr", "Braver" }, { "(No Installation)", "(no data install)" },
        { "(With Installation)", "(with data install)" },
    };
    char out[400];
    size_t n = 0;
    while (*s && n < sizeof out - 12) {
        size_t k = 0;
        while (k < sizeof T / sizeof T[0] && strncmp(s, T[k].from, strlen(T[k].from))) k++;
        if (k < sizeof T / sizeof T[0]) { n += (size_t)snprintf(out + n, sizeof out - n, "%s", T[k].to); s += strlen(T[k].from); }
        else if ((unsigned char)*s >= 0x80) s++;
        else out[n++] = *s++;
    }
    out[n] = 0;
    return strdup(trimmed(out));
}

static int parse(const char *path, int pack) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char buf[1024];
    int cur = -1, added = 0;
    if (!g_nhead) { g_head = malloc(64 * sizeof *g_head); g_head[g_nhead++] = strdup("Cheats"); }
    int head = 0;
    while (fgets(buf, sizeof buf, f)) {
        char *l = trimmed(buf);
        if (!strncmp(l, "\xEF\xBB\xBF", 3)) l += 3;
        if (!strncmp(l, "_C", 2)) {
            char *n = l + 2;
            while (isdigit((unsigned char)*n)) n++;
            n = trimmed(n);
            char *h = strstr(n, ">>>");
            if (h) {                                   /* ____[>>>Game Fixes<<<]____ */
                char *e = strstr(h + 3, "<<<");
                if (e) *e = 0;
                cur = -1;
                if (g_nhead < 64 && pack < 0) { head = g_nhead; g_head[g_nhead++] = plain(trimmed(h + 3)); char *t = strstr(g_head[head], " Cheats"); if (t) *t = 0; }
                continue;
            }
            if (!strncmp(n, "\xE2\x86\x91", 3)) {       /* a note on the cheat above */
                char *a = strstr(n, "[#"), *e = strrchr(n, ']');
                if (a && e > a && g_nch && !g_ch[g_nch - 1].hint) { *e = 0; g_ch[g_nch - 1].hint = plain(a + 2); }
                cur = -1;
                continue;
            }
            if (!*n) { cur = -1; continue; }
            g_ch = grow(g_ch, g_nch, &g_cch, sizeof *g_ch);
            cheat *c = &g_ch[cur = g_nch++];
            memset(c, 0, sizeof *c);
            c->name = plain(n); c->l0 = g_nline; c->head = head; c->pack = pack; c->ok = 1; c->lead = cur;
            added++;
        } else if (cur >= 0 && !strncmp(l, "_L", 2)) {
            unsigned a, v;
            if (sscanf(l + 2, " %x %x", &a, &v) != 2 || (!a && !v)) continue;
            g_line = grow(g_line, g_nline, &g_cline, sizeof *g_line);
            g_line[g_nline].a = a; g_line[g_nline].v = v;
            g_nline++; g_ch[cur].n++;
        }
    }
    fclose(f);
    return added;
}

/* ------------------------------------------------------------------ running the codes */

static uint32_t at(uint32_t a) { return 0x08800000u + (a & 0x0FFFFFFFu); }
static int valid(uint32_t a, uint32_t n) { return a >= 0x08800000u && a < 0x0C000000u && n <= 0x0C000000u - a; }

/* The player character's record (race, gender, ..., EXP +0x70, meseta +0x74) is on the game's heap, which this
   build lays out differently from PPSSPP. Cheats written for PPSSPP use three places for it; the game keeps a
   pointer to the record's block at 0x08ED5010 (record at +0x4A0), so writes there are moved to the real one. */
static uint32_t reloc(uint32_t a) {
    static const struct { uint32_t at, len; } ppsspp[] = {
        { 0x0910CB60u, 0x78u },   /* with data install */
        { 0x09104860u, 0x78u },   /* without */
        { 0x09111160u, 0x01u },   /* "v2" race cheats: race byte only (other cheats use this area for other data) */
    };
    for (size_t i = 0; i < sizeof ppsspp / sizeof ppsspp[0]; i++) {
        if (a < ppsspp[i].at || a >= ppsspp[i].at + ppsspp[i].len) continue;
        const uint32_t blk = psp_read32(0x08ED5010u);
        if (blk < 0x08FE3000u || blk >= 0x09CE3100u) return 0;        /* no character loaded */
        const uint32_t rec = blk + 0x4A0u;
        if (psp_read8(rec) > 4 || psp_read8(rec + 1) > 1) return 0;   /* not the record: write nothing */
        return rec + (a - ppsspp[i].at);
    }
    return a;
}

static void put(uint32_t a, int size, uint32_t v) {
    if (a >= 0x09000000u && !(a = reloc(a))) return;
    if (!valid(a, (uint32_t)size)) return;
    if (a < CODE_HI && a + (uint32_t)size > CODE_LO) {
        const uint32_t w = a & ~3u;
        if (owner(w) < 0) return;                      /* never half a change: such cheats are not offered */
        const uint32_t before = psp_read32(w);
        if (size == 1) psp_write8(a, (uint8_t)v); else if (size == 2) psp_write16(a, (uint16_t)v); else psp_write32(a, v);
        if (psp_read32(w) == before) return;
        g_code_dirty = 1;
        for (int i = 0; i < g_ntouched; i++) if (g_touched[i] == w) return;
        if (g_ntouched < (int)(sizeof g_touched / sizeof g_touched[0])) g_touched[g_ntouched++] = w;
        return;
    }
    if (size == 1) psp_write8(a, (uint8_t)v); else if (size == 2) psp_write16(a, (uint16_t)v); else psp_write32(a, v);
}
static uint32_t get(uint32_t a, int size) { if (a >= 0x09000000u && !(a = reloc(a))) return 0; return size == 1 ? psp_read8(a) : size == 2 ? psp_read16(a) : psp_read32(a); }

/* MODE_RUN: as PPSSPP does it. MODE_CHECK: 0 if it changes code this build cannot change.
   MODE_RESTORE: puts the program's own words back. MODE_SAME: 1 if every write is the original word. */
enum { MODE_RUN, MODE_CHECK, MODE_RESTORE, MODE_SAME };
static int g_mode, g_result, g_writes;

static void w(uint32_t a, int size, uint32_t v) {
    if (g_mode == MODE_RUN) { put(a, size, v); return; }
    g_writes++;
    if (a < CODE_LO || a >= CONST_HI) { if (g_mode == MODE_SAME) g_result = 0; return; }
    if (g_mode == MODE_CHECK) { if (a < CODE_HI && owner(a & ~3u) < 0) g_result = 0; }
    else if (g_mode == MODE_SAME) { if (memcmp(&v, g_orig + (a - CODE_LO), (size_t)size)) g_result = 0; }
    else for (int k = 0; k < size; k++) put(a + (uint32_t)k, 1, g_orig[a + (uint32_t)k - CODE_LO]);
}

static void run(const cheat *c, uint32_t buttons) {
    const codeline *L = g_line + c->l0;
    const int n = c->n, live = g_mode == MODE_RUN;
    int i = 0;
    while (i < n) {
        const uint32_t p1 = L[i].a, v = L[i].v, a = at(p1);
        i++;
        switch (p1 >> 28) {
        case 0x0: w(a, v & 0xFFFF0000u ? 4 : v & 0xFF00u ? 2 : 1, v); break;
        case 0x1: w(a, 2, v); break;
        case 0x2: w(a, 4, v); break;
        case 0x3: {
            const uint32_t d = at(v);
            const int k = (int)((p1 >> 20) & 15);
            uint32_t by = k <= 2 ? p1 & 0xFF : p1 & 0xFFFF;
            const int size = k <= 2 ? 1 : k <= 4 ? 2 : 4;
            if (k < 1 || k > 6) return;
            if (k >= 5) { if (i >= n) return; by = L[i++].a; }
            if (live && valid(d, 4)) put(d, size, k & 1 ? get(d, size) + by : get(d, size) - by);
            break;
        }
        case 0x4: case 0x8: {
            if (i >= n) return;
            const uint32_t first = L[i].a, add = L[i].v;
            i++;
            const int size = p1 >> 28 == 4 ? 4 : first & 0xFFFF0000u ? 2 : 1;
            const uint32_t cnt = v >> 16, step = (v & 0xFFFF) * (uint32_t)size;
            for (uint32_t k = 0; k < cnt; k++) w(a + k * step, size, first + k * add);
            break;
        }
        case 0x5:
            if (i >= n) return;
            { const uint32_t d = at(L[i++].a);
              if (g_mode == MODE_SAME) { g_result = 0; break; }
              if (v < 0x1000000u && valid(a, v) && valid(d, v)) for (uint32_t k = 0; k < v; k++) w(d + k, 1, psp_read8(a + k)); }
            break;
        case 0x6: {
            if (i >= n) return;
            const uint32_t q = L[i].a, off = L[i].v;
            i++;
            const uint32_t cnt = (q & 0xFFFF) - 1, from = a + (uint32_t)(((int32_t)q >> 20) * 4);
            const int type = (int)((q >> 16) & 15), size = 1 << (type % 3);
            if (from >= CODE_LO && from < CODE_HI) { g_result = 0; return; }   /* instructions, not a pointer: made for another version */
            if (i < n && L[i].a >> 28 == 9) {
                /* a run of writes: cnt + 1 values, "step" units apart, each "add" more than the last */
                const uint32_t step = (L[i].a & 0x0FFFFFFFu) * (uint32_t)size, add = L[i].v;
                i++;
                if (!live || cnt > 255 || !valid(from, 4)) break;
                const uint32_t base = psp_read32(from);
                if (base) for (uint32_t k = 0; k <= cnt; k++) put(base + off + k * step, size, v + k * add);
                break;
            }
            const int go = live && valid(from, 4);
            uint32_t base = go ? psp_read32(from) : 0;
            int done = 0;
            for (uint32_t k = 0; k < cnt; k++, i++) {      /* up to two steps to a line */
                if (i >= n) return;
                const int two = L[i].v >> 28 == 2 || L[i].v >> 28 == 3;
                if (!go) { k += (uint32_t)two; continue; }
                const uint32_t o = L[i].a & 0x0FFFFFFFu;
                switch (L[i].a >> 28) {
                case 0x1: {
                    const uint32_t s = psp_read32(a) + off, d = psp_read32(from) + o;
                    if (valid(a, 4) && v < 0x1000000u && valid(s, v) && valid(d, v)) for (uint32_t b = 0; b < v; b++) put(d + b, 1, psp_read8(s + b));
                    done = 1;
                    break;
                }
                case 0x2: case 0x3: {
                    const uint32_t t = L[i].a >> 28 == 3 ? base - o : base + o;
                    if (!valid(t, 4)) { done = 1; break; }
                    base = psp_read32(t);
                    const uint32_t o2 = L[i].v & 0x0FFFFFFFu;
                    if (!two) break;
                    k++;
                    const uint32_t t2 = L[i].v >> 28 == 3 ? base - o2 : base + o2;
                    if (valid(t2, 4)) base = psp_read32(t2); else done = 1;
                    break;
                }
                default: break;
                }
            }
            if (go && !done && type <= 5 && base) put(type <= 2 ? base + off : base - off, size, v);
            break;
        }
        case 0x7:
            if (live && valid(a, 2)) {
                const int size = (v >> 16) & 1 ? 2 : 1;
                const uint32_t old = get(a, size), m = v & (size == 2 ? 0xFFFFu : 0xFFu);
                put(a, size, (v >> 17) == 0 ? old | m : (v >> 17) == 1 ? old & m : old ^ m);
            }
            break;
        case 0xC: if (live && (!valid(a, 4) || psp_read32(a) != v)) return; break;
        case 0xD: {
            const uint32_t t = v >> 28;
            if (t == 1 || t == 3) {
                const int held = (buttons & (v & 0x0FFFFFFFu)) == (v & 0x0FFFFFFFu);
                if (live && held != (t == 1)) i += (int)(p1 & 0xFF) + 1;
            } else if (t == 0 || t == 2) {
                const int size = t == 2 ? 1 : 2, k = (int)((v >> 20) & 15);
                const uint32_t x = valid(a, 2) ? get(a, size) : 0, y = v & (t == 2 ? 0xFFu : 0xFFFFu);
                if (live && !(k == 0 ? x == y : k == 1 ? x != y : k == 2 ? x < y : x > y)) i++;
            } else return;
            break;
        }
        case 0xE: {
            const int size = p1 >> 24 == 0xE1 ? 1 : 2, k = (int)(v >> 28);
            const uint32_t d = at(v), x = valid(d, 2) ? get(d, size) : 0, y = p1 & (size == 1 ? 0xFFu : 0xFFFFu);
            if (live && !(k == 0 ? x == y : k == 1 ? x != y : k == 2 ? x < y : x > y)) i += (int)((p1 >> 16) & (size == 1 ? 0xFFu : 0xFFFu));
            break;
        }
        default: return;
        }
    }
}

static int mode_run(const cheat *c, int mode) {
    g_mode = mode; g_result = 1; g_writes = 0;
    run(c, 0);
    g_mode = MODE_RUN;
    return g_result;
}

static int wanted(const cheat *c) { return c->ok && (c->pack >= 0 ? g_pack_on[c->pack] : g_main && c->on); }

static uint8_t *g_running;   /* per cheat: it ran on the last tick */
static int g_nrunning;

void cheats_tick(uint32_t buttons) {
    if (!g_orig || !g_nch) return;
    if (g_nrunning < g_nch) {
        g_running = realloc(g_running, (size_t)g_nch);
        memset(g_running + g_nrunning, 0, (size_t)(g_nch - g_nrunning));
        g_nrunning = g_nch;
    }
    for (int i = 0; i < g_nch; i++)
        if (g_running[i] && !wanted(&g_ch[i])) { mode_run(&g_ch[i], MODE_RESTORE); g_running[i] = 0; }
    for (int i = 0; i < g_nch; i++)
        if (wanted(&g_ch[i])) { g_running[i] = 1; run(&g_ch[i], buttons); }
    if (g_code_dirty) {
        uint8_t on[CHEAT_FUNCS] = { 0 };
        int n = 0;
        for (int i = 0; i < g_ntouched; i++) {
            const int o = owner(g_touched[i]);
            if (o >= 0 && !on[o] && psp_read32(g_touched[i]) != orig32(g_touched[i])) { on[o] = 1; n++; }
        }
        memcpy(psp_cheat_on, on, sizeof on);
        g_code_dirty = 0;
        fprintf(stderr, "cheats: %d of the game's functions changed\n", n);
    }
}

/* ------------------------------------------------------------------ what the menu shows */

/* Two cheats that write the same places cannot be on together; with a shared name they are one row. */
static int same_places(const cheat *a, const cheat *b) {
    if (a->n != b->n || !a->n) return 0;
    for (int i = 0; i < a->n; i++) if (g_line[a->l0 + i].a != g_line[b->l0 + i].a) return 0;
    return 1;
}

static int shared_name(const char *a, const char *b) {
    int n = 0, cut = 0;
    while (a[n] && a[n] == b[n]) { n++; if (strchr(" =:([", a[n - 1]) || a[n] == ' ' || (!a[n] && b[n] == ' ')) cut = n; }
    while (cut && strchr(" =:([-", a[cut - 1])) cut--;
    return cut;
}

static int has(const char *s, const char *part) {
    const size_t n = strlen(part);
    for (; *s; s++) if (!strncasecmp(s, part, n)) return 1;
    return 0;
}

/* The port has these already, and better: they would fight with its own. */
static int built_in(const cheat *c) {
    static const char *const HAVE[] = { "FPS", "V-Blank", "Right Analog Camera", "Improved Draw Distance", "Uncapped Pal" };
    for (size_t k = 0; k < sizeof HAVE / sizeof HAVE[0]; k++) if (has(c->name, HAVE[k])) return 1;
    return 0;
}

/* The file keeps most cheats under one long heading. */
static const char *topic(const char *n) {
    static const struct { const char *word, *to; } T[] = {
        { "Weapon Generation", "Items and money" }, { "Picture Book", "Picture books" }, { "Guide Book", "Picture books" }, { "Illustrated Book", "Picture books" },
        { "Turned", "Appearance" }, { "Transformed", "Appearance" }, { "Gender", "Appearance" }, { "Clothes", "Appearance" },
        { "Camera", "Camera" }, { "Race", "Appearance" }, { "Title", "Missions and titles" }, { "Mission", "Missions and titles" }, { "Quest", "Missions and titles" }, { "Story Progress", "Missions and titles" }, { "Client Order", "Missions and titles" },
        { "EXP", "Levels and stats" }, { "Lvl", "Levels and stats" }, { " TP", "Levels and stats" }, { "Class", "Levels and stats" }, { "Reincarnation", "Levels and stats" },
        { "Rebirth", "Levels and stats" }, { "Stat.", "Levels and stats" }, { "Status", "Levels and stats" }, { "Job", "Levels and stats" }, { "Lv. Restriction", "Levels and stats" },
        { "Drop", "Items and money" }, { "Box Rare", "Items and money" }, { "Shop", "Items and money" }, { "Money", "Items and money" }, { "Meseta", "Items and money" }, { "Item", "Items and money" },
        { "Extend", "Items and money" }, { "Strengthening", "Items and money" }, { "Photon Arts", "Items and money" }, { "Equipment", "Items and money" }, { "Weapon", "Items and money" },
        { "HP", "Battle" }, { "MP", "Battle" }, { "PP", "Battle" }, { "Armor", "Battle" }, { "Attack", "Battle" }, { "Hit", "Battle" }, { "Effect", "Battle" }, { "Trap", "Battle" }, { "BG ", "Battle" },
        { "Speed", "Battle" }, { "Stop Time", "Battle" }, { "Wall", "Battle" }, { "Punisher", "Battle" },
    };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) if (strstr(n, T[i].word)) return T[i].to;
    return "Other";
}

static int head_named(const char *n) {
    for (int i = 0; i < g_nhead; i++) if (!strcmp(g_head[i], n)) return i;
    if (g_nhead >= 64) return 0;
    g_head[g_nhead] = strdup(n);
    return g_nhead++;
}

static void build_rows(void) {
    static const char *const ORDER[] = { "Battle", "Levels and stats", "Items and money", "Missions and titles", "Appearance", "Picture books", "Camera", "Other" };
    int general = -1;
    for (int h = 1; h < g_nhead; h++) if (!strncmp(g_head[h], "General", 7)) general = h;
    for (size_t k = 0; k < sizeof ORDER / sizeof ORDER[0]; k++) head_named(ORDER[k]);
    int hidden = 0, bad = 0;
    for (int i = 0; i < g_nch; i++) {
        cheat *c = &g_ch[i];
        c->ok = mode_run(c, MODE_CHECK) && c->n > 0;
        if (c->pack >= 0) continue;
        const int undo = mode_run(c, MODE_SAME) && g_writes > 0;   /* "(Off)" twins: switching off does that here */
        c->hidden = !c->n || built_in(c) || undo;
        hidden += c->hidden;
        if (c->head == general || c->head == 0) c->head = head_named(topic(c->name));
        if (!c->hidden && !c->ok) { bad++; fprintf(stderr, "cheats: not possible in this build: %s\n", c->name); }
    }
    int kept = 0;                                     /* the hidden ones go, so variants are neighbours */
    for (int i = 0; i < g_nch; i++) if (!g_ch[i].hidden) g_ch[kept++] = g_ch[i];
    const int all = g_nch;
    g_nch = kept;
    g_row = malloc((size_t)(g_nch + g_nhead + 1) * sizeof *g_row);
    for (int h = 0; h < g_nhead; h++) {
        int any = 0;
        for (int i = 0; i < g_nch; i++) {
            cheat *c = &g_ch[i];
            if (c->hidden || c->pack >= 0 || c->head != h) continue;
            if (!any) { any = 1; g_row[g_nrow++] = (row){ CR_HEAD, h, 0 }; }
            int n = 1, cut = 0;
            while (i + n < g_nch && !g_ch[i + n].hidden && g_ch[i + n].pack < 0 && g_ch[i + n].head == h && same_places(c, &g_ch[i + n])) {
                const int k = shared_name(c->name, g_ch[i + n].name);
                if (k < 4 || (cut && k < cut && k < 6)) break;
                cut = !cut || k < cut ? k : cut;
                n++;
            }
            if (n > 1) {
                char fam[200];
                snprintf(fam, sizeof fam, "%.*s", cut, c->name);
                for (int k = 0; k < n; k++) { g_ch[i + k].family = strdup(fam); g_ch[i + k].lead = i; }
            }
            g_row[g_nrow++] = (row){ CR_CHEAT, i, n };
            i += n - 1;
        }
    }
    fprintf(stderr, "cheats: %d in the list, %d left out (built in or not needed), %d not possible\n", all - hidden, hidden, bad);
}

int cheats_rows(void) { return g_nrow; }
int cheats_row_kind(int r) { return g_row[r].kind; }
const char *cheats_row_label(int r) {
    if (g_row[r].kind == CR_HEAD) return g_head[g_row[r].i];
    const cheat *c = &g_ch[g_row[r].i];
    return c->family ? c->family : c->name;
}
const char *cheats_row_hint(int r) {
    if (g_row[r].kind == CR_HEAD) return NULL;
    if (!cheats_row_ok(r)) return "Cannot work in this version of the game";
    return g_ch[g_row[r].i].hint;
}
int cheats_row_ok(int r) { return g_row[r].kind == CR_CHEAT && g_ch[g_row[r].i].ok; }
int cheats_row_choices(int r) { return g_row[r].n; }
int cheats_row_value(int r) {
    for (int k = 0; k < g_row[r].n; k++) if (g_ch[g_row[r].i + k].on) return k + 1;
    return 0;
}
const char *cheats_row_choice(int r, int c) {
    static char b[4][64];
    static int n;
    if (g_row[r].n == 1) return "On";
    const cheat *h = &g_ch[g_row[r].i + c - 1];
    const char *s = h->name + strlen(h->family);
    while (*s && strchr(" =:([-", *s)) s++;
    char *o = b[n++ & 3];
    snprintf(o, 64, "%s", !*s ? "On" : !strcmp(s, "Off]") ? "Always off" : s);
    if (!strchr(o, '(')) { char *e = strchr(o, ')'); if (e) memmove(e, e + 1, strlen(e)); }
    if (!strchr(o, '[')) { char *e = strchr(o, ']'); if (e) *e = 0; }
    return o;
}

/* A copy of the saves before the first cheat of a day; the big install folder stays out of it. */
static void copy_dir(const char *from, const char *to) {
    DIR *d = opendir(from);
    if (!d) return;
    mkdir(to, 0777);
    for (struct dirent *e; (e = readdir(d));) {
        if (e->d_name[0] == '.') continue;
        char a[1500], b[1500];
        snprintf(a, sizeof a, "%s/%s", from, e->d_name);
        snprintf(b, sizeof b, "%s/%s", to, e->d_name);
        struct stat st;
        if (stat(a, &st) || !S_ISREG(st.st_mode) || st.st_size > 16 << 20) continue;
        FILE *i = fopen(a, "rb"), *o = i ? fopen(b, "wb") : NULL;
        char buf[16384];
        size_t n;
        if (o) while ((n = fread(buf, 1, sizeof buf, i)) > 0) fwrite(buf, 1, n, o);
        if (i) fclose(i);
        if (o) fclose(o);
    }
    closedir(d);
}

static void backup_saves(void) {
    static int done;
    if (done || !g_base[0]) return;
    done = 1;
    const time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char root[1200], day[1300], from[1200];
    snprintf(root, sizeof root, "%s/save_backups", g_base);
    mkdir(root, 0777);
    snprintf(day, sizeof day, "%s/%04d-%02d-%02d", root, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    struct stat st;
    if (stat(day, &st) == 0) return;
    mkdir(day, 0777);
    snprintf(from, sizeof from, "%s/GameData/ms/PSP/SAVEDATA", g_base);
    DIR *d = opendir(from);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        const size_t n = strlen(e->d_name);
        if (e->d_name[0] == '.' || (n > 2 && !strcmp(e->d_name + n - 2, "GI"))) continue;
        char a[1500], b[1500];
        snprintf(a, sizeof a, "%s/%s", from, e->d_name);
        snprintf(b, sizeof b, "%s/%s", day, e->d_name);
        copy_dir(a, b);
    }
    closedir(d);
    fprintf(stderr, "cheats: saves copied to %s\n", day);
}

void cheats_row_set(int r, int v) {
    if (!cheats_row_ok(r)) return;
    if (v && g_main) backup_saves();
    for (int k = 0; k < g_row[r].n; k++) g_ch[g_row[r].i + k].on = k + 1 == v;
}
int cheats_on(void) { return g_main; }
int cheats_active(void) { int n = 0; for (int i = 0; i < g_nch; i++) n += g_ch[i].on && !g_ch[i].hidden && g_ch[i].ok; return n; }
void cheats_set_on(int on) { g_main = on != 0; if (g_main && cheats_active()) backup_saves(); }
void cheats_all_off(void) { for (int i = 0; i < g_nch; i++) g_ch[i].on = 0; }
const char *cheats_file(void) { return g_file; }

int cheats_ini_line(const char *l) {
    if (!strncmp(l, "cheats=", 7)) { g_main = !strncmp(l + 7, "on", 2); return 1; }
    if (strncmp(l, "cheat=", 6)) return 0;
    char b[400];
    snprintf(b, sizeof b, "%s", l + 6);
    g_want = realloc(g_want, (size_t)(g_nwant + 1) * sizeof *g_want);
    g_want[g_nwant++] = strdup(trimmed(b));
    return 1;
}
int cheats_ini_owns(const char *l) { return !strncmp(l, "cheats=", 7) || !strncmp(l, "cheat=", 6); }
void cheats_ini_write(FILE *f) {
    fprintf(f, "cheats=%s\n", g_main ? "on" : "off");
    if (!g_nch) { for (int i = 0; i < g_nwant; i++) fprintf(f, "cheat=%s\n", g_want[i]); return; }   /* the file is away: keep the choices */
    for (int i = 0; i < g_nch; i++) if (g_ch[i].on && g_ch[i].pack < 0) fprintf(f, "cheat=%s\n", g_ch[i].name);
}

static void rows_reset(void) { free(g_row); g_row = NULL; g_nrow = 0; }

void cheats_init(const char *base) {
    snprintf(g_base, sizeof g_base, "%s", base);
    for (size_t i = 0; i < sizeof FIX / sizeof FIX[0]; i++) psp_write32(FIX[i].addr, FIX[i].word);
    g_orig = malloc(CONST_HI - CODE_LO);
    if (!g_orig || psp_mem_read_block(g_orig, CODE_LO, CONST_HI - CODE_LO) != 0) { free(g_orig); g_orig = NULL; return; }
    char own[2][1200];
    snprintf(own[0], sizeof own[0], "%s/cheats/NPJH50332.ini", base);
    snprintf(own[1], sizeof own[1], "%s/cheats.ini", base);
    const char *const tries[] = { own[0], own[1], "/storage/emulated/0/Emu/PSP/PSP/Cheats/NPJH50332.ini", "/storage/emulated/0/PSP/Cheats/NPJH50332.ini" };
    for (size_t i = 0; i < sizeof tries / sizeof tries[0]; i++)
        if (parse(tries[i], -1) > 0) { snprintf(g_file, sizeof g_file, "%s", tries[i]); break; }
    char extra[1200];                                  /* our own additions, kept apart from PPSSPP's file */
    snprintf(extra, sizeof extra, "%s/cheats/extra.ini", base);
    if (parse(extra, -1) > 0 && !g_file[0]) snprintf(g_file, sizeof g_file, "%s", extra);
    if (!g_file[0]) { fprintf(stderr, "cheats: no cheat file\n"); return; }
    fprintf(stderr, "cheats: %s\n", g_file);
    rows_reset();
    build_rows();
    for (int k = 0; k < g_nwant; k++)
        for (int r = 0; r < g_nrow; r++) {
            if (g_row[r].kind != CR_CHEAT || cheats_row_value(r)) continue;
            for (int v = 0; v < g_row[r].n; v++) if (g_ch[g_row[r].i + v].ok && !strcmp(g_ch[g_row[r].i + v].name, g_want[k])) { g_ch[g_row[r].i + v].on = 1; break; }
        }
    fprintf(stderr, "cheats: main switch %s, %d on\n", g_main ? "on" : "off", cheats_active());
}

int cheats_pack_load(const char *path) {
    if (g_npack >= 256 || !g_orig) return -1;
    const int from = g_nch;
    if (parse(path, g_npack) <= 0) return -1;
    for (int i = from; i < g_nch; i++) {
        g_ch[i].ok = mode_run(&g_ch[i], MODE_CHECK) && g_ch[i].n > 0;
        if (!g_ch[i].ok && g_ch[i].n) fprintf(stderr, "mods: a code in %s changes game code this build cannot change: %s\n", path, g_ch[i].name);
    }
    return g_npack++;
}
void cheats_pack_enable(int p, int on) { if (p >= 0 && p < 256) g_pack_on[p] = on != 0; }
#endif
