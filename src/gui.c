/* The main window. One task, one window, plain GadTools. */
#include "ccc.h"

struct Window *win;
struct Screen *scr;
struct DrawInfo *dri;
APTR vi;
volatile BOOL aborted;
BOOL quitting;
int busy;
BPTR logfile;

enum { G_PAR, G_PAR1, G_PATH, G_PATH1, G_LV, G_LV1, G_INFO, G_INFO1, G_LOG, G_BTN,
       G_BTNEND = G_BTN + 8 };
enum { B_CONNECT, B_UP, B_DOWN, B_VIEW, B_RENAME, B_DELETE, B_MKDIR, B_ABORT };
enum { M_CONNECT = 1, M_DISCONNECT, M_COMMAND, M_ABOUT, M_QUIT, M_UP, M_DOWN, M_VIEW, M_RENAME, M_DELETE,
       M_MKDIR, M_CHMOD, M_REFRESH, M_ALL, M_NONE, M_INVERT, M_PATTERN, M_SORT0, M_SORT1, M_SORT2,
       M_EX0, M_EX1, M_EX2, M_EX3, M_EX4, M_HIDDEN, M_KEEP, M_SAVE };

struct Pane {
	struct DirList *dl;
	char path[PATHLEN];		/* remote: raw server bytes */
	struct Hook hook;
	WORD x, w, miny, itemh;
	LONG lastclick;
	ULONG secs, mics;
	char info[80];
};
static struct Pane pane[2];		/* 0 = local, 1 = remote */
static int active;
static struct Gadget *glist, *gads[G_BTNEND];
static int nadded;		/* how many gadgets the window holds of ours */
static struct Menu *menu;
static struct TextFont *font;
static WORD fw, fh;
static WORD sx, sy, sw, sh;		/* status bar */
static char status[160];
static WORD percent = -1;
static struct List loglist;
static int nlog;
#define MAXLOG 100

static void clicked(int side, UWORD code, ULONG s, ULONG m);
static void command(int id);

/* ---- status bar and log ---- */
static void fit(struct RastPort *rp, const char *s, WORD width)
{
	struct TextExtent te;
	Text(rp, (STRPTR)s, TextFit(rp, (STRPTR)s, strlen(s), &te, NULL, 1, width, fh + 2));
}

static void draw_status(void)
{
	struct RastPort *rp;
	WORD split;
	if (!win) return;
	rp = win->RPort;
	split = percent >= 0 ? (LONG)sw * percent / 100 : 0;
	SetFont(rp, font);
	SetDrMd(rp, JAM1);
	if (split) { SetAPen(rp, dri->dri_Pens[FILLPEN]); RectFill(rp, sx, sy, sx + split - 1, sy + sh - 1); }
	if (split < sw) { SetAPen(rp, dri->dri_Pens[BACKGROUNDPEN]); RectFill(rp, sx + split, sy, sx + sw - 1, sy + sh - 1); }
	SetAPen(rp, dri->dri_Pens[TEXTPEN]);
	Move(rp, sx + 3, sy + 1 + font->tf_Baseline);
	fit(rp, status, sw - 6);
}

void gui_status(const char *f, ...)
{
	va_list ap;
	va_start(ap, f);
	vfmt(status, sizeof status, f, ap);
	va_end(ap);
	percent = -1;
	draw_status();
}

void gui_log(const char *f, ...)
{
	char b[256], *p;
	struct Node *n;
	va_list ap;

	va_start(ap, f);
	vfmt(b, sizeof b, f, ap);
	va_end(ap);
	for (p = b; *p; p++) if ((UBYTE)*p < 32) *p = ' ';
	if (logfile) { FPuts(logfile, b); FPutC(logfile, 10); Flush(logfile); }
	if (!(n = AllocVec(sizeof *n + (p - b) + 1, MEMF_CLEAR))) return;
	n->ln_Name = strcpy((char *)(n + 1), b);
	if (win) GT_SetGadgetAttrs(gads[G_LOG], win, NULL, GTLV_Labels, ~0, TAG_DONE);
	if (nlog == MAXLOG) FreeVec(RemHead(&loglist)); else nlog++;
	AddTail(&loglist, n);
	if (win) GT_SetGadgetAttrs(gads[G_LOG], win, NULL, GTLV_Labels, (ULONG)&loglist, GTLV_Top, nlog, TAG_DONE);
}

void gui_progress(const char *name, ULONG done, ULONG total, ULONG start, ULONG from, BOOL force)
{
	static ULONG last;
	ULONG now = ticks(), t, rate, moved = done - from;
	char a[12], b[12], c[12], eta[16] = "", left[24] = "";

	if (!name) { percent = -1; return; }
	if (!force && now - last < 25) return;
	last = now;
	t = now - start;
	if (!t) t = 1;
	rate = moved > 80000000 ? moved / t * 50 : moved * 50 / t;
	human(a, done);
	human(b, total);
	human(c, rate);
	if (rate && total > done) {
		ULONG s = (total - done) / rate;
		fmt(eta, sizeof eta, " %lu:%02lu", s / 60, s % 60);
	}
	if (qcount) fmt(left, sizeof left, S(S_LEFT), qcount);
	fmt(status, sizeof status, "%s  %s/%s  %s/s%s%s", name, a, b, c, eta, left);
	percent = !total ? 0 : total > 1000000 ? done / (total / 100) : done * 100 / total;
	if (percent > 100) percent = 100;
	draw_status();
}

/* ---- panes ---- */
static void draw_entry(struct Pane *p, struct RastPort *rp, struct Entry *e, WORD x0, WORD y0, WORD x1, WORD y1)
{
	UWORD *pens = dri->dri_Pens;
	char t[20];
	WORD w = x1 - x0 + 1, base = y0 + font->tf_Baseline + (y1 - y0 + 1 - fh) / 2, right = x1 - 2;

	SetFont(rp, font);
	SetDrMd(rp, JAM1);
	SetAPen(rp, pens[e->sel ? FILLPEN : BACKGROUNDPEN]);
	RectFill(rp, x0, y0, x1, y1);
	SetAPen(rp, pens[e->sel ? FILLTEXTPEN : TEXTPEN]);
	if (w > fw * 36) {			/* room for the date */
		BOOL tim = w > fw * 46;
		fmtdate(t, e->date, tim);
		right -= fw * (tim ? 16 : 10);
		Move(rp, right, base);
		Text(rp, t, strlen(t));
		right -= fw;
	}
	if (!(p == &pane[0] && !p->path[0])) {
		if (e->isdir) strcpy(t, "Dir"); else if (e->islink) strcpy(t, "Link"); else human(t, e->size);
		Move(rp, right - TextLength(rp, t, strlen(t)), base);
		Text(rp, t, strlen(t));
		right -= fw * 8;
	}
	if (e->isdir && !e->sel) SetAPen(rp, pens[HIGHLIGHTTEXTPEN]);
	Move(rp, x0 + 2, base);
	fit(rp, e->node.ln_Name, right - x0 - 2);
}

static ULONG render(REG(a0, struct Hook *h), REG(a2, struct Node *n), REG(a1, struct LVDrawMsg *m))
{
	struct Pane *p = h->h_Data;
	if (m->lvdm_MethodID != LV_DRAW) return LVCB_UNKNOWN;
	if (m->lvdm_Bounds.MinY < p->miny) p->miny = m->lvdm_Bounds.MinY;
	p->itemh = m->lvdm_Bounds.MaxY - m->lvdm_Bounds.MinY + 1;
	p->x = m->lvdm_Bounds.MinX;
	p->w = m->lvdm_Bounds.MaxX - m->lvdm_Bounds.MinX + 1;
	draw_entry(p, m->lvdm_RastPort, (struct Entry *)n, m->lvdm_Bounds.MinX, m->lvdm_Bounds.MinY,
		   m->lvdm_Bounds.MaxX, m->lvdm_Bounds.MaxY);
	return LVCB_OK;
}

static void pane_info(int side)
{
	struct Pane *p = &pane[side];
	struct Node *n;
	ULONG sel = 0, bytes = 0;
	char h[12];

	if (p->dl) for (n = p->dl->list.lh_Head; n->ln_Succ; n = n->ln_Succ) {
		struct Entry *e = (struct Entry *)n;
		if (e->sel) { sel++; bytes = bytes + e->size < bytes ? 0xffffffff : bytes + e->size; }
	}
	human(h, bytes);
	if (side && !p->dl) scopy(p->info, S(S_NOTCONN), sizeof p->info);
	else fmt(p->info, sizeof p->info, S(S_INFO), sel, p->dl ? p->dl->count : 0, h);
	if (win) GT_SetGadgetAttrs(gads[G_INFO + side], win, NULL, GTTX_Text, (ULONG)p->info, TAG_DONE);
}

static void pane_detach(int side)
{
	if (win) GT_SetGadgetAttrs(gads[G_LV + side], win, NULL, GTLV_Labels, ~0, TAG_DONE);
}

static void pane_attach(int side, LONG top)
{
	struct Pane *p = &pane[side];
	if (win) {
		if (top >= 0) GT_SetGadgetAttrs(gads[G_LV + side], win, NULL, GTLV_Labels, p->dl ? (ULONG)&p->dl->list : 0, GTLV_Top, top, TAG_DONE);
		else GT_SetGadgetAttrs(gads[G_LV + side], win, NULL, GTLV_Labels, p->dl ? (ULONG)&p->dl->list : 0, TAG_DONE);
	}
	pane_info(side);
}

static LONG pane_top(int side)
{
	LONG top = 0;
	if (win && GT_GetGadgetAttrs(gads[G_LV + side], win, NULL, GTLV_Top, (ULONG)&top, TAG_DONE) != 1) return -1;
	return top;
}

static void show_path(int side)
{
	char t[PATHLEN];
	if (side) ftp_todisp(t, pane[1].path, sizeof t); else strcpy(t, pane[0].path);
	if (win) GT_SetGadgetAttrs(gads[G_PATH + side], win, NULL, GTST_String, (ULONG)t, TAG_DONE);
}

static void pane_set(int side, struct DirList *dl, const char *path)
{
	struct Pane *p = &pane[side];
	LONG top = strcmp(path, p->path) ? 0 : pane_top(side);

	if (!prefs.hidden && dl) {		/* .files and .info files */
		struct Node *n, *next;
		for (n = dl->list.lh_Head; (next = n->ln_Succ); n = next) {
			int l = strlen(n->ln_Name);
			if ((side && n->ln_Name[0] == '.') || (!side && l > 5 && !Stricmp(n->ln_Name + l - 5, ".info"))) { Remove(n); dl->count--; }
		}
	}
	if (dl) dl_sort(dl, prefs.sort);
	pane_detach(side);
	dl_free(p->dl);
	p->dl = dl;
	p->lastclick = -1;
	if (path != p->path) scopy(p->path, path, PATHLEN);
	show_path(side);
	pane_attach(side, top < 0 ? 0 : top);
}

static BOOL begin(void)
{
	if (busy) { DisplayBeep(scr); return FALSE; }
	busy++;
	aborted = FALSE;
	gui_state();
	return TRUE;
}

static void end(void)
{
	busy--;
	aborted = FALSE;
	gui_state();
}

BOOL gui_chdir(BOOL remote, const char *to)
{
	struct DirList *dl;
	char path[PATHLEN];
	LONG r;

	scopy(path, to, PATHLEN);
	if (remote && !begin()) return FALSE;
	if (!(dl = dl_new())) { if (remote) end(); return FALSE; }
	if (remote) {
		if ((r = ftp_ensure()) == 1) {
			char t[120];
			ftp_todisp(t, path, sizeof t);
			gui_status("%s", t);
			if (!path[0] && !ftp_pwd(path)) r = 0;
			if (r == 1) r = ftp_list(path, dl);
			if (r == 1 && (path[0] != '/' || strstr(path, ".."))) ftp_pwd(path);
		}
		if (r == 1) gui_status("%s", S(S_READY));
		else gui_status(S(S_OPFAIL), aborted ? S(S_ABORTED) : neterr[0] ? neterr : S(S_LISTFAIL));
		end();
	} else {
		/* a full, absolute path however it was typed */
		if (*path) {
			BPTR l = Lock(path, ACCESS_READ);
			if (l) { NameFromLock(l, path, PATHLEN); UnLock(l); }
		}
		if (!(r = loc_scan(dl, path))) gui_status(S(S_CANTREAD), path);
	}
	if (r != 1) { dl_free(dl); show_path(remote); return FALSE; }
	pane_set(remote ? 1 : 0, dl, path);
	return TRUE;
}

void gui_refresh(BOOL remote)
{
	char t[PATHLEN];
	strcpy(t, pane[remote ? 1 : 0].path);
	gui_chdir(remote, t);
}

static void parent(int side)
{
	char t[PATHLEN], *p;
	if (side && !pane[1].dl) return;
	strcpy(t, pane[side].path);
	if (!side) { if (loc_parent(t)) gui_chdir(FALSE, t); return; }
	if ((p = strrchr(t, '/')) && p[1]) { p[p == t] = 0; gui_chdir(TRUE, t); }
}

void gui_select(BOOL remote, int how, const char *pat)
{
	int side = remote ? 1 : 0;
	struct Node *n;
	LONG top;
	if (!pane[side].dl) return;
	top = pane_top(side);
	pane_detach(side);
	for (n = pane[side].dl->list.lh_Head; n->ln_Succ; n = n->ln_Succ) {
		struct Entry *e = (struct Entry *)n;
		switch (how) {
		case 0: e->sel = 0; break;
		case 1: e->sel = 1; break;
		case 2: e->sel = !e->sel; break;
		case 3: if (match_pattern(pat, n->ln_Name)) e->sel = 1;
		}
	}
	pane_attach(side, top);
}

/* The next selected entry after e (NULL = the first) */
static struct Entry *next_sel(int side, struct Entry *e)
{
	struct Node *n;
	if (!pane[side].dl) return NULL;
	n = e ? e->node.ln_Succ : pane[side].dl->list.lh_Head;
	for (; n->ln_Succ; n = n->ln_Succ) if (((struct Entry *)n)->sel) return (struct Entry *)n;
	return NULL;
}

/* Local and remote names for an entry on either side */
static BOOL names(int side, struct Entry *e, char *remote, char *local)
{
	char t[256];
	scopy(local, pane[0].path, PATHLEN);
	if (side) loc_safename(t, e->node.ln_Name, sizeof t);
	else scopy(t, e->node.ln_Name, sizeof t);
	if (!AddPart(local, t, PATHLEN)) return FALSE;
	if (!side) ftp_toraw(t, e->node.ln_Name, sizeof t);
	return raw_join(remote, pane[1].path, side ? e->raw : t, PATHLEN);
}

/* Only fills the queue, so it is fine to call during a transfer */
static void transfer(BOOL up, struct Entry *only)
{
	int side = up ? 0 : 1;
	struct Entry *e;
	char r[PATHLEN], l[PATHLEN];

	if (!pane[1].dl) { gui_status("%s", S(S_NOTCONN)); DisplayBeep(scr); return; }
	if (!pane[0].path[0]) { gui_status("%s", S(S_NOLOCAL)); DisplayBeep(scr); return; }
	if (!(e = only ? only : next_sel(side, NULL))) { gui_status("%s", S(S_NOSEL)); DisplayBeep(scr); return; }
	for (; e; e = only ? NULL : next_sel(side, e))
		if (names(side, e, r, l)) q_add(up, e->isdir, r, l, e->size, e->date, FALSE);
	if (!only) gui_select(!up, 0, NULL);
}
void gui_transfer(BOOL up) { transfer(up, NULL); }

static void view(int side, struct Entry *e)
{
	static UWORD serial;
	char r[PATHLEN], l[PATHLEN];
	if (!e || e->isdir) { DisplayBeep(scr); return; }
	if (!names(side, e, r, l)) return;
	if (side) {
		char *p;
		LONG x;
		if (!begin()) return;
		fmt(l, sizeof l, "T:ccc%ld-%s", (LONG)serial++, FilePart(l));
		for (p = l + 2; *p; p++)	/* this one goes on a command line */
			if (!((*p | 32) >= 'a' && (*p | 32) <= 'z') && !(*p >= '0' && *p <= '9') && *p != '.' && *p != '-') *p = '_';
		x = ftp_ensure();
		if (x == 1) x = xfer_view(r, l, e->size);
		gui_status("%s", S(x == 1 ? S_READY : aborted ? S_ABORTED : S_NOTCONN));
		if (x != 1 && x != -9) { gui_status(S(S_OPFAIL), neterr); DeleteFile(l); }
		end();
		if (x != 1) return;
	}
	loc_view(l, side);
}

static BOOL bad_name(const char *s)
{
	if (*s && !strpbrk(s, active ? "/\r\n" : "/:")) return FALSE;
	gui_status("%s", S(S_BADNAME));
	return TRUE;
}

/* Rename, delete, chmod and make directory, on the active side */
static void fileop(int op)
{
	int side = active;
	struct Entry *e = next_sel(side, NULL);
	char a[PATHLEN], b[PATHLEN], t[256] = "", raw[300];
	const char *err = NULL;
	LONG r = 1, count = 0;

	if (busy) { DisplayBeep(scr); gui_status("%s", S(S_BUSY)); return; }
	if (side && !pane[1].dl) { gui_status("%s", S(S_NOTCONN)); return; }
	if (!side && !pane[0].path[0]) { gui_status("%s", S(S_NOLOCAL)); return; }
	if (op != M_MKDIR && !e) { gui_status("%s", S(S_NOSEL)); DisplayBeep(scr); return; }
	switch (op) {
	case M_MKDIR:
		if (!ask_string(S(S_ASKDIR), t, 108, FALSE) || bad_name(t)) return;
		break;
	case M_CHMOD:
		if (!side) { DisplayBeep(scr); return; }
		if (e->mode) fmt(t, sizeof t, "%ld%ld%ld", (LONG)(e->mode >> 6 & 7), (LONG)(e->mode >> 3 & 7), (LONG)(e->mode & 7));
		if (!ask_string(S(S_ASKMODE), t, 5, FALSE)) return;
		if (strlen(t) < 3 || strspn(t, "01234567") != strlen(t)) { gui_status("%s", S(S_BADNAME)); return; }
		break;
	case M_DELETE:
		for (; e; e = next_sel(side, e)) count++;
		if (gui_ask(S(S_DELBUT), S(S_DELASK), count) != 1) return;
	}
	if (!begin()) return;
	neterr[0] = 0;
	if (side) r = ftp_ensure();
	if (r == 1 && op == M_MKDIR) {
		ftp_toraw(raw, t, sizeof raw);
		if (side) r = raw_join(a, pane[1].path, raw, PATHLEN) ? ftp_cmd("MKD %s", a) : 0;
		else {
			BPTR l;
			scopy(a, pane[0].path, PATHLEN);
			AddPart(a, t, PATHLEN);
			if ((l = CreateDir(a))) UnLock(l); else r = 0;
		}
		if (r >= 400) r = 0;
	} else if (r == 1) for (e = next_sel(side, NULL); e && r > 0 && !aborted; e = next_sel(side, e)) {
		if (side) { if (!raw_join(a, pane[1].path, e->raw, PATHLEN)) { r = 0; break; } }
		else { scopy(a, pane[0].path, PATHLEN); AddPart(a, e->node.ln_Name, PATHLEN); }
		if (op == M_DELETE) {
			if (side) r = ftp_delete(a, e->isdir && !e->islink, 0);
			else { gui_status(S(S_DELETING), e->node.ln_Name); r = loc_delete(a, 0); }
		} else if (op == M_CHMOD) r = ftp_cmd("SITE CHMOD %s %s", t, a);
		else {
			scopy(t, e->node.ln_Name, sizeof t);
			if (!ask_string(S(S_ASKNAME), t, side ? 200 : 108, FALSE)) break;
			if (!strcmp(t, e->node.ln_Name)) continue;
			if (bad_name(t)) { r = 0; err = S(S_BADNAME); break; }
			if (side) {
				ftp_toraw(raw, t, sizeof raw);
				if (!raw_join(b, pane[1].path, raw, PATHLEN)) { r = 0; break; }
				if ((r = ftp_cmd("RNFR %s", a)) == 350) r = ftp_cmd("RNTO %s", b);
			} else {
				scopy(b, pane[0].path, PATHLEN);
				AddPart(b, t, PATHLEN);
				r = Rename(a, b) != 0;
			}
		}
		if (r >= 400) r = 0;
	}
	if (r <= 0 && !err) {
		extern const char *ftp_reply_text(void);
		if (aborted) err = S(S_ABORTED);
		else if (side) err = r < 0 ? neterr : ftp_reply_text();
		else { Fault(IoErr(), NULL, t, sizeof t); err = t; }
	}
	scopy(b, err ? err : "", 200);
	end();
	if (!quitting && (!side || ftp_up)) gui_refresh(side);
	if (b[0]) gui_status(S(S_OPFAIL), b); else gui_status("%s", S(S_READY));
}

/* ---- connection ---- */
void gui_state(void)
{
	static char title[200];
	static const char *const how[] = { "", " (TLS)", " (TLS)" };
	if (!win) return;
	if (ftp_up) fmt(title, sizeof title, "CCC-FTP - %s@%s%s", cur.user[0] ? cur.user : "anonymous", cur.host, how[cur.sec]);
	else strcpy(title, "CCC-FTP " VERS);
	SetWindowTitles(win, title, (STRPTR)~0);
	GT_SetGadgetAttrs(gads[G_BTN + B_ABORT], win, NULL, GA_Disabled, !busy, TAG_DONE);
}

void gui_connect(struct Site *s)
{
	LONG r;
	struct Site copy = *s;
	if (!begin()) return;
	gui_status(S(S_LOOKUP), copy.host);
	r = ftp_open(&copy);
	if (r != 1) gui_status(S(S_OPFAIL), aborted ? S(S_ABORTED) : r ? neterr : S(S_LOGINFAIL));
	end();
	if (r != 1) return;
	if (copy.ldir[0]) gui_chdir(FALSE, copy.ldir);
	pane[1].path[0] = 0;
	if (copy.rdir[0] && gui_chdir(TRUE, copy.rdir)) return;
	gui_chdir(TRUE, "");
}

void gui_disconnect(void)
{
	if (busy) return;
	busy++;
	ftp_close();
	busy--;
	cur.host[0] = 0;		/* no automatic reconnect after this */
	pane_set(1, NULL, "");
	gui_state();
	gui_status("%s", S(S_NOTCONN));
}

/* ---- requesters ---- */
LONG gui_ask(const char *buttons, const char *f, ...)
{
	struct EasyStruct es;
	static char b[700];
	APTR arg = b;
	char *s, *d;
	WORD n = 0;
	va_list ap;
	va_start(ap, f);
	vfmt(b, sizeof b, f, ap);
	va_end(ap);
	/* a requester wider than the screen would not open at all */
	for (s = d = b; *s; s++) {
		if (*s == '\n') n = 0; else if (++n > scr->Width / fw - 8) continue;
		*d++ = *s;
	}
	*d = 0;
	es.es_StructSize = sizeof es;
	es.es_Flags = 0;
	es.es_Title = "CCC-FTP";
	es.es_TextFormat = "%s";
	es.es_GadgetFormat = (STRPTR)buttons;
	return EasyRequestArgs(win, &es, NULL, &arg);
}

/* Shows stars while the real text is collected in h_Data */
static ULONG pwedit(REG(a0, struct Hook *h), REG(a2, struct SGWork *w), REG(a1, ULONG *msg))
{
	char *real = h->h_Data;
	WORD old = strlen(real), pos = w->BufferPos;

	if (*msg != SGH_KEY) return *msg == SGH_CLICK ? ~0 : 0;
	switch (w->EditOp) {
	case EO_NOOP: case EO_MOVECURSOR: case EO_ENTER: case EO_BADFORMAT:
		return ~0;
	case EO_INSERTCHAR:
		if (pos < 1 || pos - 1 > old || old >= 62) break;
		memmove(real + pos, real + pos - 1, old - pos + 2);
		real[pos - 1] = w->Code;
		w->WorkBuffer[pos - 1] = '*';
		return ~0;
	case EO_REPLACECHAR:
		if (pos < 1 || pos > old) break;
		real[pos - 1] = w->Code;
		w->WorkBuffer[pos - 1] = '*';
		return ~0;
	default:
		if (w->NumChars == old) return ~0;
		if (w->NumChars > old || pos + old - w->NumChars > old) break;
		memmove(real + pos, real + pos + old - w->NumChars, w->NumChars - pos + 1);
		return ~0;
	}
	w->Actions = (w->Actions | SGA_BEEP) & ~SGA_USE;
	return ~0;
}

void pw_attach(struct Hook *h, char *real)
{
	h->h_Entry = (HOOKFUNC)pwedit;
	h->h_Data = real;
}

/* Next message for a dialog, keeping the main window painted meanwhile */
struct IntuiMessage *dlg_wait(struct Window *w)
{
	struct IntuiMessage *m;
	for (;;) {
		while ((m = GT_GetIMsg(win->UserPort))) {
			ULONG c = m->Class;
			GT_ReplyIMsg(m);
			if (c == IDCMP_REFRESHWINDOW) { GT_BeginRefresh(win); GT_EndRefresh(win, TRUE); draw_status(); }
			else if (c == IDCMP_NEWSIZE) gui_getsize();
		}
		while ((m = GT_GetIMsg(w->UserPort))) {
			if (m->Class != IDCMP_REFRESHWINDOW) return m;
			GT_ReplyIMsg(m);
			GT_BeginRefresh(w);
			GT_EndRefresh(w, TRUE);
		}
		Wait(1L << w->UserPort->mp_SigBit | 1L << win->UserPort->mp_SigBit);
	}
}

BOOL ask_string(const char *title, char *buf, ULONG size, BOOL secret)
{
	struct NewGadget ng;
	struct Gadget *gl = NULL, *gad, *str;
	struct Window *w = NULL;
	struct Hook hook;
	char real[64] = "";
	WORD W = fw * 44, x0 = scr->WBorLeft + 6, y0 = scr->WBorTop + scr->Font->ta_YSize + 5, bw = fw * 10;
	int res = -1;

	if (W > scr->Width - 20) W = scr->Width - 20;
	if (!(gad = CreateContext(&gl))) return FALSE;
	pw_attach(&hook, real);
	memset(&ng, 0, sizeof ng);
	ng.ng_VisualInfo = vi;
	ng.ng_TextAttr = scr->Font;
	ng.ng_LeftEdge = x0;
	ng.ng_TopEdge = y0;
	ng.ng_Width = W - 12;
	ng.ng_Height = fh + 6;
	ng.ng_GadgetID = 1;
	str = gad = CreateGadget(STRING_KIND, gad, &ng, GTST_MaxChars, size - 1, GTST_String, (ULONG)(secret ? "" : buf),
				 secret ? GTST_EditHook : TAG_IGNORE, (ULONG)&hook, TAG_DONE);
	ng.ng_TopEdge += fh + 12;
	ng.ng_Width = bw;
	ng.ng_GadgetText = (STRPTR)S(S_OK);
	ng.ng_GadgetID = 2;
	gad = CreateGadget(BUTTON_KIND, gad, &ng, TAG_DONE);
	ng.ng_LeftEdge = x0 + W - 12 - bw;
	ng.ng_GadgetText = (STRPTR)S(S_CANCEL);
	ng.ng_GadgetID = 3;
	gad = CreateGadget(BUTTON_KIND, gad, &ng, TAG_DONE);
	if (gad) w = OpenWindowTags(NULL, WA_Title, (ULONG)title, WA_PubScreen, (ULONG)scr, WA_InnerWidth, W,
		WA_InnerHeight, 2 * fh + 26, WA_AutoAdjust, TRUE, WA_Left, win->LeftEdge + (win->Width - W) / 2,
		WA_Top, win->TopEdge + win->Height / 3, WA_Gadgets, (ULONG)gl, WA_DragBar, TRUE, WA_DepthGadget, TRUE,
		WA_CloseGadget, TRUE, WA_Activate, TRUE, WA_SimpleRefresh, TRUE,
		WA_IDCMP, STRINGIDCMP | BUTTONIDCMP | IDCMP_CLOSEWINDOW | IDCMP_REFRESHWINDOW | IDCMP_VANILLAKEY, TAG_DONE);
	if (w) {
		GT_RefreshWindow(w, NULL);
		ActivateGadget(str, w, NULL);
		while (res < 0) {
			struct IntuiMessage *m = dlg_wait(w);
			ULONG c = m->Class;
			UWORD code = m->Code, id = c == IDCMP_GADGETUP ? ((struct Gadget *)m->IAddress)->GadgetID : 0;
			GT_ReplyIMsg(m);
			if (c == IDCMP_CLOSEWINDOW || id == 3 || (c == IDCMP_VANILLAKEY && code == 27)) res = 0;
			else if (id == 2 || (id == 1 && code != 9) || (c == IDCMP_VANILLAKEY && code == 13)) res = 1;
		}
		if (res) scopy(buf, secret ? real : (char *)((struct StringInfo *)str->SpecialInfo)->Buffer, size);
		CloseWindow(w);
	}
	memset(real, 0, sizeof real);
	FreeGadgets(gl);
	return res == 1 && buf[0];
}

/* ---- window ---- */
static const UWORD btext[8] = { S_CONNECT, S_UPLOAD, S_DOWNLOAD, S_VIEW, S_RENAME, S_DELETE, S_MAKEDIR, S_ABORT };
static WORD btnw(void)
{
	WORD i, m = 0;
	for (i = 0; i < 8; i++) {
		WORD l = TextLength(&scr->RastPort, (STRPTR)S(btext[i]), strlen(S(btext[i])));
		if (l > m) m = l;
	}
	return m + 10;
}

/* Intuition may have linked its own gadgets after ours, so take out exactly
   as many as we put in and cut the chain before freeing it */
static void drop_gadgets(void)
{
	struct Gadget *g = glist;
	int i;
	if (!g) return;
	if (nadded) {
		RemoveGList(win, glist, nadded);
		for (i = 1; i < nadded && g->NextGadget; i++) g = g->NextGadget;
		g->NextGadget = NULL;
		nadded = 0;
	}
	FreeGadgets(glist);
	glist = NULL;
}

static BOOL layout(void)
{
	WORD x0 = win->BorderLeft + 3, y = win->BorderTop + 2, W = win->Width - win->BorderLeft - win->BorderRight - 6;
	WORD H = win->Height - win->BorderTop - win->BorderBottom - 4, half = (W - 6) / 2, gh = fh + 5;
	WORD rows = (btnw() + 2) * 8 > W ? 2 : 1, per = 8 / rows, logh = 4 * fh + 6, listh, i;
	struct NewGadget ng;
	struct Gadget *g;
	struct RastPort *rp = win->RPort;

	drop_gadgets();
	SetAPen(rp, dri->dri_Pens[BACKGROUNDPEN]);
	SetDrMd(rp, JAM1);
	RectFill(rp, win->BorderLeft, win->BorderTop, win->Width - win->BorderRight - 1, win->Height - win->BorderBottom - 1);
	listh = H - gh - 2 - gh - 2 - rows * (gh + 2) - (fh + 6);
	if (listh - logh - 2 < 5 * fh) logh = 2 * fh + 6;
	listh -= logh + 2;
	if (!(g = CreateContext(&glist))) return FALSE;
	memset(&ng, 0, sizeof ng);
	ng.ng_VisualInfo = vi;
	ng.ng_TextAttr = scr->Font;
	for (i = 0; i < 2; i++) {
		WORD px = x0 + i * (half + 6), py = y;
		struct Pane *p = &pane[i];
		p->miny = 32767;
		p->hook.h_Entry = (HOOKFUNC)render;
		p->hook.h_Data = p;
		ng.ng_LeftEdge = px; ng.ng_TopEdge = py; ng.ng_Width = fw + 14; ng.ng_Height = gh;
		ng.ng_GadgetText = "/"; ng.ng_GadgetID = G_PAR + i; ng.ng_Flags = PLACETEXT_IN;
		gads[G_PAR + i] = g = CreateGadget(BUTTON_KIND, g, &ng, TAG_DONE);
		ng.ng_LeftEdge += fw + 16; ng.ng_Width = half - fw - 16; ng.ng_GadgetText = NULL; ng.ng_GadgetID = G_PATH + i;
		gads[G_PATH + i] = g = CreateGadget(STRING_KIND, g, &ng, GTST_MaxChars, PATHLEN - 1, TAG_DONE);
		ng.ng_LeftEdge = px; ng.ng_TopEdge = py += gh + 2; ng.ng_Width = half; ng.ng_Height = listh; ng.ng_GadgetID = G_LV + i;
		gads[G_LV + i] = g = CreateGadget(LISTVIEW_KIND, g, &ng, GTLV_Labels, p->dl ? (ULONG)&p->dl->list : 0,
			GTLV_CallBack, (ULONG)&p->hook, GTLV_ScrollWidth, 16, TAG_DONE);
		ng.ng_TopEdge = py + listh + 2; ng.ng_Height = gh; ng.ng_GadgetID = G_INFO + i;
		gads[G_INFO + i] = g = CreateGadget(TEXT_KIND, g, &ng, GTTX_Text, (ULONG)p->info, GTTX_Border, TRUE, TAG_DONE);
	}
	y += gh + 2 + listh + 2 + gh + 2;
	for (i = 0; i < 8; i++) {
		WORD c = i % per, a = (LONG)W * c / per, b = (LONG)W * (c + 1) / per;
		ng.ng_LeftEdge = x0 + a; ng.ng_Width = b - a - (c < per - 1 ? 2 : 0);
		ng.ng_TopEdge = y + i / per * (gh + 2); ng.ng_Height = gh;
		ng.ng_GadgetText = (STRPTR)S(btext[i]); ng.ng_GadgetID = G_BTN + i;
		gads[G_BTN + i] = g = CreateGadget(BUTTON_KIND, g, &ng, GA_Disabled, i == B_ABORT && !busy, TAG_DONE);
	}
	y += rows * (gh + 2);
	ng.ng_LeftEdge = x0; ng.ng_TopEdge = y; ng.ng_Width = W; ng.ng_Height = logh; ng.ng_GadgetText = NULL; ng.ng_GadgetID = G_LOG;
	gads[G_LOG] = g = CreateGadget(LISTVIEW_KIND, g, &ng, GTLV_Labels, (ULONG)&loglist, GTLV_ReadOnly, TRUE,
		GTLV_Top, nlog, GTLV_ScrollWidth, 16, TAG_DONE);
	if (!g) { FreeGadgets(glist); glist = NULL; return FALSE; }
	y += logh + 2;
	sx = x0 + 2; sy = y + 1; sw = W - 4; sh = win->Height - win->BorderBottom - 2 - y - 2;
	if (sh > fh + 4) sh = fh + 4;
	DrawBevelBox(rp, x0, y, W, sh + 2, GT_VisualInfo, (ULONG)vi, GTBB_Recessed, TRUE, TAG_DONE);
	for (nadded = 0, g = glist; g; g = g->NextGadget) nadded++;
	AddGList(win, glist, -1, nadded, NULL);
	RefreshGList(glist, win, NULL, nadded);
	GT_RefreshWindow(win, NULL);
	GT_SetGadgetAttrs(gads[G_LOG], win, NULL, GTLV_Top, nlog, TAG_DONE);
	show_path(0);
	show_path(1);
	pane_info(0);
	pane_info(1);
	draw_status();
	return TRUE;
}

void gui_getsize(void)
{
	if (!layout()) { quitting = aborted = TRUE; return; }
	RefreshWindowFrame(win);
}

static BOOL make_menu(void)
{
#define T(s) { NM_TITLE, (STRPTR)S(s), 0, 0, 0, 0 }
#define I(s, k, id) { NM_ITEM, (STRPTR)S(s), (STRPTR)k, 0, 0, (APTR)(id) }
#define SUB(s, on, x, id) { NM_SUB, (STRPTR)S(s), 0, CHECKIT | ((on) ? CHECKED : 0), x, (APTR)(id) }
#define TOG(s, on, id) { NM_ITEM, (STRPTR)S(s), 0, CHECKIT | MENUTOGGLE | ((on) ? CHECKED : 0), 0, (APTR)(id) }
#define BAR { NM_ITEM, NM_BARLABEL, 0, 0, 0, 0 }
	struct NewMenu nm[] = {
		T(S_M_PROJECT),
		I(S_M_CONNECT, "C", M_CONNECT), I(S_M_DISCONNECT, 0, M_DISCONNECT), I(S_M_COMMAND, 0, M_COMMAND), BAR,
		I(S_M_ABOUT, "?", M_ABOUT), BAR, I(S_M_QUIT, "Q", M_QUIT),
		T(S_M_FILES),
		I(S_UPLOAD, "U", M_UP), I(S_DOWNLOAD, "D", M_DOWN), I(S_VIEW, "V", M_VIEW), BAR,
		I(S_RENAME, "R", M_RENAME), I(S_DELETE, 0, M_DELETE), I(S_MAKEDIR, "N", M_MKDIR), I(S_M_CHMOD, "P", M_CHMOD), BAR,
		I(S_M_REFRESH, "L", M_REFRESH),
		T(S_M_SELECT),
		I(S_M_ALL, "A", M_ALL), I(S_M_NONE, "Z", M_NONE), I(S_M_INVERT, "I", M_INVERT), I(S_M_PATTERN, "M", M_PATTERN),
		T(S_M_SETTINGS),
		I(S_M_SORT, 0, 0),
		SUB(S_M_BYNAME, prefs.sort == 0, 6, M_SORT0), SUB(S_M_BYSIZE, prefs.sort == 1, 5, M_SORT1), SUB(S_M_BYDATE, prefs.sort == 2, 3, M_SORT2),
		I(S_M_EXISTS, 0, 0),
		SUB(S_M_ASK, prefs.exists == 0, 30, M_EX0), SUB(S_M_OVERWRITE, prefs.exists == 1, 29, M_EX1),
		SUB(S_M_RESUME, prefs.exists == 2, 27, M_EX2), SUB(S_M_NEWER, prefs.exists == 3, 23, M_EX3), SUB(S_M_SKIP, prefs.exists == 4, 15, M_EX4),
		TOG(S_M_HIDDEN, prefs.hidden, M_HIDDEN), TOG(S_M_KEEPALIVE, prefs.keepalive, M_KEEP), BAR,
		I(S_M_SAVE, 0, M_SAVE),
		{ NM_END, 0, 0, 0, 0, 0 }
	};
	if (!(menu = CreateMenus(nm, TAG_DONE))) return FALSE;
	return LayoutMenus(menu, vi, GTMN_NewLookMenus, TRUE, TAG_DONE);
}

BOOL gui_open(const char *pub)
{
	WORD minw, minh, w, h;

	NewList(&loglist);
	if (!(scr = LockPubScreen((STRPTR)pub)) && !(scr = LockPubScreen(NULL))) return FALSE;
	if (!(dri = GetScreenDrawInfo(scr)) || !(vi = GetVisualInfo(scr, TAG_DONE))) return FALSE;
	font = dri->dri_Font;
	fw = font->tf_XSize;
	fh = font->tf_YSize;
	if (!make_menu()) return FALSE;
	minw = (btnw() + 2) * 4 + 20;
	minh = 15 * fh + 60;
	if (minw > scr->Width) minw = scr->Width;
	if (minh > scr->Height) minh = scr->Height;
	w = prefs.ww ? prefs.ww : scr->Width > 800 ? 800 : scr->Width;
	h = prefs.wh ? prefs.wh : scr->Height > 600 ? 600 : scr->Height - scr->BarHeight - 1;
	if (w < minw) w = minw;
	if (h < minh) h = minh;
	win = OpenWindowTags(NULL, WA_Title, (ULONG)"CCC-FTP " VERS, WA_PubScreen, (ULONG)scr,
		WA_Left, prefs.wx >= 0 ? prefs.wx : (scr->Width - w) / 2, WA_Top, prefs.wy >= 0 ? prefs.wy : scr->BarHeight + 1,
		WA_Width, w, WA_Height, h, WA_MinWidth, minw, WA_MinHeight, minh, WA_MaxWidth, -1, WA_MaxHeight, -1,
		WA_AutoAdjust, TRUE, WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE, WA_SizeGadget, TRUE,
		WA_SizeBBottom, TRUE, WA_Activate, TRUE, WA_SimpleRefresh, TRUE, WA_NewLookMenus, TRUE,
		WA_IDCMP, LISTVIEWIDCMP | BUTTONIDCMP | STRINGIDCMP | IDCMP_CLOSEWINDOW | IDCMP_REFRESHWINDOW |
			IDCMP_NEWSIZE | IDCMP_MENUPICK | IDCMP_VANILLAKEY, TAG_DONE);
	if (!win) return FALSE;
	SetMenuStrip(win, menu);
	scopy(status, S(S_READY), sizeof status);
	return layout();
}

void gui_close(void)
{
	struct Node *n;
	if (win) {
		ClearMenuStrip(win);
		drop_gadgets();
		CloseWindow(win);
		win = NULL;
	}
	if (menu) FreeMenus(menu);
	if (vi) FreeVisualInfo(vi);
	if (dri) FreeScreenDrawInfo(scr, dri);
	if (scr) UnlockPubScreen(NULL, scr);
	dl_free(pane[0].dl);
	dl_free(pane[1].dl);
	if (loglist.lh_Head) while ((n = RemHead(&loglist))) FreeVec(n);
}

/* ---- events ---- */
ULONG gui_sigs(void) { return 1L << win->UserPort->mp_SigBit | SIGBREAKF_CTRL_C; }

static void clicked(int side, UWORD code, ULONG s, ULONG m)
{
	struct Pane *p = &pane[side];
	struct Node *n;
	struct Entry *e;
	UWORD k = code;
	LONG top;
	BOOL twice = p->lastclick == code && DoubleClick(p->secs, p->mics, s, m);

	if (!p->dl) return;
	active = side;
	for (n = p->dl->list.lh_Head; n->ln_Succ && k; n = n->ln_Succ) k--;
	if (!n->ln_Succ) return;
	e = (struct Entry *)n;
	e->sel = !e->sel;		/* the second click of a double click restores it */
	p->secs = s;
	p->mics = m;
	p->lastclick = twice ? -1 : code;
	if (twice && (e->isdir || side == 0 || !e->islink)) {
		char t[PATHLEN];
		if (e->isdir) {
			if (side) { if (raw_join(t, p->path, e->raw, PATHLEN)) gui_chdir(TRUE, t); }
			else { strcpy(t, p->path); if (AddPart(t, n->ln_Name, PATHLEN)) gui_chdir(FALSE, t); }
			return;
		}
		transfer(!side, e);
	} else if (twice) {		/* a link: a directory if it lets us in */
		char t[PATHLEN];
		if (raw_join(t, p->path, e->raw, PATHLEN)) gui_chdir(TRUE, t);
		return;
	}
	/* repaint just this line; the gadget has no call for that */
	top = pane_top(side);
	if (top >= 0 && p->miny < 32767 && code >= top)
		draw_entry(p, win->RPort, e, p->x, p->miny + (code - top) * p->itemh, p->x + p->w - 1, p->miny + (code - top + 1) * p->itemh - 1);
	else { pane_detach(side); pane_attach(side, top); }
	pane_info(side);
}

static void typed(int side)
{
	char t[PATHLEN], raw[PATHLEN];
	scopy(t, ((struct StringInfo *)gads[G_PATH + side]->SpecialInfo)->Buffer, PATHLEN);
	active = side;
	if (!side) { gui_chdir(FALSE, t); return; }
	if (!pane[1].dl) return;
	ftp_toraw(raw, t, PATHLEN);
	gui_chdir(TRUE, raw);
}

static void quit(void)
{
	if (busy && gui_ask(S(S_QUITBUT), "%s", S(S_QUITASK)) != 1) return;
	quitting = aborted = TRUE;
}

static void command(int id)
{
	switch (id) {
	case M_CONNECT: {
		static struct Site s;
		if (busy) { DisplayBeep(scr); gui_status("%s", S(S_BUSY)); break; }
		if (site_window(&s)) gui_connect(&s);
		break; }
	case M_DISCONNECT: gui_disconnect(); break;
	case M_COMMAND: {
		char t[200] = "";
		if (busy || !pane[1].dl) { DisplayBeep(scr); break; }
		if (ask_string(S(S_ASKCMD), t, sizeof t, FALSE) && begin()) {
			char r[400];
			ftp_toraw(r, t, sizeof r);
			if (ftp_ensure() == 1) ftp_cmd("%s", r);
			end();
		}
		break; }
	case M_ABOUT: gui_ask(S(S_OK), S(S_ABOUT), VERS); break;
	case M_QUIT: quit(); break;
	case M_UP: transfer(TRUE, NULL); break;
	case M_DOWN: transfer(FALSE, NULL); break;
	case M_VIEW: view(active, next_sel(active, NULL)); break;
	case M_RENAME: case M_DELETE: case M_MKDIR: case M_CHMOD: fileop(id); break;
	case M_REFRESH: if (!active || pane[1].dl) gui_refresh(active); break;
	case M_ALL: gui_select(active, 1, NULL); break;
	case M_NONE: gui_select(active, 0, NULL); break;
	case M_INVERT: gui_select(active, 2, NULL); break;
	case M_PATTERN: {
		static char pat[80];
		if (ask_string(S(S_ASKPAT), pat, sizeof pat, FALSE)) gui_select(active, 3, pat);
		break; }
	case M_SORT0: case M_SORT1: case M_SORT2: {
		int i;
		prefs.sort = id - M_SORT0;
		for (i = 0; i < 2; i++) if (pane[i].dl) { pane_detach(i); dl_sort(pane[i].dl, prefs.sort); pane[i].lastclick = -1; pane_attach(i, 0); }
		break; }
	case M_EX0: case M_EX1: case M_EX2: case M_EX3: case M_EX4: prefs.exists = id - M_EX0; break;
	case M_SAVE:
		prefs.wx = win->LeftEdge; prefs.wy = win->TopEdge; prefs.ww = win->Width; prefs.wh = win->Height;
		if (cfg_save()) gui_status("%s", S(S_SAVED));
	}
}

/* Handles everything that has arrived. Also called from inside network
   waits: commands that need the server then refuse, the rest work. */
void gui_pump(void)
{
	static const UBYTE bcmd[8] = { M_CONNECT, M_UP, M_DOWN, M_VIEW, M_RENAME, M_DELETE, M_MKDIR, 0 };
	struct IntuiMessage *m;

	while (win && (m = GT_GetIMsg(win->UserPort))) {
		ULONG cl = m->Class, s = m->Seconds, us = m->Micros;
		UWORD code = m->Code, id = cl == IDCMP_GADGETUP ? ((struct Gadget *)m->IAddress)->GadgetID : 0;
		GT_ReplyIMsg(m);
		switch (cl) {
		case IDCMP_CLOSEWINDOW: quit(); break;
		case IDCMP_REFRESHWINDOW: GT_BeginRefresh(win); GT_EndRefresh(win, TRUE);
			DrawBevelBox(win->RPort, sx - 2, sy - 1, sw + 4, sh + 2, GT_VisualInfo, (ULONG)vi, GTBB_Recessed, TRUE, TAG_DONE);
			draw_status();
			break;
		case IDCMP_NEWSIZE: gui_getsize(); break;
		case IDCMP_VANILLAKEY:
			if (code == 27) aborted = busy > 0;
			else if (code == 127) command(M_DELETE);
			else if (code == 8) parent(active);
			break;
		case IDCMP_MENUPICK:
			while (code != MENUNULL) {
				struct MenuItem *it = ItemAddress(menu, code);
				int c;
				if (!it) break;
				c = (int)GTMENUITEM_USERDATA(it);
				code = it->NextSelect;
				if (c == M_KEEP) prefs.keepalive = (it->Flags & CHECKED) != 0;
				else if (c == M_HIDDEN) {
					prefs.hidden = (it->Flags & CHECKED) != 0;
					gui_refresh(FALSE);
					if (pane[1].dl && !busy) gui_refresh(TRUE);
				} else command(c);
			}
			break;
		case IDCMP_GADGETUP:
			if (id == G_PAR || id == G_PAR1) { active = id - G_PAR; parent(active); }
			else if (id == G_PATH || id == G_PATH1) typed(id - G_PATH);
			else if (id == G_LV || id == G_LV1) clicked(id - G_LV, code, s, us);
			else if (id == G_BTN + B_ABORT) aborted = busy > 0;
			else if (id >= G_BTN && id < G_BTNEND) command(bcmd[id - G_BTN]);
		}
	}
}

/* ---- commands from ARexx and script files ---- */
LONG gui_command(char *l)
{
	static const char *const verbs[] = { "CONNECT", "DISCONNECT", "LCD", "CD", "GET", "PUT", "MKDIR", "DELETE",
		"RENAME", "QUOTE", "EXISTS", "REFRESH", "QUIT", "DELAY", NULL };
	char *a, raw[PATHLEN], b[PATHLEN];
	int v, n;
	LONG r = 0;

	while (*l == ' ') l++;
	if (!*l || *l == ';') return 0;
	for (a = l; *a && *a != ' '; a++) ;
	if (*a) *a++ = 0;
	while (*a == ' ') a++;
	n = strlen(a);
	while (n && (a[n - 1] == ' ' || a[n - 1] == '\r')) a[--n] = 0;
	if (n > 1 && a[0] == '"' && a[n - 1] == '"') { a[n - 1] = 0; a++; }
	for (v = 0; verbs[v] && Stricmp(l, verbs[v]); v++) ;
	if (v >= 3 && v <= 11 && v != 10 && !pane[1].dl && v != 11) return 10;
	switch (v) {
	case 0: {
		static struct Site s;
		struct Site *f = site_find(a);
		if (f) s = *f; else if (!site_from_url(&s, a)) return 10;
		gui_connect(&s);
		return ftp_up && pane[1].dl ? 0 : 10; }
	case 1: gui_disconnect(); return 0;
	case 2: return gui_chdir(FALSE, a) ? 0 : 10;
	case 3:
		ftp_toraw(raw, a, PATHLEN);
		if (raw[0] != '/' && raw_join(b, pane[1].path, raw, PATHLEN)) strcpy(raw, b);
		return gui_chdir(TRUE, raw) ? 0 : 10;
	case 4: case 5: {
		extern ULONG q_failed(void);
		int side = v == 5 ? 0 : 1;
		gui_select(side, 0, NULL);
		gui_select(side, 3, a);
		if (!next_sel(side, NULL)) return 5;
		gui_transfer(v == 5);
		q_run();
		return q_failed() ? 10 : 0; }
	case 10:
		for (n = 0; n < 5; n++) {
			static const char *const pol[] = { "ASK", "OVERWRITE", "RESUME", "NEWER", "SKIP" };
			if (!Stricmp(a, pol[n])) { prefs.exists = n; return 0; }
		}
		return 10;
	case 11: gui_refresh(FALSE); if (pane[1].dl) gui_refresh(TRUE); return 0;
	case 12: quitting = TRUE; return 0;
	case 13: {
		ULONG t = ticks(), d = parse_ulong(a) * 50;
		while (ticks() - t < d && !quitting) { gui_pump(); Delay(5); }
		return 0; }
	case 14: gui_log(S(S_BADCMD), l); return 10;
	}
	/* the rest work on one remote name */
	ftp_toraw(raw, a, PATHLEN);
	if (!begin()) return 10;
	if ((r = ftp_ensure()) == 1) switch (v) {
	case 6: r = raw_join(b, pane[1].path, raw, PATHLEN) ? ftp_cmd("MKD %s", b) : 0; break;
	case 9: r = ftp_cmd("%s", raw); break;
	case 7: {
		struct Node *nd;
		r = 0;
		for (nd = pane[1].dl->list.lh_Head; nd->ln_Succ; nd = nd->ln_Succ) {
			struct Entry *e = (struct Entry *)nd;
			if (Stricmp(nd->ln_Name, a)) continue;
			if (raw_join(b, pane[1].path, e->raw, PATHLEN)) r = ftp_delete(b, e->isdir && !e->islink, 0);
			break;
		}
		break; }
	case 8: {			/* RENAME old/new - a slash cannot be in a name */
		char *to = strchr(raw, '/');
		r = 0;
		if (to) {
			*to++ = 0;
			if (raw_join(b, pane[1].path, raw, PATHLEN) && (r = ftp_cmd("RNFR %s", b)) == 350 && raw_join(b, pane[1].path, to, PATHLEN))
				r = ftp_cmd("RNTO %s", b);
		} }
	}
	end();
	if (v != 9 && ftp_up) gui_refresh(TRUE);
	return r > 0 && r < 400 ? 0 : 10;
}
