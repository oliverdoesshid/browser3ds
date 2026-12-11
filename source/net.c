/*
 * net.c - libcurl based page downloader for the 3DS.
 *
 * Requires the devkitPro packages 3ds-curl and 3ds-mbedtls.
 */
#include "net.h"

#include <3ds.h>
#include <curl/curl.h>

#include <ctype.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* 1 MiB for the socket stack: the page and the pictures move in bigger
 * pieces, so a slow link still keeps the round trips down. */
#define SOC_BUFFER_SIZE (1024 * 1024)
/* The biggest page the browser can hold while it lays it out. */
#define PAGE_MAX_BYTES  NET_PAGE_MAX
#define PAGE_DIR        "sdmc:/3ds/browser3ds"
#define PAGE_PATH       NET_PAGE_PATH
#define MEDIA_DIR       "sdmc:/3ds/browser3ds/media"
#define CA_PATH         "sdmc:/config/ssl/cacert.pem"

static u32 *socBuffer = NULL;
static char sCookiePath[128];
static int socReady = 0;
static int sslcReady = 0;
static volatile int sAbort = 0;
static NetProgressFn sProgCb = NULL;
static void *sProgUd = NULL;
/* set when the body reached the size the server announced */
static int sBodyDone;
static curl_off_t sLastBytes;   /* the transfer progress at the last check */
static u64 sLastMs;             /* when the last byte arrived */
static int sStalled;            /* 1: the server stopped in the middle */
/* bytes already in the file when a resumed download started */
static curl_off_t sProgBase;
/* How long a request may send nothing before it is stopped. A page gets
 * 20 s, a picture or a media file 12 s, an API answer 8 s, so a dead
 * Invidious or Piped server gives way to the next one fast. */
static int sStallMs = 20000;
/* the write buffer of the file that a transfer fills, one at a time */
static char sWriteBuf[64 * 1024];
/* 1: this thread reads the keys during a transfer. The worker turns it
 * off, because only the main thread reads the keys. */
static int sWatchInput = 1;

/* A host that just failed is skipped for a minute, so the next stream or
 * API request does not sit on the same dead mirror. Six entries cover the
 * API servers and the stream hosts of one video. */
#define FAIL_HOSTS   6
/* A host that failed is skipped for 30 s. Each failure in a row doubles
 * the hold, up to five minutes, so a dead mirror stops costing requests.
 * A host that answers again is forgotten at once. */
#define FAIL_MS_FIRST 30000
#define FAIL_MS_MAX   (300 * 1000)
#define NET_LOG_PATH "sdmc:/3ds/browser3ds/net.log"

typedef struct {
	char host[64];
	u64 until;
	int fails;   /* failures in a row */
} FailHost;

static FailHost sFail[FAIL_HOSTS];
static int sDebug;
/* the HTTP status of the last small request, for the caller's backoff */
static int sLastStatus;

/* One handle for every request. It keeps its connections, its TLS sessions
 * and its cookies between requests, so the next page on the same server
 * starts without a new handshake. */
static CURL *sCurl = NULL;
/* set by the sleep hook: the next request opens a new connection, because
 * the old keep-alive socket died while the console slept */
static volatile int sDropConn = 0;

void net_drop_connections(void)
{
	sDropConn = 1;
}

/* A socket from before a sleep may be dead: the first request opens a
 * fresh one, every later request goes back to keep-alive. */
static void fresh_conn(CURL *h)
{
	curl_easy_setopt(h, CURLOPT_FRESH_CONNECT, sDropConn ? 1L : 0L);
	sDropConn = 0;
}

int net_was_cancelled(void)
{
	return sAbort;
}

int net_last_status(void)
{
	return sLastStatus;
}

void net_watch_input(int on)
{
	sWatchInput = on ? 1 : 0;
}

void net_cancel(void)
{
	sAbort = 1;
}


static int url_is_https(const char *u)
{
	static const char *scheme = "https://";
	size_t i;

	if (!u)
		return 0;
	for (i = 0; scheme[i]; i++) {
		if (!u[i] || tolower((unsigned char)u[i]) != scheme[i])
			return 0;
	}
	return 1;
}

/* Keep the app responsive during a slow download: the callback runs between
 * socket reads, polls the HOME button and stops the transfer when the user
 * presses B. */
static int progress_cb(void *userdata, curl_off_t dltotal, curl_off_t dlnow,
		       curl_off_t ultotal, curl_off_t ulnow)
{
	(void)userdata;
	(void)ultotal;
	(void)ulnow;

	/* The console can wait forever for the end of a TLS connection that the
	 * server keeps open. When the announced body is complete, stop here:
	 * every byte of the page or the file is already on the card. */
	if (dltotal > 0 && dlnow >= dltotal) {
		sBodyDone = 1;
		return 1;
	}

	/* A server that stops in the middle of the body sends nothing, and the
	 * low speed check of the library may not fire on this console. Watch
	 * the byte count here instead: 20 s without a new byte ends it. */
	{
		u64 now = osGetTime();

		if (dlnow > sLastBytes) {
			sLastBytes = dlnow;
			sLastMs = now;
		} else if (sLastMs && now - sLastMs > (u64)sStallMs) {
			sStalled = 1;
			return 1;
		}
	}

	if (sAbort)
		return 1;
	if (sWatchInput) {
		hidScanInput();
		if (!aptMainLoop() || (hidKeysDown() & KEY_B)) {
			sAbort = 1;
			return 1;
		}
	}
	if (sProgCb)
		sProgCb((size_t)(sProgBase + dlnow),
			(size_t)(sProgBase + dltotal), sProgUd);
	return 0;
}

/* A transfer that stopped because the body was complete ended well. */
static int rc_ok(CURLcode rc)
{
	if (rc == CURLE_OK)
		return 1;
	if (rc == CURLE_ABORTED_BY_CALLBACK && sBodyDone) {
		sBodyDone = 0;
		return 1;
	}
	return 0;
}

typedef struct {
	FILE *f;
	size_t len;
	size_t cap;
	int overflow;
	uint64_t hash;
} Sink;

/* A fast 64 bit hash of the body: eight bytes a step. The page cache
 * compares it with the hash of the page on screen. */
static uint64_t hash_add(uint64_t h, const unsigned char *p, size_t n)
{
	size_t i = 0;

	for (; i + 8 <= n; i += 8) {
		uint64_t w;

		memcpy(&w, p + i, 8);
		h = (h ^ w) * 1099511628211ULL;
	}
	for (; i < n; i++)
		h = (h ^ p[i]) * 1099511628211ULL;
	return h;
}

/* The body goes to a file on the SD card, so a big page costs no RAM. */
static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
	Sink *sink = (Sink *)userdata;
	size_t n = size * nmemb;

	if (sink->len >= sink->cap) {
		sink->overflow = 1;
	} else {
		if (sink->len + n > sink->cap) {
			n = sink->cap - sink->len;
			sink->overflow = 1;
		}
		if (n > 0) {
			if (!sink->f || fwrite(ptr, 1, n, sink->f) != n)
				sink->overflow = 1;
			else {
				sink->len += n;
				sink->hash = hash_add(sink->hash, (const unsigned char *)ptr, n);
			}
		}
	}
	return size * nmemb;
}

void net_set_cookie_path(const char *path)
{
	snprintf(sCookiePath, sizeof(sCookiePath), "%s", path ? path : "");
}

/* Every request reads the cookie file of the card. The file is small, and
 * this keeps one session from page to page and from run to run. */
static void cookies_setup(CURL *h)
{
	if (!sCookiePath[0])
		return;
	curl_easy_setopt(h, CURLOPT_COOKIEFILE, sCookiePath);
}

/* Write the cookies of a finished request back to the card. This is done by
 * hand: libcurl drops its own save when a page stops at its last byte, and
 * that is what this browser does to leave a slow page. */
static void cookies_save_from(CURL *h)
{
	struct curl_slist *list = NULL;
	struct curl_slist *p;
	char tmp[sizeof(sCookiePath) + 8];
	FILE *f;

	if (!sCookiePath[0] || !h)
		return;
	if (curl_easy_getinfo(h, CURLINFO_COOKIELIST, &list) != CURLE_OK)
		return;
	/* A new file goes next to the old one and takes its place at the end,
	 * so a card that stops in the middle of a write keeps the old one. */
	snprintf(tmp, sizeof(tmp), "%s.tmp", sCookiePath);
	f = fopen(tmp, "w");
	if (!f) {
		curl_slist_free_all(list);
		return;
	}
	fputs("# Netscape HTTP Cookie File\n"
	      "# Kept by Browser 3DS. Do not edit while the app is open.\n\n", f);
	for (p = list; p; p = p->next) {
		fputs(p->data, f);
		fputc('\n', f);
	}
	if (fclose(f) == 0)
		rename(tmp, sCookiePath);
	else
		remove(tmp);
	curl_slist_free_all(list);
}

/* ---- one handle for every request ---- */

static void request_setup(CURL *h, const char *url, curl_write_callback wf,
			  void *wd, char *errbuf, long timeout, long redirs,
			  long connectTimeout, int stallMs)
{
	curl_easy_setopt(h, CURLOPT_URL, url);
	curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, wf);
	curl_easy_setopt(h, CURLOPT_WRITEDATA, wd);
	curl_easy_setopt(h, CURLOPT_ERRORBUFFER, errbuf);
	curl_easy_setopt(h, CURLOPT_TIMEOUT, timeout);
	curl_easy_setopt(h, CURLOPT_MAXREDIRS, redirs);
	curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, connectTimeout);
	sStallMs = stallMs;
}

/* Open the one handle, or return it. The options here hold for every
 * request, so a page load sets only what changes. */
static CURL *net_handle(void)
{
	if (sCurl)
		return sCurl;
	sCurl = curl_easy_init();
	if (!sCurl)
		return NULL;
	curl_easy_setopt(sCurl, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(sCurl, CURLOPT_USERAGENT,
			 "Mozilla/5.0 (Nintendo 3DS; Homebrew) Browser3DS/1.0");
	curl_easy_setopt(sCurl, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(sCurl, CURLOPT_CAINFO, CA_PATH);
	curl_easy_setopt(sCurl, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(sCurl, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(sCurl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(sCurl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
	curl_easy_setopt(sCurl, CURLOPT_LOW_SPEED_TIME, 20L);
	curl_easy_setopt(sCurl, CURLOPT_CONNECTTIMEOUT, 10L);
	curl_easy_setopt(sCurl, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(sCurl, CURLOPT_XFERINFOFUNCTION, progress_cb);
	/* bigger curl and socket buffers: fewer calls for a fast link */
	curl_easy_setopt(sCurl, CURLOPT_BUFFERSIZE, (long)(128 * 1024));
	curl_easy_setopt(sCurl, CURLOPT_TCP_NODELAY, 1L);
	curl_easy_setopt(sCurl, CURLOPT_TCP_KEEPALIVE, 1L);
	cookies_setup(sCurl); /* the file is read once; the store stays in RAM */
	return sCurl;
}

static void request_state_reset(void)
{
	sAbort = 0;
	sBodyDone = 0;
	sStalled = 0;
	sLastBytes = 0;
	sLastMs = osGetTime();
}

int net_init(void)
{
	/* mbedTLS takes its random bytes from the ssl:C service through
	 * sslcGenerateRandomData. Without this call that service handle is
	 * 0, and every TLS connection sends a bad handle to the kernel.
	 * 3ds-mbedtls ignores the result, so HTTPS still works, but the
	 * random data is not from the service. This gives it the service. */
	if (R_SUCCEEDED(sslcInit(0)))
		sslcReady = 1;

	socBuffer = (u32 *)memalign(0x1000, SOC_BUFFER_SIZE);
	if (!socBuffer)
		return -1;
	if (R_FAILED(socInit(socBuffer, SOC_BUFFER_SIZE))) {
		free(socBuffer);
		socBuffer = NULL;
		return -2;
	}
	socReady = 1;
	curl_global_init(CURL_GLOBAL_DEFAULT);
	net_handle(); /* one handle, its options once, and the cookie file */
	return 0;
}

void net_exit(void)
{
	if (sCurl) {
		/* the cookies of this run go back to the card once */
		cookies_save_from(sCurl);
		curl_easy_cleanup(sCurl);
		sCurl = NULL;
	}
	if (socReady) {
		curl_global_cleanup();
		socExit();
		socReady = 0;
	}
	/* close ssl:C only after curl is done with it */
	if (sslcReady) {
		sslcExit();
		sslcReady = 0;
	}
	if (socBuffer) {
		free(socBuffer);
		socBuffer = NULL;
	}
}

void net_result_free(NetResult *res)
{
	if (!res)
		return;
	/* the file stays on the card; the next page overwrites it */
	res->path[0] = 0;
	res->len = 0;
}

/* The folders the app writes to on the SD card. Once a run is enough:
 * mkdir on an existing folder costs a card access too. */
static void ensure_dirs(void)
{
	static int done = 0;

	if (done)
		return;
	mkdir("sdmc:/3ds", 0777);
	mkdir(PAGE_DIR, 0777);
	mkdir(MEDIA_DIR, 0777);
	done = 1;
}

/* The host of an address, without the scheme and the path. */
static void host_of(const char *url, char *out, size_t cap)
{
	const char *p;
	size_t n = 0;

	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!url || !(p = strstr(url, "://")))
		return;
	p += 3;
	while (p[n] && p[n] != '/' && p[n] != ':' && p[n] != '?' &&
	       p[n] != '#' && n + 1 < cap)
		n++;
	memcpy(out, p, n);
	out[n] = 0;
}

void net_host_failed(const char *url)
{
	char host[64];
	u64 now = osGetTime();
	u64 hold = FAIL_MS_FIRST;
	int i;
	int k;
	int slot = 0;
	u64 first = UINT64_MAX;

	host_of(url, host, sizeof(host));
	if (!host[0])
		return;
	for (i = 0; i < FAIL_HOSTS; i++) {
		if (sFail[i].host[0] && strcmp(sFail[i].host, host) == 0) {
			slot = i;
			break;
		}
		if (sFail[i].until < first) {
			first = sFail[i].until;
			slot = i;
		}
	}
	if (strcmp(sFail[slot].host, host) != 0) {
		snprintf(sFail[slot].host, sizeof(sFail[slot].host), "%s", host);
		sFail[slot].fails = 0;
	}
	if (sFail[slot].fails < 5)
		sFail[slot].fails++;
	for (k = 1; k < sFail[slot].fails; k++)
		hold *= 2;
	if (hold > FAIL_MS_MAX)
		hold = FAIL_MS_MAX;
	sFail[slot].until = now + hold;
	net_debug("host hold: %s for %u s (%d in a row)", host,
		  (unsigned)(hold / 1000), sFail[slot].fails);
}

/* A host that answered again is trusted at once. */
void net_host_ok(const char *url)
{
	char host[64];
	int i;

	host_of(url, host, sizeof(host));
	if (!host[0])
		return;
	for (i = 0; i < FAIL_HOSTS; i++) {
		if (sFail[i].host[0] && strcmp(sFail[i].host, host) == 0) {
			sFail[i].host[0] = 0;
			sFail[i].until = 0;
			sFail[i].fails = 0;
		}
	}
}

int net_host_blocked(const char *url)
{
	char host[64];
	u64 now = osGetTime();
	int i;

	host_of(url, host, sizeof(host));
	if (!host[0])
		return 0;
	for (i = 0; i < FAIL_HOSTS; i++)
		if (sFail[i].host[0] && sFail[i].until > now &&
		    strcmp(sFail[i].host, host) == 0)
			return 1;
	return 0;
}



void net_set_debug(int on)
{
	sDebug = on ? 1 : 0;
}

void net_debug(const char *fmt, ...)
{
	FILE *f;
	va_list ap;

	if (!sDebug || !fmt)
		return;
	ensure_dirs();
	f = fopen(NET_LOG_PATH, "a");
	if (!f)
		return;
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fputc('\n', f);
	fclose(f);
}

static int fetch_into(const char *url, NetResult *res, const char *path,
		      size_t maxBytes, const char *cutMsg, int stallMs,
		      curl_off_t resumeFrom)
{
	CURL *h;
	CURLcode rc;
	Sink sink;
	char errbuf[CURL_ERROR_SIZE];
	char *eff = NULL;
	char *ctype = NULL;
	struct stat st;

	if (!res || !url || !path || maxBytes == 0)
		return -1;
	memset(res, 0, sizeof(*res));

	if (!socReady) {
		snprintf(res->error, sizeof(res->error), "Network is not ready.");
		return -1;
	}
	/* an address that long is a malformed answer of a page, not a place */
	if (strlen(url) > 2000) {
		snprintf(res->error, sizeof(res->error), "The address is too long.");
		return -1;
	}

	/* plain http needs no certificate bundle, https does */
	if (url_is_https(url) && stat(CA_PATH, &st) != 0) {
		snprintf(res->error, sizeof(res->error),
			 "Missing certificate file.\n\nCopy cacert.pem to\nsdmc:/config/ssl/cacert.pem "
			 "and start the app again.\nPlain http addresses work without it.");
		return -1;
	}

	memset(&sink, 0, sizeof(sink));
	sink.cap = maxBytes;
	errbuf[0] = 0;

	sink.f = fopen(path, resumeFrom > 0 ? "ab" : "wb");
	if (!sink.f) {
		snprintf(res->error, sizeof(res->error),
			 "Can not write to the SD card.\n\nIs sdmc:/ set up?");
		return -1;
	}
	/* 64 KB of write buffer: the TLS layer hands over 16 KB pieces, and
	 * this turns four of them into one SD card write */
	setvbuf(sink.f, sWriteBuf, _IOFBF, sizeof(sWriteBuf));

	h = net_handle();
	if (!h) {
		snprintf(res->error, sizeof(res->error), "Out of memory.");
		fclose(sink.f);
		return -1;
	}
	request_setup(h, url, write_cb, &sink, errbuf, 300L, 5L, 10L, stallMs);
	/* A stream that stopped continues where it stopped. The option is set
	 * on every request, 0 included: the handle is shared, and a leftover
	 * range would cut the head off the next page. */
	curl_easy_setopt(h, CURLOPT_RESUME_FROM_LARGE, resumeFrom);
	fresh_conn(h);
	request_state_reset();
	{
		u64 t0 = osGetTime();

		rc = curl_easy_perform(h);
		res->fetchMs = (long)(osGetTime() - t0);
	}
	/* the request is over: the handle stops pointing at this stack */
	curl_easy_setopt(h, CURLOPT_ERRORBUFFER, NULL);
	curl_easy_setopt(h, CURLOPT_WRITEDATA, NULL);
	/* the status is read even when the transfer failed: the retry needs
	 * to know whether the server took the range or sent the whole body */
	curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &res->status);
	if (!rc_ok(rc)) {
		const char *msg = errbuf[0] ? errbuf : curl_easy_strerror(rc);
		if (sAbort)
			snprintf(res->error, sizeof(res->error), "Cancelled.");
		else if (sStalled)
			snprintf(res->error, sizeof(res->error),
				 "The server stopped sending data. Try again.");
		else if (rc == CURLE_TOO_MANY_REDIRECTS)
			snprintf(res->error, sizeof(res->error),
				 "Too many redirects. The page sends the reader in a circle.");
		else if (rc == CURLE_SSL_CACERT_BADFILE || rc == CURLE_SSL_CACERT)
			snprintf(res->error, sizeof(res->error),
				 "Could not verify the secure connection with %s",
				 CA_PATH);
		else
			snprintf(res->error, sizeof(res->error), "%s", msg);
		fclose(sink.f);
		/* a broken connection is not reused: the next request opens a
		 * new socket and a new TLS session */
		sDropConn = 1;
		return -1;
	}

	curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &eff);
	curl_easy_getinfo(h, CURLINFO_CONTENT_TYPE, &ctype);
	if (eff)
		snprintf(res->url, sizeof(res->url), "%s", eff);
	if (ctype)
		snprintf(res->contentType, sizeof(res->contentType), "%s", ctype);
	res->hash = sink.hash;

	fclose(sink.f);
	snprintf(res->path, sizeof(res->path), "%s", path);
	res->len = sink.len;
	if (sink.overflow) {
		res->truncated = 1;
		snprintf(res->error, sizeof(res->error), "%s", cutMsg);
	}
	return 0;
}

int net_fetch(const char *url, NetResult *res)
{
	char cut[64];
	int rc;

	ensure_dirs();
	snprintf(cut, sizeof(cut), "The page is bigger than %d MB.",
		 (int)(PAGE_MAX_BYTES / (1024 * 1024)));
	rc = fetch_into(url, res, PAGE_PATH, PAGE_MAX_BYTES, cut, 20000, 0);
	net_debug("PAGE %s -> %s, status %ld, %zu bytes, %ld ms%s%s", url,
		  rc == 0 ? "ok" : "failed", res ? res->status : 0,
		  res ? res->len : 0, res ? res->fetchMs : 0,
		  (res && res->error[0]) ? ": " : "",
		  (res && res->error[0]) ? res->error : "");
	/* a page that did not arrive in full must not stay on the card */
	if (rc != 0 || !res || res->truncated || res->status <= 0 ||
	    res->status >= 400)
		remove(PAGE_PATH);
	else
		net_host_ok(url);
	return rc;
}

int net_download(const char *url, const char *path, size_t maxBytes, NetResult *res)
{
	return net_download_ex(url, path, maxBytes, res, NULL, NULL);
}

typedef struct {
	char *buf;
	size_t cap;
	size_t len;
	int over;
} MemSink;

static size_t mem_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
	MemSink *m = (MemSink *)userdata;
	size_t n = size * nmemb;

	if (m->len + n + 1 > m->cap) {
		m->over = 1;
		return 0; /* stop the transfer */
	}
	memcpy(m->buf + m->len, ptr, n);
	m->len += n;
	m->buf[m->len] = 0;
	return n;
}

int net_get(const char *url, char *buf, size_t cap, long timeoutSec)
{
	CURL *h;
	CURLcode rc;
	MemSink sink;
	char errbuf[CURL_ERROR_SIZE];
	long status = 0;
	int ok;

	if (!url || !buf || cap < 2)
		return -1;
	buf[0] = 0;
	if (strlen(url) > 2000)
		return -1;
	if (!socReady)
		return -1;
	if (url_is_https(url)) {
		struct stat st;

		if (stat(CA_PATH, &st) != 0)
			return -1;
	}

	h = net_handle();
	if (!h)
		return -1;
	memset(&sink, 0, sizeof(sink));
	sink.buf = buf;
	sink.cap = cap;
	errbuf[0] = 0;

	/* an API answer must fail over fast: 4 s to connect, 8 s of
	 * silence, then the next server in the list is tried */
	request_setup(h, url, mem_cb, &sink, errbuf,
		      timeoutSec > 0 ? timeoutSec : 20L, 5L, 4L, 8000);
	fresh_conn(h);
	request_state_reset();
	{
		u64 t0 = osGetTime();

		rc = curl_easy_perform(h);
		ok = rc_ok(rc);
		curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
		net_debug("GET %s -> %s, status %ld, %d bytes, %ld ms%s%s", url,
			  ok ? "ok" : "failed", status, (int)sink.len,
			  (long)(osGetTime() - t0),
			  (!ok && errbuf[0]) ? ": " : "",
			  (!ok && errbuf[0]) ? errbuf : "");
	}
	curl_easy_setopt(h, CURLOPT_ERRORBUFFER, NULL);
	curl_easy_setopt(h, CURLOPT_WRITEDATA, NULL);
	sLastStatus = (int)status;
	if (!ok || sink.over || status >= 400 || status == 0) {
		/* a 4xx answer still proves the host is up */
		if (ok && status >= 400 && status < 500)
			net_host_ok(url);
		else
			sDropConn = 1;
		return -1;
	}
	net_host_ok(url);
	return (int)sink.len;
}

int net_download_ex(const char *url, const char *path, size_t maxBytes, NetResult *res,
		    NetProgressFn cb, void *ud)
{
	int rc;
	char cut[64];
	char tmp[176];

	if (!url || !path || !res || maxBytes == 0)
		return -1;
	ensure_dirs();
	snprintf(cut, sizeof(cut), "The file is bigger than %d MB and was not saved.",
		 (int)(maxBytes / (1024 * 1024)));
	/* The bytes go to a temp file first: a download that stops leaves the
	 * old file in place, and a complete one replaces it in one step. */
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	sProgCb = cb;
	sProgUd = ud;
	sProgBase = 0;
	/* A stream that stops keeps its bytes: the next try asks for the
	 * rest with a range request. Three tries at most, so a dead server
	 * still gives way to the next stream fast. */
	{
		int attempt;
		curl_off_t done = 0;

		rc = -1;
		for (attempt = 0; attempt < 3; attempt++) {
			struct stat st;

			sProgBase = done;
			rc = fetch_into(url, res, tmp, maxBytes, cut, 12000, done);
			if (rc == 0) {
				if (done > 0 && res->status != 206) {
					/* the server sent the whole body again:
					 * the file would hold it twice */
					remove(tmp);
					done = 0;
					rc = -1;
					continue;
				}
				break;
			}
			if (net_was_cancelled())
				break;
			if (res->status >= 400 && res->status != 0)
				break;
			if (stat(tmp, &st) != 0 || st.st_size <= 0) {
				done = 0;
				continue;
			}
			done = (curl_off_t)st.st_size;
			if ((size_t)done >= maxBytes)
				break;
			net_debug("FILE retry from %lld bytes", (long long)done);
		}
	}
	sProgCb = NULL;
	sProgUd = NULL;
	/* the size of the whole file, not of the last attempt */
	if (rc == 0) {
		struct stat st;

		if (stat(tmp, &st) == 0 && st.st_size > 0)
			res->len = (size_t)st.st_size;
	}
	net_debug("FILE %s -> %s, status %ld, %zu bytes, %ld ms%s%s", url,
		  rc == 0 ? "ok" : "failed", res->status, res->len, res->fetchMs,
		  res->error[0] ? ": " : "", res->error[0] ? res->error : "");
	if (rc != 0) {
		remove(tmp); /* no half file stays behind */
		return rc;
	}
	if (res->truncated) {
		remove(tmp); /* a cut file is not a saved file */
		return -1;
	}
	if (res->status <= 0 || res->status >= 400) {
		remove(tmp);
		if (res->status >= 400)
			snprintf(res->error, sizeof(res->error), "Server error %ld.", res->status);
		else
			snprintf(res->error, sizeof(res->error), "No answer from the server.");
		remove(tmp);
		return -1;
	}
	remove(path);
	if (rename(tmp, path) != 0) {
		remove(tmp);
		snprintf(res->error, sizeof(res->error),
			 "The file could not be moved into place.");
		return -1;
	}
	snprintf(res->path, sizeof(res->path), "%s", path);
	net_host_ok(url);
	return 0;
}
