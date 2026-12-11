/*
 * reader.c - the main article of a page, without the menus.
 *
 * The page is read once from the card, tag by tag, in a small window, so a
 * 12 MB page needs no 12 MB block of memory. The scan counts the text bytes
 * of the page and of each part that looks like the text container:
 *
 *   <main>, role="main"          the strongest sign
 *   <article>                    strong, but a feed holds many of them
 *   id / class with a known name strong or weak (see tag_kind)
 *
 * The largest part wins. A page without such a part gives 0, and the app
 * then shows the whole page.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "reader.h"

#define RD_BUF       (128 * 1024) /* read window */
#define RD_TAG_MAX   4096         /* longer tags are not containers */
#define RD_STACK     10           /* nested containers we can follow */
#define RD_FOUND     48           /* closed containers we remember */
#define RD_NAME_LEN  12
#define RD_MIN_TEXT  200          /* less text is no article */

/* Kinds, strongest first. */
enum {
	RD_NONE = 0,
	RD_WEAK,    /* id or class "content", "main", ... */
	RD_STRONG,  /* id or class "mw-content-text", "post-content", ... */
	RD_ARTICLE, /* <article> */
	RD_MAIN     /* <main> or role="main" */
};

typedef struct {
	int kind;
	char name[RD_NAME_LEN];
	int depth;   /* open tags with this same name */
	size_t start;/* file offset of the first byte inside the tag */
	size_t text; /* text bytes inside */
} Open;

typedef struct {
	int kind;
	size_t start;
	size_t end;
	size_t text;
} Found;

typedef struct {
	FILE *f;
	char *buf;
	size_t pos;   /* file offset of buf[0] */
	size_t len;   /* bytes in buf */
	int eof;
	Open open[RD_STACK];
	int nOpen;
	Found found[RD_FOUND];
	int nFound;
	int raw;             /* inside a script or a style: no text, no tags */
	char rawName[RD_NAME_LEN];
	size_t textAll;
} Scan;

static int name_is(const char *a, const char *b)
{
	return strcmp(a, b) == 0;
}

static int is_raw(const char *name)
{
	return name_is(name, "script") || name_is(name, "style") ||
	       name_is(name, "template") || name_is(name, "svg");
}

static int is_void(const char *name)
{
	static const char *voids[] = {
		"br", "img", "hr", "input", "meta", "link", "source", "area",
		"base", "col", "embed", "param", "track", "wbr", NULL
	};
	int i;

	for (i = 0; voids[i]; i++) {
		if (name_is(name, voids[i]))
			return 1;
	}
	return 0;
}

/* The value of key="..." in a tag that is already in lower case with
 * quotes kept. Returns 1 when the key is there. */
static int attr_value(const char *tag, const char *key, char *out, size_t cap)
{
	size_t klen = strlen(key);
	const char *p = tag;

	while ((p = strstr(p, key)) != NULL) {
		const char *v;
		size_t n = 0;
		char quote = 0;

		/* the key must start a name, not sit inside another */
		if (p != tag && (isalnum((unsigned char)p[-1]) || p[-1] == '-' ||
				 p[-1] == '_')) {
			p += klen;
			continue;
		}
		v = p + klen;
		while (*v == ' ' || *v == '\t' || *v == '\n' || *v == '\r')
			v++;
		if (*v != '=') {
			p += klen;
			continue;
		}
		v++;
		while (*v == ' ' || *v == '\t' || *v == '\n' || *v == '\r')
			v++;
		if (*v == '"' || *v == '\'') {
			quote = *v++;
		}
		while (*v && n + 1 < cap) {
			if (quote && *v == quote)
				break;
			if (!quote && (*v == ' ' || *v == '>' || *v == '\t' ||
				       *v == '\n' || *v == '\r'))
				break;
			out[n++] = *v++;
		}
		out[n] = 0;
		return 1;
	}
	return 0;
}

/* A whole word in a list of words that spaces separate. */
static int has_word(const char *list, const char *word)
{
	size_t wl = strlen(word);
	const char *p = list;

	while (*p) {
		size_t n;

		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' ||
		       *p == '|')
			p++;
		n = strcspn(p, " \t\n\r|");
		if (n == wl && strncmp(p, word, wl) == 0)
			return 1;
		p += n;
	}
	return 0;
}

static int has_part(const char *list, const char *part)
{
	return strstr(list, part) != NULL;
}

/* What sort of container this tag opens. tag and name are lower case. */
static int tag_kind(const char *tag, const char *name)
{
	static const char *strong_parts[] = {
		"mw-content-text", "articlebody", "article-body", "article_body",
		"article-content", "article__body", "article-text",
		"post-content", "postcontent", "entry-content", "entrycontent",
		"story-body", "storybody", "story-text", "storytext",
		"main-content", "maincontent", "content-body", "contentbody",
		NULL
	};
	static const char *weak_words[] = {
		"content", "main", "article", "story", "post", "body", "entry",
		"text", NULL
	};
	char id[256];
	char cls[768];
	char role[64];
	char prop[128];
	int i;

	if (name_is(name, "main"))
		return RD_MAIN;
	if (name_is(name, "article"))
		return RD_ARTICLE;

	if (attr_value(tag, "role", role, sizeof(role)) && role[0] &&
	    strncmp(role, "main", 4) == 0)
		return RD_MAIN;
	if (attr_value(tag, "itemprop", prop, sizeof(prop)) &&
	    has_part(prop, "articlebody"))
		return RD_STRONG;

	id[0] = 0;
	cls[0] = 0;
	attr_value(tag, "id", id, sizeof(id));
	attr_value(tag, "class", cls, sizeof(cls));

	if (id[0]) {
		for (i = 0; strong_parts[i]; i++) {
			if (has_part(id, strong_parts[i]))
				return RD_STRONG;
		}
		for (i = 0; weak_words[i]; i++) {
			if (has_word(id, weak_words[i]))
				return RD_WEAK;
		}
	}
	if (cls[0]) {
		for (i = 0; strong_parts[i]; i++) {
			if (has_part(cls, strong_parts[i]))
				return RD_STRONG;
		}
		for (i = 0; weak_words[i]; i++) {
			if (has_word(cls, weak_words[i]))
				return RD_WEAK;
		}
	}
	return RD_NONE;
}

static void found_add(Scan *s, int kind, size_t start, size_t end, size_t text)
{
	int i;

	if (end <= start)
		return;
	if (s->nFound == RD_FOUND) {
		/* keep the big ones: replace the smallest */
		int small = 0;

		for (i = 1; i < s->nFound; i++) {
			if (s->found[i].text < s->found[small].text)
				small = i;
		}
		if (s->found[small].text >= text)
			return;
		s->found[small].kind = kind;
		s->found[small].start = start;
		s->found[small].end = end;
		s->found[small].text = text;
		return;
	}
	s->found[s->nFound].kind = kind;
	s->found[s->nFound].start = start;
	s->found[s->nFound].end = end;
	s->found[s->nFound].text = text;
	s->nFound++;
}

/* Text between tags goes to the page and to every open container. */
static void add_text(Scan *s, size_t n)
{
	int i;

	if (!n || s->raw)
		return;
	s->textAll += n;
	for (i = 0; i < s->nOpen; i++)
		s->open[i].text += n;
}

/* Re-read the file, keeping the last keep bytes of the window. */
static void refill(Scan *s, size_t keep)
{
	size_t got;

	if (keep > s->len)
		keep = s->len;
	if (keep) {
		memmove(s->buf, s->buf + s->len - keep, keep);
		s->pos += s->len - keep;
		s->len = keep;
	} else {
		s->pos += s->len;
		s->len = 0;
	}
	if (s->eof)
		return;
	got = fread(s->buf + s->len, 1, RD_BUF, s->f);
	if (got == 0) {
		s->eof = 1;
		return;
	}
	s->len += got;
}

static void handle_tag(Scan *s, const char *t, size_t n, size_t absPos)
{
	char name[RD_NAME_LEN];
	char tagbuf[RD_TAG_MAX + 1];
	size_t nl = 0;
	size_t k;
	int closing;
	int selfClose = 0;
	int kind;

	if (n < 3 || t[1] == '!' || t[1] == '?')
		return; /* comment, doctype, xml declaration */
	closing = (t[1] == '/');
	k = closing ? 2 : 1;
	while (k < n && nl + 1 < RD_NAME_LEN &&
	       (isalnum((unsigned char)t[k]) || t[k] == '-' || t[k] == ':'))
		name[nl++] = (char)tolower((unsigned char)t[k++]);
	name[nl] = 0;
	if (!nl || isdigit((unsigned char)name[0]))
		return;
	for (k = n; k > 1; k--) {
		if (t[k - 1] == '>') {
			size_t b = k - 2;

			while (b > 1 && isspace((unsigned char)t[b]))
				b--;
			selfClose = (t[b] == '/');
			break;
		}
	}

	/* A script holds code and strings, not page text: no tags, no text. */
	if (s->raw) {
		if (closing && name_is(name, s->rawName))
			s->raw = 0;
		return;
	}
	if (!closing && is_raw(name)) {
		/* <svg ... /> holds nothing: no skip to enter */
		if (!selfClose) {
			s->raw = 1;
			snprintf(s->rawName, sizeof(s->rawName), "%s", name);
		}
		return;
	}

	/* Close or count the frames that carry this tag name. */
	for (k = s->nOpen; k-- > 0;) {
		if (!name_is(s->open[k].name, name))
			continue;
		if (closing) {
			if (--s->open[k].depth == 0) {
				found_add(s, s->open[k].kind, s->open[k].start, absPos,
					  s->open[k].text);
				s->nOpen = (int)k; /* this frame and the ones above it end */
			}
		} else if (!selfClose && !is_void(name)) {
			s->open[k].depth++;
		}
	}

	if (closing || selfClose || is_void(name) || s->nOpen >= RD_STACK)
		return;

	/* The tag text sits in the read window and is not a C string. */
	{
		size_t tl = n < RD_TAG_MAX ? n : RD_TAG_MAX;
		size_t ti;

		for (ti = 0; ti < tl; ti++)
			tagbuf[ti] = (char)tolower((unsigned char)t[ti]);
		tagbuf[tl] = 0;
	}
	kind = tag_kind(tagbuf, name);
	if (!kind)
		return;
	s->open[s->nOpen].kind = kind;
	snprintf(s->open[s->nOpen].name, sizeof(s->open[s->nOpen].name), "%s", name);
	s->open[s->nOpen].depth = 1;
	s->open[s->nOpen].start = absPos + n;
	s->open[s->nOpen].text = 0;
	s->nOpen++;
}

/* The end of the tag that starts at from, or 0 when the window ends inside
 * the tag. A '>' inside a quoted value does not end the tag. */
static size_t tag_end_at(const char *buf, size_t len, size_t from)
{
	size_t i;
	char quote = 0;

	for (i = from; i < len; i++) {
		char ch = buf[i];

		if (quote) {
			if (ch == quote)
				quote = 0;
		} else if (ch == '"' || ch == '\'') {
			quote = ch;
		} else if (ch == '>') {
			return i + 1;
		}
	}
	return 0;
}

/* The tag at t starts a new text run: count the text before it. */
static void scan_file(Scan *s)
{
	size_t i = 0;        /* next byte to look at in buf */
	size_t textFrom = 0; /* where the current text run starts in buf */

	for (;;) {
		char *lt = (i < s->len) ? (char *)memchr(s->buf + i, '<', s->len - i)
				       : NULL;

		if (lt) {
			size_t ts = (size_t)(lt - s->buf);
			size_t te;

			if (ts > textFrom)
				add_text(s, ts - textFrom);
			te = tag_end_at(s->buf, s->len, ts);
			if (!te) {
				if (s->eof)
					break;
				if (s->len - ts > RD_TAG_MAX) {
					/* no end in sight: it is text, not a tag */
					add_text(s, s->len - ts);
					refill(s, 0);
					i = textFrom = 0;
					continue;
				}
				refill(s, s->len - ts);
				i = textFrom = 0;
				continue;
			}
			handle_tag(s, s->buf + ts, te - ts, s->pos + ts);
			i = te;
			textFrom = te;
			continue;
		}

		/* no '<' in the window */
		if (!s->eof) {
			add_text(s, s->len - textFrom);
			refill(s, 0);
			i = textFrom = 0;
			continue;
		}
		add_text(s, s->len - textFrom);
		break;
	}
}

int reader_find_main(const char *path, ReaderRange *out)
{
	Scan s;
	size_t fileSize;
	const Found *best = NULL;
	int i;
	int articleCount = 0;
	int ok = 0;

	if (!path || !out)
		return 0;
	memset(&s, 0, sizeof(s));
	/* A kept part of a tag stays while the next window is read: the
	 * buffer holds both. */
	s.buf = (char *)malloc(RD_BUF + RD_TAG_MAX + 1);
	if (!s.buf)
		return 0;
	s.f = fopen(path, "rb");
	if (!s.f) {
		free(s.buf);
		return 0;
	}
	if (fseek(s.f, 0, SEEK_END) != 0) {
		fclose(s.f);
		free(s.buf);
		return 0;
	}
	fileSize = (size_t)ftell(s.f);
	rewind(s.f);

	scan_file(&s);

	/* the file may end inside a tag or inside a container */
	{
		size_t end = s.pos + s.len;

		for (i = 0; i < s.nOpen; i++) {
			if (end > s.open[i].start)
				found_add(&s, s.open[i].kind, s.open[i].start, end,
					  s.open[i].text);
		}
	}

	for (i = 0; i < s.nFound; i++) {
		if (s.found[i].kind == RD_ARTICLE && s.found[i].text >= RD_MIN_TEXT)
			articleCount++;
	}

	/* 1. <main> or role="main" */
	for (i = 0; i < s.nFound; i++) {
		const Found *c = &s.found[i];

		if (c->kind != RD_MAIN || c->text < RD_MIN_TEXT)
			continue;
		/* a stub "Loading ..." main is not the text */
		if (c->text * 8 < s.textAll)
			continue;
		if (!best || c->text > best->text)
			best = c;
	}

	/* 2. <article>, but only when the page is not a feed of them */
	if (!best && articleCount >= 1 && articleCount <= 2) {
		for (i = 0; i < s.nFound; i++) {
			const Found *c = &s.found[i];

			if (c->kind != RD_ARTICLE || c->text < RD_MIN_TEXT)
				continue;
			if (!best || c->text > best->text)
				best = c;
		}
		if (best && best->text * 8 < s.textAll)
			best = NULL; /* a teaser, not the text */
	}

	/* 3. a known id or class: it must hold a good part of the page */
	if (!best) {
		for (i = 0; i < s.nFound; i++) {
			const Found *c = &s.found[i];

			if (c->kind != RD_STRONG || c->text < RD_MIN_TEXT)
				continue;
			if (c->text * 6 < s.textAll)
				continue;
			if (!best || c->text > best->text)
				best = c;
		}
	}
	if (!best) {
		for (i = 0; i < s.nFound; i++) {
			const Found *c = &s.found[i];

			if (c->kind != RD_WEAK || c->text < RD_MIN_TEXT)
				continue;
			if (c->text * 5 < s.textAll)
				continue;
			if (!best || c->text > best->text)
				best = c;
		}
	}

	if (best && best->end > best->start && best->end <= fileSize) {
		out->start = best->start;
		out->end = best->end;
		out->textAll = s.textAll;
		out->textMain = best->text;
		ok = 1;
	}

	fclose(s.f);
	free(s.buf);
	return ok;
}
