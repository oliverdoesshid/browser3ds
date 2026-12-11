/*
 * text.c - UTF-8, HTML entities and page charsets.
 *
 * Everything here works on bytes and returns bytes, so it is easy to test
 * on a PC.
 */
#include "text.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* utf8                                                                */
/* ------------------------------------------------------------------ */

int text_utf8_len(unsigned char c)
{
	if (c < 0x80)
		return 1;
	if ((c & 0xE0) == 0xC0)
		return 2;
	if ((c & 0xF0) == 0xE0)
		return 3;
	if ((c & 0xF8) == 0xF0)
		return 4;
	return 1;
}

static int utf8_encode(unsigned int cp, char *out)
{
	if (cp < 0x80) {
		out[0] = (char)cp;
		return 1;
	}
	if (cp < 0x800) {
		out[0] = (char)(0xC0 | (cp >> 6));
		out[1] = (char)(0x80 | (cp & 0x3F));
		return 2;
	}
	if (cp < 0x10000) {
		out[0] = (char)(0xE0 | (cp >> 12));
		out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
		out[2] = (char)(0x80 | (cp & 0x3F));
		return 3;
	}
	if (cp <= 0x10FFFF) {
		out[0] = (char)(0xF0 | (cp >> 18));
		out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
		out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
		out[3] = (char)(0x80 | (cp & 0x3F));
		return 4;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* string helpers                                                      */
/* ------------------------------------------------------------------ */

int text_starts_ci(const char *s, const char *prefix)
{
	while (*prefix) {
		if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)*prefix))
			return 0;
		s++;
		prefix++;
	}
	return 1;
}

char *text_find_ci(const char *hay, size_t hlen, const char *needle)
{
	size_t nl = strlen(needle);
	size_t i = 0;

	if (nl == 0 || hlen < nl)
		return NULL;
	/* A needle that holds no letter ("</script", "-->") matches in one
	 * case, so memchr finds each start at once. That skips a long script
	 * or style body in a few searches, not a byte at a time. */
	if (!isalpha((unsigned char)needle[0])) {
		while (i + nl <= hlen) {
			const char *p = (const char *)memchr(hay + i, needle[0],
							    hlen - i - nl + 1);
			size_t k = 1;

			if (!p)
				return NULL;
			while (k < nl && tolower((unsigned char)p[k]) ==
			       tolower((unsigned char)needle[k]))
				k++;
			if (k == nl)
				return (char *)p;
			i = (size_t)(p - hay) + 1;
		}
		return NULL;
	}
	for (i = 0; i + nl <= hlen; i++) {
		size_t k = 0;
		while (k < nl && tolower((unsigned char)hay[i + k]) == tolower((unsigned char)needle[k]))
			k++;
		if (k == nl)
			return (char *)(hay + i);
	}
	return NULL;
}

size_t text_skip_past(const char *h, size_t n, size_t from, const char *needle)
{
	char *p = text_find_ci(h + from, n - from, needle);
	char *gt;

	if (!p)
		return n;
	gt = (char *)memchr(p, '>', n - (size_t)(p - h));
	return gt ? (size_t)(gt - h) + 1 : n;
}

/* ------------------------------------------------------------------ */
/* entities                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
	const char *name;
	const char *repl;
} Entity;

static const Entity kEntities[] = {
	{ "amp", "&" }, { "lt", "<" }, { "gt", ">" }, { "quot", "\"" }, { "apos", "'" },
	{ "nbsp", " " }, { "shy", "" },
	{ "mdash", "\xE2\x80\x94" }, { "ndash", "\xE2\x80\x93" }, { "hellip", "\xE2\x80\xA6" },
	{ "lsquo", "\xE2\x80\x98" }, { "rsquo", "\xE2\x80\x99" },
	{ "ldquo", "\xE2\x80\x9C" }, { "rdquo", "\xE2\x80\x9D" },
	{ "bull", "\xE2\x80\xA2" }, { "middot", "\xC2\xB7" },
	{ "copy", "\xC2\xA9" }, { "reg", "\xC2\xAE" }, { "trade", "\xE2\x84\xA2" },
	{ "deg", "\xC2\xB0" }, { "times", "\xC3\x97" }, { "euro", "\xE2\x82\xAC" },
	{ "pound", "\xC2\xA3" }, { "cent", "\xC2\xA2" }, { "sect", "\xC2\xA7" },
	{ "para", "\xC2\xB6" }, { "laquo", "\xC2\xAB" }, { "raquo", "\xC2\xBB" },
	{ "eacute", "\xC3\xA9" }, { "egrave", "\xC3\xA8" }, { "aacute", "\xC3\xA1" },
	{ "agrave", "\xC3\xA0" }, { "iacute", "\xC3\xAD" }, { "oacute", "\xC3\xB3" },
	{ "uacute", "\xC3\xBA" }, { "ntilde", "\xC3\xB1" }, { "ccedil", "\xC3\xA7" },
	{ "uuml", "\xC3\xBC" }, { "ouml", "\xC3\xB6" }, { "auml", "\xC3\xA4" },
	{ "szlig", "\xC3\x9F" },
	{ "ucirc", "\xC3\xBB" }, { "ocirc", "\xC3\xB4" }, { "acirc", "\xC3\xA2" },
	{ "ecirc", "\xC3\xAA" }, { "icirc", "\xC3\xAE" }, { "ugrave", "\xC3\xB9" },
	{ "ograve", "\xC3\xB2" }, { "igrave", "\xC3\xAC" }, { "yacute", "\xC3\xBD" },
	{ "oelig", "\xC5\x93" },
	{ NULL, NULL }
};

static int hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

int text_entity(const char *s, size_t n, size_t *used, char *out, size_t outSize)
{
	const char *semi;
	const char *body;
	size_t blen;

	if (n < 3 || s[0] != '&')
		return 0;
	semi = (const char *)memchr(s, ';', n < 12 ? n : 12);
	if (!semi)
		return 0;
	body = s + 1;
	blen = (size_t)(semi - body);
	if (blen == 0)
		return 0;

	if (body[0] == '#') {
		unsigned int cp = 0;
		size_t i;
		int ok = 0;
		int len;

		if (blen > 1 && (body[1] == 'x' || body[1] == 'X')) {
			for (i = 2; i < blen; i++) {
				int d = hexval(body[i]);
				if (d < 0) { ok = 0; break; }
				cp = cp * 16 + (unsigned int)d;
				ok = 1;
			}
		} else {
			for (i = 1; i < blen; i++) {
				if (!isdigit((unsigned char)body[i])) { ok = 0; break; }
				cp = cp * 10 + (unsigned int)(body[i] - '0');
				ok = 1;
			}
		}
		if (!ok || cp == 0 || cp > 0x10FFFF)
			return 0;
		len = utf8_encode(cp, out);
		if (len <= 0 || (size_t)len >= outSize)
			return 0;
		out[len] = 0;
		*used = blen + 2;
		return 1;
	}

	{
		int i;
		for (i = 0; kEntities[i].name; i++) {
			size_t nl = strlen(kEntities[i].name);
			size_t rl;

			if (nl != blen || strncmp(kEntities[i].name, body, blen) != 0)
				continue;
			rl = strlen(kEntities[i].repl);
			if (rl >= outSize)
				return 0;
			memcpy(out, kEntities[i].repl, rl);
			out[rl] = 0;
			*used = blen + 2;
			return 1;
		}
	}
	return 0;
}

void text_entity_decode_inplace(char *s)
{
	size_t r = 0;
	size_t w = 0;
	size_t n = strlen(s);

	while (r < n) {
		if (s[r] == '&') {
			char rep[16];
			size_t used = 0;
			if (text_entity(s + r, n - r, &used, rep, sizeof(rep))) {
				size_t k;
				for (k = 0; rep[k]; k++)
					s[w++] = rep[k];
				r += used;
				continue;
			}
		}
		s[w++] = s[r++];
	}
	s[w] = 0;
}

/* ------------------------------------------------------------------ */
/* charset                                                             */
/* ------------------------------------------------------------------ */

/* Windows-1252 replacements for 0x80..0x9F. Empty strings are unused codes. */
static const char *kCp1252[32] = {
	"\xE2\x82\xAC", "", "\xE2\x80\x9A", "\xC6\x92",
	"\xE2\x80\x9E", "\xE2\x80\xA6", "\xE2\x80\xA0", "\xE2\x80\xA1",
	"\xCB\x86", "\xE2\x80\xB0", "\xC5\xA0", "\xE2\x80\xB9",
	"\xC5\x92", "", "\xC5\xBD", "",
	"", "\xE2\x80\x98", "\xE2\x80\x99", "\xE2\x80\x9C",
	"\xE2\x80\x9D", "\xE2\x80\xA2", "\xE2\x80\x93", "\xE2\x80\x94",
	"\xCB\x9C", "\xE2\x84\xA2", "\xC5\xA1", "\xE2\x80\xBA",
	"\xC5\x93", "", "\xC5\xBE", "\xC5\xB8"
};

static int charset_lookup(const char *s, size_t n, char *out, size_t outSize)
{
	char *p = text_find_ci(s, n, "charset=");
	const char *end = s + n;
	size_t o = 0;

	if (!p || !out || outSize < 4)
		return 0;
	p += 8;
	while (p < end && (*p == '"' || *p == '\'' || *p == ' ' || *p == '='))
		p++;
	while (p < end && o + 1 < outSize) {
		unsigned char c = (unsigned char)*p;
		if (!isalnum(c) && c != '-' && c != '_' && c != '.')
			break;
		out[o++] = (char)c;
		p++;
	}
	out[o] = 0;
	return o > 0;
}

static int is_latin1(const char *cs)
{
	return text_starts_ci(cs, "iso-8859-1") || text_starts_ci(cs, "iso8859-1") ||
	       text_starts_ci(cs, "latin1") || text_starts_ci(cs, "iso-8859-15") ||
	       text_starts_ci(cs, "windows-1252") || text_starts_ci(cs, "cp1252") ||
	       text_starts_ci(cs, "ansi");
}

int text_page_is_latin1(const char *contentType, const char *head, size_t headLen)
{
	char cs[64];

	cs[0] = 0;
	if (contentType && charset_lookup(contentType, strlen(contentType), cs, sizeof(cs)))
		return is_latin1(cs);
	if (!head)
		return 0;
	if (headLen > 1024)
		headLen = 1024;
	return charset_lookup(head, headLen, cs, sizeof(cs)) && is_latin1(cs);
}

char *text_decode_chunk(const char *src, size_t len, int latin1, int first)
{
	char *out;
	size_t i = 0;
	size_t o = 0;

	if (!src)
		len = 0;
	out = (char *)malloc(len * 2 + 1);
	if (!out)
		return NULL;

	if (!latin1) {
		if (first && len >= 3 && memcmp(src, "\xEF\xBB\xBF", 3) == 0)
			i = 3; /* drop a UTF-8 byte order mark */
		memcpy(out, src + i, len - i);
		out[len - i] = 0;
		return out;
	}

	for (; i < len; i++) {
		unsigned char c = (unsigned char)src[i];
		if (c < 0x80) {
			out[o++] = (char)c;
		} else if (c < 0xA0) {
			const char *rep = kCp1252[c - 0x80];
			size_t k;
			for (k = 0; rep[k]; k++)
				out[o++] = rep[k];
		} else {
			out[o++] = (char)(0xC0 | (c >> 6));
			out[o++] = (char)(0x80 | (c & 0x3F));
		}
	}
	out[o] = 0;
	return out;
}

char *text_to_utf8(const char *src, size_t len, const char *contentType)
{
	char head[1025];
	size_t headLen;

	if (!src)
		len = 0;
	headLen = len < 1024 ? len : 1024;
	if (headLen > 0)
		memcpy(head, src, headLen);
	head[headLen] = 0;
	return text_decode_chunk(src, len, text_page_is_latin1(contentType, head, headLen), 1);
}
