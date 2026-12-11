/*
 * url.c - resolve a href against the page address, then clean it up.
 */
#include "url.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "text.h"

/* Remove "." and ".." path segments and empty "//" runs. */
static void url_normalize(char *u)
{
	char *p = strstr(u, "://");
	char out[1024];
	char *segs[96];
	size_t segLen[96];
	int ns = 0;
	size_t olen;
	char *s;

	if (!p)
		return;
	p += 3;
	while (*p && *p != '/')
		p++;
	if (!*p)
		return;
	olen = (size_t)(p - u);
	if (olen >= sizeof(out) - 2)
		return;

	s = p;
	while (*s) {
		char *e;
		size_t len;

		while (*s == '/')
			s++;
		if (!*s)
			break;
		e = s;
		while (*e && *e != '/')
			e++;
		len = (size_t)(e - s);
		if (len == 1 && s[0] == '.') {
			/* drop */
		} else if (len == 2 && s[0] == '.' && s[1] == '.') {
			if (ns > 0)
				ns--;
		} else if (ns < 96) {
			segs[ns] = s;
			segLen[ns] = len;
			ns++;
		}
		s = e;
	}

	memcpy(out, u, olen);
	{
		int i;
		for (i = 0; i < ns; i++) {
			if (olen + segLen[i] + 2 >= sizeof(out))
				break;
			out[olen++] = '/';
			memcpy(out + olen, segs[i], segLen[i]);
			olen += segLen[i];
		}
	}
	if (ns == 0)
		out[olen++] = '/';
	out[olen] = 0;
	strncpy(u, out, 1023);
	u[1023] = 0;
}

static int url_char_ok(unsigned char c)
{
	if (isalnum(c))
		return 1;
	return c != 0 && strchr("-._~:/?#[]@!$&'()*+,;=%", c) != NULL;
}

/* Percent-encode bytes that are not safe in a URL. Existing %XX stay. */
static void url_encode(char *dst, size_t dstSize, const char *src)
{
	static const char hex[] = "0123456789ABCDEF";
	const char *p = strstr(src, "://");
	size_t keep = 0;
	size_t o;
	size_t i;
	size_t n = strlen(src);

	if (p) {
		p += 3;
		while (*p && *p != '/' && *p != '?' && *p != '#')
			p++;
		keep = (size_t)(p - src);
	}
	if (keep >= dstSize)
		keep = dstSize - 1;
	memcpy(dst, src, keep);
	o = keep;
	for (i = keep; i < n && o + 4 < dstSize; i++) {
		unsigned char c = (unsigned char)src[i];
		if (url_char_ok(c)) {
			dst[o++] = (char)c;
		} else {
			dst[o++] = '%';
			dst[o++] = hex[(c >> 4) & 0xF];
			dst[o++] = hex[c & 0xF];
		}
	}
	dst[o] = 0;
}

static int finish_url(char *tmp, char *out, size_t outSize)
{
	char enc[2048];
	size_t n;

	url_normalize(tmp);
	url_encode(enc, sizeof(enc), tmp);
	n = strlen(enc);
	if (n + 1 > outSize)
		return 0; /* would be cut: do not offer a broken link */
	memcpy(out, enc, n + 1);
	return 1;
}

int url_without_fragment(const char *url, char *out, size_t outSize)
{
	size_t n;

	if (!url || !out)
		return 0;
	n = strcspn(url, "#");
	if (n + 1 > outSize)
		return 0;
	memcpy(out, url, n);
	out[n] = 0;
	return 1;
}

static int hex_value(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

int url_fragment(const char *url, char *out, size_t outSize)
{
	const char *p;
	size_t o = 0;

	if (!url || !out)
		return 0;
	p = strchr(url, '#');
	if (!p)
		return 0;
	p++;
	while (*p && o + 1 < outSize) {
		int hi;
		int lo;

		if (*p == '%' && (hi = hex_value(p[1])) >= 0 && (lo = hex_value(p[2])) >= 0) {
			out[o++] = (char)(hi * 16 + lo);
			p += 3;
		} else {
			out[o++] = *p++;
		}
	}
	out[o] = 0;
	return 1;
}

int url_is_media(const char *url)
{
	static const char *exts[] = {
		"mp4", "m4v", "webm", "ogv", "ogg", "oga", "opus",
		"mp3", "wav", "flac", "aac", "m4a",
		"mov", "avi", "mkv", "3gp", "3g2", NULL
	};
	const char *end;
	size_t n;
	int i;

	if (!url)
		return 0;
	end = url + strcspn(url, "?#");
	n = (size_t)(end - url);
	for (i = 0; exts[i]; i++) {
		size_t k = strlen(exts[i]);
		size_t j;

		if (n < k + 2 || url[n - k - 1] != '.')
			continue;
		for (j = 0; j < k; j++) {
			if (tolower((unsigned char)url[n - k + j]) != exts[i][j])
				break;
		}
		if (j == k)
			return 1;
	}
	return 0;
}

void url_media_filename(const char *url, char *out, size_t outSize)
{
	const char *end;
	const char *start;
	size_t o = 0;

	if (!out || outSize == 0)
		return;
	out[0] = 0;
	if (!url)
		url = "";
	end = url + strcspn(url, "?#");
	start = end;
	while (start > url && start[-1] != '/' && start[-1] != ':')
		start--;
	if (start == end) {
		start = "download";
		end = start + 8;
	}
	while (start < end && o + 1 < outSize) {
		unsigned char ch = (unsigned char)*start++;
		if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.')
			out[o++] = (char)ch;
		else if (o > 0 && out[o - 1] != '_')
			out[o++] = '_';
	}
	while (o > 0 && (out[o - 1] == '_' || out[o - 1] == '.'))
		o--;
	if (o == 0 && outSize > 5) {
		memcpy(out, "file", 4);
		o = 4;
	}
	out[o] = 0;
}

/* Percent-encode a URL so it can ride inside an about: link. */
void url_encode_component(const char *s, char *out, size_t outSize)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t o = 0;

	if (!out || outSize == 0)
		return;
	out[0] = 0;
	for (; s && *s && o + 4 < outSize; s++) {
		unsigned char c = (unsigned char)*s;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
			out[o++] = (char)c;
		else {
			out[o++] = '%';
			out[o++] = hex[(c >> 4) & 0xF];
			out[o++] = hex[c & 0xF];
		}
	}
	out[o] = 0;
}

int url_decode_component(const char *s, char *out, size_t outSize)
{
	size_t o = 0;

	if (!out || outSize == 0)
		return 0;
	out[0] = 0;
	while (s && *s && o + 1 < outSize) {
		if (*s == '%' && isxdigit((unsigned char)s[1]) &&
		    isxdigit((unsigned char)s[2])) {
			char hx[3] = { s[1], s[2], 0 };
			out[o++] = (char)strtol(hx, NULL, 16);
			s += 3;
		} else {
			out[o++] = *s++;
		}
	}
	out[o] = 0;
	return o > 0;
}

int url_resolve(const char *base, const char *href, char *out, size_t outSize)
{
	char tmp[1024];
	const char *scheme_end;
	const char *host_start;
	const char *host_end;

	if (!out || outSize < 8)
		return 0;
	out[0] = 0;
	if (!href)
		return 0;
	while (*href == ' ' || *href == '\t' || *href == '\r' || *href == '\n')
		href++;
	if (!*href)
		return 0;

	if (text_starts_ci(href, "http://") || text_starts_ci(href, "https://")) {
		snprintf(tmp, sizeof(tmp), "%s", href);
		return finish_url(tmp, out, outSize);
	}
	/* settings pages link to each other */
	if (text_starts_ci(href, "about:") && text_starts_ci(base, "about:")) {
		snprintf(tmp, sizeof(tmp), "%s", href);
		return finish_url(tmp, out, outSize);
	}
	if (text_starts_ci(href, "javascript:") || text_starts_ci(href, "mailto:") ||
	    text_starts_ci(href, "data:") || text_starts_ci(href, "tel:") ||
	    text_starts_ci(href, "ftp:") || text_starts_ci(href, "about:") ||
	    text_starts_ci(href, "file:"))
		return 0;

	/* a jump inside the page: the same page, with the new section */
	if (href[0] == '#') {
		size_t keep = strcspn(base, "#");

		if (keep + strlen(href) + 1 > sizeof(tmp))
			return 0;
		snprintf(tmp, sizeof(tmp), "%.*s%s", (int)keep, base, href);
		return finish_url(tmp, out, outSize);
	}

	scheme_end = strstr(base, "://");
	if (!scheme_end)
		return 0;
	host_start = scheme_end + 3;
	host_end = host_start;
	while (*host_end && *host_end != '/' && *host_end != '?' && *host_end != '#')
		host_end++;
	if (host_end == host_start)
		return 0;

	if (href[0] == '/' && href[1] == '/') {
		snprintf(tmp, sizeof(tmp), "%.*s:%s", (int)(scheme_end - base), base, href);
	} else if (href[0] == '/') {
		snprintf(tmp, sizeof(tmp), "%.*s://%.*s%s",
			 (int)(scheme_end - base), base,
			 (int)(host_end - host_start), host_start, href);
	} else if (href[0] == '?') {
		const char *cut = base + strlen(base);
		const char *p;
		for (p = host_end; *p; p++) {
			if (*p == '?' || *p == '#') { cut = p; break; }
		}
		snprintf(tmp, sizeof(tmp), "%.*s%s", (int)(cut - base), base, href);
	} else {
		const char *last_slash = NULL;
		const char *cut = base + strlen(base);
		const char *p;
		size_t dir_len;

		for (p = host_end; *p; p++) {
			if (*p == '?' || *p == '#') { cut = p; break; }
		}
		for (p = host_end; p < cut; p++) {
			if (*p == '/')
				last_slash = p;
		}
		dir_len = last_slash ? (size_t)(last_slash - base + 1) : (size_t)(host_end - base + 1);
		snprintf(tmp, sizeof(tmp), "%.*s%s", (int)dir_len, base, href);
	}

	return finish_url(tmp, out, outSize);
}
