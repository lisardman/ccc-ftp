/* The transfer queue. Directories are expanded one level at a time, so a
   deep tree never has to fit in memory. */
#include "ccc.h"

LONG ftp_data(struct Conn *, ULONG, const char *, const char *);
LONG ftp_dataend(struct Conn *, LONG);
LONG ftp_stat(const char *, ULONG *, ULONG *);
LONG ftp_mdtm(const char *, ULONG *);
BOOL ftp_mfmt(void);

struct Job {
	struct MinNode node;
	ULONG size, date;
	UBYTE up, isdir, tries;
	UBYTE resume;		/* a retry */
	UBYTE started;		/* the target holds our data, safe to resume */
	char *local;
	char remote[1];
};

ULONG qcount;
static struct MinList queue;
static BOOL inited;
static ULONG nfiles, nbytes, nskip, nfail;
#define BUFSIZE 32768
#define TRIES 3

static void init(void)
{
	if (!inited) { NewList((struct List *)&queue); inited = TRUE; }
}

BOOL q_add(BOOL up, BOOL isdir, const char *remote, const char *local, ULONG size, ULONG date, BOOL front)
{
	ULONG rl = strlen(remote) + 1;
	struct Job *j = AllocVec(sizeof *j + rl + strlen(local) + 1, MEMF_CLEAR);
	init();
	if (!j) { gui_status("%s", S(S_NOMEM)); return FALSE; }
	j->up = up;
	j->isdir = isdir;
	j->size = size;
	j->date = date;
	strcpy(j->remote, remote);
	j->local = strcpy(j->remote + rl, local);
	if (front) AddHead((struct List *)&queue, (struct Node *)j);
	else AddTail((struct List *)&queue, (struct Node *)j);
	qcount++;
	return TRUE;
}

void q_clear(void)
{
	struct Node *n;
	init();
	while ((n = RemHead((struct List *)&queue))) FreeVec(n);
	qcount = 0;
}

enum { DO_SKIP, DO_ALL, DO_RESUME, DO_ABORT };

/* What to do about a target that exists */
static int decide(struct Job *j, const char *name, ULONG have, ULONG hdate, LONG (*getdate)(const char *, ULONG *))
{
	char a[12], b[12];
	BOOL can = have < j->size && have;
	int pol = prefs.exists;
	static int all;			/* answer for the rest of this run */

	if (!name) { all = 0; return 0; }
	if (j->resume) return can ? DO_RESUME : have == j->size && have ? DO_SKIP : DO_ALL;
	if (pol == EX_ASK && all) pol = all;
	switch (pol) {
	case EX_OVERWRITE: return DO_ALL;
	case EX_SKIP: return DO_SKIP;
	case EX_RESUME: return can ? DO_RESUME : have == j->size ? DO_SKIP : DO_ALL;
	case EX_NEWER:
		if (getdate && getdate(j->remote, &hdate) < 0) return DO_ABORT;
		return j->date > hdate + 2 ? DO_ALL : DO_SKIP;
	}
	human(a, j->size);
	human(b, have);
	pol = gui_ask(S(can ? S_EXISTBUTR : S_EXISTBUT), S(S_EXISTASK), name, a, b);
	if (can) { if (pol == 1) return DO_RESUME; if (pol) pol--; }
	switch (pol) {
	case 1: return DO_ALL;
	case 2: all = EX_OVERWRITE; return DO_ALL;
	case 3: return DO_SKIP;
	case 4: all = EX_SKIP; return DO_SKIP;
	}
	return DO_ABORT;
}

/* These return 1 = done, 0 = this file failed, -9 = skipped, or NET_ */
#define SKIPPED -9

static LONG get_file(struct Job *j)
{
	struct Conn d;
	ULONG have, hdate, from = 0, done, start;
	BOOL isdir, eof = FALSE;
	LONG r, fill = 0;
	BPTR f;
	UBYTE *buf;
	const char *name = FilePart(j->local);

	if (j->size == 0xffffffff) { gui_log(S(S_TOOBIG), name); return 0; }
	if (!j->size) {			/* links and odd servers: ask */
		ULONG s, t;
		if ((r = ftp_stat(j->remote, &s, &t)) < 0) return r;
		if (r == 1) j->size = s;
	}
	if (loc_info(j->local, &have, &hdate, &isdir)) {
		if (isdir) { gui_log(S(S_CANTWRITE), name, (LONG)ERROR_OBJECT_WRONG_TYPE); return 0; }
		switch (decide(j, name, have, hdate, NULL)) {
		case DO_SKIP: return SKIPPED;
		case DO_ABORT: aborted = TRUE; return NET_ABORT;
		case DO_RESUME: from = have;
		}
	}
	if (!(buf = AllocVec(BUFSIZE, MEMF_ANY))) { gui_log("%s", S(S_NOMEM)); return 0; }
	/* talk to the server before touching the local file */
	if ((r = ftp_data(&d, from, "RETR", j->remote)) != 1) {
		if (!r) gui_log("%s", neterr);
		FreeVec(buf);
		return r;
	}
	f = Open(j->local, from ? MODE_READWRITE : MODE_NEWFILE);
	if (!f || (from && Seek(f, 0, OFFSET_END) == -1)) {
		gui_log(S(S_CANTWRITE), name, IoErr());
		if (f) Close(f);
		FreeVec(buf);
		ftp_dataend(&d, NET_ERR);
		return 0;
	}
	j->started = TRUE;
	done = from;
	start = ticks();
	gui_progress(name, done, j->size, start, from, TRUE);
	while (!eof) {
		r = net_read(&d, buf + fill, BUFSIZE - fill);
		if (r > 0) fill += r; else eof = TRUE;
		if (fill == BUFSIZE || (eof && fill)) {	/* few, large writes */
			if (Write(f, buf, fill) != fill) {
				gui_log(S(S_CANTWRITE), name, IoErr());
				ftp_dataend(&d, NET_ERR);
				r = 0;
				goto out;
			}
			done += fill;
			fill = 0;
		}
		gui_progress(name, done + fill, j->size, start, from, FALSE);
		if (SetSignal(0, 0) & gui_sigs()) gui_pump();
		if (aborted) { r = NET_ABORT; eof = TRUE; }
	}
	r = ftp_dataend(&d, r);
	if (!r) gui_log("%s", neterr);
	if (r == 1 && j->size && done < j->size) { gui_log(S(S_BADSIZE), name); r = 0; }
out:
	if (!Close(f) && r == 1) r = 0;
	FreeVec(buf);
	nbytes += done - from;
	if (r == 1) loc_setdate(j->local, j->date);
	return r;
}

static LONG put_file(struct Job *j)
{
	struct Conn d;
	ULONG have, hdate, from = 0, done, start;
	LONG r, n;
	BPTR f;
	UBYTE *buf;
	const char *name = FilePart(j->local);

	if ((r = ftp_stat(j->remote, &have, &hdate)) < 0) return r;
	if (r == 1) switch (decide(j, name, have, 0, ftp_mdtm)) {
	case DO_SKIP: return SKIPPED;
	case DO_ABORT: if (ftp_up) aborted = TRUE; return ftp_up ? NET_ABORT : NET_ERR;
	case DO_RESUME: from = have;
	}
	if (!(f = Open(j->local, MODE_OLDFILE))) { gui_log(S(S_CANTREAD), name); return 0; }
	if (!(buf = AllocVec(BUFSIZE, MEMF_ANY))) { gui_log("%s", S(S_NOMEM)); Close(f); return 0; }
	if (from && Seek(f, from, OFFSET_BEGINNING) == -1) { gui_log(S(S_CANTREAD), name); r = 0; goto out; }
	/* APPE continues at the end of the remote file, which is where we are */
	if ((r = ftp_data(&d, 0, from ? "APPE" : "STOR", j->remote)) != 1) {
		if (!r) gui_log("%s", neterr);
		goto out;
	}
	j->started = TRUE;
	done = from;
	start = ticks();
	gui_progress(name, done, j->size, start, from, TRUE);
	n = 0;
	while ((r = Read(f, buf, BUFSIZE)) > 0) {
		UBYTE *p = buf;
		LONG left = r;
		while (left && n >= 0) {	/* small steps keep the display moving */
			LONG k = left > 8192 ? 8192 : left;
			if ((n = net_write(&d, p, k)) < 0) break;
			p += k;
			left -= k;
			done += k;
			gui_progress(name, done, j->size, start, from, FALSE);
			if (SetSignal(0, 0) & gui_sigs()) gui_pump();
			if (aborted) n = NET_ABORT;
		}
		if (n < 0) { r = n; break; }
	}
	if (r < 0 && n >= 0) {		/* local read error */
		gui_log(S(S_CANTREAD), name);
		ftp_dataend(&d, NET_ERR);
		r = 0;
		goto out;
	}
	r = ftp_dataend(&d, r);
	if (!r) gui_log("%s", neterr);
	nbytes += done - from;
	if (r == 1 && ftp_mfmt() && j->date) {
		char t[20], z[20];
		ULONG u = j->date - gmtoff, s = u % 86400;
		fmtdate(t, u, FALSE);
		t[4] = t[7] = t[10] = 0;
		fmt(z, sizeof z, "%s%s%s%02ld%02ld%02ld", t, t + 5, t + 8, s / 3600, s / 60 % 60, s % 60);
		if ((n = ftp_cmd("MFMT %s %s", z, j->remote)) == NET_ABORT) r = n;
	}
out:
	FreeVec(buf);
	Close(f);
	return r;
}

/* Puts the contents of a directory at the front of the queue, in order */
static LONG expand(struct Job *j)
{
	struct DirList *l = dl_new();
	struct Node *n;
	char *a, *b, safe[108];
	LONG r = 0;

	if (!l) return 0;
	if (!(a = AllocVec(PATHLEN * 2, MEMF_ANY))) { dl_free(l); return 0; }
	b = a + PATHLEN;
	if (j->up) {
		if ((r = ftp_cmd("CWD %s", j->remote)) >= 0) {
			if (r >= 200 && r < 300) r = 1;
			else if ((r = ftp_cmd("MKD %s", j->remote)) >= 0) r = r >= 200 && r < 300;
		}
		if (r == 1 && !loc_scan(l, j->local)) { gui_log(S(S_CANTREAD), j->local); r = 0; }
	} else {
		ULONG s, t;
		BOOL isdir = FALSE;
		BPTR lock;
		if (loc_info(j->local, &s, &t, &isdir)) r = isdir;
		else if ((lock = CreateDir(j->local))) { UnLock(lock); r = 1; }
		if (!r) gui_log(S(S_CANTWRITE), j->local, IoErr());
		else if ((r = ftp_list(j->remote, l)) == 0) gui_log("%s", neterr);
	}
	if (r == 1) {
		dl_sort(l, SORT_NAME);
		for (n = l->list.lh_TailPred; n->ln_Pred; n = n->ln_Pred) {
			struct Entry *e = (struct Entry *)n;
			BOOL ok;
			if (j->up) {
				char raw[256];
				ftp_toraw(raw, e->node.ln_Name, sizeof raw);
				scopy(b, j->local, PATHLEN);
				ok = raw_join(a, j->remote, raw, PATHLEN) && AddPart(b, e->node.ln_Name, PATHLEN);
			} else {
				loc_safename(safe, e->node.ln_Name, sizeof safe);
				scopy(b, j->local, PATHLEN);
				ok = raw_join(a, j->remote, e->raw, PATHLEN) && AddPart(b, safe, PATHLEN);
			}
			/* a linked directory could lead round in circles */
			if (e->isdir && e->islink) { gui_log(S(S_SKIPPED), e->node.ln_Name); nskip++; continue; }
			if (!ok || !q_add(j->up, e->isdir, a, b, e->size, e->date, TRUE)) nfail++;
		}
	}
	FreeVec(a);
	dl_free(l);
	return r;
}

void q_run(void)
{
	struct Job *j;
	BOOL up = FALSE, down = FALSE;
	char h[12];

	init();
	nfiles = nbytes = nskip = nfail = 0;
	decide(NULL, NULL, 0, 0, NULL);
	busy++;
	aborted = FALSE;
	gui_state();
	while (!aborted && (j = (struct Job *)RemHead((struct List *)&queue))) {
		LONG r;
		ULONG before = nbytes;
		qcount--;
		if (j->up) up = TRUE; else down = TRUE;
		if ((r = ftp_ensure()) == 1) r = j->isdir ? expand(j) : j->up ? put_file(j) : get_file(j);
		else if (r == 0) {		/* refused, for example a wrong password */
			nfail += qcount;
			q_clear();
		}
		if (r == 1) { if (!j->isdir) nfiles++; }
		else if (r == SKIPPED) { nskip++; gui_log(S(S_SKIPPED), FilePart(j->local)); }
		else if (r == NET_ABORT) aborted = TRUE;
		else if (r < 0 && j->tries < TRIES) {	/* lost the line: come back and resume */
			LONG t;
			if (nbytes != before) j->tries = 0;	/* it got further: worth going on */
			j->tries++;
			j->resume = j->started;
			AddHead((struct List *)&queue, (struct Node *)j);
			qcount++;
			ftp_drop();
			gui_log(S(S_RECONNECT), (LONG)j->tries, (LONG)TRIES);
			for (t = 0; t < j->tries * 100 && !aborted; t += 10) { Delay(10); gui_pump(); }
			continue;
		} else {
			nfail++;
			if (r < 0) {		/* gave up on the server: the rest would fail as well */
				nfail += qcount;
				q_clear();
			}
		}
		FreeVec(j);
	}
	if (aborted) q_clear();
	human(h, nbytes);
	gui_progress(NULL, 0, 0, 0, 0, TRUE);
	if (aborted) gui_status("%s", S(S_ABORTED));
	else gui_status(S(S_QDONE), nfiles, h, nskip, nfail);
	gui_log(S(S_QDONE), nfiles, h, nskip, nfail);
	aborted = FALSE;
	busy--;
	if (down && !quitting) gui_refresh(FALSE);
	if (up && !quitting && ftp_up) gui_refresh(TRUE);
	gui_state();
}

/* Fetches one file for viewing, outside the queue */
LONG xfer_view(const char *remote, const char *local, ULONG size)
{
	struct Job *j = AllocVec(sizeof *j + strlen(remote) + 1, MEMF_CLEAR);
	LONG r;
	if (!j) return 0;
	strcpy(j->remote, remote);
	j->local = (char *)local;
	j->size = size;
	DeleteFile((STRPTR)local);
	r = get_file(j);
	FreeVec(j);
	return r;
}

ULONG q_failed(void) { return nfail; }
