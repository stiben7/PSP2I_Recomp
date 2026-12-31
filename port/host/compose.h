#pragma once
#include <stdint.h>
#include <stdio.h>
/* HD character textures built from HD part pictures (see compose.c) */
void compose_set(int on);
void compose_blit(uint32_t entry, uint32_t base, uint32_t rect, uint32_t part);   /* from the game's sheet builder */
uint8_t *compose_build(uint32_t addr, int w, int h, uint8_t **mask, uint64_t *sig);   /* mask: 1 where an HD part went; free() both               /* 4x index map, or NULL; free() it */
void compose_report(FILE *f);
void compose_pack_reloaded(void);extern int g_char_models_detailed; extern int g_npc_models_detailed; extern int g_enemy_models_detailed; extern int g_weapon_detail;   /* Character models: 0 simple (the game), 1 detailed */
void char_models_patch(void);


