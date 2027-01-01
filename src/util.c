/* Small helpers: formatting, dates, character sets, directory lists */
#include "ccc.h"

LONG gmtoff;

static const char *const str_en[] = {
#define STR(id, en, sv) en,
#include "strings.h"
#undef STR
};
static const char *const str_sv[] = {
#define STR(id, en, sv) sv,
#include "strings.h"
#undef STR
};
extern BOOL swedish;
const char *S(int id) { return swedish ? str_sv[id] : str_en[id]; }

/* %s %ld %lu %lx %c %%, with optional 0 and width. Always terminates. */
void vfmt(char *b, ULONG size, const char *f, va_list ap)
{
	char *e = b + size - 1, tmp[12];

	while (*f && b < e) {
		const char *s;
		int width = 0, len;
		char pad = ' ';

		if (*f != '%') { *b++ = *f++; continue; }
		f++;
		if (*f == '0') { pad = '0'; f++; }
		while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
		if (*f == 'l') f++;
		if (!*f) break;
		switch (*f) {
		case 's': s = va_arg(ap, char *); if (!s) s = ""; break;
		case 'c': tmp[0] = va_arg(ap, int); tmp[1] = 0; s = tmp; break;
		case 'd': case 'u': case 'x': {
			ULONG v = va_arg(ap, ULONG), base = *f == 'x' ? 16 : 10;
			BOOL neg = *f == 'd' && (LONG)v < 0;
			char *p = tmp + 11;
			if (neg) v = -v;
			*p = 0;
			do { *--p = "0123456789ABCDEF"[v % base]; v /= base; } while (v);
			if (neg) *--p = '-';
			s = p;
			break; }
		default: tmp[0] = *f; tmp[1] = 0; s = tmp;
		}
		f++;
		len = strlen(s);
		while (width-- > len && b < e) *b++ = pad;
		while (*s && b < e) *b++ = *s++;
	}
	*b = 0;
}

void fmt(char *b, ULONG size, const char *f, ...)
{
	va_list ap;
	va_start(ap, f);
	vfmt(b, size, f, ap);
	va_end(ap);
}

void scopy(char *d, const char *s, ULONG size)
{
	while (--size && *s) *d++ = *s++;
	*d = 0;
}

void human(char *b, ULONG n)
{
	if (n == 0xffffffff) strcpy(b, ">4G");
	else if (n < 100000) fmt(b, 12, "%lu", n);
	else if (n < 10240000) fmt(b, 12, "%luK", n >> 10);
	else fmt(b, 12, "%lu.%luM", n >> 20, ((n >> 10) & 1023) * 10 >> 10);
}

ULONG ticks(void)
{
	struct DateStamp d;
	DateStamp(&d);
	return (d.ds_Days * 1440 + d.ds_Minute) * 3000 + d.ds_Tick;
}

ULONG now_secs(void)
{
	struct DateStamp d;
	DateStamp(&d);
	return d.ds_Days * 86400 + d.ds_Minute * 60 + d.ds_Tick / 50;
}

static BOOL leap(int y) { return !(y & 3) && (y % 100 || !(y % 400)); }
static const UBYTE mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

ULONG mkdate(int y, int mo, int d, int h, int mi, int s)
{
	ULONG days = 0;
	int i;

	if (y < 1978 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 24 || mi > 59) return 0;
	for (i = 1978; i < y; i++) days += leap(i) ? 366 : 365;
	for (i = 1; i < mo; i++) days += mdays[i - 1] + (i == 2 && leap(y));
	return (days + d - 1) * 86400 + h * 3600L + mi * 60 + s;
}

void fmtdate(char *b, ULONG t, BOOL withtime)
{
	ULONG days = t / 86400, rest = t % 86400;
	int y = 1978, m = 0, n;

	if (!t) { *b = 0; return; }
	while (days >= (ULONG)(n = leap(y) ? 366 : 365)) { days -= n; y++; }
	while (days >= (ULONG)(n = mdays[m] + (m == 1 && leap(y)))) { days -= n; m++; }
	fmt(b, 20, "%04ld-%02ld-%02ld", (LONG)y, (LONG)m + 1, days + 1);
	if (withtime) fmt(b + 10, 10, " %02ld:%02ld", rest / 3600, rest / 60 % 60);
}

/* Decodes one UTF-8 character. Returns its length, 0 if invalid. */
static int u8(const UBYTE *s, ULONG *cp)
{
	int n, i;
	if (*s < 0x80) { *cp = *s; return 1; }
	if (*s >= 0xc2 && *s < 0xe0) { n = 2; *cp = *s & 0x1f; }
	else if ((*s & 0xf0) == 0xe0) { n = 3; *cp = *s & 0x0f; }
	else if (*s >= 0xf0 && *s < 0xf5) { n = 4; *cp = *s & 7; }
	else return 0;
	for (i = 1; i < n; i++) {
		if ((s[i] & 0xc0) != 0x80) return 0;
		*cp = *cp << 6 | (s[i] & 0x3f);
	}
	return n;
}

BOOL is_utf8(const char *s)
{
	BOOL high = FALSE;
	ULONG c;
	while (*s) {
		int n = u8((const UBYTE *)s, &c);
		if (!n) return FALSE;
		if (n > 1) high = TRUE;
		s += n;
	}
	return high;
}

void utf8_to_latin(char *d, const char *s, ULONG size)
{
	char *start = d;
	ULONG c;
	while (*s && --size) {
		int n = u8((const UBYTE *)s, &c);
		if (!n) { c = (UBYTE)*s; n = 1; }
		s += n;
		/* macOS sends a base letter plus a combining accent */
		if (c >= 0x300 && c < 0x370 && d > start) {
			static const char from[] = "aoAOaAeEuU";
			static const UBYTE acc[] = { 8, 8, 8, 8, 10, 10, 1, 1, 8, 8 };
			static const UBYTE to[] = { 0xe4, 0xf6, 0xc4, 0xd6, 0xe5, 0xc5, 0xe9, 0xc9, 0xfc, 0xdc };
			int i;
			for (i = 0; i < 10; i++)
				if (d[-1] == from[i] && c - 0x300 == acc[i]) { d[-1] = to[i]; break; }
			size++;
			continue;
		}
		*d++ = c < 256 ? c : '_';
	}
	*d = 0;
}

BOOL latin_to_utf8(char *d, const char *s, ULONG size)
{
	while (*s) {
		UBYTE c = *s++;
		if (size < 3) { *d = 0; return FALSE; }
		if (c < 0x80) { *d++ = c; size--; }
		else { *d++ = 0xc0 | c >> 6; *d++ = 0x80 | (c & 0x3f); size -= 2; }
	}
	*d = 0;
	return TRUE;
}

ULONG parse_ulong(const char *s)
{
	ULONG v = 0;
	while (*s >= '0' && *s <= '9') {
		ULONG c = *s++ - '0';
		if (v > 429496729 || (v == 429496729 && c > 4)) return 0xffffffff;
		v = v * 10 + c;
	}
	return v;
}

BOOL match_pattern(const char *pat, const char *name)
{
	char buf[260];
	char p[128];
	/* accept the * wildcard people know from other systems */
	if (!strcmp(pat, "*")) pat = "#?";
	else if (!strncmp(pat, "*.", 2)) { fmt(p, sizeof p, "#?%s", pat + 1); pat = p; }
	if (strlen(pat) > 126 || ParsePatternNoCase((STRPTR)pat, buf, sizeof buf) < 0) return FALSE;
	return MatchPatternNoCase(buf, (STRPTR)name) != 0;
}

BOOL raw_join(char *d, const char *dir, const char *name, ULONG size)
{
	ULONG l = strlen(dir);
	if (l + strlen(name) + 2 > size) return FALSE;
	memmove(d, dir, l);
	if (!l || d[l - 1] != '/') d[l++] = '/';
	strcpy(d + l, name);
	return TRUE;
}

/* ---- lists ---- */
struct DirList *dl_new(void)
{
	struct DirList *l = AllocVec(sizeof *l, MEMF_CLEAR);
	if (!l) return NULL;
	NewList(&l->list);
	if (!(l->pool = CreatePool(MEMF_ANY, 4096, 2048))) { FreeVec(l); return NULL; }
	return l;
}

void dl_free(struct DirList *l)
{
	if (!l) return;
	DeletePool(l->pool);
	FreeVec(l);
}

struct Entry *dl_add(struct DirList *l, const char *raw, const char *disp, ULONG size,
		     ULONG date, UWORD mode, BOOL isdir, BOOL islink)
{
	ULONG a = strlen(disp) + 1, b = strcmp(raw, disp) ? strlen(raw) + 1 : 0;
	struct Entry *e = AllocPooled(l->pool, (sizeof *e + a + b + 3) & ~3);

	if (!e) return NULL;
	memset(e, 0, sizeof *e);
	e->node.ln_Name = strcpy((char *)(e + 1), disp);
	e->raw = b ? strcpy((char *)(e + 1) + a, raw) : e->node.ln_Name;
	e->size = size;
	e->date = date;
	e->mode = mode;
	e->isdir = isdir;
	e->islink = islink;
	AddTail(&l->list, &e->node);
	l->count++;
	return e;
}

static int cmp(struct Entry *a, struct Entry *b, int mode)
{
	if (a->isdir != b->isdir) return a->isdir ? -1 : 1;
	if (mode == SORT_SIZE && a->size != b->size) return a->size > b->size ? -1 : 1;
	if (mode == SORT_DATE && a->date != b->date) return a->date > b->date ? -1 : 1;
	return Stricmp(a->node.ln_Name, b->node.ln_Name);
}

void dl_sort(struct DirList *l, int mode)
{
	ULONG n = l->count, i, j, gap = 1;
	struct Entry **v, *t;
	struct Node *nd;

	if (n < 2 || !(v = AllocVec(n * sizeof *v, MEMF_ANY))) return;
	for (i = 0, nd = l->list.lh_Head; nd->ln_Succ; nd = nd->ln_Succ) v[i++] = (struct Entry *)nd;
	while (gap < n / 3) gap = gap * 3 + 1;
	for (; gap; gap /= 3)
		for (i = gap; i < n; i++) {
			t = v[i];
			for (j = i; j >= gap && cmp(v[j - gap], t, mode) > 0; j -= gap) v[j] = v[j - gap];
			v[j] = t;
		}
	NewList(&l->list);
	for (i = 0; i < n; i++) AddTail(&l->list, &v[i]->node);
	FreeVec(v);
}
