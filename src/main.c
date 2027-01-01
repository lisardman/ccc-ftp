/* Startup, main loop, ARexx port */
#include "ccc.h"
#include <workbench/startup.h>
#include <exec/tasks.h>
#include <rexx/storage.h>

const char version[] = "$VER: CCC-FTP " VERS " (" VERDATE ")";
BOOL swedish;
struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
struct Library *GadToolsBase;
struct Library *UtilityBase;
struct LocaleBase *LocaleBase;

#define STACK 65536			/* AmiSSL wants plenty */
#define TEMPLATE "SITE,PUBSCREEN/K,SCRIPT/K,LOG/K,LANGUAGE/K"
static LONG args[5];
static struct MsgPort *rexx;

static void rexx_poll(void)
{
	struct RexxMsg *m;
	char b[600];
	while (!busy && !quitting && rexx && (m = (struct RexxMsg *)GetMsg(rexx))) {
		scopy(b, (char *)m->rm_Args[0], sizeof b);
		m->rm_Result1 = gui_command(b);
		m->rm_Result2 = 0;
		ReplyMsg((struct Message *)m);
	}
}

static void script(const char *name)
{
	char b[600];
	BPTR f = Open((STRPTR)name, MODE_OLDFILE);
	if (!f) { gui_status(S(S_CANTREAD), name); return; }
	while (!quitting && FGets(f, b, sizeof b)) {
		char *p = strchr(b, '\n');
		LONG rc;
		if (p) *p = 0;
		/* a URL can hold a password */
		if (*b && *b != ';') gui_log("[%s]", strstr(b, "://") ? "CONNECT" : b);
		if ((rc = gui_command(b))) gui_log("RC %ld", rc);
	}
	Close(f);
}

static void run(void)
{
	struct RDArgs *rda = NULL;
	struct Process *me = (struct Process *)FindTask(NULL);
	struct Locale *loc;
	APTR oldwin = me->pr_WindowPtr;
	static struct Site s;

	if (me->pr_CLI && !(rda = ReadArgs(TEMPLATE, args, NULL))) { PrintFault(IoErr(), "CCC-FTP"); return; }
	NewList(&sites);
	if (LocaleBase && (loc = OpenLocale(NULL))) {
		gmtoff = -loc->loc_GMTOffset * 60;
		swedish = !Strnicmp(loc->loc_LanguageName, "svenska", 7) || !Strnicmp(loc->loc_LanguageName, "swedish", 7);
		CloseLocale(loc);
	}
	if (args[4]) swedish = !Strnicmp((STRPTR)args[4], "sv", 2);
	cfg_load();
	if (args[3]) logfile = Open((STRPTR)args[3], MODE_NEWFILE);
	if (gui_open((char *)args[1])) {
		me->pr_WindowPtr = win;		/* DOS requesters on our screen */
		Forbid();
		if (!FindPort("CCC-FTP")) rexx = CreateMsgPort();
		if (rexx) { rexx->mp_Node.ln_Name = "CCC-FTP"; AddPort(rexx); }
		Permit();
		gui_chdir(FALSE, "");
		if (args[0]) {
			struct Site *f = site_find((char *)args[0]);
			if (f) s = *f;
			if (f || site_from_url(&s, (char *)args[0])) gui_connect(&s);
			else gui_status(S(S_NOHOST), args[0]);
		}
		if (args[2]) script((char *)args[2]);
		while (!quitting) {
			ULONG sigs = gui_sigs() | (rexx ? 1L << rexx->mp_SigBit : 0);
			gui_pump();
			rexx_poll();
			if (quitting) break;
			if (qcount) { q_run(); continue; }
			if (ftp_up) ftp_idle(sigs);
			else if (Wait(sigs) & SIGBREAKF_CTRL_C) break;
		}
		aborted = quitting = FALSE;
		busy++;
		q_clear();
		ftp_close();
		if (rexx) {
			struct Message *m;
			Forbid();
			RemPort(rexx);
			while ((m = GetMsg(rexx))) { ((struct RexxMsg *)m)->rm_Result1 = 20; ReplyMsg(m); }
			DeleteMsgPort(rexx);
			Permit();
		}
	} else PutStr("CCC-FTP: cannot open the window\n");
	me->pr_WindowPtr = oldwin;
	gui_close();
	net_exit();
	sites_free();
	if (logfile) Close(logfile);
	if (rda) FreeArgs(rda);
}

/* Everything runs on our own stack, whatever the icon or the shell gave us */
static void __attribute__((noinline)) on_stack(void)
{
	static struct StackSwapStruct sss;
	static APTR mem;
	struct Task *t = FindTask(NULL);

	if ((ULONG)t->tc_SPUpper - (ULONG)t->tc_SPLower >= STACK) { run(); return; }
	if (!(mem = AllocVec(STACK, MEMF_ANY))) return;
	sss.stk_Lower = mem;
	sss.stk_Upper = (ULONG)mem + STACK;
	sss.stk_Pointer = (APTR)((ULONG)mem + STACK - 16);
	StackSwap(&sss);
	run();
	StackSwap(&sss);
	FreeVec(mem);
}

int main(void)
{
	int rc = 20;
	IntuitionBase = (struct IntuitionBase *)OpenLibrary("intuition.library", 39);
	GfxBase = (struct GfxBase *)OpenLibrary("graphics.library", 39);
	GadToolsBase = OpenLibrary("gadtools.library", 39);
	UtilityBase = OpenLibrary("utility.library", 39);
	LocaleBase = (struct LocaleBase *)OpenLibrary("locale.library", 38);
	if (IntuitionBase && GfxBase && GadToolsBase && UtilityBase) { on_stack(); rc = 0; }
	if (LocaleBase) CloseLibrary((struct Library *)LocaleBase);
	if (UtilityBase) CloseLibrary(UtilityBase);
	if (GadToolsBase) CloseLibrary(GadToolsBase);
	if (GfxBase) CloseLibrary((struct Library *)GfxBase);
	if (IntuitionBase) CloseLibrary((struct Library *)IntuitionBase);
	return rc;
}
