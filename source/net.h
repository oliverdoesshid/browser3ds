/*
 * net.h - page downloader.
 */
#ifndef BROWSER3DS_NET_H
#define BROWSER3DS_NET_H

#include <stddef.h>
#include <stdint.h>

/* The biggest page the downloader keeps. The layout needs about twice
 * this much RAM, so the value fits a page the app can show. */
#define NET_PAGE_MAX ((size_t)48 * 1024 * 1024)

/* The file that net_fetch() writes a page body to. */
#define NET_PAGE_PATH "sdmc:/3ds/browser3ds/page.html"

typedef struct {
	char path[64];       /* the saved body on the SD card */
	size_t len;          /* body size in bytes */
	int truncated;       /* 1 when the body hit the size limit */
	long status;         /* HTTP status code, 0 when there was no answer */
	char url[512];       /* URL after redirects */
	char contentType[128];
	char error[256];     /* empty when the request succeeded */
	uint64_t hash;       /* hash of the body, for the page cache */
	long fetchMs;        /* time the transfer took */
} NetResult;

/* Where the cookies are kept between runs, in the Netscape cookie file
 * format. Set it before the first request. */
void net_set_cookie_path(const char *path);

int net_init(void);
void net_exit(void);
int net_fetch(const char *url, NetResult *res);

/* Fetch a small answer (an API reply) into buf, NUL terminated. Returns the
 * byte count, or -1 when the request failed or the answer is too big. */
int net_get(const char *url, char *buf, size_t cap, long timeoutSec);

/* Called while a file downloads: bytes so far, total (0 when unknown). */
typedef void (*NetProgressFn)(size_t now, size_t total, void *ud);

/* Save url to a file instead of the page store. The file is removed when the
 * download fails or stops. Returns 0 on success. */
int net_download(const char *url, const char *path, size_t maxBytes, NetResult *res);

/* The same, and cb sees the progress. */
int net_download_ex(const char *url, const char *path, size_t maxBytes, NetResult *res,
		    NetProgressFn cb, void *ud);
void net_result_free(NetResult *res);

/* 1 when the last fetch stopped because the user pressed B or HOME. */
int net_was_cancelled(void);
/* The HTTP status of the last small request: 0 when none came. */
int net_last_status(void);

/* 1 (the default): the thread that runs the transfer also reads the keys,
 * so B and HOME stop it. The worker turns this off and the main thread
 * calls net_cancel() instead. */
void net_watch_input(int on);

/* Stop the running transfer. It ends at the next block of bytes. */
void net_cancel(void);
/* the console slept: the next request opens a new connection */
void net_drop_connections(void);

/* A stream or API host that just failed or stalled is skipped for a minute,
 * so the next request does not wait on the same dead mirror. */
void net_host_failed(const char *url);
int net_host_blocked(const char *url);
/* The host answered: forget its failures and its hold. */
void net_host_ok(const char *url);

/* Diagnostics: when on, every request adds one line to net.log on the SD
 * card. Off by default, because each line costs a card write. */
void net_set_debug(int on);
void net_debug(const char *fmt, ...);

#endif
