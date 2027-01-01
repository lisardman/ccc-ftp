/* TLS through AmiSSL. Compiled twice, see struct TlsOps. */
#include "ccc.h"
#if SSLGEN == 5
#define AmiSSLMasterBase AmiSSLMasterBase5
#define AmiSSLBase AmiSSLBase5
#define AmiSSLExtBase AmiSSLExtBase5
#else
#define AmiSSLMasterBase AmiSSLMasterBase6
#define AmiSSLBase AmiSSLBase6
#define AmiSSLExtBase AmiSSLExtBase6
#endif
#include <proto/amisslmaster.h>
#include <proto/amissl.h>
#include <libraries/amisslmaster.h>
#include <libraries/amissl.h>
#include <amissl/amissl.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>

struct Library *AmiSSLMasterBase, *AmiSSLBase, *AmiSSLExtBase;
static SSL_CTX *ctx;

/* Many servers insist that data connections resume the control session. A
   TLS 1.3 ticket often works only once, so keep the unused ones. */
#define TICKETS 4
static SSL_SESSION *ticket[TICKETS];
static int ntickets;

static int new_session(SSL *ssl, SSL_SESSION *s)
{
	if (SSL_SESSION_get_protocol_version(s) != TLS1_3_VERSION) return 0;
	if (ntickets == TICKETS) {
		SSL_SESSION_free(ticket[0]);
		memmove(ticket, ticket + 1, (TICKETS - 1) * sizeof ticket[0]);
		ntickets--;
	}
	ticket[ntickets++] = s;
	return 1;			/* we keep the reference */
}

static void drop_tickets(void)
{
	while (ntickets) SSL_SESSION_free(ticket[--ntickets]);
}

static void t_exit(void)
{
	if (ctx) { drop_tickets(); SSL_CTX_free(ctx); ctx = NULL; }
	if (AmiSSLBase) { CloseAmiSSL(); AmiSSLBase = NULL; }
	if (AmiSSLMasterBase) { CloseLibrary(AmiSSLMasterBase); AmiSSLMasterBase = NULL; }
}

static BOOL t_init(struct Library *sb, LONG *errnoptr)
{
	if (!(AmiSSLMasterBase = OpenLibrary("amisslmaster.library", AMISSLMASTER_MIN_VERSION))) return FALSE;
	if (OpenAmiSSLTags(
#if SSLGEN == 5
			AMISSL_V3xx,
#else
			AMISSL_V4xx,
#endif
			AmiSSL_UsesOpenSSLStructs, FALSE,
			AmiSSL_GetAmiSSLBase, (ULONG)&AmiSSLBase,
			AmiSSL_GetAmiSSLExtBase, (ULONG)&AmiSSLExtBase,
			AmiSSL_SocketBase, (ULONG)sb,
			AmiSSL_ErrNoPtr, (ULONG)errnoptr, TAG_DONE)) {
		AmiSSLBase = NULL;
		t_exit();
		return FALSE;
	}
	if (!(ctx = SSL_CTX_new(TLS_client_method()))) { t_exit(); return FALSE; }
	SSL_CTX_set_default_verify_paths(ctx);
	SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
	/* ChaCha20 is much cheaper than AES on a 680x0 */
	SSL_CTX_set_ciphersuites(ctx, "TLS_CHACHA20_POLY1305_SHA256:TLS_AES_128_GCM_SHA256:TLS_AES_256_GCM_SHA384");
	SSL_CTX_set_options(ctx, SSL_OP_IGNORE_UNEXPECTED_EOF);
	SSL_CTX_set_mode(ctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
	SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_CLIENT | SSL_SESS_CACHE_NO_INTERNAL);
	SSL_CTX_sess_set_new_cb(ctx, new_session);
	return TRUE;
}

/* Turns an SSL result into "try again" (1) or a NET_ code; 0 = clean end */
static LONG again(struct Conn *c, LONG r)
{
	ULONG e;
	switch (SSL_get_error(c->ssl, r)) {
	case SSL_ERROR_WANT_READ: return net_wait(c->fd, FALSE, 60);
	case SSL_ERROR_WANT_WRITE: return net_wait(c->fd, TRUE, 60);
	case SSL_ERROR_ZERO_RETURN: return 0;
	}
	neterror(NET_ERR);
	if ((e = ERR_get_error())) {
		const char *s = ERR_reason_error_string(e);
		if (s) scopy(neterr, s, sizeof neterr);
	}
	return NET_ERR;
}

static BOOL fingerprint(SSL *ssl, char *out)
{
	X509 *x = SSL_get1_peer_certificate(ssl);
	UBYTE md[32];
	unsigned int n = 32, i;
	BOOL ok = FALSE;

	*out = 0;
	if (!x) return FALSE;
	if (X509_digest(x, EVP_sha256(), md, &n) && n == 32) {
		for (i = 0; i < 32; i++) fmt(out + 2 * i, 3, "%02lx", (ULONG)md[i]);
		ok = TRUE;
	}
	X509_free(x);
	return ok;
}

/* parent == NULL: control connection, checked against the CA store and the
   pinned fingerprint. Otherwise a data connection: must show the same
   certificate as its parent, whose session it resumes. */
static LONG t_start(struct Conn *c, const char *host, struct Conn *parent)
{
	SSL *ssl;
	LONG r, v;
	char fp[68], pfp[68];
	const char *why;

	if (!(ssl = SSL_new(ctx))) return neterror(NET_ERR);
	c->ssl = ssl;
	SSL_set_fd(ssl, c->fd);
	if (!is_ip(host)) SSL_set_tlsext_host_name(ssl, host);
	if (!parent) {
		X509_VERIFY_PARAM *vp = SSL_get0_param(ssl);
		drop_tickets();
		if (is_ip(host)) X509_VERIFY_PARAM_set1_ip_asc(vp, host);
		else X509_VERIFY_PARAM_set1_host(vp, host, 0);
	} else {
		SSL_SESSION *s = ntickets ? ticket[--ntickets] : SSL_get1_session(parent->ssl);
		if (s) { SSL_set_session(ssl, s); SSL_SESSION_free(s); }
	}
	ERR_clear_error();
	while ((r = SSL_connect(ssl)) != 1) {
		LONG w = again(c, r);
		if (w != 1) {
			char t[100];
			if (w == NET_ABORT) return w;
			scopy(t, neterr, sizeof t);
			fmt(neterr, sizeof neterr, S(S_TLSFAIL), t);
			return NET_ERR;
		}
		ERR_clear_error();
	}
	if (!fingerprint(ssl, fp)) return neterror(NET_ERR);
	if (parent) {
		if (!fingerprint(parent->ssl, pfp) || strcmp(fp, pfp)) {
			scopy(neterr, S(S_CERTDATA), sizeof neterr);
			return NET_ERR;
		}
		return 1;
	}
	gui_log(S(S_TLSOK), SSL_get_version(ssl), SSL_CIPHER_get_name(SSL_get_current_cipher(ssl)));
	if (!strcmp(fp, cur.fp)) return 1;
	v = SSL_get_verify_result(ssl);		/* includes the host name */
	if (v == X509_V_OK) return 1;
	why = v == X509_V_ERR_HOSTNAME_MISMATCH || v == X509_V_ERR_IP_ADDRESS_MISMATCH ? S(S_CERTNAME) :
		X509_verify_cert_error_string(v);
	scopy(pfp, fp, 33);			/* two lines of 32 digits */
	pfp[32] = '\n';
	strcpy(pfp + 33, fp + 32);
	switch (gui_ask(S(S_CERTBUT), S(S_CERTASK), host, why, pfp)) {
	case 1: {
		struct Site *s = site_find(cur.name);
		if (s && !strcmp(s->host, cur.host)) { strcpy(s->fp, fp); cfg_save(); }
		} /* fall through */
	case 2:
		strcpy(cur.fp, fp);		/* until we quit or change site */
		return 1;
	}
	return neterror(NET_ABORT);
}

static LONG t_read(struct Conn *c, APTR buf, LONG len)
{
	LONG r;
	for (;;) {
		ERR_clear_error();
		if ((r = SSL_read(c->ssl, buf, len)) > 0) return r;
		if ((r = again(c, r)) != 1) return r;
	}
}

static LONG t_write(struct Conn *c, const void *buf, LONG len)
{
	LONG r;
	for (;;) {
		ERR_clear_error();
		if ((r = SSL_write(c->ssl, buf, len)) > 0) return r;
		if ((r = again(c, r)) == 0) return neterror(NET_ERR);
		if (r != 1) return r;
	}
}

static BOOL t_pending(struct Conn *c) { return SSL_pending(c->ssl) > 0; }

static void t_close(struct Conn *c, BOOL graceful)
{
	if (graceful) {
		SSL_shutdown(c->ssl);
		/* after an upload we have read nothing yet, so the next ticket
		   is still on its way: read until the server hangs up */
		if (!ntickets && SSL_version(c->ssl) == TLS1_3_VERSION && c->data) {
			char b[64];
			LONG r;
			do {
				ERR_clear_error();
				r = SSL_read(c->ssl, b, sizeof b);
			} while (r > 0 || (SSL_get_error(c->ssl, r) == SSL_ERROR_WANT_READ && net_wait(c->fd, FALSE, 5) == 1));
		}
	} else SSL_set_quiet_shutdown(c->ssl, 1);
	SSL_free(c->ssl);
	c->ssl = NULL;
}

#if SSLGEN == 5
const struct TlsOps tls5 =
#else
const struct TlsOps tls6 =
#endif
	{ t_init, t_exit, t_start, t_read, t_write, t_pending, t_close };
