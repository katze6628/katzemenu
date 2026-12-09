/* Katze Menu additions: settings, favourites, research dumps (files in /data/katze, or a folder the game can write).
 * The pad thread only changes memory (favourite list, request flags); every file operation runs on the script
 * thread in hook_katze.inc (katze_tick). */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifndef KATZE_VERSION
#define KATZE_VERSION "dev"
#endif

#define KATZE_PAGE 49     /* "Katze" settings page (static rows, kKatze) */
#define KATZE_PAGE_FAV 50 /* "Favourites" page (rows built by katze_fav_item) */
#define KATZE_PAGES 51    /* size of kPages */
#define KATZE_ACTION 47   /* run_action: g_kzReq = item->arg */

/* g_kzReq values (KATZE_ACTION rows use them as arg) */
enum {
	KZ_REQ_SAVE = 1,     /* save settings now */
	KZ_REQ_LOAD = 2,     /* load saved settings */
	KZ_REQ_FAV_CLEAR = 3,
	KZ_REQ_DUMP_CAT = 4, /* item catalogue -> /data/katze/catalog.bin */
	KZ_REQ_DUMP_VEH = 5, /* current vehicle object -> /data/katze/vehicle_N.bin */
	/* Experimental tracker remover: candidates from comparing dumps of a tracked car with three untracked ones
	   (hook_katze.inc, kz_tracker). Each test changes one field of the vehicle you sit in; undo restores them. */
	KZ_REQ_TRK_A = 6,    /* +0x3EC: set bit 0x200 (set on every untracked car, clear on the tracked one) */
	KZ_REQ_TRK_B = 7,    /* +0x1348: clear bit 31 */
	KZ_REQ_TRK_C = 8,    /* +0x318: clear 0x8000 (flag next to the +0x310 pointer; the pointer is left alone) */
	KZ_REQ_TRK_UNDO = 9,
};

/* Favourite kinds: the index is into kVeh, kPlaces or kSecrets. */
enum { KZ_FAV_VEHICLE = 1, KZ_FAV_PLACE = 2, KZ_FAV_SECRET = 3 };
#define KZ_FAV_MAX 64

typedef struct KatzeFav {
	uint8_t kind;
	uint8_t pad;
	uint16_t index;
} KatzeFav;

extern volatile int32_t g_kzReq;
extern int32_t g_kzAutosave;
extern KatzeFav g_kzFav[KZ_FAV_MAX];
extern volatile int32_t g_kzFavN;
extern volatile int32_t g_kzFavDirty; /* favourites changed: the script thread saves them */
extern volatile int32_t g_kzMsg;
extern char g_kzDirText[48];        /* folder the files are in (Katze page) */
extern char g_kzVehText[96];        /* live tracker fields of the current vehicle (Katze page) */      /* 1 added, 2 removed, 3 list full: the script thread shows it */

int katze_fav_find(int kind, int index);
/* Adds or removes a favourite; returns 1 added, 2 removed, 3 list full. Pad thread. */
int katze_fav_toggle(int kind, int index);
/* The favourite a menu row stands for (vehicle, place or secret row), or 0. */
int katze_fav_kind_of(int action, int arg);
