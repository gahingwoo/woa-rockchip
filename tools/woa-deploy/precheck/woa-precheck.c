// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * woa-precheck: look at a freshly deployed, never started Windows and say
 * what would stop its first start.
 *
 * One portable C file. It runs in WinPE as a native ARM64 program (no
 * PowerShell, no WMI, no registry API: the hives are parsed as files) and
 * on Linux in CI against a synthetic tree, so both use the same rules.
 *
 *   woa-precheck --windows W:\Windows --bcd S:\EFI\Microsoft\Boot\BCD
 *                --soc RK3576 --services precheck-services.tsv
 *                [--boot-set boot-set.tsv] [--out report.txt]
 *                [--system FILE] [--software FILE]
 *
 * --system and --software name hive files to read in place of the ones
 * under System32\config (a running WinPE: reg save them first).
 *
 * Output, one line per finding:
 *   block|warn <TAB> ID <TAB> subject <TAB> English <TAB> Chinese
 * Exit code: 0 nothing blocks, 2 at least one block, 1 could not run.
 */
#ifndef _WIN32
#define _DEFAULT_SOURCE
#endif
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#define SEP '\\'
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <dirent.h>
#include <strings.h>
#define SEP '/'
#endif

static int n_block, n_warn;
static FILE *g_out;

static void emit_line(const char *s)
{
#ifdef _WIN32
	/* The console code page of WinPE cannot show UTF-8; write UTF-16. */
	HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
	DWORD mode, n;
	if (GetConsoleMode(h, &mode)) {
		static wchar_t w[2048];
		int len = MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 2047);
		if (len > 1) {
			WriteConsoleW(h, w, (DWORD)(len - 1), &n, NULL);
			WriteConsoleW(h, L"\r\n", 2, &n, NULL);
		}
	} else
#endif
	{
		fputs(s, stdout);
		fputc('\n', stdout);
	}
	if (g_out) {
		fputs(s, g_out);
		fputc('\n', g_out);
	}
}

static void finding(int block, const char *id, const char *subject,
		    const char *en, const char *zh, ...)
{
	char a[600], b[600], line[1600];
	va_list ap, ap2;

	/* en and zh take the same arguments in the same order */
	va_start(ap, zh);
	va_copy(ap2, ap);
	vsnprintf(a, sizeof(a), en, ap);
	vsnprintf(b, sizeof(b), zh, ap2);
	va_end(ap2);
	va_end(ap);
	snprintf(line, sizeof(line), "%s\t%s\t%s\t%s\t%s",
		 block ? "block" : "warn", id, subject, a, b);
	emit_line(line);
	if (block)
		n_block++;
	else
		n_warn++;
}

/* ---------- files ---------- */

struct buf {
	uint8_t *p;
	size_t n;
};

#ifndef _WIN32
/* Windows paths are case-insensitive; find the real spelling on disk. */
static int fix_case(char *path)
{
	char *p = path;

	if (*p == '/')
		p++;
	while (*p) {
		char *e = strchr(p, '/'), save;
		DIR *d;
		struct dirent *de;
		int found = 0;

		if (e)
			*e = 0;
		if (p == path) {
			d = opendir(".");
		} else {
			save = p[-1];
			p[-1] = 0;
			d = opendir(*path ? path : "/");
			p[-1] = save;
		}
		if (!d)
			return -1;
		while ((de = readdir(d)))
			if (!strcasecmp(de->d_name, p)) {
				memcpy(p, de->d_name, strlen(p));
				found = 1;
				break;
			}
		closedir(d);
		if (e)
			*e = '/';
		if (!found)
			return -1;
		if (!e)
			break;
		p = e + 1;
	}
	return 0;
}
#endif

static FILE *open_ci(const char *path)
{
	char tmp[1024];
	size_t i;

	snprintf(tmp, sizeof(tmp), "%s", path);
	for (i = 0; tmp[i]; i++)
		if (tmp[i] == '\\' || tmp[i] == '/')
			tmp[i] = SEP;
#ifndef _WIN32
	if (fix_case(tmp))
		return NULL;
#endif
	return fopen(tmp, "rb");
}

static int slurp(const char *path, struct buf *b)
{
	FILE *f = open_ci(path);
	long n;

	b->p = NULL;
	b->n = 0;
	if (!f)
		return -1;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n <= 0 || !(b->p = malloc((size_t)n)) ||
	    fread(b->p, 1, (size_t)n, f) != (size_t)n) {
		fclose(f);
		free(b->p);
		b->p = NULL;
		return -1;
	}
	fclose(f);
	b->n = (size_t)n;
	return 0;
}

static int exists_ci(const char *path)
{
	FILE *f = open_ci(path);

	if (f)
		fclose(f);
	return f != NULL;
}

static uint32_t rd32(const struct buf *b, size_t o)
{
	if (o + 4 > b->n)
		return 0;
	return b->p[o] | b->p[o + 1] << 8 | b->p[o + 2] << 16 |
	       (uint32_t)b->p[o + 3] << 24;
}

static uint16_t rd16(const struct buf *b, size_t o)
{
	if (o + 2 > b->n)
		return 0;
	return (uint16_t)(b->p[o] | b->p[o + 1] << 8);
}

/* ---------- registry hive (regf), read only ---------- */

#define HBASE 0x1000u
#define NOCELL 0xffffffffu

/* file offset of the data of cell 'off', or 0 */
static size_t cell(const struct buf *h, uint32_t off)
{
	size_t o = (size_t)off + HBASE;

	if (off == NOCELL || o + 8 > h->n)
		return 0;
	return o + 4;
}

static uint32_t hive_root(const struct buf *h)
{
	if (h->n < HBASE + 0x60 || memcmp(h->p, "regf", 4))
		return NOCELL;
	return rd32(h, 0x24);
}

static void nk_name(const struct buf *h, size_t nk, char *out, size_t cap)
{
	unsigned len = rd16(h, nk + 0x48), i, step;

	step = (rd16(h, nk + 2) & 0x20) ? 1 : 2; /* compressed name or UTF-16 */
	for (i = 0; i * step < len && i + 1 < cap && nk + 0x4c + i * step < h->n; i++)
		out[i] = (char)h->p[nk + 0x4c + i * step];
	out[i] = 0;
}

typedef int (*key_cb)(const struct buf *h, uint32_t key, const char *name,
		      void *ctx);

static int walk_list(const struct buf *h, uint32_t list, key_cb cb, void *ctx,
		     int depth)
{
	size_t l = cell(h, list);
	unsigned n, i;
	int r;

	if (!l || depth > 4)
		return 0;
	n = rd16(h, l + 2);
	if (!memcmp(h->p + l, "ri", 2)) {
		for (i = 0; i < n; i++) {
			r = walk_list(h, rd32(h, l + 4 + 4 * i), cb, ctx,
				      depth + 1);
			if (r)
				return r;
		}
		return 0;
	}
	for (i = 0; i < n; i++) {
		uint32_t k;
		size_t nk;
		char name[256];

		if (!memcmp(h->p + l, "li", 2))
			k = rd32(h, l + 4 + 4 * i);
		else /* lf, lh */
			k = rd32(h, l + 4 + 8 * i);
		nk = cell(h, k);
		if (!nk || nk + 0x4c > h->n || memcmp(h->p + nk, "nk", 2))
			continue;
		nk_name(h, nk, name, sizeof(name));
		r = cb(h, k, name, ctx);
		if (r)
			return r;
	}
	return 0;
}

static int each_subkey(const struct buf *h, uint32_t key, key_cb cb, void *ctx)
{
	size_t nk = cell(h, key);

	if (!nk || !rd32(h, nk + 0x14))
		return 0;
	return walk_list(h, rd32(h, nk + 0x1c), cb, ctx, 0);
}

struct find {
	const char *want;
	size_t len;
	uint32_t hit;
};

static int find_cb(const struct buf *h, uint32_t key, const char *name,
		   void *ctx)
{
	struct find *f = ctx;

	(void)h;
	if (strlen(name) == f->len && !strncasecmp(name, f->want, f->len)) {
		f->hit = key;
		return 1;
	}
	return 0;
}

/* path with backslashes, relative to 'key' */
static uint32_t open_key(const struct buf *h, uint32_t key, const char *path)
{
	while (*path && key != NOCELL) {
		const char *e = strchr(path, '\\');
		struct find f = { path, e ? (size_t)(e - path) : strlen(path),
				  NOCELL };

		each_subkey(h, key, find_cb, &f);
		key = f.hit;
		if (!e)
			break;
		path = e + 1;
	}
	return key;
}

/* Value data: returns length, sets *type and *data (pointer into the hive). */
static long get_value(const struct buf *h, uint32_t key, const char *name,
		      uint32_t *type, const uint8_t **data)
{
	size_t nk = cell(h, key), vl;
	unsigned n, i;

	if (!nk)
		return -1;
	n = rd32(h, nk + 0x24);
	vl = cell(h, rd32(h, nk + 0x28));
	if (!n || !vl)
		return -1;
	for (i = 0; i < n; i++) {
		size_t vk = cell(h, rd32(h, vl + 4 * i));
		unsigned nl, j, step;
		uint32_t sz;
		char vn[256];

		if (!vk || vk + 0x14 > h->n || memcmp(h->p + vk, "vk", 2))
			continue;
		nl = rd16(h, vk + 2);
		step = (rd16(h, vk + 0x10) & 1) ? 1 : 2;
		for (j = 0; j * step < nl && j + 1 < sizeof(vn) &&
			    vk + 0x14 + j * step < h->n; j++)
			vn[j] = (char)h->p[vk + 0x14 + j * step];
		vn[j] = 0;
		if (strcasecmp(vn, name))
			continue;
		sz = rd32(h, vk + 4);
		if (type)
			*type = rd32(h, vk + 0xc);
		if (sz & 0x80000000u) { /* data lives in the offset field */
			*data = h->p + vk + 8;
			return (long)(sz & 0x7fffffffu) > 4 ? 4 :
			       (long)(sz & 0x7fffffffu);
		} else {
			size_t d = cell(h, rd32(h, vk + 8));

			if (!d || d + sz > h->n)
				return -1;
			*data = h->p + d;
			return (long)sz;
		}
	}
	return -1;
}

static int get_dword(const struct buf *h, uint32_t key, const char *name,
		     uint32_t *v)
{
	const uint8_t *d;
	long n = get_value(h, key, name, NULL, &d);

	if (n < 4)
		return -1;
	*v = d[0] | d[1] << 8 | d[2] << 16 | (uint32_t)d[3] << 24;
	return 0;
}

/* REG_SZ, UTF-16LE, to plain ASCII (other characters become '?') */
static int get_string(const struct buf *h, uint32_t key, const char *name,
		      char *out, size_t cap)
{
	const uint8_t *d;
	long n = get_value(h, key, name, NULL, &d), i;

	out[0] = 0;
	if (n < 0)
		return -1;
	for (i = 0; i + 1 < n && (size_t)(i / 2) + 1 < cap; i += 2) {
		if (!d[i] && !d[i + 1])
			break;
		out[i / 2] = d[i + 1] ? '?' : (char)d[i];
	}
	out[i / 2] = 0;
	return 0;
}

/* ---------- PE images ---------- */

struct pe {
	struct buf b;
	uint16_t machine;
	size_t sec, nsec, dir;
};

static size_t rva2off(const struct pe *pe, uint32_t rva)
{
	size_t i;

	for (i = 0; i < pe->nsec; i++) {
		size_t s = pe->sec + 40 * i;
		uint32_t va = rd32(&pe->b, s + 12), raw = rd32(&pe->b, s + 16);
		uint32_t vs = rd32(&pe->b, s + 8);

		if (vs < raw)
			vs = raw;
		if (rva >= va && rva < va + vs)
			return rd32(&pe->b, s + 20) + (rva - va);
	}
	return 0;
}

static int pe_open(const char *path, struct pe *pe)
{
	size_t nt, opt;

	memset(pe, 0, sizeof(*pe));
	if (slurp(path, &pe->b))
		return -1;
	nt = rd32(&pe->b, 0x3c);
	if (pe->b.n < 0x40 || memcmp(pe->b.p, "MZ", 2) ||
	    nt + 0x108 > pe->b.n || memcmp(pe->b.p + nt, "PE\0\0", 4))
		return -2;
	pe->machine = rd16(&pe->b, nt + 4);
	pe->nsec = rd16(&pe->b, nt + 6);
	opt = nt + 24;
	if (rd16(&pe->b, opt) != 0x20b)
		return -2;
	pe->dir = opt + 112;
	pe->sec = opt + rd16(&pe->b, nt + 20);
	return 0;
}

static const char *pe_str(const struct pe *pe, uint32_t rva)
{
	size_t o = rva2off(pe, rva);

	if (!o || o >= pe->b.n || !memchr(pe->b.p + o, 0, pe->b.n - o))
		return NULL;
	return (const char *)pe->b.p + o;
}

static int pe_exports(const struct pe *pe, const char *name)
{
	size_t ed = rva2off(pe, rd32(&pe->b, pe->dir));
	uint32_t n, lo = 0, hi;
	size_t names;

	if (!ed)
		return 0;
	n = rd32(&pe->b, ed + 24);
	names = rva2off(pe, rd32(&pe->b, ed + 32));
	if (!names)
		return 0;
	hi = n; /* the name table is sorted; fall back to a scan if it is not */
	while (lo < hi) {
		uint32_t mid = lo + (hi - lo) / 2;
		const char *s = pe_str(pe, rd32(&pe->b, names + 4 * mid));
		int c = s ? strcmp(s, name) : 1;

		if (!c)
			return 1;
		if (c < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	for (lo = 0; lo < n; lo++) {
		const char *s = pe_str(pe, rd32(&pe->b, names + 4 * lo));

		if (s && !strcmp(s, name))
			return 1;
	}
	return 0;
}

/* ---------- the rules ---------- */

static const char *g_win, *g_soc = "*";
static struct buf g_sys, g_sw;
static uint32_t g_cs = NOCELL; /* ControlSetNNN of the SYSTEM hive */
static unsigned g_build;

static void win_path(char *out, size_t cap, const char *rel)
{
	snprintf(out, cap, "%s%c%s", g_win, SEP, rel);
}

/* Services\<svc>\ImagePath to a path below the Windows directory */
static void image_rel(uint32_t svc_key, const char *svc, char *out, size_t cap)
{
	char ip[400];
	const char *p = ip;

	if (get_string(&g_sys, svc_key, "ImagePath", ip, sizeof(ip)) || !ip[0]) {
		snprintf(out, cap, "System32\\drivers\\%s.sys", svc);
		return;
	}
	if (!strncasecmp(p, "\\SystemRoot\\", 12))
		p += 12;
	else if (!strncasecmp(p, "\\??\\", 4) && strlen(p) > 15)
		p = strchr(p + 7, '\\') ? strchr(p + 7, '\\') + 1 : p;
	snprintf(out, cap, "%s", p);
}

/*
 * Every import of a driver must be exported by the file of the installed
 * build that carries the name. A miss is what the loader reports as
 * 0xc0000263 / a 0x7B or 0x7E at the first start.
 */
static void check_imports(const char *svc, const struct pe *pe, int block)
{
	size_t id = rva2off(pe, rd32(&pe->b, pe->dir + 8));
	char missing[300];

	for (; id && id + 20 <= pe->b.n; id += 20) {
		uint32_t thunks = rd32(&pe->b, id), name = rd32(&pe->b, id + 12);
		const char *mod;
		char path[700], rel[300];
		struct pe dll;
		size_t t;
		int miss = 0, r;

		if (!name && !thunks && !rd32(&pe->b, id + 16))
			break;
		mod = pe_str(pe, name);
		if (!mod)
			continue;
		if (!thunks)
			thunks = rd32(&pe->b, id + 16);
		snprintf(rel, sizeof(rel), "System32\\drivers\\%s", mod);
		win_path(path, sizeof(path), rel);
		r = pe_open(path, &dll);
		if (r) {
			free(dll.b.p);
			snprintf(rel, sizeof(rel), "System32\\%s", mod);
			win_path(path, sizeof(path), rel);
			r = pe_open(path, &dll);
		}
		if (r) {
			free(dll.b.p);
			/* API sets are resolved by the schema, not by a file */
			if (!strncasecmp(mod, "api-ms-", 7) ||
			    !strncasecmp(mod, "ext-ms-", 7))
				continue;
			finding(block, "IMPORT-MODULE", svc,
				"%s imports from %s, which this Windows build %u does not have. Use the driver package made for this build.",
				"%s 依赖 %s，而当前这份 Windows（build %u）里没有这个文件。请换用为该版本构建的驱动包。",
				svc, mod, g_build);
			continue;
		}
		missing[0] = 0;
		for (t = rva2off(pe, thunks); t && t + 8 <= pe->b.n; t += 8) {
			uint32_t lo = rd32(&pe->b, t), hi = rd32(&pe->b, t + 4);
			const char *fn;

			if (!lo && !hi)
				break;
			if (hi & 0x80000000u) /* by ordinal: not judged */
				continue;
			fn = pe_str(pe, lo + 2);
			if (!fn || pe_exports(&dll, fn))
				continue;
			if (miss++ < 4 &&
			    strlen(missing) + strlen(fn) + 3 < sizeof(missing)) {
				if (missing[0])
					strcat(missing, ", ");
				strcat(missing, fn);
			}
		}
		free(dll.b.p);
		if (miss)
			finding(block, "IMPORT-MISSING", svc,
				"%s needs %d function(s) that %s of build %u does not export (%s). The driver was built for a newer Windows; use the package for this build.",
				"%s 需要的 %d 个函数在 %s（build %u）里没有导出（%s）。这个驱动是为更新的 Windows 构建的，请换用对应版本的驱动包。",
				svc, miss, mod, g_build, missing);
	}
}

struct row {
	char soc[16], svc[64], inf[80];
	int start;
	unsigned minb, maxb;
};

struct pkg_find {
	const char *inf;
	int hit;
};

static int pkg_cb(const struct buf *h, uint32_t key, const char *name,
		  void *ctx)
{
	struct pkg_find *f = ctx;
	size_t n = strlen(f->inf);

	(void)h;
	(void)key;
	if (!strncasecmp(name, f->inf, n) && name[n] == '_')
		f->hit = 1;
	return f->hit;
}

/* services judged by the boot set, so the general pass does not repeat them */
static char g_seen[64][64];
static int g_nseen;

static void check_row(const struct row *r)
{
	char rel[400], path[900], key[200];
	uint32_t k, start = 99;
	struct pe pe;
	int rc;

	if (r->minb && g_build && g_build < r->minb)
		finding(1, "BUILD-TOO-OLD", r->svc,
			"%s is made for Windows build %u and later; this image is build %u. Install the driver set for this build.",
			"%s 面向 Windows build %u 及以上，而这份镜像是 build %u。请安装对应版本的驱动集。",
			r->svc, r->minb, g_build);
	if (r->maxb && g_build > r->maxb)
		finding(1, "BUILD-TOO-NEW", r->svc,
			"%s is made for Windows up to build %u; this image is build %u. Install the driver set for this build.",
			"%s 只支持到 Windows build %u，而这份镜像是 build %u。请安装对应版本的驱动集。",
			r->svc, r->maxb, g_build);

	if (g_nseen < 64)
		snprintf(g_seen[g_nseen++], 64, "%s", r->svc);
	snprintf(key, sizeof(key), "Services\\%s", r->svc);
	k = open_key(&g_sys, g_cs, key);
	if (k == NOCELL) {
		if (r->start == 4)
			return; /* wanted off and not there at all: fine */
		finding(1, "SERVICE-MISSING", r->svc,
			"The boot driver %s is not installed in this Windows (no Services key). Inject the boot driver set again.",
			"启动所需的驱动 %s 没有装进这份 Windows（没有 Services 项）。请重新注入启动驱动集。",
			r->svc);
		return;
	}
	get_dword(&g_sys, k, "Start", &start);
	if ((int)start != r->start) {
		finding(1, "START-TYPE", r->svc,
			"%s has Start=%u but must be %d, or the system disk is not reachable at the first start (stop code 0x7B).",
			"%s 的 Start=%u，必须是 %d，否则第一次启动时找不到系统盘（蓝屏 0x7B）。",
			r->svc, start, r->start);
	}
	if (r->start == 4)
		return;

	if (strcmp(r->inf, "-")) {
		struct pkg_find f = { r->inf, 0 };
		uint32_t dp = open_key(&g_sys, hive_root(&g_sys),
				       "DriverDatabase\\DriverPackages");

		if (dp != NOCELL)
			each_subkey(&g_sys, dp, pkg_cb, &f);
		if (!f.hit)
			finding(1, "NOT-STAGED", r->svc,
				"%s is not in the driver database of this Windows, so the device gets no driver. Run the driver injection again.",
				"%s 不在这份 Windows 的驱动数据库里，设备将没有驱动。请重新执行驱动注入。",
				r->inf);
	}

	image_rel(k, r->svc, rel, sizeof(rel));
	win_path(path, sizeof(path), rel);
	rc = pe_open(path, &pe);
	if (rc == -1) {
		finding(1, "IMAGE-MISSING", r->svc,
			"The file of boot driver %s (%s) is missing. Inject the boot driver set again.",
			"启动驱动 %s 的文件（%s）不存在。请重新注入启动驱动集。",
			r->svc, rel);
	} else if (rc || pe.machine != 0xaa64) {
		finding(1, "WRONG-ARCH", r->svc,
			"%s (%s) is not an ARM64 driver. Use the ARM64 package.",
			"%s（%s）不是 ARM64 驱动。请使用 ARM64 的驱动包。",
			r->svc, rel);
	} else {
		check_imports(r->svc, &pe, 1);
	}
	free(pe.b.p);
}

static void check_services(const char *tsv)
{
	FILE *f = open_ci(tsv);
	char line[512];
	int rows = 0;

	if (!f) {
		finding(1, "NO-SERVICE-LIST", "precheck-services.tsv",
			"The list of boot drivers (%s) cannot be read, so nothing was checked.",
			"读不到启动驱动清单（%s），无法检查。", tsv);
		return;
	}
	while (fgets(line, sizeof(line), f)) {
		struct row r;
		char start[16], minb[16], maxb[16];

		line[strcspn(line, "\r\n")] = 0;
		if (line[0] == '#' || !line[0])
			continue;
		if (sscanf(line, "%15[^\t]\t%63[^\t]\t%79[^\t]\t%15[^\t]\t%15[^\t]\t%15[^\t]",
			   r.soc, r.svc, r.inf, start, minb, maxb) != 6) {
			finding(1, "SERVICE-LIST-FORMAT", "precheck-services.tsv",
				"Bad line in the boot driver list: %s",
				"启动驱动清单里有一行格式不对：%s", line);
			continue;
		}
		if (strcmp(r.soc, "*") && strcasecmp(r.soc, g_soc))
			continue;
		r.start = atoi(start);
		r.minb = (unsigned)atoi(minb);
		r.maxb = (unsigned)atoi(maxb);
		check_row(&r);
		rows++;
	}
	fclose(f);
	if (!rows)
		finding(1, "SERVICE-LIST-EMPTY", g_soc,
			"The boot driver list has no entry for %s.",
			"启动驱动清单里没有 %s 的条目。", g_soc);
}

/*
 * boot-set.tsv: soc, board, package, inf, where, reason. Every package with
 * "offline" for this SoC should be in the driver database. The file has no
 * Windows build per row and some packages are for one build only, so a miss
 * warns; what the first start cannot do without is in precheck-services.tsv.
 */
static void check_boot_set(const char *tsv)
{
	FILE *f = open_ci(tsv);
	char line[1024], soc[16], board[32], pkg[64], inf[80], where[48];
	uint32_t dp = open_key(&g_sys, hive_root(&g_sys),
			       "DriverDatabase\\DriverPackages");

	if (!f) {
		finding(0, "NO-BOOT-SET", "boot-set.tsv",
			"The boot set list (%s) cannot be read; the packages were not compared with it.",
			"读不到启动集清单（%s），没有和它核对驱动包。", tsv);
		return;
	}
	while (fgets(line, sizeof(line), f)) {
		struct pkg_find pf = { inf, 0 };

		if (line[0] == '#' ||
		    sscanf(line, "%15s %31s %63s %79s %47s", soc, board, pkg,
			   inf, where) != 5)
			continue;
		if ((strcasecmp(soc, "all") && strcasecmp(soc, g_soc)) ||
		    !strstr(where, "offline"))
			continue;
		if (dp != NOCELL)
			each_subkey(&g_sys, dp, pkg_cb, &pf);
		if (!pf.hit)
			finding(0, "BOOT-SET-NOT-STAGED", pkg,
				"%s (%s) is in the boot set of %s but not in this Windows. If it is meant for this Windows build, run the driver injection again.",
				"%s（%s）在 %s 的启动集里，但没有装进这份 Windows。如果它适用于这个版本，请重新执行驱动注入。",
				pkg, inf, g_soc);
	}
	fclose(f);
}

/* Boot-start services that are not ours: every one must load, or no start. */
static int bootstart_cb(const struct buf *h, uint32_t key, const char *name,
			void *ctx)
{
	uint32_t start = 99, type = 0, errctl = 1;
	char rel[400], path[900], group[64];
	struct pe pe;
	int rc;

	(void)ctx;
	if (get_dword(h, key, "Start", &start) || start != 0)
		return 0;
	for (rc = 0; rc < g_nseen; rc++)
		if (!strcasecmp(g_seen[rc], name))
			return 0;
	get_dword(h, key, "Type", &type);
	if (!(type & 3)) /* kernel or file system driver only */
		return 0;
	image_rel(key, name, rel, sizeof(rel));
	win_path(path, sizeof(path), rel);
	rc = pe_open(path, &pe);
	/* the loader gives up only for ErrorControl 3 (critical) */
	get_dword(h, key, "ErrorControl", &errctl);
	if (rc == -1)
		finding(errctl >= 3, "BOOTSTART-FILE-MISSING", name,
			"Boot-start driver %s points to %s, which does not exist. If Windows needs it to start, the first start stops (0xc000000e or 0xc0000098).",
			"开机即加载的驱动 %s 指向 %s，但该文件不存在。如果启动离不开它，第一次启动就会停住（0xc000000e 或 0xc0000098）。",
			name, rel);
	else if (rc || pe.machine != 0xaa64)
		finding(1, "BOOTSTART-WRONG-ARCH", name,
			"Boot-start driver %s (%s) is not ARM64.",
			"开机即加载的驱动 %s（%s）不是 ARM64。", name, rel);
	else
		check_imports(name, &pe, 0);
	free(pe.b.p);
	get_string(h, key, "Group", group, sizeof(group));
	if (!strcasecmp(group, "Early-Launch") && strcasecmp(name, "WdBoot"))
		finding(0, "ELAM-THIRD-PARTY", name,
			"%s is an early-launch antimalware driver of another vendor; it judges our test-signed boot drivers.",
			"%s 是第三方的早期启动反恶意软件驱动，它会审查我们测试签名的启动驱动。",
			name);
	return 0;
}

/* Two of our packages claiming one ACPI ID (RK3588 has had two NVMe/USB sets) */
static int acpi_cb(const struct buf *h, uint32_t key, const char *name,
		   void *ctx)
{
	size_t nk = cell(h, key), vl;
	unsigned n, i, oem = 0;

	(void)ctx;
	if (!nk)
		return 0;
	n = rd32(h, nk + 0x24);
	vl = cell(h, rd32(h, nk + 0x28));
	for (i = 0; vl && i < n; i++) {
		size_t vk = cell(h, rd32(h, vl + 4 * i));

		if (vk && vk + 0x18 < h->n && !memcmp(h->p + vk, "vk", 2) &&
		    tolower(h->p[vk + 0x14]) == 'o' &&
		    tolower(h->p[vk + 0x14 + ((rd16(h, vk + 0x10) & 1) ? 1 : 2)]) == 'e')
			oem++;
	}
	if (oem > 1)
		finding(0, "ACPI-ID-TWICE", name,
			"%u injected driver packages match ACPI\\%s; Windows picks one by rank and date, maybe not the one you want. Remove the extra package.",
			"有 %u 个注入的驱动包同时匹配 ACPI\\%s；Windows 按等级和日期挑一个，不一定是想要的那个。请去掉多余的包。",
			oem, name);
	return 0;
}

/* testsigning in the BCD store, which is a hive too */
struct bcd_ctx {
	int osloaders, testsign;
};

static int bcd_cb(const struct buf *h, uint32_t key, const char *name,
		  void *ctx)
{
	struct bcd_ctx *c = ctx;
	uint32_t type = 0, e;
	uint32_t d = open_key(h, key, "Description");
	const uint8_t *v;

	(void)name;
	if (d == NOCELL || get_dword(h, d, "Type", &type))
		return 0;
	if (type != 0x10200003) /* Windows boot loader application */
		return 0;
	c->osloaders++;
	e = open_key(h, key, "Elements\\16000049"); /* AllowPrereleaseSignatures */
	if (e != NOCELL && get_value(h, e, "Element", NULL, &v) >= 1 && v[0])
		c->testsign++;
	return 0;
}

static void check_bcd(const char *path)
{
	struct buf b;
	struct bcd_ctx c = { 0, 0 };
	uint32_t objs;

	if (slurp(path, &b) || hive_root(&b) == NOCELL) {
		finding(1, "BCD-UNREADABLE", "BCD",
			"The boot configuration (%s) is missing or damaged. Run bcdboot again.",
			"引导配置（%s）不存在或已损坏。请重新运行 bcdboot。", path);
		free(b.p);
		return;
	}
	objs = open_key(&b, hive_root(&b), "Objects");
	if (objs != NOCELL)
		each_subkey(&b, objs, bcd_cb, &c);
	if (!c.osloaders)
		finding(1, "BCD-NO-LOADER", "BCD",
			"The boot configuration has no Windows entry. Run bcdboot again.",
			"引导配置里没有 Windows 启动项。请重新运行 bcdboot。");
	else if (c.testsign < c.osloaders)
		finding(1, "BCD-TESTSIGNING", "BCD",
			"Test signing is off in %d of %d boot entries. Our drivers are test-signed: the first start would end in 0xc0000428. Run: bcdedit /store <BCD> /set {default} testsigning on",
			"%d/%d 个启动项没有打开测试签名。我们的驱动是测试签名的，第一次启动会停在 0xc0000428。请运行：bcdedit /store <BCD> /set {default} testsigning on",
			c.osloaders - c.testsign, c.osloaders);
	free(b.p);
}

static void usage(void)
{
	fprintf(stderr,
		"usage: woa-precheck --windows DIR --bcd FILE --services TSV [--boot-set TSV] [--soc RK3576] [--out FILE] [--system HIVE] [--software HIVE]\n");
	exit(1);
}

int main(int argc, char **argv)
{
	const char *bcd = NULL, *tsv = NULL, *out = NULL;
	const char *sysf = NULL, *swf = NULL, *svcs = NULL;
	char path[900], s[64];
	uint32_t sel, cur = 1, k;
	struct pe pe;
	int i, rc;

	for (i = 1; i + 1 < argc; i += 2) {
		if (!strcmp(argv[i], "--windows"))
			g_win = argv[i + 1];
		else if (!strcmp(argv[i], "--bcd"))
			bcd = argv[i + 1];
		else if (!strcmp(argv[i], "--boot-set"))
			tsv = argv[i + 1];
		else if (!strcmp(argv[i], "--soc"))
			g_soc = argv[i + 1];
		else if (!strcmp(argv[i], "--out"))
			out = argv[i + 1];
		else if (!strcmp(argv[i], "--services"))
			svcs = argv[i + 1];
		else if (!strcmp(argv[i], "--system"))
			sysf = argv[i + 1];
		else if (!strcmp(argv[i], "--software"))
			swf = argv[i + 1];
		else
			usage();
	}
	if (!g_win || !bcd || !svcs || i != argc)
		usage();
	if (out)
		g_out = fopen(out, "wb");

	win_path(path, sizeof(path), "System32\\config\\SYSTEM");
	if (sysf)
		snprintf(path, sizeof(path), "%s", sysf);
	if (slurp(path, &g_sys) || hive_root(&g_sys) == NOCELL) {
		finding(1, "SYSTEM-HIVE", "SYSTEM",
			"The SYSTEM registry of the new Windows cannot be read (%s). The image was not applied completely; deploy again.",
			"读不到新 Windows 的 SYSTEM 注册表（%s）。镜像没有完整写入，请重新部署。",
			path);
		goto done;
	}
	sel = open_key(&g_sys, hive_root(&g_sys), "Select");
	if (sel != NOCELL)
		get_dword(&g_sys, sel, "Current", &cur);
	snprintf(s, sizeof(s), "ControlSet%03u", cur);
	g_cs = open_key(&g_sys, hive_root(&g_sys), s);
	if (g_cs == NOCELL) {
		finding(1, "SYSTEM-HIVE", s,
			"The SYSTEM registry has no %s. Deploy again.",
			"SYSTEM 注册表里没有 %s。请重新部署。", s);
		goto done;
	}

	win_path(path, sizeof(path), "System32\\config\\SOFTWARE");
	if (swf)
		snprintf(path, sizeof(path), "%s", swf);
	if (!slurp(path, &g_sw) && hive_root(&g_sw) != NOCELL) {
		k = open_key(&g_sw, hive_root(&g_sw),
			     "Microsoft\\Windows NT\\CurrentVersion");
		if (k != NOCELL &&
		    !get_string(&g_sw, k, "CurrentBuildNumber", s, sizeof(s)))
			g_build = (unsigned)atoi(s);
	}
	if (!g_build)
		finding(0, "BUILD-UNKNOWN", "SOFTWARE",
			"The Windows build number cannot be read; build range rules were skipped.",
			"读不到 Windows 的版本号，已跳过版本范围检查。");

	win_path(path, sizeof(path), "System32\\ntoskrnl.exe");
	rc = pe_open(path, &pe);
	if (rc || pe.machine != 0xaa64)
		finding(1, "NOT-ARM64-WINDOWS", "ntoskrnl.exe",
			"This is not an ARM64 Windows (the kernel is missing or of another architecture). Use an ARM64 ISO.",
			"这不是 ARM64 版 Windows（内核缺失或是别的架构）。请使用 ARM64 的 ISO。");
	free(pe.b.p);

	check_bcd(bcd);
	check_services(svcs);
	if (tsv)
		check_boot_set(tsv);

	/*
	 * The inbox NVMe driver hangs Windows on the RK3588; rk3xnvme takes
	 * its place. Not every deployment path turns stornvme off yet, so
	 * this warns.
	 */
	if (!strcasecmp(g_soc, "RK3588") &&
	    open_key(&g_sys, g_cs, "Services\\rk3xnvme") != NOCELL) {
		uint32_t st = 99;

		k = open_key(&g_sys, g_cs, "Services\\stornvme");
		if (k != NOCELL && !get_dword(&g_sys, k, "Start", &st) && st != 4)
			finding(0, "STORNVME-ON-RK3588", "stornvme",
				"The NVMe driver of Windows (stornvme, Start=%u) is still on beside rk3xnvme. On the RK3588 it can hang Windows when an NVMe drive is fitted; run win10-nvme.cmd on this Windows, or take the drive out for the first start.",
				"Windows 自带的 NVMe 驱动（stornvme，Start=%u）还开着，和 rk3xnvme 并存。在 RK3588 上装着 NVMe 盘时它可能让 Windows 卡死；请对这份 Windows 运行 win10-nvme.cmd，或者第一次启动时先拔掉 NVMe 盘。",
				st);
	}

	k = open_key(&g_sys, g_cs, "Services");
	if (k != NOCELL)
		each_subkey(&g_sys, k, bootstart_cb, NULL);
	k = open_key(&g_sys, hive_root(&g_sys), "DriverDatabase\\DeviceIds\\ACPI");
	if (k != NOCELL)
		each_subkey(&g_sys, k, acpi_cb, NULL);

	win_path(path, sizeof(path), "WinSxS\\pending.xml");
	if (exists_ci(path))
		finding(0, "PENDING-ACTIONS", "pending.xml",
			"Servicing actions are pending in the image; the first start will take longer and can roll back. Do not switch the board off.",
			"镜像里有未完成的组件维护操作；第一次启动会更久，也可能回滚。期间不要断电。");

done:
	if (n_block) {
		emit_line("");
		emit_line("DO NOT RESTART YET. This Windows would not start: see the lines marked \"block\" above, do what they say, then run the check again.");
		emit_line("先不要重启。这份 Windows 现在启动不了：请看上面标着 block 的几行，按说明处理后再检查一次。");
	}
	if (g_out)
		fclose(g_out);
	fprintf(stderr, "woa-precheck: %d block, %d warn\n", n_block, n_warn);
	return n_block ? 2 : 0;
}
