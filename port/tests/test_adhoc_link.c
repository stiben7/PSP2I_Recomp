/* test_adhoc_link: Multi Mode's direct link (host/adhoc_link.c) can be started again after the
 * player backs out, with a new address or port, and the old link is fully closed.
 * Uses loopback TCP on ports 27391-27395 only. MIT License, from InfinityPlus1
 * (https://gitlab.com/rolandhazoto/Plus1), Copyright (c) 2026 rolandhazoto. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE   /* adhoc_link_posix.h: pthread_timedjoin_np */
#endif
#include "adhoc_link.h"
#include "plugins.h"

#ifdef _WIN32
#include <ws2tcpip.h>
#else   /* Linux: the same calls on POSIX (adhoc_link_posix.h) */
#include "adhoc_link_posix.h"
#include <arpa/inet.h>
#define GetTickCount() ((DWORD)GetTickCount64())
#endif
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

int plugins_list(plugin_id *out, int max) { (void)out; (void)max; return 0; }
int plugins_restrict(const plugin_id *allowed, int n) { (void)allowed; (void)n; return 0; }

static int g_fail, g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fail++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

static void quiet(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    printf("  log: ");
    vprintf(fmt, a);
    printf("\n");
    va_end(a);
}
static void saved(const char *addr, int port) { (void)addr; (void)port; }

static int wait_state(const psp_adhoc_link *l, int want, int ms) {
    for (int t = 0; t < ms; t += 10) { if (l->state() == want) return 1; Sleep(10); }
    return l->state() == want;
}

static int wait_prompt(int *host, char *addr, int *port) {
    for (int t = 0; t < 3000; t += 10) { if (adhoc_link_prompt_wanted(host, addr, 256, port)) return 1; Sleep(10); }
    return 0;
}

/* Is anything listening on 127.0.0.1:port? */
static int listening(int port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int ok = connect(s, (struct sockaddr *)&a, sizeof a) == 0;
    closesocket(s);
    return ok;
}

/* A listener that accepts but never answers (a wrong address where something else listens). */
static SOCKET mute_listener(int port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || listen(s, 4) != 0) { closesocket(s); return INVALID_SOCKET; }
    return s;
}

int main(void) {
    const psp_adhoc_link *l = adhoc_link_init(NULL, "", 27391, "TEST", saved, quiet);
    CHECK(l != NULL);
    if (!l) return 1;
    adhoc_link_use_prompt(1);
    int host = 0, port = 0;
    char addr[256];

    printf("host on 27391, back out, host again on 27392\n");
    l->begin(PSP_ADHOC_ROLE_HOST);
    CHECK(wait_prompt(&host, addr, &port));
    CHECK(host == 1 && port == 27391);
    adhoc_link_prompt_answer(1, "", 27391, "");
    CHECK(wait_state(l, PSP_ADHOC_LINK_UP, 2000));
    CHECK(listening(27391));
    l->end();
    CHECK(l->state() == PSP_ADHOC_LINK_IDLE);
    CHECK(!listening(27391));
    l->begin(PSP_ADHOC_ROLE_HOST);
    CHECK(wait_prompt(&host, addr, &port));
    CHECK(port == 27391);
    adhoc_link_prompt_answer(1, "", 27392, "");
    CHECK(wait_state(l, PSP_ADHOC_LINK_UP, 2000));
    CHECK(listening(27392));
    CHECK(!listening(27391));
    l->end();
    CHECK(!listening(27392));

    printf("join a wrong port (nobody there): the prompt asks again with why; cancel fails it\n");
    l->begin(PSP_ADHOC_ROLE_JOIN);
    CHECK(wait_prompt(&host, addr, &port));
    CHECK(host == 0);
    char err[64];
    adhoc_link_last_error(err, sizeof err);
    CHECK(err[0] == '\0');
    DWORD t1 = GetTickCount();
    adhoc_link_prompt_answer(1, "127.0.0.1", 27393, NULL);
    {
        int again = 0;
        for (int t = 0; t < 9000 && !again; t += 10) { again = adhoc_link_prompt_wanted(&host, addr, 256, &port); Sleep(10); }
        CHECK(again);
        printf("  asked again after %lu ms\n", (unsigned long)(GetTickCount() - t1));
        CHECK(GetTickCount() - t1 < 9000);   /* JOIN_CONNECT_MS: 8 s at most */
    }
    CHECK(l->state() == PSP_ADHOC_LINK_ASKING);   /* the game stays on "Awaiting party leader." */
    CHECK(!strcmp(addr, "127.0.0.1") && port == 27393);
    adhoc_link_last_error(err, sizeof err);
    CHECK(strstr(err, "NOBODY ANSWERED") != NULL);
    adhoc_link_prompt_answer(0, NULL, 0, NULL);
    CHECK(wait_state(l, PSP_ADHOC_LINK_FAILED, 2000));
    adhoc_link_last_error(err, sizeof err);
    CHECK(err[0] == '\0');
    l->end();
    l->begin(PSP_ADHOC_ROLE_JOIN);
    CHECK(wait_prompt(&host, addr, &port));
    CHECK(!strcmp(addr, "127.0.0.1") && port == 27393);
    adhoc_link_prompt_answer(0, NULL, 0, NULL);
    CHECK(wait_state(l, PSP_ADHOC_LINK_FAILED, 2000));

    printf("join something that accepts but never answers: asked again after 10 s with why\n");
    {
        SOCKET m2 = mute_listener(27395);
        CHECK(m2 != INVALID_SOCKET);
        l->end();
        l->begin(PSP_ADHOC_ROLE_JOIN);
        CHECK(wait_prompt(&host, addr, &port));
        t1 = GetTickCount();
        adhoc_link_prompt_answer(1, "127.0.0.1", 27395, NULL);
        int again = 0;
        for (int t = 0; t < 13000 && !again; t += 10) { again = adhoc_link_prompt_wanted(&host, addr, 256, &port); Sleep(10); }
        CHECK(again && GetTickCount() - t1 >= 9500);
        adhoc_link_last_error(err, sizeof err);
        CHECK(strstr(err, "NO GAME ANSWERED") != NULL);
        CHECK(l->state() == PSP_ADHOC_LINK_ASKING);
        adhoc_link_prompt_answer(0, NULL, 0, NULL);
        CHECK(wait_state(l, PSP_ADHOC_LINK_FAILED, 2000));
        closesocket(m2);
        l->end();
    }

    printf("back out while the prompt is shown: the next begin asks again at once\n");
    l->end();
    l->begin(PSP_ADHOC_ROLE_JOIN);
    CHECK(wait_prompt(&host, addr, &port));
    l->end();
    CHECK(l->state() == PSP_ADHOC_LINK_IDLE);
    l->begin(PSP_ADHOC_ROLE_JOIN);
    CHECK(l->state() == PSP_ADHOC_LINK_ASKING);
    CHECK(wait_prompt(&host, addr, &port));
    adhoc_link_prompt_answer(0, NULL, 0, NULL);
    CHECK(wait_state(l, PSP_ADHOC_LINK_FAILED, 2000));
    Sleep(100);

    printf("back out while waiting for a host that never answers: the old attempt is dropped\n");
    SOCKET mute = mute_listener(27394);
    CHECK(mute != INVALID_SOCKET);
    l->end();
    l->begin(PSP_ADHOC_ROLE_JOIN);
    CHECK(wait_prompt(&host, addr, &port));
    adhoc_link_prompt_answer(1, "127.0.0.1", 27394, NULL);
    Sleep(300);
    CHECK(l->state() == PSP_ADHOC_LINK_ASKING);
    const DWORD t0 = GetTickCount();
    l->end();
    CHECK(GetTickCount() - t0 < 2500);
    CHECK(l->state() == PSP_ADHOC_LINK_IDLE);
    l->begin(PSP_ADHOC_ROLE_JOIN);
    CHECK(wait_prompt(&host, addr, &port));
    CHECK(port == 27394);
    adhoc_link_prompt_answer(0, NULL, 0, NULL);
    CHECK(wait_state(l, PSP_ADHOC_LINK_FAILED, 2000));
    Sleep(300);
    CHECK(l->state() == PSP_ADHOC_LINK_FAILED); /* the dropped attempt changed nothing */
    closesocket(mute);
    l->end();

    printf("the address and port set from elsewhere (a settings page) reach the next prompt\n");
    adhoc_link_set_address("10.0.0.5", 27400);
    char ga[64]; int gp = 0;
    adhoc_link_get_address(ga, sizeof ga, &gp);
    CHECK(!strcmp(ga, "10.0.0.5") && gp == 27400);
    l->begin(PSP_ADHOC_ROLE_JOIN);
    CHECK(wait_prompt(&host, addr, &port));
    CHECK(!strcmp(addr, "10.0.0.5") && port == 27400);
    adhoc_link_prompt_answer(0, NULL, 0, NULL);
    CHECK(wait_state(l, PSP_ADHOC_LINK_FAILED, 2000));
    l->end();

    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
