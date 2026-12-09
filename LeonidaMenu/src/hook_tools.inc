#include "runtime.h"

/* Extra tools: player health/stamina/god mode, explosion, clock speed and date, vehicle repair/engine/flip/boost. */
typedef union ToolVec {
	NativeVector3 v;
	uint64_t s[2];
} ToolVec;

static void tools_vehicle(int request, Entity ped)
{
	Entity car = veh_current(ped);
	if (!veh_resolve(&car)) {
		hook_sound(0xc9206cac);
		return;
	}
	switch (request) {
	case 37: nat2(NATIVE_SET_VEHICLE_FIXED, car.slot[0], car.slot[1]); break;
	case 38: nat5(NATIVE_SET_VEHICLE_ENGINE_ON, car.slot[0], car.slot[1], 1, 1, 0); break;
	case 39: nat5(NATIVE_SET_VEHICLE_ENGINE_ON, car.slot[0], car.slot[1], 0, 1, 1); break;
	case 40: {
		ToolVec r;
		uint64_t get[] = {car.slot[0], car.slot[1], 2};
		r.v = nat_vec3(NATIVE_GET_ENTITY_ROTATION, get, 3);
		r.v.x = 0.0f;
		r.v.y = 0.0f;
		uint64_t set[] = {car.slot[0], car.slot[1], r.s[0], r.s[1], 2, 1};
		nat_call(NATIVE_SET_ENTITY_ROTATION, set, 6);
		break;
	}
	case 41:
	case 42: {
		ToolVec v = {{0, 0, 0, 0}};
		if (request == 41) {
			uint64_t get[] = {car.slot[0], car.slot[1], 0};
			v.v = nat_vec3(NATIVE_GET_ENTITY_SPEED_VECTOR, get, 3);
			v.v.x *= 1.5f;
			v.v.y *= 1.5f;
			v.v.z *= 1.5f;
		}
		nat4(NATIVE_SET_ENTITY_VELOCITY, car.slot[0], car.slot[1], v.s[0], v.s[1]);
		break;
	}
	}
	hook_sound(0x5e1d47a4);
}

static void tools_explosion(Entity ped)
{
	uintptr_t player = *(uintptr_t*)(uintptr_t)GAME_LOCAL_PED_POINTER;
	if (!player) return;
	const float* forward = (const float*)(player + 0x50);
	float length, square = forward[0] * forward[0] + forward[1] * forward[1];
	__asm__("sqrtss %1, %0" : "=x"(length) : "x"(square));
	if (length < 0.01f) return;
	ToolVec pos;
	veh_coords(ped, &pos.v);
	pos.v.x += forward[0] / length * 5.0f;
	pos.v.y += forward[1] / length * 5.0f;
	uint64_t args[] = {ped.slot[0], ped.slot[1], pos.s[0], pos.s[1], (uint64_t)(uint32_t)g_exType,
	                   nat_float(1.0f), 1, 0, nat_float(1.0f)};
	nat_call(NATIVE_ADD_OWNED_EXPLOSION, args, 9);
	hook_sound(0x5e1d47a4);
}

static void tools_tick(void)
{
	static int god, speed = 1, base_ms;
	int request = g_toReq;
	bool every30 = (uint32_t)g_frame % 30 == 0;
	if (!request && g_slGod == god && !(god && every30) && !(g_slStamina && every30) && g_ckSpeed == speed) return;
	g_toReq = 0;
	Entity ped = veh_player();
	if (!veh_valid(ped)) return;
	if (g_slGod != god || (god && every30)) {
		bool changed = g_slGod != god;
		god = g_slGod;
		nat3(NATIVE_SET_PLAYER_INVINCIBLE, ped.slot[0], ped.slot[1], god != 0);
		nat3(NATIVE_SET_ENTITY_INVINCIBLE, ped.slot[0], ped.slot[1], god != 0);
		if (changed) hook_sound(0x5e1d47a4);
	}
	if (g_slStamina && every30) nat3(NATIVE_SET_PED_STAMINA_FULL_FRACTION, ped.slot[0], ped.slot[1], nat_float(1.0f));
	if (g_ckSpeed != speed) {
		if (!base_ms) {
			base_ms = (int)nat0(NATIVE_GET_MS_PER_GAME_MINUTE);
			if (base_ms <= 0 || base_ms > 100000) base_ms = 5000;
		}
		speed = g_ckSpeed < 1 ? 1 : g_ckSpeed;
		nat1(NATIVE_SET_MS_PER_GAME_MINUTE, (uint64_t)(uint32_t)(base_ms / speed));
	}
	switch (request) {
	case 32: {
		uint64_t max_bits = nat2(NATIVE_GET_PED_MAX_HEALTH, ped.slot[0], ped.slot[1]);
		float max = nat_as_float(max_bits);
		if (!(max > 1.0f && max < 100000.0f)) max = 200.0f;
		nat3(NATIVE_SET_ENTITY_HEALTH, ped.slot[0], ped.slot[1], nat_float(max));
		hook_sound(0x5e1d47a4);
		break;
	}
	case 33:
		nat3(NATIVE_SET_PED_STAMINA_FULL_FRACTION, ped.slot[0], ped.slot[1], nat_float(1.0f));
		hook_sound(0x5e1d47a4);
		break;
	case 34: tools_explosion(ped); break;
	case 35:
		nat0(NATIVE_RESET_MS_PER_GAME_MINUTE);
		g_ckSpeed = speed = 1;
		++g_valRev;
		hook_sound(0x5e1d47a4);
		break;
	case 36:
		nat3(NATIVE_SET_CLOCK_DATE, (uint64_t)(uint32_t)g_ckDay, (uint64_t)(uint32_t)(g_ckMonth - 1),
		     (uint64_t)(uint32_t)g_ckYear);
		hook_sound(0x5e1d47a4);
		break;
	case 37:
	case 38:
	case 39:
	case 40:
	case 41:
	case 42: tools_vehicle(request, ped); break;
	}
}
