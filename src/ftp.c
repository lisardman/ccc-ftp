/* The FTP protocol: RFC 959, 2228/4217 (TLS), 2389, 2428 (EPSV), 3659 (MLSD, REST) */
#include "ccc.h"

BOOL ftp_up;
struct Site cur;
static struct Conn ctl = { -1, NULL };
static char rbuf[1024];
static int rpos, rlen;
static char reply[512];
static ULONG server_ip;
static BOOL f_mlsd, f_utf8, f_mfmt, f_noepsv, f_prot, f_size;
BOOL ftp_mfmt(void) { return f_mfmt; }
const char *ftp_reply_text(void) { return reply; }

void ftp_toraw(char *d, const char *s, ULONG size)
{
	if (f_utf8) latin_to_utf8(d, s, size); else scopy(d, s, size);
}
void ftp_todisp(char *d, const char *s, ULONG size)
{
	if (f_utf8 || is_utf8(s)) utf8_to_latin(d, s, size); else scopy(d, s, size);
}

void ftp_drop(void)
{
	net_close(&ctl, FALSE);
	rpos = rlen = 0;
	ftp_up = FALSE;
	gui_state();
}

void ftp_close(void)
{
	if (ftp_up && ctl.fd >= 0) net_write(&ctl, "QUIT\r\n", 6);
	net_close(&ctl, TRUE);
	rpos = rlen = 0;
	ftp_up = FALSE;
	gui_state();
}

static LONG readline(char *b, int size)
{
	int n = 0;
	for (;;) {
		if (rpos >= rlen) {
			LONG r = net_read(&ctl, rbuf, sizeof rbuf);
			if (r <= 0) {
				if (r == 0) { scopy(neterr, S(S_LOST), sizeof neterr); r = NET_ERR; }
				return r;
			}
			rpos = 0;
			rlen = r;
		}
		while (rpos < rlen) {
			char c = rbuf[rpos++];
			if (c == '\n') {
				if (n && b[n - 1] == '\r') n--;
				b[n] = 0;
				return n;
			}
			if (n < size - 1) b[n++] = c;
		}
	}
}

static void feature(const char *l)
{
	while (*l == ' ') l++;
	if (!Strnicmp(l, "MLST", 4)) f_mlsd = TRUE;
	else if (!Strnicmp(l, "UTF8", 4)) f_utf8 = TRUE;
	else if (!Strnicmp(l, "MFMT", 4)) f_mfmt = TRUE;
	else if (!Strnicmp(l, "SIZE", 4)) f_size = TRUE;
}

/* Reads one complete reply. Lines of a multi line reply go to feature() if feat. */
static int get_reply(BOOL feat)
{
	char code[4] = "";
	for (;;) {
		LONG r = readline(reply, sizeof reply);
		if (r < 0) {
			if (r != NET_ABORT) gui_log("%s", neterr);
			ftp_drop();
			return r;
		}
		if (feat) { if (reply[0] == ' ') feature(reply); }
		else {
			char t[200];
			ftp_todisp(t, reply, sizeof t);
			gui_log("%s", t);
		}
		if (reply[0] < '1' || reply[0] > '5' || r < 3) continue;
		if (!code[0]) {
			memcpy(code, reply, 3);
			if (reply[3] != '-') break;
		} else if (!memcmp(code, reply, 3) && reply[3] != '-') break;
	}
	return (reply[0] - '0') * 100 + (reply[1] - '0') * 10 + reply[2] - '0';
}

static LONG vsend(const char *f, va_list ap)
{
	static char b[PATHLEN + 64];
	char *p, t[200];
	LONG r;

	if (ctl.fd < 0) { scopy(neterr, S(S_NOTCONN), sizeof neterr); return NET_ERR; }
	vfmt(b, sizeof b - 2, f, ap);
	/* never let a file name smuggle in a second command */
	for (p = b; *p; p++) if (*p == '\r' || *p == '\n') *p = '_';
	if (!strncmp(b, "PASS ", 5)) scopy(t, "PASS ****", sizeof t);
	else ftp_todisp(t, b, sizeof t);
	gui_log("> %s", t);
	strcpy(p, "\r\n");
	r = net_write(&ctl, b, p - b + 2);
	memset(b, 0, sizeof b);
	if (r < 0) { if (r != NET_ABORT) gui_log("%s", neterr); ftp_drop(); }
	return r;
}

int ftp_cmd(const char *f, ...)
{
	va_list ap;
	LONG r;
	va_start(ap, f);
	r = vsend(f, ap);
	va_end(ap);
	return r < 0 ? r : get_reply(!strcmp(f, "FEAT"));
}

static LONG fail(LONG r, const char *msg)
{
	if (msg) gui_log("%s", msg);
	ftp_drop();
	return r;
}

static LONG login(struct Site *s)
{
	LONG r, port = s->port ? s->port : s->sec == SEC_IMPLICIT ? 990 : 21;
	const char *user = s->user[0] ? s->user : "anonymous";
	char t[128];

	f_mlsd = f_utf8 = f_mfmt = f_noepsv = f_prot = f_size = FALSE;
	gui_log(S(S_CONNECTING), s->host, port);
	if ((r = net_connect(&ctl, s->host, 0, port, &server_ip)) < 0) return fail(r, neterr);
	if (s->sec == SEC_IMPLICIT && (r = net_tls(&ctl, s->host, NULL)) < 0) return fail(r, neterr);
	do r = get_reply(FALSE); while (r >= 100 && r < 200);
	if (r < 0) return r;
	if (r != 220) return fail(NET_ERR, NULL);
	if (s->sec == SEC_EXPLICIT) {
		if ((r = ftp_cmd("AUTH TLS")) < 0) return r;
		if (r != 234) return fail(0, S(S_NOAUTH));
		rpos = rlen = 0;	/* drop anything injected before the handshake */
		if ((r = net_tls(&ctl, s->host, NULL)) < 0) return fail(r, neterr);
	}
	r = ftp_cmd("USER %s", user);
	if (r == 331) {
		if (s->user[0] && !s->pass[0]) {
			fmt(t, sizeof t, S(S_ASKPASS), user);
			if (!ask_string(t, s->pass, sizeof s->pass, TRUE)) return fail(NET_ABORT, S(S_ABORTED));
		}
		r = ftp_cmd("PASS %s", s->user[0] ? s->pass : "ccc-ftp@");
	}
	if (r < 0) return r;
	if (r != 230 && r != 202 && r != 232) {
		if (r == 530) s->pass[0] = 0;	/* ask again next time */
		return fail(0, S(S_LOGINFAIL));
	}
	if ((r = ftp_cmd("FEAT")) < 0) return r;
	if (f_utf8 && (r = ftp_cmd("OPTS UTF8 ON")) < 0) return r;
	if (s->sec) {
		if ((r = ftp_cmd("PBSZ 0")) < 0 || (r = ftp_cmd("PROT P")) < 0) return r;
		if (r != 200) return fail(0, S(S_NOAUTH));	/* no silent plaintext data */
		f_prot = TRUE;
	}
	if ((r = ftp_cmd("TYPE I")) < 0) return r;
	ftp_up = TRUE;
	gui_state();
	return 1;
}

LONG ftp_open(struct Site *s)
{
	if (!net_init()) { gui_log("%s", S(S_NOSTACK)); gui_status("%s", S(S_NOSTACK)); return NET_ERR; }
	ftp_close();
	if (s != &cur) cur = *s;
	return login(&cur);
}

/* Reconnects if the server hung up on an idle session */
LONG ftp_ensure(void)
{
	if (ftp_up) return 1;
	if (!cur.host[0]) { gui_status("%s", S(S_NOTCONN)); return NET_ERR; }
	return ftp_open(&cur);
}

void ftp_idle(ULONG sigs)
{
	static ULONG last;
	LONG r;
	if (rpos >= rlen && !net_pending(&ctl)) {
		r = net_idle(&ctl, sigs, 45);
		if (r == 2) return;
		if (r == 0) {
			if (prefs.keepalive && ticks() - last > 40 * 50) { busy++; ftp_cmd("NOOP"); busy--; last = ticks(); }
			return;
		}
	}
	/* unsolicited: normally "421 Timeout" followed by a hangup */
	busy++;
	get_reply(FALSE);
	busy--;
}

BOOL ftp_pwd(char *b)
{
	char *p, *d = b;
	if (ftp_cmd("PWD") != 257 || !(p = strchr(reply, '"'))) return FALSE;
	for (p++; *p && d < b + PATHLEN - 1; p++) {
		if (*p == '"' && *++p != '"') break;
		*d++ = *p;
	}
	*d = 0;
	return TRUE;
}

/* Opens a data connection and issues the command. 1 = data flows. */
LONG ftp_data(struct Conn *d, ULONG offset, const char *verb, const char *arg)
{
	LONG r, port = 0;
	char *p;

	d->fd = -1;
	d->ssl = NULL;
	d->data = TRUE;
	if (!f_noepsv) {
		if ((r = ftp_cmd("EPSV")) < 0) return r;
		if (r == 229 && (p = strchr(reply, '('))) {
			char sep = *++p;
			int n = 0;
			while (*p && n < 3) if (*p++ == sep) n++;
			port = parse_ulong(p);
		} else f_noepsv = TRUE;
	}
	if (!port) {
		if ((r = ftp_cmd("PASV")) < 0) return r;
		if (r == 227) {
			int n = 0;
			p = strchr(reply, '(');
			if (!p) for (p = reply + 3; *p && (*p < '0' || *p > '9'); p++) ; else p++;
			while (*p && n < 4) if (*p++ == ',') n++;
			port = parse_ulong(p) << 8;
			while (*p && *p != ',') p++;
			if (*p) port |= parse_ulong(p + 1) & 255;
		}
	}
	if (port <= 0 || port > 65535) { scopy(neterr, reply, sizeof neterr); return 0; }
	/* always the control host: PASV addresses lie behind NAT, and may be hostile */
	if ((r = net_connect(d, NULL, server_ip, port, NULL)) < 0) { gui_log("%s", neterr); return r; }
	if (offset) {
		if ((r = ftp_cmd("REST %lu", offset)) != 350) {
			net_close(d, FALSE);
			if (r > 0) scopy(neterr, S(S_NOREST), sizeof neterr);
			return r < 0 ? r : 0;
		}
	}
	r = arg ? ftp_cmd("%s %s", verb, arg) : ftp_cmd("%s", verb);
	if (r < 100 || r >= 200) {
		net_close(d, FALSE);
		scopy(neterr, reply, sizeof neterr);
		return r < 0 ? r : 0;
	}
	if (f_prot && (r = net_tls(d, cur.host, &ctl)) < 0) {
		char why[128];
		net_close(d, FALSE);
		scopy(why, neterr, sizeof why);
		gui_log("%s", why);
		if (r != NET_ABORT) {
			LONG q = get_reply(FALSE);
			scopy(neterr, why, sizeof neterr);
			return q < 0 ? q : 0;	/* a refusal, not a lost line */
		}
		ftp_drop();
		return r;
	}
	return 1;
}

/* Ends a transfer. r is what the data loop returned. 1 = server confirmed it. */
LONG ftp_dataend(struct Conn *d, LONG r)
{
	LONG q;
	net_close(d, r >= 0);
	if (r == NET_ABORT) { ftp_drop(); return r; }	/* resynchronising is slower than a new login */
	q = get_reply(FALSE);
	if (r < 0) return r;
	if (q < 0) return q;
	if (q >= 200 && q < 300) return 1;
	scopy(neterr, reply, sizeof neterr);
	return 0;
}

/* 1 = exists, 0 = does not, or NET_ */
LONG ftp_stat(const char *path, ULONG *size, ULONG *date)
{
	int r = ftp_cmd("SIZE %s", path);
	*size = *date = 0;
	if (r < 0) return r;
	if (r != 213) return 0;
	*size = parse_ulong(reply + 4);
	return 1;
}
LONG ftp_mdtm(const char *path, ULONG *date);

/* ---- listings ---- */
static int num(const char *s, int n)
{
	int v = 0;
	while (n--) { if (*s < '0' || *s > '9') return 0; v = v * 10 + *s++ - '0'; }
	return v;
}

static ULONG timeval14(const char *s)
{
	ULONG t = mkdate(num(s, 4), num(s + 4, 2), num(s + 6, 2), num(s + 8, 2), num(s + 10, 2), num(s + 12, 2));
	return t ? t + gmtoff : 0;
}

LONG ftp_mdtm(const char *path, ULONG *date)
{
	int r = ftp_cmd("MDTM %s", path);
	*date = r == 213 && strlen(reply) >= 18 ? timeval14(reply + 4) : 0;
	return r < 0 ? r : 1;
}

static void add(struct DirList *l, const char *name, ULONG size, ULONG date, UWORD mode, BOOL dir, BOOL link)
{
	char disp[256];
	const char *p;
	if (!*name || !strcmp(name, ".") || !strcmp(name, "..")) return;
	for (p = name; *p; p++) if (*p == '/' || (UBYTE)*p < 32) return;	/* not a plain name */
	ftp_todisp(disp, name, sizeof disp);
	dl_add(l, name, disp, dir ? 0 : size, date, mode, dir, link);
}

void parse_mlsd(struct DirList *l, char *s)
{
	ULONG size = 0, date = 0;
	UWORD mode = 0;
	BOOL dir = FALSE, link = FALSE;
	char *name = strchr(s, ' ');

	if (!name) return;
	*name++ = 0;
	while (*s) {
		char *e = strchr(s, ';'), *v = strchr(s, '=');
		if (e) *e = 0;
		if (v) {
			*v++ = 0;
			if (!Stricmp(s, "type")) {
				if (!Stricmp(v, "cdir") || !Stricmp(v, "pdir")) return;
				if (!Stricmp(v, "dir")) dir = TRUE;
				else if (!Strnicmp(v, "OS.unix=s", 9)) link = TRUE;
			} else if (!Stricmp(s, "size")) size = parse_ulong(v);
			else if (!Stricmp(s, "modify") && strlen(v) >= 14) date = timeval14(v);
			else if (!Stricmp(s, "unix.mode")) while (*v >= '0' && *v <= '7') mode = mode * 8 + *v++ - '0';
		}
		if (!e) break;
		s = e + 1;
	}
	add(l, name, size, date, mode & 07777, dir, link);
}

static int month(const char *s)
{
	static const char m[] = "janfebmaraprmayjunjulaugsepoctnovdec";
	int i;
	if (strlen(s) < 3) return 0;
	for (i = 0; i < 12; i++) if (!Strnicmp(s, m + i * 3, 3)) return i + 1;
	return 0;
}

void parse_list(struct DirList *l, char *s)
{
	char tok[12][24], *p = s, *after[12];
	int n = 0, i;

	while (n < 12) {		/* split, remembering where each token ended */
		int k = 0;
		while (*p == ' ' || *p == '\t') p++;
		if (!*p) break;
		while (*p && *p != ' ' && *p != '\t') { if (k < 23) tok[n][k++] = *p; p++; }
		tok[n][k] = 0;
		after[n++] = p;
	}
	if (n >= 4 && tok[0][2] == '-' && tok[0][5] == '-') {	/* MS-DOS style */
		int y = parse_ulong(tok[0] + 6), h = num(tok[1], 2);
		if (y < 100) y += y < 70 ? 2000 : 1900;
		if (tok[1][5] == 'P' && h < 12) h += 12;
		if (tok[1][5] == 'A' && h == 12) h = 0;
		for (p = after[2]; *p == ' '; p++) ;
		add(l, p, parse_ulong(tok[2]), mkdate(y, num(tok[0], 2), num(tok[0] + 3, 2), h, num(tok[1] + 3, 2), 0),
		    0, tok[2][0] == '<', FALSE);
		return;
	}
	if (!strchr("-dlbcps", s[0]) || strlen(tok[0]) < 10) return;	/* "total 123" */
	for (i = 2; i + 2 < n; i++) {
		int mo = month(tok[i]), day, y, h = 0, mi = 0, b;
		ULONG date;
		UWORD mode = 0;
		if (!mo || tok[i - 1][0] < '0' || tok[i - 1][0] > '9' || !(day = parse_ulong(tok[i + 1])) || day > 31) continue;
		if ((p = strchr(tok[i + 2], ':'))) {	/* no year: the last twelve months */
			char now[20];
			fmtdate(now, now_secs(), FALSE);
			y = num(now, 4);
			h = parse_ulong(tok[i + 2]);
			mi = parse_ulong(p + 1);
			if ((date = mkdate(y, mo, day, h, mi, 0)) > now_secs() + 86400) date = mkdate(y - 1, mo, day, h, mi, 0);
		} else date = mkdate(parse_ulong(tok[i + 2]), mo, day, 0, 0, 0);
		for (b = 1; b < 10; b++) mode = mode << 1 | (tok[0][b] != '-' && tok[0][b] != 'S' && tok[0][b] != 'T');
		p = after[i + 2];
		if (*p) p++;			/* exactly one blank: names may start with one */
		if (s[0] == 'l') { char *a = strstr(p, " -> "); if (a) *a = 0; }
		add(l, p, parse_ulong(tok[i - 1]), date, mode, s[0] == 'd', s[0] == 'l');
		return;
	}
}

/* Changes to a directory and reads it. 1 = ok, 0 = refused, or NET_ */
LONG ftp_list(const char *path, struct DirList *l)
{
	struct Conn d;
	LONG r;
	char *buf, *line;
	int n = 0;
	BOOL mlsd;

	if ((r = ftp_cmd("CWD %s", path)) < 0) return r;
	if (r < 200 || r >= 300) { scopy(neterr, reply, sizeof neterr); return 0; }
again:
	mlsd = f_mlsd;
	if ((r = ftp_data(&d, 0, mlsd ? "MLSD" : "LIST", NULL)) != 1) {
		if (r == 0 && mlsd && reply[0] == '5' && reply[1] == '0') { f_mlsd = FALSE; goto again; }
		/* some servers answer 450/550 for an empty directory */
		if (r == 0 && (!strncmp(reply, "450", 3))) return 1;
		return r;
	}
	if (!(buf = AllocVec(4096 + 1024, MEMF_ANY))) { net_close(&d, FALSE); ftp_drop(); return NET_ERR; }
	line = buf + 4096;
	while ((r = net_read(&d, buf, 4096)) > 0) {
		LONG i;
		for (i = 0; i < r; i++) {
			if (buf[i] == '\n') {
				if (n && line[n - 1] == '\r') n--;
				line[n] = 0;
				if (n) { if (mlsd) parse_mlsd(l, line); else parse_list(l, line); }
				n = 0;
			} else if (n < 1022) line[n++] = buf[i];
		}
		if (SetSignal(0, 0) & gui_sigs()) gui_pump();
		if (aborted) { r = NET_ABORT; break; }
	}
	FreeVec(buf);
	return ftp_dataend(&d, r);
}

LONG ftp_delete(const char *path, BOOL isdir, int depth)
{
	struct DirList *l;
	struct Node *n;
	char *p, *s;
	LONG r;

	{ char t[120]; ftp_todisp(t, path, sizeof t); gui_status(S(S_DELETING), t); }
	if (!isdir) {
		if ((r = ftp_cmd("DELE %s", path)) < 0) return r;
		return r >= 200 && r < 300;
	}
	if (depth > 40 || !(l = dl_new())) return 0;
	if ((r = ftp_list(path, l)) == 1 && (p = AllocVec(PATHLEN, MEMF_ANY))) {
		for (n = l->list.lh_Head; n->ln_Succ && r == 1; n = n->ln_Succ) {
			struct Entry *e = (struct Entry *)n;
			r = raw_join(p, path, e->raw, PATHLEN) ? ftp_delete(p, e->isdir && !e->islink, depth + 1) : 0;
		}
		if (r == 1) {		/* we are standing in it: step out first */
			scopy(p, path, PATHLEN);
			if ((s = strrchr(p, '/'))) { s[s == p] = 0; r = ftp_cmd("CWD %s", p); }
			if (r >= 0) r = ftp_cmd("RMD %s", path);
			if (r >= 0) r = r >= 200 && r < 300;
		}
		FreeVec(p);
	}
	dl_free(l);
	return r;
}
