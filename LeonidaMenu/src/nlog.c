/* Native call counter ("native logger").
 *
 * The loader redirects the game's shared lock helper (0x401050, called near the start of 6415 of the
 * 6477 native handlers) to nlog_hook().  The hook receives the helper's return address, which lies
 * inside one native handler, and counts it in a small hash table.  Nothing is written to disk and no
 * sockets are used: tools/katze_trace.py reads this table through ps5debug, resolves the addresses to
 * native names/hashes and saves the result on the PC.
 *
 * Layout (read by the PC tool):  magic 'KATZENLG', on, version, slots, pad, total, then slots[] of
 * {key = return address, count, last = pad frame of the most recent hit}.
 * The table is idle until the PC sets `on` to 1. */
#include "globals.h"
#include "types.h"

#define NLOG_SLOTS 16384u
#define NLOG_LO 0x04a0b340ull /* lowest native handler */
#define NLOG_HI 0x08fc72c0ull /* highest native handler + 0x100 */

typedef struct {
	uint64_t key;
	uint32_t count;
	uint32_t last;
} NlogSlot;

typedef struct {
	uint64_t magic;
	volatile uint32_t on;
	uint32_t version;
	uint32_t slots;
	uint32_t pad;
	volatile uint64_t total;
	NlogSlot s[NLOG_SLOTS];
} Nlog;

Nlog g_nlog __attribute__((used)) = {.magic = 0x474c4e455a54414bull /* "KATZENLG" */, .version = 1, .slots = NLOG_SLOTS};

/* Called from the trampoline with all registers saved; must not call anything that takes the game lock. */
__attribute__((used)) void nlog_hook(uint64_t ret)
{
	if (!g_nlog.on || ret < NLOG_LO || ret >= NLOG_HI) return;
	uint32_t idx = (uint32_t)((ret * 0x9e3779b97f4a7c15ull) >> 50);
	for (uint32_t i = 0; i < 64; ++i, idx = (idx + 1) & (NLOG_SLOTS - 1)) {
		NlogSlot* slot = &g_nlog.s[idx];
		uint64_t key = slot->key;
		if (key == 0) {
			if (!__sync_bool_compare_and_swap(&slot->key, 0ull, ret)) key = slot->key;
			else key = ret;
		}
		if (key == ret) {
			__sync_fetch_and_add(&slot->count, 1u);
			slot->last = (uint32_t)g_frame;
			__sync_fetch_and_add(&g_nlog.total, 1ull);
			return;
		}
	}
}
