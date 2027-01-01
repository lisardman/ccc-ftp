/* Sockets and TLS. Everything is non-blocking underneath: whenever we have
   to wait, WaitSelect() also waits for the window, so the GUI stays alive
   without a second task. */
#include "ccc.h"
#include <proto/bsdsocket.h>
#include <sys/ioctl.h>
#include <netinet/tcp.h>
#include <bsdsocket/socketbasetags.h>
#include <errno.h>
struct Library *SocketBase;
static const struct TlsOps *tls;
char neterr[128];
static LONG sockerrno;

BOOL net_init(void)
{
	if (SocketBase) return TRUE;
	if (!(SocketBase = OpenLibrary("bsdsocket.library", 4))) return FALSE;
	SocketBaseTags(SBTM_SETVAL(SBTC_ERRNOLONGPTR), (ULONG)&sockerrno,
		       SBTM_SETVAL(SBTC_BREAKMASK), 0, TAG_DONE);
	return TRUE;
}

void net_exit(void)
{
	if (tls) { tls->exit(); tls = NULL; }
	if (SocketBase) { CloseLibrary(SocketBase); SocketBase = NULL; }
}

LONG neterror(LONG e)
{
	switch (e) {
	case NET_TIMEOUT: scopy(neterr, S(S_TIMEOUT), sizeof neterr); break;
	case NET_ABORT: scopy(neterr, S(S_ABORTED), sizeof neterr); break;
	default: scopy(neterr, S(S_LOST), sizeof neterr);
	}
	return e;
}

/* Waits until the socket is ready. Returns 1 or a NET_ code. */
LONG net_wait(LONG fd, BOOL wr, LONG secs)
{
	ULONG start = ticks();

	for (;;) {
		fd_set set;
		struct timeval tv;
		ULONG sigs = gui_sigs();
		LONG n;

		FD_ZERO(&set);
		FD_SET(fd, &set);
		tv.tv_sec = 1;
		tv.tv_usec = 0;
		n = WaitSelect(fd + 1, wr ? NULL : &set, wr ? &set : NULL, NULL, &tv, &sigs);
		if (sigs) gui_pump();
		if (sigs & SIGBREAKF_CTRL_C) aborted = quitting = TRUE;
		if (aborted) return neterror(NET_ABORT);
		if (n > 0) return 1;
		if (n < 0 && sockerrno != EINTR) return neterror(NET_ERR);
		if (ticks() - start > (ULONG)secs * 50) return neterror(NET_TIMEOUT);
	}
}

/* Idle wait. Returns 1 if the server said something, 0 on a signal or timeout. */
LONG net_idle(struct Conn *c, ULONG sigs, LONG secs)
{
	fd_set set;
	struct timeval tv;
	LONG n;

	FD_ZERO(&set);
	FD_SET(c->fd, &set);
	tv.tv_sec = secs;
	tv.tv_usec = 0;
	n = WaitSelect(c->fd + 1, &set, NULL, NULL, &tv, &sigs);
	if (sigs & SIGBREAKF_CTRL_C) quitting = TRUE;
	return sigs ? 2 : n;
}

LONG net_connect(struct Conn *c, const char *host, ULONG ip, LONG port, ULONG *ipout)
{
	struct sockaddr_in sa;
	LONG one = 1, err = 0, r;
	socklen_t len = sizeof err;

	c->fd = -1;
	c->ssl = NULL;
	if (host) {
		if ((ip = inet_addr((STRPTR)host)) == INADDR_NONE) {
			struct hostent *h = gethostbyname((STRPTR)host);
			if (!h || h->h_addrtype != AF_INET) {
				fmt(neterr, sizeof neterr, S(S_NOHOST), host);
				return NET_ERR;
			}
			memcpy(&ip, h->h_addr_list[0], 4);
		}
		*ipout = ip;
	}
	memset(&sa, 0, sizeof sa);
	sa.sin_family = AF_INET;
	sa.sin_len = sizeof sa;
	sa.sin_port = htons(port);
	sa.sin_addr.s_addr = ip;
	if ((c->fd = socket(AF_INET, SOCK_STREAM, 0)) < 0) return neterror(NET_ERR);
	IoctlSocket(c->fd, FIONBIO, (APTR)&one);
	setsockopt(c->fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one);
	if (connect(c->fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
		if (sockerrno != EINPROGRESS && sockerrno != EWOULDBLOCK) r = NET_ERR;
		else if ((r = net_wait(c->fd, TRUE, 30)) == 1) {
			getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &err, &len);
			if (err) r = NET_ERR;
		}
		if (r < 0) {
			net_close(c, FALSE);
			if (r == NET_ERR) scopy(neterr, S(S_NOCONN), sizeof neterr);
			return r;
		}
	}
	return 1;
}

BOOL is_ip(const char *h) { return inet_addr((STRPTR)h) != INADDR_NONE; }

LONG net_tls(struct Conn *c, const char *host, struct Conn *parent)
{
	if (!tls && (SysBase->AttnFlags & AFF_68020)) {
		if (tls6.init(SocketBase, &sockerrno)) tls = &tls6;
		else if (tls5.init(SocketBase, &sockerrno)) tls = &tls5;
	}
	if (!tls) { scopy(neterr, S(S_NOSSL), sizeof neterr); return NET_ERR; }
	return tls->start(c, host, parent);
}

/* > 0 bytes, 0 = end of stream, or a NET_ code */
LONG net_read(struct Conn *c, APTR buf, LONG len)
{
	for (;;) {
		LONG r;
		if (c->ssl) {
			return tls->read(c, buf, len);
		} else {
			if ((r = recv(c->fd, buf, len, 0)) >= 0) return r;
			if (sockerrno != EWOULDBLOCK && sockerrno != EINTR) return neterror(NET_ERR);
			if ((r = net_wait(c->fd, FALSE, 60)) != 1) return r;
		}
	}
}

/* Writes everything. Returns len or a NET_ code. */
LONG net_write(struct Conn *c, const void *buf, LONG len)
{
	const UBYTE *p = buf;
	LONG left = len;
	while (left) {
		LONG r;
		if (c->ssl) {
			if ((r = tls->write(c, p, left)) < 0) return r;
		} else if ((r = send(c->fd, (APTR)p, left, 0)) < 0) {
			if (sockerrno != EWOULDBLOCK && sockerrno != EINTR) return neterror(NET_ERR);
			if ((r = net_wait(c->fd, TRUE, 60)) != 1) return r;
			continue;
		}
		p += r;
		left -= r;
	}
	return len;
}

BOOL net_pending(struct Conn *c) { return c->ssl && tls->pending(c); }

void net_close(struct Conn *c, BOOL graceful)
{
	if (c->ssl) tls->close(c, graceful);
	if (c->fd >= 0) CloseSocket(c->fd);
	c->fd = -1;
}
