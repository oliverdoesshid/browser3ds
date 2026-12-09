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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define SOC_BUFFER_SIZE (1024 * 1024)
#define MAX_BODY        (768 * 1024)
#define CA_PATH         "sdmc:/config/ssl/cacert.pem"

static u32 *socBuffer = NULL;
static int socReady = 0;
static int sslcReady = 0;
static volatile int sAbort = 0;

int net_was_cancelled(void)
{
	return sAbort;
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
	(void)dltotal;
	(void)dlnow;
	(void)ultotal;
	(void)ulnow;

	hidScanInput();
	if (!aptMainLoop() || (hidKeysDown() & KEY_B)) {
		sAbort = 1;
		return 1;
	}
	return 0;
}

typedef struct {
	char *data;
	size_t len;
	int overflow;
} Sink;

static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
	Sink *sink = (Sink *)userdata;
	size_t n = size * nmemb;

	if (sink->len + n > MAX_BODY) {
		n = MAX_BODY - sink->len;
		sink->overflow = 1;
	}
	if (n > 0) {
		char *p = (char *)realloc(sink->data, sink->len + n + 1);
		if (!p)
			return 0;
		sink->data = p;
		memcpy(sink->data + sink->len, ptr, n);
		sink->len += n;
		sink->data[sink->len] = 0;
	}
	return size * nmemb;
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
	return 0;
}

void net_exit(void)
{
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
	free(res->data);
	res->data = NULL;
	res->len = 0;
}

int net_fetch(const char *url, NetResult *res)
{
	CURL *h;
	CURLcode rc;
	Sink sink;
	char errbuf[CURL_ERROR_SIZE];
	char *eff = NULL;
	char *ctype = NULL;
	struct stat st;

	if (!res)
		return -1;
	memset(res, 0, sizeof(*res));

	if (!socReady) {
		snprintf(res->error, sizeof(res->error), "Network is not ready.");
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
	errbuf[0] = 0;

	h = curl_easy_init();
	if (!h) {
		snprintf(res->error, sizeof(res->error), "Out of memory.");
		return -1;
	}

	curl_easy_setopt(h, CURLOPT_URL, url);
	curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, write_cb);
	curl_easy_setopt(h, CURLOPT_WRITEDATA, &sink);
	curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(h, CURLOPT_MAXREDIRS, 8L);
	curl_easy_setopt(h, CURLOPT_USERAGENT,
			 "Mozilla/5.0 (Nintendo 3DS; Homebrew) Browser3DS/1.0");
	curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 15L);
	curl_easy_setopt(h, CURLOPT_TIMEOUT, 45L);
	curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(h, CURLOPT_CAINFO, CA_PATH);
	curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(h, CURLOPT_ERRORBUFFER, errbuf);
	curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, progress_cb);

	sAbort = 0;
	rc = curl_easy_perform(h);
	if (rc != CURLE_OK) {
		const char *msg = errbuf[0] ? errbuf : curl_easy_strerror(rc);
		if (sAbort)
			snprintf(res->error, sizeof(res->error), "Cancelled.");
		else if (rc == CURLE_SSL_CACERT_BADFILE || rc == CURLE_SSL_CACERT)
			snprintf(res->error, sizeof(res->error),
				 "Could not verify the secure connection with %s",
				 CA_PATH);
		else
			snprintf(res->error, sizeof(res->error), "%s", msg);
		curl_easy_cleanup(h);
		free(sink.data);
		return -1;
	}

	curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &res->status);
	curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &eff);
	curl_easy_getinfo(h, CURLINFO_CONTENT_TYPE, &ctype);
	if (eff)
		snprintf(res->url, sizeof(res->url), "%s", eff);
	if (ctype)
		snprintf(res->contentType, sizeof(res->contentType), "%s", ctype);
	curl_easy_cleanup(h);

	res->data = sink.data;
	res->len = sink.len;
	if (sink.overflow) {
		res->truncated = 1;
		snprintf(res->error, sizeof(res->error), "Page was cut at %d KB.", (int)(MAX_BODY / 1024));
	}
	return 0;
}
