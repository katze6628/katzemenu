/* Katze Menu: settings, favourites and research dumps. Included by hooks.c after hook_vehicle.inc (it uses
 * veh_player/veh_current/veh_resolve and hud_if_ready). Runs on the script thread only.
 *
 * Files (in /data/katze, or else /download0/katze or /temp0/katze: the first the game process can write):
 *   settings.txt    key=value per line (KZ_SETTINGS below)
 *   favourites.txt  "v <kVeh index>", "p <kPlaces index>" or "s <kSecrets index>" per line
 *   catalog.bin     item catalogue dump (KZ_REQ_DUMP_CAT), for working out outfit names/IDs
 *   vehicle_N.bin   current vehicle object (KZ_REQ_DUMP_VEH), for the tracker / Pay'n'Spray research
 * The loader resolves the libkernel file functions into the control block (io_magic); without them nothing
 * here touches a file. */
#include "katze.h"

/* The menu runs inside the game process, which is sandboxed: /data may not be reachable from there. The first
   folder in which a file can be created (or an existing file is found) is used from then on; g_kzDirText shows it
   on the Katze page. */
static const char* const KZ_DIRS[] = {"/data/katze", "/download0/katze", "/temp0/katze"};
#define KZ_NDIRS ((int)(sizeof(KZ_DIRS) / sizeof(KZ_DIRS[0])))
static int s_kzDir = -1;           /* index into KZ_DIRS once a folder worked */
static int s_kzMkErr[KZ_NDIRS];    /* last sceKernelMkdir result per folder (0 = made, else error code) */
static int s_kzOpenErr[KZ_NDIRS];  /* last sceKernelOpen error per folder */
#define KZ_O_RDONLY 0x0
#define KZ_O_WRONLY 0x1
#define KZ_O_CREAT 0x200
#define KZ_O_TRUNC 0x400

/* ---- file I/O through the loader-resolved libkernel functions ---- */
static bool kz_io(void)
{
	return g_args && g_args->io_magic == KATZE_IO_MAGIC && g_args->fn_open && g_args->fn_read &&
	       g_args->fn_write && g_args->fn_close && g_args->fn_mkdir;
}

static int kz_open(const char* path, int flags, int mode)
{
	return ((int (*)(const char*, int, int))g_args->fn_open)(path, flags, mode);
}

static int64_t kz_read(int fd, void* buf, uint64_t len)
{
	return ((int64_t (*)(int, void*, uint64_t))g_args->fn_read)(fd, buf, len);
}

static int64_t kz_write(int fd, const void* buf, uint64_t len)
{
	return ((int64_t (*)(int, const void*, uint64_t))g_args->fn_write)(fd, buf, len);
}

static void kz_close(int fd)
{
	((int (*)(int))g_args->fn_close)(fd);
}

static int kz_mkdir(const char* dir)
{
	return ((int (*)(const char*, int))g_args->fn_mkdir)(dir, 0755); /* an error when it exists is fine */
}

/* dir + "/" + name into out (64 bytes) */
static const char* kz_join(char* out, const char* dir, const char* name)
{
	int n = 0;
	while (*dir && n < 40) out[n++] = *dir++;
	out[n++] = '/';
	while (*name && n < 63) out[n++] = *name++;
	out[n] = 0;
	return out;
}

static void kz_use_dir(int i)
{
	s_kzDir = i;
	int n = 0;
	for (const char* d = KZ_DIRS[i]; *d && n < (int)sizeof(g_kzDirText) - 1; ++d) g_kzDirText[n++] = *d;
	g_kzDirText[n] = 0;
	++g_rev;
}

/* Writes in pieces; returns false when a write fails or comes up short. */
static bool kz_write_all(int fd, const void* buf, uint64_t len)
{
	const uint8_t* p = (const uint8_t*)buf;
	while (len) {
		uint64_t n = len > 0x10000 ? 0x10000 : len;
		int64_t w = kz_write(fd, p, n);
		if (w <= 0) return false;
		p += w;
		len -= (uint64_t)w;
	}
	return true;
}

/* Creates (truncates) name in the folder in use, or in the first folder that allows it. */
static int kz_create(const char* name)
{
	char path[64];
	for (int i = s_kzDir >= 0 ? s_kzDir : 0; i < KZ_NDIRS; ++i) {
		s_kzMkErr[i] = kz_mkdir(KZ_DIRS[i]);
		int fd = kz_open(kz_join(path, KZ_DIRS[i], name), KZ_O_WRONLY | KZ_O_CREAT | KZ_O_TRUNC, 0644);
		if (fd >= 0) {
			if (s_kzDir != i) kz_use_dir(i);
			return fd;
		}
		s_kzOpenErr[i] = fd;
		if (s_kzDir >= 0) break; /* the folder that worked before fails now: report, do not move */
	}
	return -1;
}

/* Reads up to max-1 bytes of name and terminates; returns the length, or -1 when no folder has the file. */
static int kz_read_text(const char* name, char* buf, int max)
{
	char path[64];
	int fd = -1;
	for (int i = s_kzDir >= 0 ? s_kzDir : 0; i < KZ_NDIRS && fd < 0; ++i) {
		fd = kz_open(kz_join(path, KZ_DIRS[i], name), KZ_O_RDONLY, 0);
		if (fd >= 0 && s_kzDir != i) kz_use_dir(i);
		if (s_kzDir >= 0) break;
	}
	if (fd < 0) return -1;
	int len = 0;
	while (len < max - 1) {
		int64_t r = kz_read(fd, buf + len, (uint64_t)(max - 1 - len));
		if (r <= 0) break;
		len += (int)r;
	}
	kz_close(fd);
	buf[len] = 0;
	return len;
}

/* ---- tiny text helpers (no libc in the menu) ---- */
static char* kz_str(char* p, const char* s)
{
	while (*s) *p++ = *s++;
	return p;
}

static char* kz_int(char* p, int64_t v)
{
	char tmp[24];
	int n = 0;
	uint64_t u = v < 0 ? (uint64_t)(-v) : (uint64_t)v;
	if (v < 0) *p++ = '-';
	do {
		tmp[n++] = (char)('0' + u % 10);
		u /= 10;
	} while (u && n < 20);
	while (n) *p++ = tmp[--n];
	return p;
}

static char* kz_hex(char* p, uint32_t v)
{
	for (int shift = 28; shift >= 0; shift -= 4) *p++ = "0123456789abcdef"[(v >> shift) & 15];
	return p;
}

/* "<what>: cannot create a file. data: open 80020002 mkdir 80020002, ..." (the codes of every folder tried) */
static void kz_fail(char* msg, const char* what)
{
	char* p = kz_str(msg, what);
	p = kz_str(p, ": cannot create a file.");
	for (int i = 0; i < KZ_NDIRS; ++i) {
		const char* d = KZ_DIRS[i] + 1; /* "data/katze" -> "data" */
		*p++ = ' ';
		while (*d && *d != '/') *p++ = *d++;
		p = kz_str(p, ": open ");
		p = kz_hex(p, (uint32_t)s_kzOpenErr[i]);
		p = kz_str(p, " mkdir ");
		p = kz_hex(p, (uint32_t)s_kzMkErr[i]);
	}
	*p = 0;
}

static bool kz_key_eq(const char* a, int alen, const char* b)
{
	int i = 0;
	for (; i < alen && b[i]; ++i)
		if (a[i] != b[i]) return false;
	return i == alen && !b[i];
}

/* Parses an optionally negative decimal at *p; returns false when there is no digit. */
static bool kz_parse_int(const char** p, int32_t* out)
{
	const char* s = *p;
	while (*s == ' ' || *s == '\t') ++s;
	bool neg = *s == '-';
	if (neg) ++s;
	if (*s < '0' || *s > '9') return false;
	int64_t v = 0;
	while (*s >= '0' && *s <= '9' && v < 100000000) v = v * 10 + (*s++ - '0');
	*out = (int32_t)(neg ? -v : v);
	*p = s;
	return true;
}

static void kz_say(const char* msg)
{
	uintptr_t hud = hud_if_ready();
	if (hud) ((void (*)(uintptr_t, const char*))(uintptr_t)GAME_HELP_TEXT)(hud, msg);
}

/* ---- settings ---- */
typedef struct KzSetting {
	const char* key;
	int32_t* value;
	int32_t min, max;
} KzSetting;

static const KzSetting KZ_SETTINGS[] = {
	{"vis_no_vignette", &g_visVignette, 0, 1},
	{"vis_no_dark_edges", &g_visDarkEdges, 0, 1},
	{"vis_no_depth_of_field", &g_visDof, 0, 1},
	{"vis_no_lens_flare", &g_visLensFlare, 0, 1},
	{"esp_on", &g_espOn, 0, 1},
	{"esp_lines", &g_espLines, 0, 1},
	{"esp_box", &g_espBox, 0, 1},
	{"esp_skeleton", &g_espBones, 0, 1},
	{"esp_head", &g_espHead, 0, 1},
	{"esp_colour_line", &g_espColLine, 0, 8},
	{"esp_colour_box", &g_espColBox, 0, 8},
	{"esp_colour_skeleton", &g_espColBone, 0, 8},
	{"esp_thickness", &g_espPx, 1, 6},
	{"esp_animals", &g_espAnimals, 0, 1},
	{"esp_dead", &g_espDead, 0, 1},
	{"esp_on_screen_only", &g_espVisible, 0, 1},
	{"esp_max_distance", &g_espDist, 10, 500},
	{"esp_anchor", &g_espAnchor, 0, 1},
	{"esp_lag_frames", &g_espLead, 0, 30},
	{"vehicle_spawn_inside", &g_vsInside, 0, 1},
	{"vehicle_replace_previous", &g_vsReplace, 0, 1},
	{"vehicle_god_mode", &g_vGod, 0, 1},
	{"vehicle_bulletproof_tyres", &g_vTyres, 0, 1},
	{"wanted_never", &g_wlNever, 0, 1},
	{"player_god_mode", &g_slGod, 0, 1},
	{"player_infinite_stamina", &g_slStamina, 0, 1},
	{"time_sync_console_clock", &g_tmSync, 0, 1},
	{"font_header", &g_font[0], 0, 23},
	{"font_footer", &g_font[1], 0, 23},
	{"font_options", &g_font[2], 0, 23},
	{"autosave_on_close", &g_kzAutosave, 0, 1},
};
#define KZ_NSETTINGS ((int)(sizeof(KZ_SETTINGS) / sizeof(KZ_SETTINGS[0])))

static int32_t s_kzSaved[KZ_NSETTINGS]; /* values as last saved or loaded, for the autosave check */

static void kz_snapshot(void)
{
	for (int i = 0; i < KZ_NSETTINGS; ++i) s_kzSaved[i] = *KZ_SETTINGS[i].value;
}

static bool kz_settings_changed(void)
{
	for (int i = 0; i < KZ_NSETTINGS; ++i)
		if (s_kzSaved[i] != *KZ_SETTINGS[i].value) return true;
	return false;
}

static bool kz_settings_save(void)
{
	static char buf[2048];
	char* p = kz_str(buf, "# Katze Menu settings (" KATZE_VERSION "). One key=value per line.\n");
	for (int i = 0; i < KZ_NSETTINGS; ++i) {
		p = kz_str(p, KZ_SETTINGS[i].key);
		*p++ = '=';
		p = kz_int(p, *KZ_SETTINGS[i].value);
		*p++ = '\n';
	}
	int fd = kz_create("settings.txt");
	if (fd < 0) return false;
	bool ok = kz_write_all(fd, buf, (uint64_t)(p - buf));
	kz_close(fd);
	if (ok) kz_snapshot();
	return ok;
}

/* Returns the number of values applied, or -1 when there is no settings file. */
static int kz_settings_load(void)
{
	static char buf[4096];
	if (kz_read_text("settings.txt", buf, sizeof(buf)) < 0) {
		kz_snapshot(); /* no file yet: the defaults count as saved, autosave writes the first change */
		return -1;
	}
	int applied = 0;
	for (const char* line = buf; *line;) {
		const char* end = line;
		while (*end && *end != '\n') ++end;
		const char* eq = line;
		while (eq < end && *eq != '=') ++eq;
		if (*line != '#' && eq < end) {
			const char* v = eq + 1;
			int32_t value;
			if (kz_parse_int(&v, &value))
				for (int i = 0; i < KZ_NSETTINGS; ++i)
					if (kz_key_eq(line, (int)(eq - line), KZ_SETTINGS[i].key)) {
						if (value >= KZ_SETTINGS[i].min && value <= KZ_SETTINGS[i].max) {
							*KZ_SETTINGS[i].value = value;
							++applied;
						}
						break;
					}
		}
		line = *end ? end + 1 : end;
	}
	kz_snapshot();
	++g_rev; /* redraw the rows with the loaded values */
	return applied;
}

/* ---- favourites ---- */
static bool kz_fav_save(void)
{
	static char buf[KZ_FAV_MAX * 10 + 64];
	char* p = kz_str(buf, "# Katze Menu favourites: v = vehicle, p = place, s = secret\n");
	int n = g_kzFavN;
	for (int i = 0; i < n; ++i) {
		*p++ = g_kzFav[i].kind == KZ_FAV_VEHICLE ? 'v' : g_kzFav[i].kind == KZ_FAV_PLACE ? 'p' : 's';
		*p++ = ' ';
		p = kz_int(p, g_kzFav[i].index);
		*p++ = '\n';
	}
	int fd = kz_create("favourites.txt");
	if (fd < 0) return false;
	bool ok = kz_write_all(fd, buf, (uint64_t)(p - buf));
	kz_close(fd);
	return ok;
}

static void kz_fav_load(void)
{
	static char buf[KZ_FAV_MAX * 16 + 256];
	if (kz_read_text("favourites.txt", buf, sizeof(buf)) < 0) return;
	int n = 0;
	for (const char* line = buf; *line && n < KZ_FAV_MAX;) {
		const char* end = line;
		while (*end && *end != '\n') ++end;
		int kind = *line == 'v' ? KZ_FAV_VEHICLE : *line == 'p' ? KZ_FAV_PLACE : *line == 's' ? KZ_FAV_SECRET : 0;
		const char* v = line + 1;
		int32_t index;
		int limit = kind == KZ_FAV_VEHICLE ? 327 : kind == KZ_FAV_PLACE ? 1550 : 566; /* kVeh, kPlaces, kSecrets */
		if (kind && kz_parse_int(&v, &index) && index >= 0 && index < limit) {
			bool dup = false;
			for (int i = 0; i < n; ++i) dup |= g_kzFav[i].kind == kind && g_kzFav[i].index == index;
			if (!dup) g_kzFav[n++] = (KatzeFav){(uint8_t)kind, 0, (uint16_t)index};
		}
		line = *end ? end + 1 : end;
	}
	g_kzFavN = n;
	++g_rev;
}

/* ---- research dumps ---- */
/* A pointer the game could own: canonical user space, above the low guard area. */
static bool kz_ptr_ok(uintptr_t p)
{
	return p >= 0x100000 && p < UINT64_C(0x800000000000) && !(p & 7);
}

/* Item catalogue: [game_base + 0xDCF0030] -> catalogue; +0x30 offer-set table (0x28-byte rows sorted by id),
 * +0x38 u16 count; row +0x18 item pointer, +0x20 u16 item count (from GET_SHOP_OFFER_DATA / engine 0xF7E820).
 * The item layout is not known yet, so each set's items are dumped raw (KZ_CAT_ITEM_BYTES per item). */
#define KZ_CAT_GLOBAL 0xDCF0030u
#define KZ_CAT_ITEM_BYTES 0x80u
static bool kz_dump_catalogue(char* msg)
{
	uintptr_t cat = *(volatile uintptr_t*)(g_args->game_base + KZ_CAT_GLOBAL);
	if (!kz_ptr_ok(cat)) {
		kz_str(msg, "Catalogue: not loaded yet - open a shop once and try again")[0] = 0;
		return false;
	}
	uintptr_t sets = *(volatile uintptr_t*)(cat + 0x30);
	uint32_t count = *(volatile uint16_t*)(cat + 0x38);
	if (!kz_ptr_ok(sets) || !count) {
		kz_str(msg, "Catalogue: no offer sets")[0] = 0;
		return false;
	}
	int fd = kz_create("catalog.bin");
	if (fd < 0) {
		kz_fail(msg, "Catalogue");
		return false;
	}
	/* header: magic, game address of the catalogue, set count, bytes per item, then the catalogue head (0x80),
	   the set table (count * 0x28), and per set: u32 set index, u32 item count, u64 item pointer, raw items */
	struct {
		char magic[8];
		uint64_t cat, sets;
		uint32_t count, item_bytes;
	} head = {{'K', 'Z', 'C', 'A', 'T', '1', 0, 0}, cat, sets, count, KZ_CAT_ITEM_BYTES};
	bool ok = kz_write_all(fd, &head, sizeof(head)) && kz_write_all(fd, (const void*)cat, 0x80) &&
	          kz_write_all(fd, (const void*)sets, (uint64_t)count * 0x28);
	uint32_t dumped = 0;
	for (uint32_t i = 0; ok && i < count; ++i) {
		const uint8_t* row = (const uint8_t*)sets + (uint64_t)i * 0x28;
		struct {
			uint32_t index, items;
			uint64_t ptr;
		} set = {i, *(const uint16_t*)(row + 0x20), *(const uint64_t*)(row + 0x18)};
		if (!kz_ptr_ok(set.ptr) || set.items > 4096) set.items = 0;
		ok = kz_write_all(fd, &set, sizeof(set));
		if (ok && set.items) {
			ok = kz_write_all(fd, (const void*)(uintptr_t)set.ptr, (uint64_t)set.items * KZ_CAT_ITEM_BYTES);
			++dumped;
		}
	}
	kz_close(fd);
	char* p = kz_str(msg, ok ? "Catalogue saved: " : "Catalogue: write failed after ");
	p = kz_int(p, dumped);
	p = kz_str(p, " of ");
	p = kz_int(p, count);
	p = kz_str(p, " sets -> ");
	*kz_str(p, KZ_DIRS[s_kzDir]) = 0;
	return ok;
}

#define KZ_VEH_BYTES 0x2000u
static bool kz_dump_vehicle(char* msg)
{
	static int32_t number;
	Entity ped = veh_player();
	Entity car = veh_current(ped);
	intptr_t obj = veh_resolve(&car);
	if (!obj) {
		kz_str(msg, "Vehicle dump: get in a vehicle first")[0] = 0;
		return false;
	}
	char name[32], path[64];
	char* p = kz_str(name, "vehicle_");
	p = kz_int(p, ++number);
	*kz_str(p, ".bin") = 0;
	int fd = kz_create(name);
	if (fd < 0) {
		kz_fail(msg, "Vehicle dump");
		return false;
	}
	kz_join(path, KZ_DIRS[s_kzDir], name);
	struct {
		char magic[8];
		uint64_t object;
		uint32_t slot0, slot1, bytes, pad;
	} head = {{'K', 'Z', 'V', 'E', 'H', '1', 0, 0}, (uint64_t)obj, car.slot[0], car.slot[1], KZ_VEH_BYTES, 0};
	bool ok = kz_write_all(fd, &head, sizeof(head)) && kz_write_all(fd, (const void*)obj, KZ_VEH_BYTES);
	kz_close(fd);
	p = kz_str(msg, ok ? "Vehicle saved: " : "Vehicle dump: write failed: ");
	*kz_str(p, path) = 0;
	return ok;
}

/* ---- experimental tracker remover ---- */
/* Fields that differ between a tracked car (3 dumps) and 3 untracked cars, the same in each group. Not proven yet:
   the cars were different models, so each test changes one field and can be undone. */
#define KZ_TRK_FLAGS 0x3ecu  /* u32: bit 0x200 set on untracked cars */
#define KZ_TRK_PTR 0x310u    /* u64 pointer (0 on untracked cars) */
#define KZ_TRK_PFLAG 0x318u  /* u32: 0x8000 with the pointer */
#define KZ_TRK_HIGH 0x1348u  /* u32: bit 31 set on the tracked car */

static struct {
	intptr_t obj; /* vehicle the backup belongs to */
	uint32_t flags, pflag, high;
} s_kzTrk;

static intptr_t kz_current_vehicle(void)
{
	Entity ped = veh_player();
	Entity car = veh_current(ped);
	return veh_resolve(&car);
}

/* "+310 114b876b00  +318 8000  +3EC 60  +1348 80000000" */
static void kz_trk_text(char* out, intptr_t obj)
{
	if (!obj) {
		kz_str(out, "not in a vehicle")[0] = 0;
		return;
	}
	char* p = kz_str(out, "+310 ");
	uint64_t ptr = *(volatile uint64_t*)(obj + KZ_TRK_PTR);
	p = kz_hex(p, (uint32_t)(ptr >> 32));
	p = kz_hex(p, (uint32_t)ptr);
	p = kz_str(p, "  +318 ");
	p = kz_hex(p, *(volatile uint32_t*)(obj + KZ_TRK_PFLAG));
	p = kz_str(p, "  +3EC ");
	p = kz_hex(p, *(volatile uint32_t*)(obj + KZ_TRK_FLAGS));
	p = kz_str(p, "  +1348 ");
	p = kz_hex(p, *(volatile uint32_t*)(obj + KZ_TRK_HIGH));
	*p = 0;
}

static void kz_tracker(int req, char* msg)
{
	intptr_t obj = kz_current_vehicle();
	if (!obj) {
		kz_str(msg, "Tracker test: get in the vehicle first")[0] = 0;
		return;
	}
	volatile uint32_t* flags = (volatile uint32_t*)(obj + KZ_TRK_FLAGS);
	volatile uint32_t* pflag = (volatile uint32_t*)(obj + KZ_TRK_PFLAG);
	volatile uint32_t* high = (volatile uint32_t*)(obj + KZ_TRK_HIGH);
	if (req == KZ_REQ_TRK_UNDO) {
		if (s_kzTrk.obj != obj) {
			kz_str(msg, "Tracker undo: nothing changed on this vehicle")[0] = 0;
			return;
		}
		*flags = s_kzTrk.flags;
		*pflag = s_kzTrk.pflag;
		*high = s_kzTrk.high;
		s_kzTrk.obj = 0;
		kz_str(msg, "Tracker undo: original values back")[0] = 0;
		return;
	}
	if (s_kzTrk.obj != obj) { /* first change on this vehicle: remember the originals */
		s_kzTrk.obj = obj;
		s_kzTrk.flags = *flags;
		s_kzTrk.pflag = *pflag;
		s_kzTrk.high = *high;
	}
	char* p;
	uint32_t before;
	switch (req) {
	case KZ_REQ_TRK_A:
		before = *flags;
		*flags = before | 0x200u;
		p = kz_str(msg, "Tracker test A: +3EC ");
		break;
	case KZ_REQ_TRK_B:
		before = *high;
		*high = before & 0x7fffffffu;
		p = kz_str(msg, "Tracker test B: +1348 ");
		break;
	default:
		before = *pflag;
		*pflag = before & ~0x8000u;
		p = kz_str(msg, "Tracker test C: +318 ");
		break;
	}
	p = kz_hex(p, before);
	p = kz_str(p, " -> ");
	p = kz_hex(p, req == KZ_REQ_TRK_A ? *flags : req == KZ_REQ_TRK_B ? *high : *pflag);
	*kz_str(p, ". Do the police still find the car?") = 0;
}

/* ---- tick ---- */
static void katze_tick(void)
{
	static bool loaded, was_open, warned;
	static char msg[256];

	/* Tracker tests and the live vehicle line need no files. */
	int treq = g_kzReq;
	if (treq >= KZ_REQ_TRK_A && treq <= KZ_REQ_TRK_UNDO) {
		g_kzReq = 0;
		kz_tracker(treq, msg);
		kz_say(msg);
	}
	if (g_open && g_page == KATZE_PAGE && !((uint32_t)g_frame % 15)) {
		char line[96];
		kz_trk_text(line, kz_current_vehicle());
		bool same = true;
		for (int i = 0; i < (int)sizeof(line); ++i) {
			if (line[i] != g_kzVehText[i]) same = false;
			if (!line[i] || !same) break;
		}
		if (!same) {
			for (int i = 0; i < (int)sizeof(line); ++i)
				if (!(g_kzVehText[i] = line[i])) break;
			++g_rev;
		}
	}

	if (!kz_io()) {
		if (g_kzReq && !warned) {
			warned = true;
			kz_say("Katze: file access missing - rebuild and send the new katzemenu.elf");
		}
		g_kzReq = 0;
		return;
	}
	if (!loaded) { /* first script tick: bring back the saved settings and favourites */
		loaded = true;
		kz_settings_load();
		kz_fav_load();
		was_open = g_open;
	}

	int req = g_kzReq;
	if (req) {
		g_kzReq = 0;
		msg[0] = 0;
		switch (req) {
		case KZ_REQ_SAVE:
			if (kz_settings_save())
				*kz_str(kz_str(msg, "Settings saved in "), KZ_DIRS[s_kzDir]) = 0;
			else
				kz_fail(msg, "Settings");
			break;
		case KZ_REQ_LOAD: {
			int n = kz_settings_load();
			char* p = n < 0 ? kz_str(msg, "Settings: no saved settings yet") : kz_str(msg, "Settings loaded: ");
			if (n >= 0) p = kz_int(p, n);
			*p = 0;
			break;
		}
		case KZ_REQ_FAV_CLEAR:
			g_kzFavN = 0;
			++g_rev;
			if (kz_fav_save())
				kz_str(msg, "Favourites cleared")[0] = 0;
			else
				kz_fail(msg, "Favourites");
			g_kzFavDirty = 0;
			break;
		case KZ_REQ_DUMP_CAT: kz_dump_catalogue(msg); break;
		case KZ_REQ_DUMP_VEH: kz_dump_vehicle(msg); break;
		default: break;
		}
		if (msg[0]) kz_say(msg);
	}

	if (g_kzFavDirty) {
		g_kzFavDirty = 0;
		bool ok = kz_fav_save();
		int m = g_kzMsg;
		g_kzMsg = 0;
		if (!ok) {
			kz_fail(msg, "Favourites");
			kz_say(msg);
		} else
			kz_say(m == 1 ? "Added to favourites" : m == 2 ? "Removed from favourites" : "Favourites saved");
	} else if (g_kzMsg == 3) {
		g_kzMsg = 0;
		kz_say("Favourites are full (64)");
	}

	bool open = g_open != 0;
	if (was_open && !open && g_kzAutosave && kz_settings_changed()) kz_settings_save();
	was_open = open;
}
