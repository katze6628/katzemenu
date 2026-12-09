#include "runtime.h"
#include "scan.h"
#include "offsets.h"

// inlined into script_hook @ 0x2365-0x4830
static Entity veh_player(void)
{
	NativeResult r = nat_result(NATIVE_PLAYER_PED_ID, 0, 0);
	return (Entity){{r.slot[0], r.slot[1]}};
}

static int veh_valid(Entity e)
{
	return (e.slot[0] | e.slot[1]) != 0;
}
static intptr_t veh_resolve(Entity* e)
{
	return veh_valid(*e) ? ((intptr_t (*)(Entity*))(uintptr_t)GAME_ENTITY_FROM_HANDLE)(e) : 0;
}
static Entity veh_current(Entity ped)
{
	uint64_t args[] = {ped.slot[0], ped.slot[1], 0};
	NativeResult r = nat_result(NATIVE_GET_VEHICLE_PED_IS_IN, args, 3);
	return (Entity){{r.slot[0], r.slot[1]}};
}
static void veh_coords(Entity ped, NativeVector3* pos)
{
	uint64_t args[] = {ped.slot[0], ped.slot[1], 1};
	*pos = nat_vec3(NATIVE_GET_ENTITY_COORDS, args, 3);
}
static Entity veh_player_car(void)
{
	Entity ped = veh_player();
	if (!veh_valid(ped)) return (Entity){{0, 0}};
	NativeVector3 pos;
	veh_coords(ped, &pos);
	return veh_current(ped);
}
static void veh_native_token(uintptr_t handler, Entity e, uint32_t token)
{
	nat3(handler, e.slot[0], e.slot[1], token);
}

// inlined into script_hook @ 0x421b-0x4846
static void veh_look_tick(void)
{
	static int dirt, god, tyres;
	int requested_dirt = g_vDirt, wash = g_vWash;
	if ((god || g_vGod || tyres || g_vTyres) && (uint32_t)g_frame % 15 == 0) {
		Entity car = veh_player_car();
		if (veh_resolve(&car)) {
			if (god || g_vGod) {
				veh_native_token(NATIVE_SET_ENTITY_INVINCIBLE, car, g_vGod != 0);
				god = g_vGod;
			}
			if (tyres || g_vTyres) {
				veh_native_token(NATIVE_0xCAEF901A142F5B16, car, g_vTyres == 0);
				tyres = g_vTyres;
			}
		}
	}
	if (wash || requested_dirt != dirt) {
		g_vWash = 0;
		dirt = requested_dirt;
		Entity ped = veh_player();
		if (!veh_valid(ped)) return;
		NativeVector3 pos;
		veh_coords(ped, &pos);
		Entity car = veh_current(ped);
		if (!veh_resolve(&car)) {
			hook_sound(0xc9206cac);
			return;
		}
		if (wash) {
			nat2(NATIVE_0x64F3F1110638A77E, car.slot[0], car.slot[1]);
			dirt = g_vDirt = 0;
			++g_rev;
		} else if (requested_dirt >= 0) {
			nat3(NATIVE_0x116EA2F58A73CB9F, car.slot[0], car.slot[1], nat_float((float)requested_dirt * 0.01f));
		}
		hook_sound(0x45021b6f);
	}
}

static uint8_t* veh_item_registry(uint32_t* count, uint32_t** offsets)
{
	uint8_t* registry = *(uint8_t**)(uintptr_t)GAME_VEHICLE_ITEM_REGISTRY;
	uint8_t* base = *(uint8_t**)(uintptr_t)GAME_RESOURCE_BASE;
	if (!registry || !base) return 0;
	*count = *(uint32_t*)(registry + 0x14);
	*offsets = *(uint32_t**)(registry + 0x18);
	return *offsets && *count && *count < 200000 ? base : 0;
}
static int veh_paint_index(uint8_t* item)
{
	uint8_t** refs = *(uint8_t***)(item + 0x30);
	if (!refs) return 0;
	uint8_t* ref = refs[item[0x70]];
	if (!ref) return 0;
	uint8_t* value = *(uint8_t**)(ref + 0x10);
	if (!value) return 0;
	uintptr_t vt = *(uintptr_t*)value;
	return vt == GAME_VEHICLE_PAINT_REF_A || vt == GAME_VEHICLE_PAINT_REF_B ? *(int*)(value + 0x10) : 0;
}
static int veh_item_category(uint8_t* item, uint32_t category)
{
	if (*(uintptr_t*)item != GAME_VEHICLE_ITEM_VTABLE || item[0x19] != 1) return 0;
	uint8_t* cat = *(uint8_t**)(item + 0x10);
	return (cat ? *(uint32_t*)(cat + 0xc) : 0) == category;
}
static uint32_t veh_paint_token(uint32_t category, int paint)
{
	uint32_t n, *offsets;
	uint8_t* base = veh_item_registry(&n, &offsets);
	if (!base) return 0;
	for (uint32_t i = 0; i < n; ++i) {
		if (!offsets[i]) continue;
		uint8_t* item = base + offsets[i];
		if (veh_item_category(item, category) && veh_paint_index(item) == paint) return *(uint32_t*)(item + 0x1c);
	}
	return 0;
}

// inlined into script_hook @ 0x345f-0x421b, cold blocks 0x36af, 0x3fcd, 0x40c1
static void veh_item_tick(void)
{
	static uint32_t txt;
	if (!(txt++ & 127)) {
		if (!(nat2(NATIVE_0xDBAB40D05DCF1C47, 0x990cafbc, 0) & 1)) nat2(NATIVE_0x0AEFBBF666EBA88C, 0x990cafbc, 0);
	}
	if (g_rgbReq) {
		g_rgbReq = 0;
		uint32_t n, *offsets, best = UINT32_MAX, selected = 0;
		uint8_t* base = veh_item_registry(&n, &offsets);
		int zone = g_rgbZone;
		if (base)
			for (uint32_t i = 0; i < n; ++i) {
				if (!offsets[i]) continue;
				uint8_t* item = base + offsets[i];
				if (!veh_item_category(item, kPaintCat[zone ? zone - 1 : 0])) continue;
				int paint = veh_paint_index(item);
				if (!paint) continue;
				uint32_t classification;
				uint32_t rgb = vc_paint_rgb(paint, &classification);
				int b = (int)(rgb & 255) - g_rgbB;
				int g = (int)((rgb >> 8) & 255) - g_rgbG;
				int r = (int)(rgb >> 16) - g_rgbR;
				uint32_t score = 3 * b * b + 4 * g * g + 2 * r * r;
				if (score < best) {
					best = score;
					selected = *(uint32_t*)(item + 0x1c);
				}
			}
		g_vcReq = selected;
		if (!selected)
			hook_sound(0xc9206cac);
		else
			g_vcCat = -2 - zone;
	}
	uint32_t request = g_vcReq;
	int scan = g_vcScan;
	if (!request && !scan) return;
	g_vcReq = 0;
	Entity ped = veh_player();
	if (!veh_valid(ped)) return;
	NativeVector3 pos;
	veh_coords(ped, &pos);
	Entity car = veh_current(ped);
	intptr_t entity = veh_resolve(&car);
	intptr_t data =
	    entity ? ((intptr_t (*)(uint32_t))(uintptr_t)GAME_VEHICLE_DATA_LOOKUP)(*(uint32_t*)(entity + 0x9c)) : 0;
	if (scan) {
		g_vcScan = 0;
		if (scan == 2)
			g_vcRowN = 0;
		else
			g_vcN = 0;
		if (data) {
			if (scan == 2)
				vc_rows(entity, data);
			else
				vc_fill(entity, data);
		}
		++g_rev;
		return;
	}
	if (!data) {
		hook_sound(0xc9206cac);
		return;
	}
	if (g_vcCat < -1) {
		intptr_t* definition = vc_item_def(request);
		int paint = definition ? veh_paint_index((uint8_t*)definition) : 0;
		int first = g_vcCat == -2 ? 0 : -3 - g_vcCat;
		int last = g_vcCat == -2 ? 2 : first;
		veh_native_token(NATIVE_0xF8D9720AB9633C40, car, request);
		for (int i = first; i <= last && paint; ++i) {
			if (i != first) {
				uint32_t token = veh_paint_token(kPaintCat[i], paint);
				if (token) veh_native_token(NATIVE_0xF8D9720AB9633C40, car, token);
			}
			uint32_t token = veh_paint_token(kPaintLayers[i], paint);
			if (token) veh_native_token(NATIVE_0xF8D9720AB9633C40, car, token);
		}
	} else if (g_vcCat == -1) {
		veh_native_token(NATIVE_0x6641A3E95C5A9BCF, car, request);
	} else {
		uint32_t old = 0, n = *(uint32_t*)(data + 0x304);
		uint8_t** items = *(uint8_t***)(data + 0x308);
		if (items && n && n < 1024)
			for (uint32_t i = 0; i < n; ++i) {
				uint8_t* item = items[i];
				if (!item) continue;
				uint8_t* cat = *(uint8_t**)(item + 0x10);
				if ((cat ? *(uint32_t*)(cat + 0xc) : 0) == kVehCat[g_vcCat].hash) old = *(uint32_t*)(item + 0x1c);
			}
		if (old == request) {
			sound(3);
			return;
		}
		if (old) veh_native_token(NATIVE_0xBAF45734DD937C4E, car, old);
		if (request) veh_native_token(NATIVE_0xF8D9720AB9633C40, car, request);
	}
	hook_sound(0x45021b6f);
}

/* Spawner diagnostics: one help-text line with the stage reached, so a failing spawn can be reported precisely. */
static char s_spawnMsg[192];
static void sp_str(char** p, const char* s)
{
	while (*s) *(*p)++ = *s++;
}
static void sp_hex(char** p, uint64_t v)
{
	char tmp[16];
	int n = 0;
	do {
		tmp[n++] = "0123456789abcdef"[v & 15];
		v >>= 4;
	} while (v && n < 16);
	while (n) *(*p)++ = tmp[--n];
}
static void sp_dec(char** p, int64_t v)
{
	char tmp[24];
	int n = 0;
	if (v < 0) {
		*(*p)++ = '-';
		v = -v;
	}
	do {
		tmp[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v && n < 20);
	while (n) *(*p)++ = tmp[--n];
}
static void sp_show(char* end)
{
	*end = 0;
	uintptr_t hud = hud_if_ready();
	if (hud) ((void (*)(uintptr_t, const char*))(uintptr_t)GAME_HELP_TEXT)(hud, s_spawnMsg);
}

// inlined into script_hook @ 0x247f and 0x2b2f (no symbol in the original)
static inline __attribute__((always_inline)) void veh_retire_last(Entity ped)
{
	Entity last = {{g_vsLast[0], g_vsLast[1]}};
	intptr_t old = veh_resolve(&last);
	Entity current = veh_current(ped);
	char* q = s_spawnMsg;
	if (!old) {
		sp_str(&q, "Delete: no spawned vehicle known (handle 0x");
		sp_hex(&q, last.slot[0]);
		sp_str(&q, ")");
	} else if (*(uint8_t*)(old + 0x30) != 2) {
		sp_str(&q, "Delete: handle is not a vehicle, type ");
		sp_dec(&q, *(uint8_t*)(old + 0x30));
	} else if (veh_resolve(&current) == old) {
		g_vsOld[0] = last.slot[0];
		g_vsOld[1] = last.slot[1];
		sp_str(&q, "Delete: you are inside it - it is removed when you get out");
	} else {
		((void (*)(intptr_t))(uintptr_t)GAME_ENTITY_DELETE)(old);
		sp_str(&q, "Delete: vehicle removed");
	}
	sp_show(q);
	g_vsLast[0] = g_vsLast[1] = 0;
}

// inlined into script_hook @ 0x2365-0x345f, 0x3ca2-0x3eb9
static void veh_spawn_tick(void)
{
	static struct {
		int phase, no_seat;
		uint64_t model;
		int timer;
		float x, y, distance;
		uint8_t occupied[512];
	} state;
	if (g_vsDelete) {
		g_vsDelete = 0;
		Entity ped = veh_player();
		if (veh_valid(ped)) {
			NativeVector3 pos;
			veh_coords(ped, &pos);
			veh_retire_last(ped);
			hook_sound(0x45021b6f);
		}
	}
	if ((g_vsOld[0] || g_vsOld[1]) && (uint32_t)g_frame % 30 == 0) {
		Entity ped = veh_player();
		if (veh_valid(ped)) {
			NativeVector3 pos;
			veh_coords(ped, &pos);
			Entity old_handle = {{g_vsOld[0], g_vsOld[1]}};
			intptr_t old = veh_resolve(&old_handle);
			Entity current = veh_current(ped);
			if (!old || *(uint8_t*)(old + 0x30) != 2) {
				g_vsOld[0] = g_vsOld[1] = 0;
			} else if (veh_resolve(&current) != old) {
				if (*(uint8_t*)(old + 0x30) == 2) ((void (*)(intptr_t))(uintptr_t)GAME_ENTITY_DELETE)(old);
				g_vsOld[0] = g_vsOld[1] = 0;
			}
		}
	}
	if (!state.phase) {
		/* g_vsReq is written by the loader, never by the menu, so read it
		   through a volatile pointer or LTO folds it to its zero initialiser. */
		volatile uint64_t* request = &g_vsReq;
		uint64_t model = *request;
		state.no_seat = 0;
		state.distance = (float)g_vsDist;
		if ((uint32_t)g_vsIdx < 327) {
			const VehicleRow* row = &kVeh[g_vsIdx];
			model = (uint64_t)row->u_00 | ((uint64_t)row->u_04 << 32);
			uint8_t flags = (uint8_t)(row->u_0c >> 8);
			state.no_seat = flags & 1;
			if (flags & 0x16) state.distance = 14.0f;
		}
		g_vsLastIdx = g_vsIdx;
		g_vsIdx = -1;
		if (model) {
			{
				char* q = s_spawnMsg;
				sp_str(&q, "Spawn: request model 0x");
				sp_hex(&q, model);
				sp_str(&q, " idx ");
				sp_dec(&q, g_vsLastIdx);
				sp_show(q);
			}
			*request = 0;
			state.model = model;
			state.timer = 0;
			state.phase = 1;
			nat2(NATIVE_REQUEST_MODEL, model, 0);
		}
		return;
	}
	uint8_t* pool = *(uint8_t**)(uintptr_t)GAME_VEHICLE_POOL;
	uint8_t* player = *(uint8_t**)(uintptr_t)GAME_LOCAL_PED_POINTER;
	static int dbg_status, dbg_ret, dbg_stage;
	dbg_stage = pool ? (player ? 3 : 2) : 1; /* 1 no pool, 2 no player, 3 ok so far */
	Entity ped = {{0, 0}};
	if (pool && player) {
		ped = veh_player();
		if (veh_valid(ped)) {
			NativeVector3 pos;
			veh_coords(ped, &pos);
			uint32_t count = *(uint32_t*)(pool + 0xc);
			uint32_t* flags = *(uint32_t**)(pool + 0x20);
			if (count <= 4096 && flags) {
				if (state.phase == 1) {
					uint8_t request[0x200] __attribute__((aligned(32))) = {0}, result[0x100] __attribute__((aligned(32))) = {0}; /* callee reads up to +0xac of request and 0x60 of result */
					float dx = *(float*)(player + 0x50), dy = *(float*)(player + 0x54);
					state.x = pos.x + dx * state.distance;
					state.y = pos.y + dy * state.distance;
					*(uint64_t*)(request + 0) = state.model;
					*(uint32_t*)(request + 0x1c) = UINT32_MAX;
					*(float*)(request + 0x20) = state.x;
					*(float*)(request + 0x24) = state.y;
					*(float*)(request + 0x28) = pos.z - 0.9f;
					float ax = __builtin_fabsf(dx), ay = __builtin_fabsf(dy);
					float hi = ax > ay ? ax : ay, lo = ax < ay ? ax : ay, angle = 0;
					if (hi != 0) {
						float t = lo / hi, t2 = t * t;
						angle = t * (((((t2 * -0.0117212f + 0.05265332f) * t2 - 0.11643287f) * t2 + 0.19354346f) * t2 -
						              0.33262348f) *
						                 t2 +
						             0.99997723f);
						if (ay < ax) angle = 1.5707964f - angle;
						if (dy < 0) angle = 3.1415927f - angle;
						if (dx > 0) angle = -angle;
					}
					*(float*)(request + 0x30) = angle;
					request[0x3a] = 1;
					request[0x45] = 1;
					*(float*)(request + 0x54) = 3.0f;
					memset(state.occupied, 0, sizeof state.occupied);
					if (g_vsReplace) veh_retire_last(ped);
					for (uint32_t i = 0; i < count; ++i)
						if ((flags[i] & 0x1ffff) == 0x1ffff) state.occupied[i >> 3] |= (uint8_t)(1u << (i & 7));
					int status = 0;
					int ret =
					    ((int (*)(void*, void*, int*))(uintptr_t)GAME_VEHICLE_CREATE_REQUEST)(request, result, &status);
					dbg_status = status;
					dbg_ret = ret;
					dbg_stage = 4;
					if (status == 5 && ret != -1) {
						state.phase = 2;
						state.timer = 0;
						return;
					}
					if (status == 1 && ++state.timer < 300) return;
				} else {
					uint8_t* vehicle = *(uint8_t**)pool;
					uint32_t stride = *(uint32_t*)(pool + 8);
					for (uint32_t i = 0; i < count; ++i, vehicle += stride) {
						if ((flags[i] & 0x1ffff) != 0x1ffff || (state.occupied[i >> 3] & (1u << (i & 7)))) continue;
						uint8_t* info = *(uint8_t**)(vehicle + 0x20);
						if (!info || *(uint64_t*)(info + 0x60) != state.model) continue;
						((void (*)(void*, uint64_t*, int))(uintptr_t)GAME_HANDLE_FROM_ENTITY)(vehicle, g_vsLast, 2);
						if (!g_vsInside || state.no_seat)
							sound(3);
						else
							warp_seat(state.x, state.y, ped.slot, (intptr_t)vehicle, -1);
						{
							char* q = s_spawnMsg;
							sp_str(&q, "Spawn ok (handle ");
							sp_hex(&q, g_vsLast[0]);
							sp_str(&q, ")");
							sp_show(q);
						}
						nat2(NATIVE_0xD742B065B5269106, state.model, 0);
						state.phase = 0;
						return;
					}
					if (++state.timer < 600) return;
				}
			}
		}
	}
	{
		char* q = s_spawnMsg;
		sp_str(&q, "Spawn failed: phase ");
		sp_dec(&q, state.phase);
		sp_str(&q, " stage ");
		sp_dec(&q, dbg_stage);
		sp_str(&q, " status ");
		sp_dec(&q, dbg_status);
		sp_str(&q, " ret ");
		sp_dec(&q, dbg_ret);
		sp_str(&q, " timer ");
		sp_dec(&q, state.timer);
		sp_show(q);
	}
	if (state.model) nat2(NATIVE_0xD742B065B5269106, state.model, 0);
	state.phase = 0;
	hook_sound(0xc9206cac);
}

/* Stepwise spawn test (Vehicle > Spawn test).  Each button runs ONE stage of the spawn, so when the game
   crashes the stage is known.  The message is shown before and after the risky call. */
static uint64_t s_stepModel;
static void step_msg(const char* a, uint64_t v, const char* b, int64_t n)
{
	char* q = s_spawnMsg;
	sp_str(&q, a);
	sp_hex(&q, v);
	sp_str(&q, b);
	sp_dec(&q, n);
	sp_show(q);
}

static void veh_step_tick(void)
{
	int step = g_vsStep;
	if (!step) return;
	g_vsStep = 0;
	if (step == 1) {
		int idx = g_vsLastIdx >= 0 && g_vsLastIdx < 327 ? g_vsLastIdx : 0;
		const VehicleRow* row = &kVeh[idx];
		s_stepModel = (uint64_t)row->u_00 | ((uint64_t)row->u_04 << 32);
		step_msg("Step 1: REQUEST_MODEL 0x", s_stepModel, " idx ", idx);
		nat2(NATIVE_REQUEST_MODEL, s_stepModel, 0);
		step_msg("Step 1 ok: model requested 0x", s_stepModel, " idx ", idx);
	} else if (step == 2) {
		if (!s_stepModel) {
			step_msg("Step 2: do step 1 first", 0, " ", 0);
			return;
		}
		uint64_t loaded = nat1(NATIVE_HAS_MODEL_LOADED, s_stepModel);
		step_msg("Step 2: HAS_MODEL_LOADED = ", loaded & 0xff, " model idx ", g_vsLastIdx);
	} else if (step == 3) {
		uint8_t* pool = *(uint8_t**)(uintptr_t)GAME_VEHICLE_POOL;
		uint8_t* player = *(uint8_t**)(uintptr_t)GAME_LOCAL_PED_POINTER;
		Entity ped = veh_player();
		if (!s_stepModel || !pool || !player || !veh_valid(ped)) {
			step_msg("Step 3: not ready (model/pool/player/ped) ", (!!s_stepModel) | (!!pool << 1) | (!!player << 2) | (veh_valid(ped) << 3), " ", 0);
			return;
		}
		NativeVector3 pos;
		veh_coords(ped, &pos);
		float dx = *(float*)(player + 0x50), dy = *(float*)(player + 0x54);
		uint8_t request[0x200] __attribute__((aligned(32))) = {0}, result[0x100] __attribute__((aligned(32))) = {0}; /* callee reads up to +0xac of request and 0x60 of result */
		*(uint64_t*)(request + 0) = s_stepModel;
		*(uint32_t*)(request + 0x1c) = UINT32_MAX;
		*(float*)(request + 0x20) = pos.x + dx * 6.0f;
		*(float*)(request + 0x24) = pos.y + dy * 6.0f;
		*(float*)(request + 0x28) = pos.z - 0.9f;
		request[0x3a] = 1;
		request[0x45] = 1;
		*(float*)(request + 0x54) = 3.0f;
		step_msg("Step 3: calling create request, model 0x", s_stepModel, " pool ", (int64_t)(*(uint32_t*)(pool + 0xc)));
		int status = 0;
		int ret = ((int (*)(void*, void*, int*))(uintptr_t)GAME_VEHICLE_CREATE_REQUEST)(request, result, &status);
		step_msg("Step 3 ok: status ", (uint64_t)(uint32_t)status, " ret ", ret);
	} else if (step == 4) {
		if (s_stepModel) nat2(NATIVE_0xD742B065B5269106, s_stepModel, 0);
		step_msg("Step 4: model released 0x", s_stepModel, " ", 0);
		s_stepModel = 0;
	}
}
