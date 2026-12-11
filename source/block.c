/*
 * block.c - optional adblocker, in the style of uBlock Origin Lite.
 *
 * Basic blocks ad and tracker servers by domain. Complete does the same and
 * also cuts tracking tags from link addresses. Trackers that live on the
 * page's own server can not be told apart from the page, so they stay.
 */
#include "block.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* Well known ad and tracker hosts. A page server that ends in one of these
 * is blocked, including its subdomains. */
static const char *blocked_hosts[] = {
	"doubleclick.net",
	"googlesyndication.com",
	"googleadservices.com",
	"googletagservices.com",
	"googletagmanager.com",
	"google-analytics.com",
	"analytics.google.com",
	"admeld.com",
	"2mdn.net",
	"amazon-adsystem.com",
	"taboola.com",
	"outbrain.com",
	"criteo.com",
	"criteo.net",
	"rubiconproject.com",
	"pubmatic.com",
	"openx.com",
	"openx.net",
	"adsrvr.org",
	"advertising.com",
	"ads.yahoo.com",
	"moatads.com",
	"scorecardresearch.com",
	"quantserve.com",
	"hotjar.com",
	"fullstory.com",
	"mixpanel.com",
	"segment.io",
	"amplitude.com",
	"clarity.ms",
	"mc.yandex.ru",
	"facebook.net",
	"analytics.tiktok.com",
	"demdex.net",
	"omtrdc.net",
	"everesttech.net",
	"360yield.com",
	NULL
};

/* Query tags that only track the user. Complete mode drops them. */
static const char *tracking_tags[] = {
	"utm_source", "utm_medium", "utm_campaign", "utm_term", "utm_content",
	"utm_id", "utm_source_platform", "utm_creative_format",
	"utm_marketing_tactic",
	"fbclid", "fb_action_ids", "fb_action_types",
	"gclid", "gbraid", "wbraid", "dclid",
	"msclkid", "ttclid", "twclid",
	"mc_cid", "mc_eid", "yclid",
	"srsltid", "vero_conv", "vero_id",
	NULL
};

int block_load(const char *path, int *mode)
{
	FILE *f;
	char line[256];
	int found = -1;

	if (!path || !mode)
		return -1;
	f = fopen(path, "r");
	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, "adblock=", 8) == 0 && line[8] >= '0' &&
		    line[8] <= '2') {
			found = line[8] - '0';
			break;
		}
	}
	fclose(f);
	if (found < 0)
		return -1;
	*mode = found;
	return 0;
}

int block_save(const char *path, int mode)
{
	char tmp[160];
	FILE *in;
	FILE *out;
	char line[512];
	int ok = 1;

	if (!path || mode < BLOCK_OFF || mode > BLOCK_COMPLETE)
		return -1;
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	out = fopen(tmp, "w");
	if (!out)
		return -1;
	in = fopen(path, "r");
	if (in) {
		while (fgets(line, sizeof(line), in)) {
			if (strncmp(line, "adblock=", 8) == 0)
				continue;
			if (fputs(line, out) == EOF)
				ok = 0;
		}
		fclose(in);
	}
	if (fprintf(out, "adblock=%d\n", mode) < 0)
		ok = 0;
	if (fclose(out) != 0)
		ok = 0;
	if (!ok) {
		remove(tmp);
		return -1;
	}
	remove(path);
	if (rename(tmp, path) != 0) {
		remove(tmp);
		return -1;
	}
	return 0;
}

/* Copy the host of an http(s) address, lowercased, without a port. */
static int url_host(const char *url, char *out, size_t outSize)
{
	const char *p;
	const char *end;
	size_t n;
	size_t i;

	if (!url || !out || outSize == 0)
		return 0;
	out[0] = 0;
	p = strstr(url, "://");
	if (!p)
		return 0;
	p += 3;
	end = p + strcspn(p, "/?#");
	/* cut a userinfo@ prefix: it is not part of the host */
	{
		const char *at = memchr(p, '@', (size_t)(end - p));
		if (at) {
			p = at + 1;
			end = p + strcspn(p, "/?#");
		}
	}
	n = (size_t)(end - p);
	if (n == 0 || n + 1 > outSize)
		return 0;
	for (i = 0; i < n; i++)
		out[i] = (char)tolower((unsigned char)p[i]);
	out[n] = 0;
	/* cut a :port tail */
	for (i = n; i > 0; i--) {
		if (out[i - 1] == ':') {
			out[i - 1] = 0;
			break;
		}
		if (out[i - 1] < '0' || out[i - 1] > '9')
			break;
	}
	return out[0] != 0;
}

static int host_is_blocked(const char *host)
{
	int i;

	for (i = 0; blocked_hosts[i]; i++) {
		const char *d = blocked_hosts[i];
		size_t hl = strlen(host);
		size_t dl = strlen(d);

		if (hl < dl)
			continue;
		if (strcmp(host, d) == 0)
			return 1;
		if (hl > dl && host[hl - dl - 1] == '.' &&
		    strcmp(host + hl - dl, d) == 0)
			return 1;
	}
	return 0;
}

int block_url_blocked(const char *url, int mode)
{
	char host[256];

	if (mode == BLOCK_OFF)
		return 0;
	if (!url_host(url, host, sizeof(host)))
		return 0;
	return host_is_blocked(host);
}

static int is_tracking_tag(const char *name, size_t len)
{
	int i;

	for (i = 0; tracking_tags[i]; i++) {
		size_t k = strlen(tracking_tags[i]);

		if (k == len && strncmp(name, tracking_tags[i], k) == 0)
			return 1;
	}
	return 0;
}

void block_clean_url(const char *url, char *out, size_t outSize)
{
	const char *q;
	const char *frag;
	size_t frag_len = 0;
	const char *qs;
	const char *qe;
	size_t base_len;
	size_t o = 0;
	int first = 1;

	if (!out || outSize == 0)
		return;
	if (!url)
		return;
	q = strchr(url, '?');
	if (!q) {
		/* out may be url itself: only copy when they differ */
		if (out != url)
			snprintf(out, outSize, "%s", url);
		return;
	}
	/* From here on out only grows behind what is still read, so out
	 * may be url itself. out[o] = 0 at the end terminates. */
	frag = strchr(q, '#');
	if (frag)
		frag_len = strlen(frag);
	base_len = (size_t)(q - url);
	if (base_len + 1 >= outSize) {
		snprintf(out, outSize, "%s", url);
		return;
	}
	memcpy(out, url, base_len);
	o = base_len;
	qs = q + 1;
	qe = frag ? frag : url + strlen(url);
	while (qs < qe) {
		const char *amp = memchr(qs, '&', (size_t)(qe - qs));
		const char *end = amp ? amp : qe;
		const char *eq = memchr(qs, '=', (size_t)(end - qs));
		size_t name_len = eq ? (size_t)(eq - qs) : (size_t)(end - qs);
		char lname[64];
		size_t k;
		size_t keep;

		if (name_len > sizeof(lname) - 1)
			name_len = sizeof(lname) - 1;
		for (k = 0; k < name_len; k++)
			lname[k] = (char)tolower((unsigned char)qs[k]);
		lname[name_len] = 0;

		keep = (size_t)(end - qs);
		if (!is_tracking_tag(lname, name_len)) {
			if (o + 1 + keep + frag_len >= outSize)
				break;
			out[o++] = first ? '?' : '&';
			memcpy(out + o, qs, keep);
			o += keep;
			first = 0;
		}
		if (!amp)
			break;
		qs = amp + 1;
	}
	if (frag_len > 0 && o + frag_len < outSize) {
		memcpy(out + o, frag, frag_len);
		o += frag_len;
	}
	out[o] = 0;
}
