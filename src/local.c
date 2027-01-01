/* The Amiga side of the file operations */
#include "ccc.h"

BOOL loc_scan(struct DirList *l, const char *path)
{
	struct FileInfoBlock *fib;
	BPTR lock;
	BOOL ok = FALSE;

	if (!*path) {			/* list volumes and assigns */
		ULONG flags = LDF_VOLUMES | LDF_ASSIGNS | LDF_READ;
		struct DosList *d = LockDosList(flags);
		while ((d = NextDosEntry(d, flags & ~LDF_READ))) {
			UBYTE *b = BADDR(d->dol_Name);
			char name[110];
			int n = b[0] > 107 ? 107 : b[0];
			memcpy(name, b + 1, n);
			strcpy(name + n, ":");
			dl_add(l, name, name, 0, 0, 0, TRUE, FALSE);
		}
		UnLockDosList(flags);
		return TRUE;
	}
	if (!(fib = AllocDosObject(DOS_FIB, NULL))) return FALSE;
	if ((lock = Lock((STRPTR)path, ACCESS_READ))) {
		if (Examine(lock, fib) && fib->fib_DirEntryType > 0) {
			while (ExNext(lock, fib)) {
				ULONG t = fib->fib_Date.ds_Days * 86400 + fib->fib_Date.ds_Minute * 60 + fib->fib_Date.ds_Tick / 50;
				if (!dl_add(l, fib->fib_FileName, fib->fib_FileName, fib->fib_Size, t, 0,
					    fib->fib_DirEntryType > 0, fib->fib_DirEntryType == ST_SOFTLINK || fib->fib_DirEntryType == ST_LINKDIR)) break;
			}
			ok = IoErr() == ERROR_NO_MORE_ENTRIES;
		}
		UnLock(lock);
	}
	FreeDosObject(DOS_FIB, fib);
	return ok;
}

BOOL loc_info(const char *path, ULONG *size, ULONG *date, BOOL *isdir)
{
	struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
	BPTR lock;
	BOOL ok = FALSE;

	if (!fib) return FALSE;
	if ((lock = Lock((STRPTR)path, ACCESS_READ))) {
		if (Examine(lock, fib)) {
			*size = fib->fib_Size;
			*date = fib->fib_Date.ds_Days * 86400 + fib->fib_Date.ds_Minute * 60 + fib->fib_Date.ds_Tick / 50;
			*isdir = fib->fib_DirEntryType > 0;
			ok = TRUE;
		}
		UnLock(lock);
	}
	FreeDosObject(DOS_FIB, fib);
	return ok;
}

void loc_setdate(const char *path, ULONG t)
{
	struct DateStamp d;
	if (!t) return;
	d.ds_Days = t / 86400;
	d.ds_Minute = t % 86400 / 60;
	d.ds_Tick = t % 60 * 50;
	SetFileDate((STRPTR)path, &d);
}

BOOL loc_delete(const char *path, int depth)
{
	ULONG size, date;
	BOOL isdir;

	/* DeleteFile() on a link removes the link, so try that first */
	if (DeleteFile((STRPTR)path)) return TRUE;
	if (IoErr() != ERROR_DIRECTORY_NOT_EMPTY || depth > 40) return FALSE;
	if (loc_info(path, &size, &date, &isdir) && isdir) {
		struct DirList *l = dl_new();
		struct Node *n;
		BOOL ok = l && loc_scan(l, path);
		char *p = ok ? AllocVec(PATHLEN, MEMF_ANY) : NULL;
		if (!p) ok = FALSE;
		if (ok) for (n = l->list.lh_Head; n->ln_Succ && ok && !aborted; n = n->ln_Succ) {
			scopy(p, path, PATHLEN);
			ok = AddPart(p, n->ln_Name, PATHLEN) && loc_delete(p, depth + 1);
			gui_pump();
		}
		FreeVec(p);
		dl_free(l);
		if (!ok || aborted) return FALSE;
	}
	return DeleteFile((STRPTR)path) != 0;
}

/* A server decides the names we get, so never let one escape the directory */
void loc_safename(char *d, const char *s, ULONG size)
{
	char *o = d;
	if (size > 104) size = 104;
	while (*s && --size) {
		UBYTE c = *s++;
		*d++ = (c == '/' || c == ':' || c < 32 || (c > 126 && c < 160)) ? '_' : c;
	}
	*d = 0;
	if (!*o) strcpy(o, "_");
}

BOOL loc_parent(char *p)
{
	int n = strlen(p);
	if (!n) return FALSE;
	if (p[n - 1] == ':') { *p = 0; return TRUE; }
	if (p[n - 1] == '/') p[--n] = 0;
	while (n && p[n - 1] != '/' && p[n - 1] != ':') n--;
	if (n && p[n - 1] == '/') n--;
	p[n] = 0;
	return TRUE;
}

void loc_view(const char *path, BOOL temp)
{
	char cmd[PATHLEN + 80], q[PATHLEN];
	const char *s;
	char *d = q;
	BPTR in, out;

	/* the name ends up on a shell command line: quote it */
	for (s = path; *s && d < q + PATHLEN - 3; s++) {
		if (*s == '`' || *s == '$' || (UBYTE)*s < 32) { gui_status("%s", S(S_BADNAME)); return; }
		if (*s == '"' || *s == '*') *d++ = '*';
		*d++ = *s;
	}
	*d = 0;
	fmt(cmd, sizeof cmd, temp ? "SYS:Utilities/MultiView \"%s\"\nC:Delete >NIL: \"%s\"\n" : "SYS:Utilities/MultiView \"%s\"\n", q, q);
	in = Open("NIL:", MODE_OLDFILE);
	out = Open("NIL:", MODE_NEWFILE);
	if (SystemTags(cmd, SYS_Input, in, SYS_Output, out, SYS_Asynch, TRUE, NP_StackSize, 16384, TAG_DONE) == -1) {
		Close(in);
		Close(out);
	}
}
