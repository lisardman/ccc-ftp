/* CCC-FTP - a small graphical FTP client for AmigaOS 3.x */
#ifndef CCC_H
#define CCC_H

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/execbase.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <dos/datetime.h>
#include <intuition/intuition.h>
#include <intuition/gadgetclass.h>
#include <intuition/sghooks.h>
#include <libraries/gadtools.h>
#include <libraries/locale.h>
#include <utility/hooks.h>
#include <string.h>
#include <stdarg.h>
#include <clib/alib_protos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/gadtools.h>
#include <proto/utility.h>
#include <proto/locale.h>

#define VERS "1.0"
#define VERDATE "30.12.2026"

enum {
#define STR(id, en, sv) id,
#include "strings.h"
#undef STR
	S_COUNT
};
const char *S(int id);

/* ---- directory lists ---- */
struct Entry {
	struct Node node;		/* ln_Name = display name (ISO-8859-1) */
	ULONG size;			/* 0xffffffff = 4 GB or more */
	ULONG date;			/* seconds since 1978, local time, 0 = unknown */
	char *raw;			/* name exactly as the server sent it */
	UWORD mode;
	UBYTE isdir, islink, sel, pad;
};
struct DirList {
	struct List list;
	APTR pool;
	ULONG count;
};
struct DirList *dl_new(void);
void dl_free(struct DirList *);
struct Entry *dl_add(struct DirList *, const char *raw, const char *disp, ULONG size,
		     ULONG date, UWORD mode, BOOL isdir, BOOL islink);
void dl_sort(struct DirList *, int mode);

/* ---- sites and preferences ---- */
enum { SEC_NONE, SEC_EXPLICIT, SEC_IMPLICIT };
struct Site {
	struct Node node;
	char name[40], host[80], user[64], pass[64], rdir[160], ldir[160], fp[68];
	LONG port;
	WORD sec;
};
enum { EX_ASK, EX_OVERWRITE, EX_RESUME, EX_NEWER, EX_SKIP };
enum { SORT_NAME, SORT_SIZE, SORT_DATE };
struct Prefs {
	WORD sort, exists, hidden, keepalive;
	WORD wx, wy, ww, wh;
};
extern struct Prefs prefs;
extern struct List sites;
void cfg_load(void);
BOOL cfg_save(void);
struct Site *site_new(void);
struct Site *site_find(const char *name);
void site_defaults(struct Site *);
BOOL site_from_url(struct Site *, const char *url);
void sites_free(void);
BOOL site_window(struct Site *out);	/* TRUE = connect to *out */

/* ---- util ---- */
#define PATHLEN 512
void vfmt(char *buf, ULONG size, const char *f, va_list ap);
void fmt(char *buf, ULONG size, const char *f, ...);
void scopy(char *dst, const char *src, ULONG size);
void human(char *buf, ULONG bytes);	/* buf >= 12 */
ULONG ticks(void);			/* 1/50 s */
ULONG now_secs(void);
ULONG mkdate(int y, int mo, int d, int h, int mi, int s);
void fmtdate(char *buf, ULONG secs, BOOL withtime);	/* buf >= 20 */
extern LONG gmtoff;			/* seconds to add to UTC for local time */
void utf8_to_latin(char *dst, const char *src, ULONG size);
BOOL latin_to_utf8(char *dst, const char *src, ULONG size);
BOOL is_utf8(const char *s);
ULONG parse_ulong(const char *s);	/* saturates */
BOOL match_pattern(const char *pat, const char *name);
BOOL raw_join(char *dst, const char *dir, const char *name, ULONG size);

/* ---- local files ---- */
BOOL loc_scan(struct DirList *, const char *path);
BOOL loc_info(const char *path, ULONG *size, ULONG *date, BOOL *isdir);
void loc_setdate(const char *path, ULONG secs);
BOOL loc_delete(const char *path, int depth);
void loc_safename(char *dst, const char *src, ULONG size);
BOOL loc_parent(char *path);
void loc_view(const char *path, BOOL temp);

/* ---- network ---- */
enum { NET_ERR = -1, NET_ABORT = -2, NET_TIMEOUT = -3 };
struct Conn { LONG fd; APTR ssl; BOOL data; };
/* AmiSSL 6 broke the binary interface of AmiSSL 5, so tls.c is compiled once
   against each SDK and the right copy is picked at run time. */
struct TlsOps {
	BOOL (*init)(struct Library *socketbase, LONG *errnoptr);
	void (*exit)(void);
	LONG (*start)(struct Conn *, const char *host, struct Conn *parent);
	LONG (*read)(struct Conn *, APTR, LONG);
	LONG (*write)(struct Conn *, const void *, LONG);	/* may be partial */
	BOOL (*pending)(struct Conn *);
	void (*close)(struct Conn *, BOOL graceful);
};
extern const struct TlsOps tls5, tls6;
LONG neterror(LONG e);
BOOL is_ip(const char *host);
extern char neterr[128];
BOOL net_init(void);
void net_exit(void);
LONG net_wait(LONG fd, BOOL wr, LONG secs);
LONG net_idle(struct Conn *, ULONG sigs, LONG secs);
LONG net_connect(struct Conn *, const char *host, ULONG ip, LONG port, ULONG *ipout);
LONG net_tls(struct Conn *, const char *host, struct Conn *parent);
LONG net_read(struct Conn *, APTR, LONG);
LONG net_write(struct Conn *, const void *, LONG);
void net_close(struct Conn *, BOOL graceful);
BOOL net_pending(struct Conn *);

/* ---- ftp ---- */
extern BOOL ftp_up;			/* logged in */
extern struct Site cur;			/* where */
LONG ftp_open(struct Site *);
LONG ftp_ensure(void);
void ftp_close(void);
void ftp_drop(void);
int ftp_cmd(const char *f, ...);	/* reply code, or NET_xxx */
void ftp_idle(ULONG sigs);
BOOL ftp_pwd(char *buf);
LONG ftp_list(const char *rawpath, struct DirList *);
LONG ftp_delete(const char *rawpath, BOOL isdir, int depth);
void ftp_toraw(char *dst, const char *src, ULONG size);
void ftp_todisp(char *dst, const char *src, ULONG size);
void parse_mlsd(struct DirList *, char *line);
void parse_list(struct DirList *, char *line);

/* ---- transfer queue ---- */
extern ULONG qcount;
BOOL q_add(BOOL up, BOOL isdir, const char *remote, const char *local, ULONG size, ULONG date, BOOL front);
void q_clear(void);
void q_run(void);
LONG xfer_view(const char *remote, const char *local, ULONG size);

/* ---- gui ---- */
extern struct Window *win;
extern struct Screen *scr;
extern APTR vi;
extern struct DrawInfo *dri;
extern volatile BOOL aborted;
extern BOOL quitting;
extern int busy;
BOOL gui_open(const char *pubscreen);
void gui_close(void);
ULONG gui_sigs(void);
void gui_pump(void);
void gui_log(const char *f, ...);
void gui_status(const char *f, ...);
void gui_progress(const char *name, ULONG done, ULONG total, ULONG start, ULONG from, BOOL force);
LONG gui_ask(const char *buttons, const char *f, ...);
BOOL ask_string(const char *title, char *buf, ULONG size, BOOL secret);
struct IntuiMessage *dlg_wait(struct Window *w);
void pw_attach(struct Hook *h, char *real);
void gui_connect(struct Site *);
void gui_disconnect(void);
void gui_refresh(BOOL remote);
void gui_state(void);
BOOL gui_chdir(BOOL remote, const char *path);
void gui_select(BOOL remote, int how, const char *pat);
void gui_transfer(BOOL up);
LONG gui_command(char *line);	/* ARexx return code */
void gui_getsize(void);
extern BPTR logfile;
#define ARRAY(x) (sizeof(x) / sizeof((x)[0]))
#define REG(r, a) register a __asm(#r)

#endif
