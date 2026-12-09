#include "runtime.h"

/* Wanted level: clear, set 0-5 stars, or switch the police off (max wanted level 0). */
static void wanted_set(Entity ped, int level)
{
	nat3(NATIVE_SET_PLAYER_WANTED_LEVEL, ped.slot[0], ped.slot[1], (uint64_t)(uint32_t)level);
}

static void wanted_tick(void)
{
	static int applied, never, saved_max = 5;
	int want_clear = g_wlClear, level = g_wlLevel, want_never = g_wlNever;
	if (!want_clear && level == applied && want_never == never && !(never && (uint32_t)g_frame % 30 == 0)) return;
	Entity ped = veh_player();
	if (!veh_valid(ped)) {
		g_wlClear = 0;
		return;
	}
	if (want_never != never) {
		never = want_never;
		if (never) {
			int current = (int)nat0(NATIVE_GET_MAX_WANTED_LEVEL);
			saved_max = current > 0 && current <= 5 ? current : 5;
			nat1(NATIVE_SET_MAX_WANTED_LEVEL, 0);
			want_clear = 1;
		} else
			nat1(NATIVE_SET_MAX_WANTED_LEVEL, (uint64_t)saved_max);
		hook_sound(0x5e1d47a4);
	}
	if (never && level != 0) {
		g_wlLevel = level = 0;
		++g_valRev;
	}
	if (want_clear) {
		g_wlClear = 0;
		g_wlLevel = level = 0;
		++g_valRev;
		wanted_set(ped, 0);
		hook_sound(0x5e1d47a4);
	} else if (level != applied)
		wanted_set(ped, level);
	else if (never)
		wanted_set(ped, 0);
	applied = level;
}
