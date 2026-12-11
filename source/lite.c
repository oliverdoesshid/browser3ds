/*
 * lite.c - open a heavy site on its light version.
 *
 * The light versions are made for old browsers: no scripts, small pages.
 * The map holds only sites that keep the same path, so a link to an
 * article still works. NPR is the one site with a different address: its
 * text site takes the story number only.
 */
#include "lite.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

typedef struct {
	const char *from;
	const char *to;
} LiteHost;

static const LiteHost liteHosts[] = {
	{ "reddit.com", "old.reddit.com" },
	{ "www.reddit.com", "old.reddit.com" },
	{ "m.reddit.com", "old.reddit.com" },
	{ "np.reddit.com", "old.reddit.com" },
	{ "cnn.com", "lite.cnn.com" },
	{ "www.cnn.com", "lite.cnn.com" },
	{ "edition.cnn.com", "lite.cnn.com" },
	{ "us.cnn.com", "lite.cnn.com" },
	{ "npr.org", "text.npr.org" },
	{ "www.npr.org", "text.npr.org" },
	{ "facebook.com", "mbasic.facebook.com" },
	{ "www.facebook.com", "mbasic.facebook.com" },
	{ "m.facebook.com", "mbasic.facebook.com" },
	{ "web.facebook.com", "mbasic.facebook.com" }
};

static const LiteHost fullHosts[] = {
	{ "old.reddit.com", "www.reddit.com" },
	{ "lite.cnn.com", "www.cnn.com" },
	{ "mbasic.facebook.com", "www.facebook.com" }
};

/* Split "scheme://host/rest". The host is lower case. */
static int split_url(const char *url, char *scheme, size_t schemeSize,
		     char *host, size_t hostSize, const char **rest)
{
	const char *p;
	const char *h;
	const char *e;
	size_t n;

	if (!url || !url[0])
		return 0;
	p = strstr(url, "://");
	if (!p || p == url || (size_t)(p - url) >= schemeSize)
		return 0;
	memcpy(scheme, url, (size_t)(p - url));
	scheme[p - url] = 0;
	if (strcmp(scheme, "http") != 0 && strcmp(scheme, "https") != 0)
		return 0;
	h = p + 3;
	e = h;
	while (*e && *e != '/' && *e != '?' && *e != '#')
		e++;
	n = (size_t)(e - h);
	if (n == 0 || n >= hostSize)
		return 0;
	for (size_t i = 0; i < n; i++) {
		if (h[i] == ':') /* a port: leave the address alone */
			return 0;
		host[i] = (char)tolower((unsigned char)h[i]);
	}
	host[n] = 0;
	*rest = e;
	return 1;
}

/* The story number of an NPR address: the last part with 6 or more digits. */
static int npr_id(const char *rest, char *id, size_t idSize)
{
	const char *p = rest;
	const char *best = NULL;
	size_t bestLen = 0;

	while (*p) {
		const char *s;
		size_t n;
		size_t i;
		int digits = 1;

		while (*p == '/')
			p++;
		s = p;
		while (*p && *p != '/' && *p != '?' && *p != '#')
			p++;
		n = (size_t)(p - s);
		if (n < 6 || n >= idSize)
			continue;
		for (i = 0; i < n; i++) {
			if (!isdigit((unsigned char)s[i])) {
				digits = 0;
				break;
			}
		}
		if (digits) {
			best = s;
			bestLen = n;
		}
	}
	if (!best)
		return 0;
	memcpy(id, best, bestLen);
	id[bestLen] = 0;
	return 1;
}

int lite_rewrite(const char *url, char *out, size_t outSize)
{
	char scheme[8];
	char host[128];
	const char *rest;
	size_t i;

	if (!split_url(url, scheme, sizeof(scheme), host, sizeof(host), &rest))
		return 0;
	/* 68k.news is the news front of FrogFind: go straight to it, because
	 * its redirect loses the body on an old browser. */
	if (strcmp(host, "68k.news") == 0 || strcmp(host, "www.68k.news") == 0) {
		snprintf(out, outSize, "%s://frogfind.com/news", scheme);
		return 1;
	}
	for (i = 0; i < sizeof(liteHosts) / sizeof(liteHosts[0]); i++) {
		if (strcmp(host, liteHosts[i].from) != 0)
			continue;
		if (strcmp(liteHosts[i].to, "text.npr.org") == 0) {
			char id[32];

			if (npr_id(rest, id, sizeof(id)))
				snprintf(out, outSize, "%s://text.npr.org/%s", scheme, id);
			else
				snprintf(out, outSize, "%s://text.npr.org/", scheme);
			return 1;
		}
		snprintf(out, outSize, "%s://%s%s", scheme, liteHosts[i].to, rest);
		return 1;
	}
	return 0;
}

int lite_full(const char *url, char *out, size_t outSize)
{
	char scheme[8];
	char host[128];
	const char *rest;
	size_t i;

	if (!split_url(url, scheme, sizeof(scheme), host, sizeof(host), &rest))
		return 0;
	for (i = 0; i < sizeof(fullHosts) / sizeof(fullHosts[0]); i++) {
		if (strcmp(host, fullHosts[i].from) != 0)
			continue;
		snprintf(out, outSize, "%s://%s%s", scheme, fullHosts[i].to, rest);
		return 1;
	}
	return 0;
}
