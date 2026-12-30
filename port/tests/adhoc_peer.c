/* adhoc_peer: one side of a Multi Mode direct link (host/adhoc_link.c), without the game, so two
 * systems (Windows and Linux, or two Linux copies) can be checked against each other.
 *
 *   adhoc_peer host <port> [password] [seconds]
 *   adhoc_peer join <address> <port> [password] [seconds]
 *
 * Once linked, each side sends "hello <n> from <system> <name>" to everyone every 500 ms, prints
 * what it receives and who is in the session, and at the end one line:
 *   RESULT <role>: peers <n>, received <n> message(s), last "<text>"
 * Exit 0 when it saw at least one peer and one message. MIT License, from InfinityPlus1
 * (https://gitlab.com/rolandhazoto/Plus1), Copyright (c) 2026 rolandhazoto. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE   /* adhoc_link_posix.h: pthread_timedjoin_np */
#endif
#include "adhoc_link.h"
#include "plugins.h"

#ifdef _WIN32
#define SYSTEM_NAME "windows"
#else
#include "adhoc_link_posix.h"
#ifdef __ANDROID__
#define SYSTEM_NAME "android"
#elif defined(__APPLE__)
#define SYSTEM_NAME "mac"
#else
#define SYSTEM_NAME "linux"
#endif
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int plugins_list(plugin_id *out, int max) { (void)out; (void)max; return 0; }
int plugins_restrict(const plugin_id *allowed, int n) { (void)allowed; (void)n; return 0; }

static void say(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    printf("  link: ");
    vprintf(fmt, a);
    printf("\n");
    fflush(stdout);
    va_end(a);
}
static void saved(const char *addr, int port) { (void)addr; (void)port; }

int main(int argc, char **argv) {
    if (argc < 3 || (strcmp(argv[1], "host") && strcmp(argv[1], "join")) || (!strcmp(argv[1], "join") && argc < 4)) {
        fprintf(stderr, "usage: adhoc_peer host <port> [password] [seconds] | join <address> <port> [password] [seconds]\n");
        return 2;
    }
    const int host = !strcmp(argv[1], "host");
    const char *addr = host ? "" : argv[2];
    const int port = atoi(argv[host ? 2 : 3]);
    const char *pass = argc > (host ? 3 : 4) ? argv[host ? 3 : 4] : "";
    const int seconds = argc > (host ? 4 : 5) ? atoi(argv[host ? 4 : 5]) : 20;
    char nick[32];
    snprintf(nick, sizeof nick, "%s-%s", SYSTEM_NAME, host ? "HOST" : "JOIN");

    const psp_adhoc_link *l = adhoc_link_init(NULL, addr, port, nick, saved, say);
    if (!l) { printf("RESULT %s: no link\n", argv[1]); return 1; }
    adhoc_link_use_prompt(1);
    l->begin(host ? PSP_ADHOC_ROLE_HOST : PSP_ADHOC_ROLE_JOIN);
    int ph = 0, pp = 0;
    char pa[256];
    for (int t = 0; t < 3000 && !adhoc_link_prompt_wanted(&ph, pa, sizeof pa, &pp); t += 10) Sleep(10);
    adhoc_link_prompt_answer(1, addr, port, pass);   /* as the in-game prompt: the address, the port, a host's password */

    int sent = 0, got = 0, gated = 0, npeers = 0;
    char last[520] = "";
    const ULONGLONG until = GetTickCount64() + (ULONGLONG)seconds * 1000u;
    ULONGLONG next_send = 0;
    while (GetTickCount64() < until) {
        const int st = l->state();
        if (st == PSP_ADHOC_LINK_FAILED) { printf("  the link failed\n"); break; }
        if (st == PSP_ADHOC_LINK_UP) {
            if (!host && gated != 1) {   /* the game's join gate: a locked room asks for its password */
                int wrong = 0;
                if (adhoc_link_password_wanted(&wrong)) { printf("  password asked%s\n", wrong ? " again (wrong)" : ""); adhoc_link_password_answer(1, pass); }
                const int g = adhoc_link_join_gate((const uint8_t *)"\0\0\0\0\0\0");
                if (g == 1) { gated = 1; printf("  joined (the gate let us in)\n"); }
                if (g < 0) { printf("  the gate refused\n"); break; }
            }
            psp_adhoc_peer peers[16];
            const int n = l->peers(peers, 16);
            if (n != npeers) {
                npeers = n;
                printf("  peers: %d", n);
                for (int i = 0; i < n; i++) printf(" [%s]", peers[i].nickname);
                printf("\n");
            }
            if ((host || gated == 1) && GetTickCount64() >= next_send) {
                char m[120];
                const int len = snprintf(m, sizeof m, "hello %d from %s", ++sent, nick);
                static const uint8_t ALL[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
                l->send(ALL, (const uint8_t *)m, (uint32_t)len + 1);
                next_send = GetTickCount64() + 500;
            }
            uint8_t from[6], buf[512];
            int k;
            while ((k = l->recv(from, buf, sizeof buf - 1)) > 0) {
                buf[k] = 0;
                if (!got) printf("  first message: \"%s\"\n", (const char *)buf);
                got++;
                snprintf(last, sizeof last, "%s", (const char *)buf);
            }
        }
        Sleep(20);
    }
    printf("RESULT %s (%s): peers %d, sent %d, received %d message(s), last \"%s\"\n", argv[1], SYSTEM_NAME, npeers, sent, got, last);
    fflush(stdout);
    l->end();
    return npeers > 0 && got > 0 ? 0 : 1;
}
