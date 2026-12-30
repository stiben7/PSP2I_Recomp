/* cc -Ihost tests/test_savekeys.c host/savekeys.c -o t && ./t [good keys] [PARAM.SFO of an encrypted save] */
#include "savekeys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int bad;
static void check(const char *what, const char *f, size_t n, const char *want) {
    char why[160];
    const int r = savekeys_problem((const uint8_t *)f, n, why, sizeof why), ok = want ? r && strstr(why, want) : !r && !why[0];
    bad += !ok;
    printf("%s %s -> %s\n", ok ? "pass" : "FAIL", what, r ? why : "accepted");
}
#define S(w, f, x) check(w, f, strlen(f), x)
#define H "00112233445566778899aabbccddeeff"
#define SD "sd1 = " H "\nsd2=" H "\nsd3=" H "\nsd4=" H "\nsd5=" H "\nsd6=" H "\n"
#define KK "kirk12=" H "\nkirk14=" H "\nkirk16=" H "\nkirk18=" H "\nkirk87=" H "\nkirk100=" H
int main(int c, char **v) {
    S("minimum set", SD KK, NULL);
    S("Windows line ends", "sd1=" H "\r\nsd2=" H "\r\nsd3=" H "\r\nsd4=" H "\r\nsd5=" H "\r\nsd6=" H "\r\n" KK "\r\n", NULL);
    S("comments and spaces", "# note\n" SD "  kirk4 = 0011:2233 4455,6677 8899aabb ccddeeff # x\n" KK, NULL);
    S("unknown line ignored", "kirk999=zz\n" SD KK, NULL);
    S("one game's key", "NPJH50332=" H, "one game (NPJH50332)");
    S("empty", "", "empty");
    S("only sd", SD, "kirk12, kirk14, kirk16, kirk18 and 2 more");
    S("one missing", "sd1=" H "\nsd2=" H "\nsd4=" H "\nsd5=" H "\nsd6=" H "\n" KK, "sd3 is missing");
    S("short key", "sd1=0011\n" SD KK, "sd1 is not 32");
    S("not hex", "kirk12=zz112233445566778899aabbccddeeff\n" SD KK, "kirk12 is not 32");
    S("BOM", "\xEF\xBB\xBF" SD KK, "BOM");
    check("UTF-16", "s\0d\0001\0", 6, "plain text");
    S("other text", "hello\n", "none of");
    char *big = malloc(70000); memset(big, 'a', 70000); check("too big", big, 70000, "too big");
    char why[160];
    if (c > 1) { const int r = savekeys_problem_file(v[1], why, sizeof why); bad += r; printf("%s working file -> %s\n", r ? "FAIL" : "pass", r ? why : "accepted"); }
    if (c > 2) {
        static uint8_t b[65536]; FILE *f = fopen(v[2], "rb"); const size_t n = f ? fread(b, 1, sizeof b, f) : 0;
        const int e = savekeys_sfo_encrypted(b, n); bad += !e; printf("%s encrypted save seen\n", e ? "pass" : "FAIL");
        for (size_t i = 0; i < n; i++) { uint8_t *t = malloc(i + 1); memcpy(t, b, i); savekeys_sfo_encrypted(t, i); free(t); }
    }
    printf(bad ? "FAILED %d\n" : "ALL PASS\n", bad);
    return bad != 0;
}
