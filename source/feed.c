/*
 * feed.c - read an RSS or Atom feed and make a page of it.
 *
 * A feed is XML, so the reader is small: it finds the items, takes the
 * title, link, date and summary of each one, and builds a page with the
 * same blocks as any other page. No XML library is needed.
 */
#include "feed.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "text.h"
#include "url.h"

#define FEED_READ_MAX  (4u * 1024u * 1024u)
#define FEED_ITEMS_MAX 80
#define FEED_TEXT_MAX  512
#define FEED_SUM_MAX   400
#define FEED_LINK_MAX  512
#define FEED_TMP_MAX   1024

/* ------------------------------------------------------------------ */
/* small text helpers                                                  */
/* ------------------------------------------------------------------ */

static int ci_prefix(const char *s, const char *pre)
{
	while (*pre) {
		if (tolower((unsigned char)*s) != tolower((unsigned char)*pre))
			return 0;
		s++;
		pre++;
	}
	return 1;
}

/* Case-insensitive search in a block that is not NUL terminated. */
static const char *ci_find(const char *hay, size_t len, const char *needle)
{
	size_t n = strlen(needle);
	size_t i;

	if (n == 0 || len < n)
		return NULL;
	for (i = 0; i + n <= len; i++)
		if (ci_prefix(hay + i, needle))
			return hay + i;
	return NULL;
}

/* <tag ...> or <tag>: the name must end at a boundary. */
static const char *find_open(const char *block, size_t len, const char *tag)
{
	const char *p = block;
	size_t n = strlen(tag);

	while ((p = ci_find(p, len - (size_t)(p - block), tag)) != NULL) {
		char c = p[n];

		if (c == '>' || c == '/' || isspace((unsigned char)c))
			return p;
		p += n;
	}
	return NULL;
}

/* </tag> */
static const char *find_close(const char *s, size_t len, const char *tag)
{
	size_t n = strlen(tag);
	size_t i;

	for (i = 0; i + 2 + n <= len; i++) {
		if (s[i] == '<' && s[i + 1] == '/' && ci_prefix(s + i + 2, tag)) {
			size_t j = i + 2 + n;

			if (j < len && (s[j] == '>' || isspace((unsigned char)s[j])))
				return s + i;
		}
	}
	return NULL;
}

static void decode_entities(const char *in, size_t len, char *out, size_t outSize)
{
	size_t i = 0;
	size_t o = 0;

	while (i < len && o + 1 < outSize) {
		if (in[i] == '&') {
			size_t used = 0;
			char ent[16];

			if (text_entity(in + i, len - i, &used, ent, sizeof(ent))) {
				size_t n = strlen(ent);
				size_t k;

				if (o + n >= outSize)
					break;
				for (k = 0; k < n; k++)
					out[o++] = ent[k];
				i += used;
				continue;
			}
		}
		out[o++] = in[i++];
	}
	out[o] = 0;
}

/* One line of text: no CDATA, no tags, no entities, no long spaces. */
static void clean_text(const char *in, size_t len, char *out, size_t outSize)
{
	char tmp[FEED_TMP_MAX];
	char dec[FEED_TMP_MAX];
	size_t i = 0;
	size_t o = 0;
	size_t d;
	int space = 0;

	out[0] = 0;
	while (len && isspace((unsigned char)*in)) {
		in++;
		len--;
	}
	if (len >= 9 && strncmp(in, "<![CDATA[", 9) == 0) {
		const char *e = NULL;

		for (i = 9; i + 3 <= len; i++) {
			if (in[i] == ']' && in[i + 1] == ']' && in[i + 2] == '>') {
				e = in + i;
				break;
			}
		}
		if (e) {
			in += 9;
			len = (size_t)(e - in);
		}
	}
	for (i = 0; i < len && o + 1 < sizeof(tmp); i++) {
		if (in[i] == '<') {
			while (i < len && in[i] != '>')
				i++;
			continue;
		}
		tmp[o++] = in[i];
	}
	tmp[o] = 0;
	decode_entities(tmp, o, dec, sizeof(dec));
	o = 0;
	for (d = 0; dec[d] && o + 1 < outSize; d++) {
		if (isspace((unsigned char)dec[d])) {
			space = 1;
			continue;
		}
		if (space && o > 0 && o + 1 < outSize)
			out[o++] = ' ';
		space = 0;
		out[o++] = dec[d];
	}
	out[o] = 0;
}

/* Text inside <tag ...> ... </tag>. */
static int tag_text(const char *block, size_t len, const char *tag,
		    char *out, size_t outSize)
{
	const char *open = find_open(block, len, tag);
	const char *gt;
	const char *close;

	out[0] = 0;
	if (!open)
		return 0;
	gt = memchr(open, '>', len - (size_t)(open - block));
	if (!gt)
		return 0;
	close = find_close(gt + 1, len - (size_t)(gt + 1 - block), tag + 1);
	if (!close)
		return 0;
	clean_text(gt + 1, (size_t)(close - (gt + 1)), out, outSize);
	return out[0] != 0;
}

/* The value of name="..." inside a tag. */
static int attr_value(const char *tag, size_t len, const char *name,
		      char *out, size_t outSize)
{
	const char *p = tag;
	size_t n = strlen(name);

	out[0] = 0;
	while ((p = ci_find(p, len - (size_t)(p - tag), name)) != NULL) {
		const char *v;

		if (p > tag && (isalnum((unsigned char)p[-1]) || p[-1] == '-' ||
				p[-1] == ':')) {
			p += n;
			continue;
		}
		v = p + n;
		while (*v == ' ' || *v == '\t')
			v++;
		if (*v != '=') {
			p += n;
			continue;
		}
		v++;
		while (*v == ' ' || *v == '\t')
			v++;
		if (*v == '"' || *v == '\'') {
			char q = *v++;
			const char *e = memchr(v, q, len - (size_t)(v - tag));

			if (!e)
				return 0;
			snprintf(out, outSize, "%.*s", (int)(e - v), v);
			return out[0] != 0;
		}
		p += n;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* feed detection                                                      */
/* ------------------------------------------------------------------ */

int feed_file_is_feed(const char *path)
{
	FILE *f;
	char buf[1024];
	size_t n;
	const char *p;
	size_t left;

	if (!path || !path[0])
		return 0;
	f = fopen(path, "rb");
	if (!f)
		return 0;
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = 0;
	p = buf;
	left = n;
	if (left >= 3 && (unsigned char)p[0] == 0xEF &&
	    (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) {
		p += 3;
		left -= 3;
	}
	for (;;) {
		while (left && isspace((unsigned char)*p)) {
			p++;
			left--;
		}
		if (left >= 5 && ci_prefix(p, "<?xml")) {
			const char *e = strstr(p, "?>");

			if (!e)
				return 0;
			left -= (size_t)(e + 2 - p);
			p = e + 2;
			continue;
		}
		if (left >= 4 && strncmp(p, "<!--", 4) == 0) {
			const char *e = strstr(p, "-->");

			if (!e)
				return 0;
			left -= (size_t)(e + 3 - p);
			p = e + 3;
			continue;
		}
		break;
	}
	if (left >= 4 && ci_prefix(p, "<rss") &&
	    (p[4] == '>' || p[4] == '/' || isspace((unsigned char)p[4])))
		return 1;
	if (left >= 5 && ci_prefix(p, "<feed") &&
	    (p[5] == '>' || p[5] == '/' || isspace((unsigned char)p[5])))
		return 1;
	if (left >= 9 && ci_prefix(p, "<rdf:rdf") &&
	    (p[9] == '>' || p[9] == '/' || isspace((unsigned char)p[9])))
		return 1;
	return 0;
}

int feed_find_link(const char *path, const char *baseUrl, char *out, size_t outSize)
{
	FILE *f;
	char *buf;
	size_t n;
	const char *p;
	int found = 0;

	if (!path || !path[0] || !out || outSize == 0)
		return 0;
	out[0] = 0;
	f = fopen(path, "rb");
	if (!f)
		return 0;
	buf = (char *)malloc(512 * 1024 + 1);
	if (!buf) {
		fclose(f);
		return 0;
	}
	n = fread(buf, 1, 512 * 1024, f);
	fclose(f);
	buf[n] = 0;
	p = buf;
	while ((p = ci_find(p, n - (size_t)(p - buf), "<link")) != NULL) {
		const char *gt = memchr(p, '>', n - (size_t)(p - buf));
		char rel[64];
		char type[128];
		char href[FEED_LINK_MAX];

		if (!gt)
			break;
		attr_value(p, (size_t)(gt - p), "rel", rel, sizeof(rel));
		attr_value(p, (size_t)(gt - p), "type", type, sizeof(type));
		attr_value(p, (size_t)(gt - p), "href", href, sizeof(href));
		if (href[0] && strstr(rel, "alternate") &&
		    (strstr(type, "rss") || strstr(type, "atom"))) {
			if (url_resolve(baseUrl, href, out, outSize)) {
				found = 1;
				break;
			}
		}
		p = gt + 1;
	}
	free(buf);
	return found;
}

/* ------------------------------------------------------------------ */
/* the page                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
	char *p;
	size_t len;
	size_t cap;
} Buf;

static int buf_add(Buf *b, const char *s, size_t n)
{
	if (b->len + n + 1 > b->cap) {
		size_t cap = b->cap ? b->cap : 4096;
		char *np;

		while (cap < b->len + n + 1)
			cap *= 2;
		np = (char *)realloc(b->p, cap);
		if (!np)
			return 0;
		b->p = np;
		b->cap = cap;
	}
	memcpy(b->p + b->len, s, n);
	b->len += n;
	b->p[b->len] = 0;
	return 1;
}

static int buf_str(Buf *b, const char *s)
{
	return buf_add(b, s, strlen(s));
}

static void esc(const char *in, char *out, size_t outSize)
{
	size_t o = 0;

	if (!in || !out || outSize == 0)
		return;
	for (; *in && o + 7 < outSize; in++) {
		if (*in == '&')
			o += (size_t)snprintf(out + o, outSize - o, "&amp;");
		else if (*in == '<')
			o += (size_t)snprintf(out + o, outSize - o, "&lt;");
		else if (*in == '>')
			o += (size_t)snprintf(out + o, outSize - o, "&gt;");
		else if (*in == '"')
			o += (size_t)snprintf(out + o, outSize - o, "&quot;");
		else
			out[o++] = *in;
	}
	out[o] = 0;
}

/* The first <item> or <entry> in the feed. */
static const char *first_item(const char *data, size_t len, int *isEntry)
{
	const char *it = find_open(data, len, "<item");
	const char *en = find_open(data, len, "<entry");

	if (it && en) {
		*isEntry = en < it;
		return en < it ? en : it;
	}
	if (it) {
		*isEntry = 0;
		return it;
	}
	if (en) {
		*isEntry = 1;
		return en;
	}
	return NULL;
}

/* The link of one item: Atom uses href, RSS uses the text of <link>. */
static int item_link(const char *block, size_t len, char *out, size_t outSize)
{
	const char *p = block;

	out[0] = 0;
	while ((p = ci_find(p, len - (size_t)(p - block), "<link")) != NULL) {
		const char *gt = memchr(p, '>', len - (size_t)(p - block));
		char href[FEED_LINK_MAX];
		char rel[32];

		if (!gt)
			break;
		attr_value(p, (size_t)(gt - p), "href", href, sizeof(href));
		attr_value(p, (size_t)(gt - p), "rel", rel, sizeof(rel));
		if (href[0] && (rel[0] == 0 || strcmp(rel, "alternate") == 0)) {
			snprintf(out, outSize, "%s", href);
			return 1;
		}
		p = gt + 1;
	}
	if (tag_text(block, len, "<link", out, outSize))
		return 1;
	if (tag_text(block, len, "<guid", out, outSize) &&
	    (strncmp(out, "http://", 7) == 0 || strncmp(out, "https://", 8) == 0))
		return 1;
	out[0] = 0;
	return 0;
}

char *feed_page_html(const char *path, const char *contentType)
{
	FILE *f;
	char *data;
	size_t len;
	Buf head;
	Buf items;
	char title[FEED_TEXT_MAX];
	char itemTitle[FEED_TEXT_MAX];
	char link[FEED_LINK_MAX];
	char date[128];
	char sum[FEED_SUM_MAX];
	char escbuf[FEED_TMP_MAX * 2];
	char tmp[128];
	const char *p;
	size_t left;
	int isEntry = 0;
	int count = 0;

	if (!path || !path[0])
		return NULL;
	f = fopen(path, "rb");
	if (!f)
		return NULL;
	data = (char *)malloc(FEED_READ_MAX + 1);
	if (!data) {
		fclose(f);
		return NULL;
	}
	len = fread(data, 1, FEED_READ_MAX, f);
	fclose(f);
	data[len] = 0;
	/* an old feed can use Latin-1: the page path converts it, so this
	 * path converts it too */
	if (text_page_is_latin1(contentType, data, len < 4096 ? len : 4096)) {
		char *utf8 = text_to_utf8(data, len, contentType);

		if (utf8) {
			free(data);
			data = utf8;
			len = strlen(utf8);
		}
	}

	memset(&head, 0, sizeof(head));
	memset(&items, 0, sizeof(items));
	title[0] = 0;
	p = first_item(data, len, &isEntry);
	if (p)
		tag_text(data, (size_t)(p - data), "<title", title, sizeof(title));
	if (!title[0])
		snprintf(title, sizeof(title), "Feed");

	esc(title, escbuf, sizeof(escbuf));
	if (!buf_str(&head, "<title>") || !buf_str(&head, escbuf) ||
	    !buf_str(&head, "</title><h1>") || !buf_str(&head, escbuf) ||
	    !buf_str(&head, "</h1>"))
		goto fail;

	p = data;
	left = len;
	while (count < FEED_ITEMS_MAX) {
		const char *open = first_item(p, left, &isEntry);
		const char *close;
		size_t blen;

		if (!open)
			break;
		close = find_close(open, (size_t)(data + len - open),
				   isEntry ? "entry" : "item");
		if (!close)
			break;
		blen = (size_t)(close - open);

		itemTitle[0] = 0;
		if (!tag_text(open, blen, "<title", itemTitle, sizeof(itemTitle)))
			snprintf(itemTitle, sizeof(itemTitle), "No title");
		item_link(open, blen, link, sizeof(link));
		date[0] = 0;
		if (!tag_text(open, blen, "<pubdate", date, sizeof(date)) &&
		    !tag_text(open, blen, "<updated", date, sizeof(date)) &&
		    !tag_text(open, blen, "<published", date, sizeof(date)))
			tag_text(open, blen, "<dc:date", date, sizeof(date));
		sum[0] = 0;
		if (!tag_text(open, blen, "<description", sum, sizeof(sum)) &&
		    !tag_text(open, blen, "<summary", sum, sizeof(sum)))
			tag_text(open, blen, "<content", sum, sizeof(sum));

		if (!buf_str(&items, "<h2>"))
			goto fail;
		if (link[0]) {
			esc(link, escbuf, sizeof(escbuf));
			if (!buf_str(&items, "<a href=\"") || !buf_str(&items, escbuf) ||
			    !buf_str(&items, "\">"))
				goto fail;
		}
		esc(itemTitle, escbuf, sizeof(escbuf));
		if (!buf_str(&items, escbuf))
			goto fail;
		if (link[0] && !buf_str(&items, "</a>"))
			goto fail;
		if (!buf_str(&items, "</h2>"))
			goto fail;
		if (date[0]) {
			esc(date, escbuf, sizeof(escbuf));
			if (!buf_str(&items, "<p>") || !buf_str(&items, escbuf) ||
			    !buf_str(&items, "</p>"))
				goto fail;
		}
		if (sum[0]) {
			esc(sum, escbuf, sizeof(escbuf));
			if (!buf_str(&items, "<p>") || !buf_str(&items, escbuf) ||
			    !buf_str(&items, "</p>"))
				goto fail;
		}
		count++;
		p = close + (isEntry ? 7 : 6);
		if (*p == '>')
			p++;
		left = (size_t)(data + len - p);
	}

	snprintf(tmp, sizeof(tmp), "<p>%d item%s</p>", count, count == 1 ? "" : "s");
	if (!buf_str(&head, tmp))
		goto fail;
	if (count == 0 && !buf_str(&head, "<p>This feed has no items.</p>"))
		goto fail;
	if (items.p && !buf_add(&head, items.p, items.len))
		goto fail;

	free(items.p);
	free(data);
	return head.p;

fail:
	free(items.p);
	free(head.p);
	free(data);
	return NULL;
}
