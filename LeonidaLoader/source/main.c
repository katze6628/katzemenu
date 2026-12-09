/*
 * LeonidaLoader — reconstructed from LeonidaLoader.elf (ps5-payload-sdk payload, Homebrew clang/LLD 22.1.8).
 *
 * Injects the embedded freestanding menu image (menu_elf_start..menu_elf_end, see menu_blob.S) into the running
 * GTA VI process (PPSA38500 01.002.001, eboot mapped at 0x400000, no ASLR) through the ps5debug-NG server on
 * 127.0.0.1:744, then installs three hooks:
 *   - game fn-ptr slot 0xa7ea780 (pad/input callback)  -> menu pad_hook
 *   - game fn-ptr slot 0xa6caff0 (OnAcquire, 0x1b53b30) -> menu acq_hook
 *   - the `call 0x401050` (native lock) inside the PLAYER_PED_ID handler (0x707c1d0) -> trampoline -> script_hook
 * Every address below is a game runtime address.
 *
 * Function addresses in comments are offsets in the original LeonidaLoader.elf.
 */
#include <ps5/kernel.h>

#include <elf.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <netinet/in.h>
#include <unistd.h>

#include "menu_syms.h" /* MENU_SYM_* offsets of the embedded menu image (generated from its symtab) */
#ifndef KATZE_VERSION
#define KATZE_VERSION "dev" /* the Makefile passes the git commit */
#endif
#include "visual_sites.h" /* LeonidaMenu/src: eboot pages the menu writes for its post-effect toggles */

#define LOG_PATH "/data/leonida_loader.log"

/* ps5debug-NG wire protocol (ps5debug-NG/common/include/protocol.h) */
#define PS5DEBUG_PORT 744
#define PACKET_MAGIC 0xFFAABBCCu
#define CMD_PROC_READ 0xBDAA0002u
#define CMD_PROC_WRITE 0xBDAA0003u
#define CMD_PROC_PROTECT 0xBDAA0008u
#define CMD_PROC_ALLOC 0xBDAA000Bu
#define CMD_PROC_ALLOC_HINTED 0xBDAA000Eu
#define CMD_SUCCESS 0x80000000u

struct cmd_packet {
	uint32_t magic;
	uint32_t cmd;
	uint32_t datalen;
} __attribute__((packed));

struct cmd_proc_rw_packet {
	uint32_t pid;
	uint64_t address;
	uint32_t length;
} __attribute__((packed));

struct cmd_proc_protect_packet {
	uint32_t pid;
	uint64_t address;
	uint32_t length;
	uint32_t prot;
} __attribute__((packed));

struct cmd_proc_alloc_packet {
	uint32_t pid;
	uint32_t length;
} __attribute__((packed));

struct cmd_proc_alloc_hinted_packet {
	uint32_t pid;
	uint64_t hint;
	uint32_t length;
} __attribute__((packed));

/* Game (PPSA38500 01.002.001) runtime addresses */
#define GAME_IMAGE_BASE 0x400000ul
#define GAME_PAD_CALLBACK_SLOT 0xa7ea780ul  /* fn ptr called with the pad state; replaced by pad_hook */
#define GAME_ONACQUIRE_SLOT 0xa6caff0ul     /* fn ptr; replaced by acq_hook */
#define GAME_ONACQUIRE_ORIG 0x1b53b30ul     /* expected original value of GAME_ONACQUIRE_SLOT */
#define GAME_PLAYER_PED_ID 0x707c1d0ul      /* native handler PLAYER_PED_ID (0x6471F11FF69D8A77) */
#define GAME_NATIVE_LOCK 0x401050ul         /* called at the start of every native handler */
#define GAME_HUD_LIST 0xeb6f4d0ul           /* pointer to {.., +0x1c u32 count, +0x20 entries[]} */
/* Katze: Close Game error fix (EizoVoid, 01.002.001 only). `mov dword [rbx+0x20], 0x20` -> imm 1, so the game no
   longer hangs on the PS menu's Close Game after loading story progress (CE-108255-1). Same byte as the patch XML. */
#define GAME_CLOSE_FIX_INSN 0x69743afull    /* c7 43 20 20 00 00 00 */
#define GAME_CLOSE_FIX_BYTE 0x69743b2ull    /* the immediate's low byte: 0x20 -> 0x01 */

/* Control page: the menu finds everything it needs here (see LeonidaMenu/src/types.h ControlBlock). */
#define CTRL_ADDR 0x9200000000ul
#define CTRL_PAGE_SIZE 0x4000
#define CTRL_MAGIC 0x324c4e454d534242ul /* "BBSMENL2" */
#define EXT_SIZE 0x10000

extern const uint8_t menu_elf_start[];
extern const uint8_t menu_elf_end[];

static int PID = -1;
static int g_sock = -1;

// 0x9370
static void LOG(const char *msg)
{
	FILE *f = fopen(LOG_PATH, "a");
	if (!f) return;
	fputs(msg, f);
	fputc('\n', f);
	fclose(f);
}

static bool send_all(const void *buf, int len)
{
	const uint8_t *p = buf;
	while (len) {
		int n = (int)write(g_sock, p, len);
		if (n <= 0) return false;
		len -= n;
		p += n;
	}
	return true;
}

static bool recv_all(void *buf, int len)
{
	uint8_t *p = buf;
	while (len) {
		int n = (int)read(g_sock, p, len);
		if (n <= 0) return false;
		len -= n;
		p += n;
	}
	return true;
}

static bool send_cmd(uint32_t cmd, const void *body, uint32_t len)
{
	struct cmd_packet hdr = {PACKET_MAGIC, cmd, len};
	return send_all(&hdr, sizeof(hdr)) && send_all(body, len);
}

static bool recv_status_ok(void)
{
	uint32_t status = 0;
	return recv_all(&status, sizeof(status)) && status == CMD_SUCCESS;
}

// 0x9bc0
static int dbg_status(void)
{
	return recv_status_ok() ? 0 : -1;
}

// 0x9a80
static void dbg_read(int pid, uint64_t addr, void *buf, int len)
{
	struct cmd_proc_rw_packet rp = {pid, addr, len};
	if (!send_cmd(CMD_PROC_READ, &rp, sizeof(rp))) return;
	if (!recv_status_ok()) return;
	recv_all(buf, len);
}

// 0x9630
static void dbg_write(int pid, uint64_t addr, const void *buf, int len)
{
	struct cmd_proc_rw_packet wp = {pid, addr, len};
	if (!send_cmd(CMD_PROC_WRITE, &wp, sizeof(wp))) return;
	if (!recv_status_ok()) return;
	if (!send_all(buf, len)) return;
	dbg_status();
}

// 0x9520
// Returns false when the request failed or the kernel refused the mprotect; the original discards
// the status and returns nothing (callers there ignore it).
static bool dbg_protect(int pid, uint64_t addr, uint32_t len)
{
	struct cmd_proc_protect_packet pp = {pid, addr, len, 7 /* rwx */};
	if (!send_cmd(CMD_PROC_PROTECT, &pp, sizeof(pp))) return false;
	uint32_t status;
	if (!recv_all(&status, sizeof(status))) return false;
	return status == CMD_SUCCESS;
}

// 0x93d0
static uint64_t dbg_alloc(int pid, uint32_t len)
{
	struct cmd_proc_alloc_packet ap = {pid, len};
	uint64_t addr = 0;
	if (!send_cmd(CMD_PROC_ALLOC, &ap, sizeof(ap))) return 0;
	if (!recv_status_ok()) return 0;
	if (!recv_all(&addr, sizeof(addr))) return 0;
	return addr;
}

/* inlined into main @ 0x8c88..0x8dd3; the server sends the address even on failure */
static uint64_t dbg_alloc_hinted(int pid, uint64_t hint, uint32_t len)
{
	struct cmd_proc_alloc_hinted_packet ap = {pid, hint, len};
	uint64_t addr = 0;
	if (!send_cmd(CMD_PROC_ALLOC_HINTED, &ap, sizeof(ap))) return 0;
	bool ok = recv_status_ok();
	recv_all(&addr, sizeof(addr));
	return ok ? addr : 0;
}

static uint64_t rd64(uint64_t addr)
{
	uint64_t v = 0;
	dbg_read(PID, addr, &v, sizeof(v));
	return v;
}

/*
 * 0x9780 — pick the HUD/UI object the menu draws through. [GAME_HUD_LIST] holds a count (+0x1c) and an array
 * (+0x20) of entries; for the first 64, entry->+0x1348 is a candidate object. A candidate qualifies when the
 * string at [[[obj+0xc0]+0x48]+0x68] contains ",824569,"; its score is the u32 at [[[[obj+0xc0]+0x58]+0xd8]]+0xe0.
 * Highest score wins (later entries win ties); a best score below 10 means "not found".
 */
static uint64_t find_hud(void)
{
	uint64_t list = rd64(GAME_HUD_LIST);
	if (!list) return 0;
	uint32_t count = 0;
	dbg_read(PID, list + 0x1c, &count, sizeof(count));
	uint64_t entries = rd64(list + 0x20);
	if (!count) return 0;

	uint32_t best = 0;
	uint64_t hud = 0;
	for (uint64_t i = 0; i < count && i < 64; ++i, entries += 8) {
		uint64_t obj = rd64(rd64(entries) + 0x1348);
		if (!obj) continue;
		uint64_t desc = rd64(obj + 0xc0);
		if (!desc) continue;
		uint64_t info = rd64(desc + 0x48);
		if (!info) continue;
		char name[0x80];
		dbg_read(PID, rd64(info + 0x68), name, sizeof(name));
		name[sizeof(name) - 1] = 0;
		if (!strstr(name, ",824569,")) continue;

		uint32_t score = 0;
		uint64_t p = rd64(rd64(desc + 0x58) + 0xd8);
		if (p && (p = rd64(p)) != 0) score = (uint32_t)rd64(p + 0xe0);
		if (score >= best) {
			best = score;
			hud = obj;
		}
	}
	return best >= 10 ? hud : 0;
}

/* inlined into main @ 0x8820..0x89c4: pid of the (last) process named eboot.bin, or -1 */
static int find_eboot_pid(void)
{
	int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
	size_t len = 0;
	if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || len == 0) return -1;
	len += len >> 2;
	uint8_t *buf = malloc(len);
	if (!buf || sysctl(mib, 4, buf, &len, NULL, 0) != 0 || len < sizeof(struct kinfo_proc)) {
		free(buf);
		return -1;
	}
	int pid = -1;
	for (size_t off = 0;;) {
		struct kinfo_proc *kp = (struct kinfo_proc *)(buf + off);
		int size = kp->ki_structsize;
		if (size < (int)sizeof(struct kinfo_proc)) break;
		if (!strcmp(kp->ki_comm, "eboot.bin")) pid = kp->ki_pid;
		off += size;
		if (off + sizeof(struct kinfo_proc) > len) break;
	}
	free(buf);
	return pid;
}

static intptr_t resolve(const char *nid)
{
	intptr_t addr = kernel_dynlib_resolve(PID, 1, nid); /* libkernel */
	if (!addr) addr = kernel_dynlib_resolve(PID, 0x2001, nid); /* libkernel_sys */
	return addr;
}

/* What the 0x220-byte control block written to CTRL_ADDR holds (see the menu's ControlBlock). */
struct control_init {
	uint64_t magic;         /* +0x00 "BBSMENL2" */
	uint32_t stop;          /* +0x08 */
	uint32_t loaded;        /* +0x0c */
	uint64_t game_base;     /* +0x10 */
	uint64_t usleep;        /* +0x18 sceKernelUsleep */
	uint64_t image;         /* +0x20 menu image in the game */
	uint64_t image_size;    /* +0x28 */
	uint64_t orig_pad_cb;   /* +0x30 old [GAME_PAD_CALLBACK_SLOT] */
	uint64_t orig_acquire;  /* +0x38 GAME_ONACQUIRE_ORIG */
	uint8_t pad40[0xc0];    /* +0x40 probe area, used by the menu at run time */
	uint64_t hud;           /* +0x100 find_hud() */
	uint32_t pad_status;    /* +0x108 written by the menu at run time */
	uint32_t visual_magic;  /* +0x10c LEONIDA_VISUAL_MAGIC once the visual_sites pages are writable */
	uint32_t io_magic;      /* +0x110 KATZE_IO_MAGIC when the file functions below are resolved */
	uint32_t io_pad;
	uint64_t fn_open;       /* +0x118 sceKernelOpen */
	uint64_t fn_read;       /* +0x120 sceKernelRead */
	uint64_t fn_write;      /* +0x128 sceKernelWrite */
	uint64_t fn_close;      /* +0x130 sceKernelClose */
	uint64_t fn_mkdir;      /* +0x138 sceKernelMkdir */
	uint8_t pad140[0xe0];
};
_Static_assert(sizeof(struct control_init) == 0x220, "control block");

static void put64(uint64_t addr, uint64_t v)
{
	dbg_write(PID, addr, &v, sizeof(v));
}

// 0x8820
int main(void)
{
	char msg[0x100];

	PID = find_eboot_pid();
	if (PID < 0) {
		LOG("game not running");
		return 1;
	}

	g_sock = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in sa = {0};
	sa.sin_family = AF_INET;
	sa.sin_port = htons(PS5DEBUG_PORT);
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (g_sock < 0 || connect(g_sock, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
		LOG("ps5debug not reachable on 744 - load ps5debug first");
		return 2;
	}
	snprintf(msg, sizeof(msg), "Katze Menu %s: pid %d, ps5debug ok", KATZE_VERSION, PID);
	LOG(msg);

	if (rd64(CTRL_ADDR) == CTRL_MAGIC) {
		LOG("menu already loaded - restart the game");
		return 0;
	}

	intptr_t fn_usleep = resolve("1jfXLRVzisc");          /* sceKernelUsleep */
	intptr_t fn_gettimeofday = resolve("ejekcaNQNq0");    /* sceKernelGettimeofday */
	intptr_t fn_utc_to_local = resolve("-o5uEDpN+oY");    /* sceKernelConvertUtcToLocaltime */
	/* Katze: file functions for settings, favourites and dumps (/data/katze). */
	intptr_t fn_open = resolve("1G3lF1Gg1k8");            /* sceKernelOpen */
	intptr_t fn_read = resolve("Cg4srZ6TKbU");            /* sceKernelRead */
	intptr_t fn_write = resolve("4wSze92BhLI");           /* sceKernelWrite */
	intptr_t fn_close = resolve("UK2Tl2DWUns");           /* sceKernelClose */
	intptr_t fn_mkdir = resolve("1-LFLmRFxxM");           /* sceKernelMkdir */

	/* Image size = highest PT_LOAD end, rounded up to 16 KiB. */
	const Elf64_Ehdr *eh = (const Elf64_Ehdr *)menu_elf_start;
	const Elf64_Phdr *ph = (const Elf64_Phdr *)(menu_elf_start + eh->e_phoff);
	uint64_t end = 0;
	for (uint64_t i = 0; i < eh->e_phnum; ++i)
		if (ph[i].p_type == PT_LOAD && ph[i].p_vaddr + ph[i].p_memsz > end) end = ph[i].p_vaddr + ph[i].p_memsz;
	uint32_t image_size = ((uint32_t)end + 0x3fff) & ~0x3fffu;

	uint64_t image = dbg_alloc(PID, image_size);
	uint64_t tramp = dbg_alloc(PID, 0x4000);
	uint64_t ext = dbg_alloc(PID, EXT_SIZE);
	uint64_t ctrl = dbg_alloc_hinted(PID, CTRL_ADDR, CTRL_PAGE_SIZE);

	snprintf(msg, sizeof(msg), "IMAGE 0x%lx T 0x%lx ext 0x%lx ctrl 0x%lx", image, tramp, ext, ctrl);
	LOG(msg);
	if (!image || !tramp || !ext) {
		LOG("alloc failed");
		return 3;
	}
	if (ctrl != CTRL_ADDR) {
		LOG("control page did not land at 0x9200000000 - cannot continue");
		return 4;
	}
	if (tramp > 0x7f000000) { /* the hooked call site must reach it with a rel32 */
		LOG("trampoline out of rel32 reach");
		return 5;
	}
	(void)dbg_protect(PID, image, image_size);
	(void)dbg_protect(PID, tramp, 0x4000);

	/* Unlock the eboot text pages holding the menu's post-effect toggle sites (visual_sites.h), one
	   16 KiB protect per distinct page.  The menu writes them only when visual_magic below is set. */
	uint32_t visual_pages = 0, visual_failed = 0;
	for (uint32_t i = 0; i < VISUAL_SITE_COUNT; ++i) {
		uint64_t page = (GAME_IMAGE_BASE + visual_sites[i].offset) & ~(uint64_t)(VISUAL_PAGE_SIZE - 1);
		bool seen = false;
		for (uint32_t j = 0; j < i && !seen; ++j)
			seen = ((GAME_IMAGE_BASE + visual_sites[j].offset) & ~(uint64_t)(VISUAL_PAGE_SIZE - 1)) == page;
		if (seen) continue;
		++visual_pages;
		if (!dbg_protect(PID, page, VISUAL_PAGE_SIZE)) ++visual_failed;
	}
	if (visual_pages && !visual_failed) LOG("visual pages unlocked");

	/* Build the image locally: copy PT_LOAD file contents, apply R_X86_64_RELATIVE relocations. */
	uint8_t *local = calloc(1, image_size);
	for (uint64_t i = 0; i < eh->e_phnum; ++i)
		if (ph[i].p_type == PT_LOAD) memcpy(local + ph[i].p_vaddr, menu_elf_start + ph[i].p_offset, ph[i].p_filesz);
	const Elf64_Shdr *sh = (const Elf64_Shdr *)(menu_elf_start + eh->e_shoff);
	for (uint64_t i = 0; i < eh->e_shnum; ++i) {
		if (sh[i].sh_type != SHT_RELA) continue;
		for (uint64_t off = sh[i].sh_offset; off < sh[i].sh_offset + sh[i].sh_size; off += sizeof(Elf64_Rela)) {
			const Elf64_Rela *r = (const Elf64_Rela *)(menu_elf_start + off);
			if (ELF64_R_TYPE(r->r_info) == R_X86_64_RELATIVE) *(uint64_t *)(local + r->r_offset) = image + r->r_addend;
		}
	}
	dbg_write(PID, image, local, image_size);
	free(local);

	put64(CTRL_ADDR + 0x800, ext);

	uint64_t hud = find_hud();
	snprintf(msg, sizeof(msg), "hud 0x%lx", hud);
	LOG(msg);

	struct control_init cb;
	memset(&cb, 0, sizeof(cb));
	cb.magic = CTRL_MAGIC;
	cb.game_base = GAME_IMAGE_BASE;
	cb.usleep = fn_usleep;
	cb.image = image;
	cb.image_size = image_size;
	cb.orig_pad_cb = rd64(GAME_PAD_CALLBACK_SLOT);
	cb.orig_acquire = GAME_ONACQUIRE_ORIG;
	cb.hud = hud;
	cb.visual_magic = visual_pages && !visual_failed ? LEONIDA_VISUAL_MAGIC : 0;
	cb.fn_open = fn_open;
	cb.fn_read = fn_read;
	cb.fn_write = fn_write;
	cb.fn_close = fn_close;
	cb.fn_mkdir = fn_mkdir;
	cb.io_magic = fn_open && fn_read && fn_write && fn_close && fn_mkdir ? 0x4f495a4bu : 0; /* "KZIO" */
	LOG(cb.io_magic ? "katze io: ok" : "katze io: missing - settings/favourites off");
	dbg_write(PID, CTRL_ADDR, &cb, sizeof(cb));

	/* Menu globals the menu cannot resolve itself. */
	put64(image + MENU_SYM_g_orig, cb.orig_pad_cb);
	put64(image + MENU_SYM_g_args, CTRL_ADDR);
	put64(image + MENU_SYM_g_fnGettimeofday, fn_gettimeofday);
	put64(image + MENU_SYM_g_fnUtcToLocal, fn_utc_to_local);
	put64(image + MENU_SYM_g_acq_orig, GAME_ONACQUIRE_ORIG);

	/* Hook 1: pad callback. */
	put64(GAME_PAD_CALLBACK_SLOT, image + MENU_SYM_pad_hook);

	/* Hook 2: OnAcquire. */
	if (rd64(GAME_ONACQUIRE_SLOT) != GAME_ONACQUIRE_ORIG) LOG("warn: OnAcquire slot mismatch");
	put64(GAME_ONACQUIRE_SLOT, image + MENU_SYM_acq_hook);

	/* Hook 3: the `call GAME_NATIVE_LOCK` in PLAYER_PED_ID. */
	uint8_t code[0x40];
	dbg_read(PID, GAME_PLAYER_PED_ID, code, sizeof(code));
	int site = -1;
	for (int i = 0; i <= 0x3a && site < 0; ++i)
		if (code[i] == 0xe8 && (int64_t)GAME_PLAYER_PED_ID + i + 5 + *(int32_t *)(code + i + 1) == GAME_NATIVE_LOCK)
			site = i;
	if (site < 0) {
		LOG("warn: PPID call site not found");
	} else {
		/* T+0:  push rdi; call [rip+0x39] (-> T+0x40 = script_hook); pop rdi; jmp GAME_NATIVE_LOCK */
		uint8_t stub[13] = {0x57, 0xff, 0x15, 0x39, 0x00, 0x00, 0x00, 0x5f, 0xe9};
		int32_t rel = (int32_t)(GAME_NATIVE_LOCK - (tramp + sizeof(stub)));
		memcpy(stub + 9, &rel, sizeof(rel));
		dbg_write(PID, tramp, stub, sizeof(stub));
		put64(tramp + 0x40, image + MENU_SYM_script_hook);
		rel = (int32_t)(tramp - (GAME_PLAYER_PED_ID + site + 5));
		dbg_write(PID, GAME_PLAYER_PED_ID + site + 1, &rel, sizeof(rel));
	}
#ifndef KATZE_NO_NLOG
	/* Hook 4: native logger.  Redirect the shared lock helper (GAME_NATIVE_LOCK) to nlog_hook() through a
	   trampoline; the table stays idle until tools/katze_trace.py switches it on.  The 6 bytes replaced
	   (push rbp; mov rbp,rsp; push r15) are re-executed in the trampoline. */
	{
		static const uint8_t expect[6] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57};
		uint8_t head[8];
		dbg_read(PID, GAME_NATIVE_LOCK, head, sizeof(head));
		if (memcmp(head, expect, sizeof(expect)) != 0) {
			LOG("warn: native lock prologue differs - native logger not installed");
		} else {
			uint64_t t = tramp + 0x100;
			uint8_t c[0x80];
			memset(c, 0xcc, sizeof(c));
			int n = 0;
			static const uint8_t pre[] = {0x9c, 0x50, 0x51, 0x52, 0x56, 0x57, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53,
			                              0x48, 0x8b, 0x7c, 0x24, 0x50, 0x48, 0x83, 0xec, 0x08, 0xff, 0x15};
			memcpy(c + n, pre, sizeof(pre));
			n += sizeof(pre);
			int32_t disp_at = n; /* rip-relative slot filled below */
			n += 4;
			static const uint8_t post[] = {0x48, 0x83, 0xc4, 0x08, 0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58,
			                               0x5f, 0x5e, 0x5a, 0x59, 0x58, 0x9d, 0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0xe9};
			memcpy(c + n, post, sizeof(post));
			n += sizeof(post);
			int32_t back = (int32_t)((GAME_NATIVE_LOCK + 6) - (t + n + 4));
			memcpy(c + n, &back, 4);
			n += 4;
			n = (n + 7) & ~7;
			int32_t disp = (int32_t)(n - (disp_at + 4));
			memcpy(c + disp_at, &disp, 4);
			uint64_t target = image + MENU_SYM_nlog_hook;
			memcpy(c + n, &target, 8);
			dbg_write(PID, t, c, sizeof(c));
			put64(CTRL_ADDR + 0x810, image + MENU_SYM_g_nlog);
			/* one 8-byte write: jmp rel32 + the 3 original bytes after it */
			uint8_t patch[8];
			memcpy(patch, head, sizeof(patch));
			patch[0] = 0xe9;
			int32_t jr = (int32_t)(t - (GAME_NATIVE_LOCK + 5));
			memcpy(patch + 1, &jr, 4);
			dbg_write(PID, GAME_NATIVE_LOCK, patch, sizeof(patch));
			snprintf(msg, sizeof(msg), "native logger: table 0x%lx", image + MENU_SYM_g_nlog);
			LOG(msg);
		}
	}
#endif
	/* Katze: Close Game error fix. Only written when the original instruction is there (or it is already fixed). */
	{
		static const uint8_t want[7] = {0xc7, 0x43, 0x20, 0x20, 0x00, 0x00, 0x00};
		uint8_t have[7];
		dbg_read(PID, GAME_CLOSE_FIX_INSN, have, sizeof(have));
		if (memcmp(have, want, sizeof(want)) == 0) {
			const uint8_t one = 0x01;
			dbg_write(PID, GAME_CLOSE_FIX_BYTE, &one, 1);
			dbg_read(PID, GAME_CLOSE_FIX_INSN, have, sizeof(have));
			LOG(have[3] == 0x01 ? "close game fix: on" : "close game fix: write failed");
		} else if (have[0] == 0xc7 && have[1] == 0x43 && have[2] == 0x20 && have[3] == 0x01) {
			LOG("close game fix: already on (patch tool)");
		} else {
			snprintf(msg, sizeof(msg), "close game fix: skipped, unexpected bytes %02x %02x %02x %02x", have[0], have[1],
				 have[2], have[3]);
			LOG(msg);
		}
	}
	LOG("menu installed: L3 + Square");
	return 0;
}
