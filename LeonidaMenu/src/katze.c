#include "katze.h"

volatile int32_t g_kzReq;
int32_t g_kzAutosave = 1;
KatzeFav g_kzFav[KZ_FAV_MAX];
volatile int32_t g_kzFavN;
volatile int32_t g_kzFavDirty;
volatile int32_t g_kzMsg;
char g_kzDirText[48] = "not found yet";
char g_kzVehText[96] = "open this page in a vehicle";

int katze_fav_find(int kind, int index)
{
	for (int i = 0; i < g_kzFavN; ++i)
		if (g_kzFav[i].kind == kind && g_kzFav[i].index == index) return i;
	return -1;
}

int katze_fav_toggle(int kind, int index)
{
	if (kind <= 0 || index < 0 || index > 0xffff) return 0;
	int at = katze_fav_find(kind, index);
	if (at >= 0) {
		for (int i = at; i + 1 < g_kzFavN; ++i) g_kzFav[i] = g_kzFav[i + 1];
		--g_kzFavN;
		g_kzFavDirty = 1;
		return 2;
	}
	if (g_kzFavN >= KZ_FAV_MAX) return 3;
	g_kzFav[g_kzFavN] = (KatzeFav){(uint8_t)kind, 0, (uint16_t)index};
	++g_kzFavN;
	g_kzFavDirty = 1;
	return 1;
}

int katze_fav_kind_of(int action, int arg)
{
	if (arg < 0) return 0;
	switch (action) {
	case 25: return KZ_FAV_VEHICLE; /* spawn a vehicle: arg = kVeh index */
	case 13: return KZ_FAV_PLACE;   /* teleport to a place: arg = kPlaces index */
	case 14: return KZ_FAV_SECRET;  /* teleport to a secret: arg = kSecrets index */
	default: return 0;
	}
}
