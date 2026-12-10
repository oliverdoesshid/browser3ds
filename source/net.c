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
#define MAX_PAGE        (24 * 1024 * 1024)
#define PAGE_DIR        "sdmc:/3ds/browser3ds"
#define PAGE_PATH       "sdmc:/3ds/browser3ds/page.html"
#define MEDIA_DIR       "sdmc:/3ds/browser3ds/media"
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
	FILE *f;
	size_t len;
	size_t cap;
	int overflow;
} Sink;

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
			else
				sink->len += n;
		}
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
	/* the file stays on the card; the next page overwrites it */
	res->path[0] = 0;
	res->len = 0;
}

/* The folders the app writes to on the SD card. */
static void ensure_dirs(void)
{
	mkdir("sdmc:/3ds", 0777);
	mkdir(PAGE_DIR, 0777);
	mkdir(MEDIA_DIR, 0777);
}

static int fetch_into(const char *url, NetResult *res, const char *path,
		      size_t maxBytes, const char *cutMsg)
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

	sink.f = fopen(path, "wb");
	if (!sink.f) {
		snprintf(res->error, sizeof(res->error),
			 "Can not write to the SD card.\n\nIs sdmc:/ set up?");
		return -1;
	}

	h = curl_easy_init();
	if (!h) {
		snprintf(res->error, sizeof(res->error), "Out of memory.");
		fclose(sink.f);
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
	curl_easy_setopt(h, CURLOPT_TIMEOUT, 90L);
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
		fclose(sink.f);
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

	ensure_dirs();
	snprintf(cut, sizeof(cut), "Page was cut at %d MB.",
		 (int)(MAX_PAGE / (1024 * 1024)));
	return fetch_into(url, res, PAGE_PATH, MAX_PAGE, cut);
}

int net_download(const char *url, const char *path, size_t maxBytes, NetResult *res)
{
	int rc;
	char cut[64];

	if (!url || !path || !res || maxBytes == 0)
		return -1;
	ensure_dirs();
	snprintf(cut, sizeof(cut), "The file is bigger than %d MB and was not saved.",
		 (int)(maxBytes / (1024 * 1024)));
	rc = fetch_into(url, res, path, maxBytes, cut);
	if (rc != 0) {
		remove(path); /* no half file stays behind */
		return rc;
	}
	if (res->truncated) {
		remove(path); /* a cut file is not a saved file */
		return -1;
	}
	if (res->status <= 0 || res->status >= 400) {
		if (res->status >= 400)
			snprintf(res->error, sizeof(res->error), "Server error %ld.", res->status);
		else
			snprintf(res->error, sizeof(res->error), "No answer from the server.");
		remove(path);
		return -1;
	}
	return 0;
}
