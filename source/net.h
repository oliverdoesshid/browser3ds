/*
 * net.h - page downloader.
 */
#ifndef BROWSER3DS_NET_H
#define BROWSER3DS_NET_H

#include <stddef.h>

typedef struct {
	char path[64];       /* the saved body on the SD card */
	size_t len;          /* body size in bytes */
	int truncated;       /* 1 when the body hit the size limit */
	long status;         /* HTTP status code, 0 when there was no answer */
	char url[512];       /* URL after redirects */
	char contentType[128];
	char error[256];     /* empty when the request succeeded */
} NetResult;

int net_init(void);
void net_exit(void);
int net_fetch(const char *url, NetResult *res);

/* Save url to a file instead of the page store. The file is removed when the
 * download fails or stops. Returns 0 on success. */
int net_download(const char *url, const char *path, size_t maxBytes, NetResult *res);
void net_result_free(NetResult *res);

/* 1 when the last fetch stopped because the user pressed B or HOME. */
int net_was_cancelled(void);

#endif
