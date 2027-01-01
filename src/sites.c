/* Saved sites, preferences and the site window */
#include "ccc.h"

struct Prefs prefs = { SORT_NAME, EX_ASK, 0, 1, -1, -1, 0, 0 };
struct List sites;
#define CFG "PROGDIR:CCC-FTP.prefs"

static const struct { const char *key; WORD *val; } nums[] = {
	{ "sort", &prefs.sort }, { "exists", &prefs.exists }, { "hidden", &prefs.hidden },
	{ "keepalive", &prefs.keepalive }, { "x", &prefs.wx }, { "y", &prefs.wy },
	{ "w", &prefs.ww }, { "h", &prefs.wh },
};
#define F(n, f) { n, (ULONG)&((struct Site *)0)->f, sizeof ((struct Site *)0)->f }
static const struct { const char *key; ULONG off, size; } strs[] = {
	F("name", name), F("host", host), F("user", user), F("pass", pass),
	F("remote", rdir), F("local", ldir), F("cert", fp),
};

void site_defaults(struct Site *s) { memset(s, 0, sizeof *s); }

struct Site *site_new(void)
{
	struct Site *s = AllocVec(sizeof *s, MEMF_CLEAR);
	if (!s) return NULL;
	scopy(s->name, S(S_NEWSITE), sizeof s->name);
	s->node.ln_Name = s->name;
	AddTail(&sites, &s->node);
	return s;
}

struct Site *site_find(const char *name)
{
	struct Node *n;
	if (*name) for (n = sites.lh_Head; n->ln_Succ; n = n->ln_Succ)
		if (!Stricmp(n->ln_Name, name)) return (struct Site *)n;
	return NULL;
}

void sites_free(void)
{
	struct Node *n;
	while ((n = RemHead(&sites))) FreeVec(n);
}

void cfg_load(void)
{
	BPTR f = Open(CFG, MODE_OLDFILE);
	struct Site *s = NULL;
	char b[300], *v;
	ULONG i;

	if (!f) return;
	while (FGets(f, b, sizeof b)) {
		int n = strlen(b);
		if (n && b[n - 1] == '\n') b[--n] = 0;
		if (!strcmp(b, "[site]")) { s = site_new(); continue; }
		if (!(v = strchr(b, '='))) continue;
		*v++ = 0;
		if (!s) {
			LONG x;
			for (i = 0; i < ARRAY(nums); i++)
				if (!strcmp(b, nums[i].key) && StrToLong(v, &x) > 0) *nums[i].val = x;
		} else if (!strcmp(b, "port")) s->port = parse_ulong(v) & 65535;
		else if (!strcmp(b, "security")) s->sec = parse_ulong(v) % 3;
		else for (i = 0; i < ARRAY(strs); i++)
			if (!strcmp(b, strs[i].key)) scopy((char *)s + strs[i].off, v, strs[i].size);
	}
	Close(f);
	if (prefs.sort < 0 || prefs.sort > 2) prefs.sort = 0;
	if (prefs.exists < 0 || prefs.exists > 4) prefs.exists = 0;
}

static void put(BPTR f, const char *k, const char *v)
{
	FPuts(f, (STRPTR)k);
	FPutC(f, '=');
	FPuts(f, (STRPTR)v);
	FPutC(f, '\n');
}

BOOL cfg_save(void)
{
	/* write a new file first, so that a full disk cannot eat the old one */
	BPTR f = Open(CFG ".new", MODE_NEWFILE);
	struct Node *n;
	char t[16];
	ULONG i;
	BOOL ok;

	if (!f) { gui_status(S(S_CANTWRITE), CFG, IoErr()); return FALSE; }
	SetIoErr(0);
	for (i = 0; i < ARRAY(nums); i++) { fmt(t, sizeof t, "%ld", (LONG)*nums[i].val); put(f, nums[i].key, t); }
	for (n = sites.lh_Head; n->ln_Succ; n = n->ln_Succ) {
		struct Site *s = (struct Site *)n;
		FPuts(f, "[site]\n");
		for (i = 0; i < ARRAY(strs); i++) put(f, strs[i].key, (char *)s + strs[i].off);
		fmt(t, sizeof t, "%ld", s->port); put(f, "port", t);
		fmt(t, sizeof t, "%ld", (LONG)s->sec); put(f, "security", t);
	}
	ok = Flush(f) && !IoErr();
	if (!Close(f)) ok = FALSE;
	if (ok) { DeleteFile(CFG); ok = Rename(CFG ".new", CFG) != 0; }
	if (!ok) gui_status(S(S_CANTWRITE), CFG, IoErr());
	return ok;
}

static void unpercent(char *s)
{
	char *d = s;
	while (*s) {
		int i, v = 0;
		if (*s == '%' && s[1] && s[2]) {
			for (i = 1; i < 3; i++) {
				char c = s[i] | 32;
				v = v * 16 + (c >= 'a' && c <= 'f' ? c - 'a' + 10 : c - '0');
			}
			*d++ = v;
			s += 3;
		} else *d++ = *s++;
	}
	*d = 0;
}

/* ftp://user:pass@host:port/path, ftps:// (implicit) or ftpes:// (explicit) */
BOOL site_from_url(struct Site *s, const char *url)
{
	char b[400], *p, *q;

	site_defaults(s);
	if (!Strnicmp(url, "ftp://", 6)) url += 6;
	else if (!Strnicmp(url, "ftps://", 7)) { url += 7; s->sec = SEC_IMPLICIT; }
	else if (!Strnicmp(url, "ftpes://", 8)) { url += 8; s->sec = SEC_EXPLICIT; }
	else return FALSE;
	scopy(b, url, sizeof b);
	if ((p = strchr(b, '/'))) {
		if (p[1]) { scopy(s->rdir, p, sizeof s->rdir); unpercent(s->rdir); }
		*p = 0;
	}
	p = b;
	if ((q = strrchr(b, '@'))) {
		char *c;
		*q = 0;
		if ((c = strchr(b, ':'))) { *c++ = 0; scopy(s->pass, c, sizeof s->pass); unpercent(s->pass); }
		scopy(s->user, b, sizeof s->user);
		unpercent(s->user);
		p = q + 1;
	}
	if ((q = strchr(p, ':'))) { *q++ = 0; s->port = parse_ulong(q) & 65535; }
	scopy(s->host, p, sizeof s->host);
	return s->host[0] != 0;
}

/* ---- window ---- */
enum { W_LIST, W_NAME, W_HOST, W_PORT, W_USER, W_PASS, W_RDIR, W_LDIR, W_SEC,
       W_NEW, W_REMOVE, W_SAVE, W_CONNECT, W_CANCEL, W_COUNT };
static struct Gadget *g[W_COUNT];
static char passbuf[64];
static struct Hook passhook;

#define SBUF(i) (((struct StringInfo *)g[i]->SpecialInfo)->Buffer)

static void from_gadgets(struct Site *s, WORD sec)
{
	scopy(s->name, SBUF(W_NAME), sizeof s->name);
	if (Stricmp(s->host, SBUF(W_HOST))) s->fp[0] = 0;	/* other host, other certificate */
	scopy(s->host, SBUF(W_HOST), sizeof s->host);
	scopy(s->user, SBUF(W_USER), sizeof s->user);
	scopy(s->pass, passbuf, sizeof s->pass);
	scopy(s->rdir, SBUF(W_RDIR), sizeof s->rdir);
	scopy(s->ldir, SBUF(W_LDIR), sizeof s->ldir);
	s->port = parse_ulong(SBUF(W_PORT)) & 65535;
	s->sec = sec;
	if (!s->name[0]) scopy(s->name, s->host[0] ? s->host : S(S_NEWSITE), sizeof s->name);
}

static void to_gadgets(struct Window *w, struct Site *s)
{
	char port[12] = "", stars[64];
	int n = strlen(s->pass);
	if (s->port) fmt(port, sizeof port, "%ld", s->port);
	memset(stars, '*', n);
	stars[n] = 0;
	strcpy(passbuf, s->pass);
#define SETS(i, v) GT_SetGadgetAttrs(g[i], w, NULL, GTST_String, (ULONG)(v), TAG_DONE)
	SETS(W_NAME, s->name);
	SETS(W_HOST, s->host);
	SETS(W_PORT, port);
	SETS(W_USER, s->user);
	SETS(W_PASS, stars);
	SETS(W_RDIR, s->rdir);
	SETS(W_LDIR, s->ldir);
	GT_SetGadgetAttrs(g[W_SEC], w, NULL, GTCY_Active, s->sec, TAG_DONE);
}

BOOL site_window(struct Site *out)
{
	static const UWORD labels[] = { 0, S_NAME, S_HOST, S_PORT, S_USER, S_PASS, S_RDIR, S_LDIR, S_SECURITY,
					S_NEW, S_REMOVE, S_SAVE, S_CONNECT, S_CANCEL };
	static const UBYTE maxc[] = { 0, 39, 79, 5, 63, 63, 159, 159 };
	STRPTR secs[4] = { (STRPTR)S(S_SEC0), (STRPTR)S(S_SEC1), (STRPTR)S(S_SEC2), NULL };
	struct NewGadget ng;
	struct Gadget *glist = NULL, *gad;
	struct Window *w = NULL;
	struct IntuiMessage *m;
	struct Site *sel = NULL;
	static struct Site scratch;		/* fields without a saved site: quick connect */
	WORD fw = dri->dri_Font->tf_XSize, fh = dri->dri_Font->tf_YSize, row = fh + 8;
	WORD listw = fw * 20, labw = 0, fieldw = fw * 30, W, H, x0, y0, i, bw = 0, sec = 0, lastsel = -1;
	BOOL done = FALSE, ok = FALSE;

	for (i = W_NAME; i < W_COUNT; i++) {
		WORD l = TextLength(&scr->RastPort, (STRPTR)S(labels[i]), strlen(S(labels[i])));
		if (i <= W_SEC) { if (l > labw) labw = l; } else if (l > bw) bw = l;
	}
	labw += 8;
	bw += 16;
	W = listw + labw + fieldw + 20;
	if (W < 5 * (bw + 4) + 12) { fieldw += 5 * (bw + 4) + 12 - W; W = 5 * (bw + 4) + 12; }
	x0 = scr->WBorLeft + 4;
	y0 = scr->WBorTop + scr->Font->ta_YSize + 4;
	H = 9 * row + 8;
	if (!(gad = CreateContext(&glist))) return FALSE;
	memset(&ng, 0, sizeof ng);
	ng.ng_VisualInfo = vi;
	ng.ng_TextAttr = scr->Font;
	ng.ng_LeftEdge = x0 + 2;
	ng.ng_TopEdge = y0;
	ng.ng_Width = listw;
	ng.ng_Height = 8 * row - 2;
	ng.ng_GadgetID = W_LIST;
	g[W_LIST] = gad = CreateGadget(LISTVIEW_KIND, gad, &ng, GTLV_Labels, (ULONG)&sites, GTLV_ShowSelected, 0, TAG_DONE);
	ng.ng_LeftEdge = x0 + listw + labw + 10;
	ng.ng_Width = fieldw;
	ng.ng_Height = fh + 6;
	ng.ng_Flags = PLACETEXT_LEFT;
	pw_attach(&passhook, passbuf);
	for (i = W_NAME; i <= W_SEC; i++) {
		ng.ng_TopEdge = y0 + (i - 1) * row;
		ng.ng_GadgetText = (STRPTR)S(labels[i]);
		ng.ng_GadgetID = i;
		if (i == W_SEC) g[i] = gad = CreateGadget(CYCLE_KIND, gad, &ng, GTCY_Labels, (ULONG)secs, TAG_DONE);
		else g[i] = gad = CreateGadget(STRING_KIND, gad, &ng, GTST_MaxChars, maxc[i],
				i == W_PASS ? GTST_EditHook : TAG_IGNORE, (ULONG)&passhook, TAG_DONE);
	}
	ng.ng_Flags = PLACETEXT_IN;
	ng.ng_TopEdge = y0 + 8 * row + 2;
	ng.ng_Width = bw;
	for (i = W_NEW; i < W_COUNT; i++) {
		ng.ng_LeftEdge = x0 + 2 + (i - W_NEW) * (W - 4 - bw) / 4;
		ng.ng_GadgetText = (STRPTR)S(labels[i]);
		ng.ng_GadgetID = i;
		g[i] = gad = CreateGadget(BUTTON_KIND, gad, &ng, TAG_DONE);
	}
	if (gad) w = OpenWindowTags(NULL, WA_Title, (ULONG)S(S_SITES), WA_PubScreen, (ULONG)scr,
		WA_InnerWidth, W + 4, WA_InnerHeight, H, WA_AutoAdjust, TRUE,
		WA_Left, win->LeftEdge + 20, WA_Top, win->TopEdge + 20,
		WA_Gadgets, (ULONG)glist, WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE,
		WA_Activate, TRUE, WA_SimpleRefresh, TRUE,
		WA_IDCMP, LISTVIEWIDCMP | STRINGIDCMP | BUTTONIDCMP | CYCLEIDCMP | IDCMP_CLOSEWINDOW | IDCMP_REFRESHWINDOW | IDCMP_VANILLAKEY, TAG_DONE);
	if (!w) { FreeGadgets(glist); gui_status("%s", S(S_NOMEM)); return FALSE; }
	GT_RefreshWindow(w, NULL);
	if (cur.host[0] && !scratch.host[0]) scratch = cur;
	if ((sel = site_find(cur.name))) {
		struct Node *n;
		for (lastsel = 0, n = sites.lh_Head; n != &sel->node; n = n->ln_Succ) lastsel++;
		GT_SetGadgetAttrs(g[W_LIST], w, NULL, GTLV_Selected, lastsel, TAG_DONE);
	}
	to_gadgets(w, sel ? sel : &scratch);
	sec = (sel ? sel : &scratch)->sec;
	if (!sel && !sites.lh_Head->ln_Succ) ActivateGadget(g[W_HOST], w, NULL);

	while (!done) {
		struct Site *s;
		UWORD code, id;
		ULONG cl, secs1, mic;
		static ULONG ls, lm;

		m = dlg_wait(w);
		cl = m->Class;
		code = m->Code;
		secs1 = m->Seconds;
		mic = m->Micros;
		id = cl == IDCMP_GADGETUP || cl == IDCMP_GADGETDOWN ? ((struct Gadget *)m->IAddress)->GadgetID : 0;
		GT_ReplyIMsg(m);
		s = sel ? sel : &scratch;
		if (cl == IDCMP_CLOSEWINDOW || (cl == IDCMP_VANILLAKEY && code == 27)) break;
		if (cl != IDCMP_GADGETUP) continue;
		if (id == W_SEC) { sec = code; continue; }
		if (id >= W_NAME && id < W_SEC) {	/* Return moves to the next field */
			if (code != 9 && id < W_LDIR) ActivateGadget(g[id + 1], w, NULL);
			continue;
		}
		if (id == W_CANCEL) break;
		if (id != W_REMOVE) {
			GT_SetGadgetAttrs(g[W_LIST], w, NULL, GTLV_Labels, ~0, TAG_DONE);
			if (id == W_SAVE && !sel) {
				if ((sel = site_new())) s = sel;
				lastsel = -2;
			}
			from_gadgets(s, sec);
		}
		switch (id) {
		case W_LIST: {
			struct Node *n;
			WORD k = code;
			BOOL twice = code == lastsel && DoubleClick(ls, lm, secs1, mic);
			ls = secs1; lm = mic;
			for (n = sites.lh_Head; n->ln_Succ && k; n = n->ln_Succ) k--;
			if (n->ln_Succ) { sel = (struct Site *)n; lastsel = code; }
			if (twice && sel->host[0]) { *out = *sel; ok = done = TRUE; }
			break; }
		case W_NEW:
			if ((s = site_new())) sel = s;
			lastsel = -2;
			break;
		case W_REMOVE:
			GT_SetGadgetAttrs(g[W_LIST], w, NULL, GTLV_Labels, ~0, TAG_DONE);
			if (sel) { Remove(&sel->node); FreeVec(sel); sel = NULL; lastsel = -1; site_defaults(&scratch); cfg_save(); }
			break;
		case W_SAVE:
			if (cfg_save()) gui_status("%s", S(S_SAVED));
			break;
		case W_CONNECT:
			if (s->host[0]) { *out = *s; if (!sel) out->name[0] = 0; ok = done = TRUE; }
			else { DisplayBeep(scr); gui_status("%s", S(S_NEEDHOST)); ActivateGadget(g[W_HOST], w, NULL); }
			break;
		}
		if (lastsel == -2) {			/* the new one is last */
			struct Node *n;
			for (lastsel = -1, n = sites.lh_Head; n->ln_Succ; n = n->ln_Succ) lastsel++;
		}
		GT_SetGadgetAttrs(g[W_LIST], w, NULL, GTLV_Labels, (ULONG)&sites, GTLV_Selected, (ULONG)(LONG)lastsel, TAG_DONE);
		if (!done && id != W_CONNECT) {
			s = sel ? sel : &scratch;
			to_gadgets(w, s);
			sec = s->sec;
			if (id == W_NEW) SETS(W_NAME, "");
			if (id == W_NEW) ActivateGadget(g[W_NAME], w, NULL);
		}
	}
	CloseWindow(w);
	FreeGadgets(glist);
	memset(passbuf, 0, sizeof passbuf);
	return ok;
}
