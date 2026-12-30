
#ifndef PSP2I_ADHOC_LINK_H
#define PSP2I_ADHOC_LINK_H

#include <psprecomp/adhoc.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#else
#include <stddef.h>
#include <stdint.h>
typedef void *HWND;   /* Linux: unused (no address window there; the in-game prompt) */
#endif

const psp_adhoc_link *adhoc_link_init(HWND owner, const char *addr, int port, const char *nick,
                                      void (*save)(const char *addr, int port), void (*log)(const char *fmt, ...));

int adhoc_link_pad(uint32_t buttons);

/* The Multi Mode address and port (one place; saved via the save callback, used next time). */
void adhoc_link_set_address(const char *addr, int port);
void adhoc_link_get_address(char *addr, size_t cap, int *port);

void adhoc_link_use_prompt(int on);
int  adhoc_link_prompt_wanted(int *host, char *addr, size_t cap, int *port);
void adhoc_link_prompt_answer(int ok, const char *addr, int port, const char *password);
/* Why the last join could not connect ("" none): the join prompt shows it when it asks again. */
void adhoc_link_last_error(char *out, size_t cap);

int  adhoc_link_join_gate(const uint8_t host[6]);
int  adhoc_link_password_wanted(int *wrong);

int  adhoc_link_plugins_wanted(char lines[][48], int max);
void adhoc_link_plugins_answer(int ok);
void adhoc_link_password_answer(int ok, const char *password);

int  adhoc_link_players(int *ids, int max, int *self);
/* For a status page: 0 = not in a room, 1 = joined one, 2 = hosting; *others = the other players in it. */
int  adhoc_link_status(int *others);
int  adhoc_link_has(const uint8_t mac[6]);   /* is this player connected (not this one) */
int  adhoc_link_plugin_send(int to, const char *plugin, const void *data, uint32_t len);
int  adhoc_link_plugin_recv(int *from, char plugin[32], void **data, uint32_t *len);
const void *adhoc_link_plugin_bytes(void *data);
void adhoc_link_plugin_done(void *data);

#endif
