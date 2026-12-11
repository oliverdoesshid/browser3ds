/*
 * md.c - Markdown to HTML, for the cloud reader.
 *
 * r.jina.ai answers with Markdown. This file turns the parts that a reader
 * needs into the HTML that html.c already understands: headings, lists,
 * links, pictures, code, quotes and tables. It is not a full Markdown
 * engine and it does not try to be one.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "md.h"

/* The biggest answer this converter reads. The cloud text is small. */
#define MD_MAX_IN ((size_t)8 * 1024 * 1024)
/* A scratch buffer above this size goes back to the heap after the answer:
 * one giant page must not hold RAM for the rest of the run. */
#define MD_KEEP ((size_t)2 * 1024 * 1024)
/* The text page title is short; a longer Title: line is cut. */
#define MD_TITLE_MAX 200

/* The buffers of the last answer, filled again by the next one. */
static char *sOutP;
static size_t sOutCap;
static char *sParaP;
static size_t sParaCap;
static char *sInP;
static size_t sInCap;
static int sKeepImages = 0;

typedef struct {
	char *p;
	size_t len;
	size_t cap;
	int bad;
} Buf;

static void buf_need(Buf *b, size_t extra)
{
	size_t nc;
	char *np;

	if (b->bad)
		return;
	if (b->len + extra + 1 <= b->cap)
		return;
	nc = b->cap ? b->cap : 4096;
	while (nc < b->len + extra + 1)
		nc *= 2;
	np = (char *)realloc(b->p, nc);
	if (!np) {
		b->bad = 1;
		return;
	}
	b->p = np;
	b->cap = nc;
}

static void bput(Buf *b, const char *s, size_t n)
{
	buf_need(b, n);
	if (b->bad)
		return;
	memcpy(b->p + b->len, s, n);
	b->len += n;
	b->p[b->len] = 0;
}

static void bstr(Buf *b, const char *s)
{
	bput(b, s, strlen(s));
}

static void bch(Buf *b, char c)
{
	bput(b, &c, 1);
}

static void breset(Buf *b)
{
	b->len = 0;
	if (b->p)
		b->p[0] = 0;
}

/* Text for the page: &, < and > must not open a tag. */
static void esc(Buf *b, const char *s, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (s[i] == '&')
			bstr(b, "&amp;");
		else if (s[i] == '<')
			bstr(b, "&lt;");
		else if (s[i] == '>')
			bstr(b, "&gt;");
		else
			bch(b, s[i]);
	}
}

/* Text for an attribute value: the quote ends the value. */
static void esc_attr(Buf *b, const char *s, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (s[i] == '&')
			bstr(b, "&amp;");
		else if (s[i] == '<')
			bstr(b, "&lt;");
		else if (s[i] == '>')
			bstr(b, "&gt;");
		else if (s[i] == '"')
			bstr(b, "&quot;");
		else
			bch(b, s[i]);
	}
}

/* A link or a picture target that the browser can use: http(s) or a
 * relative address. blob:, data:, mailto: and javascript: are dropped. */
static int url_ok(const char *u, size_t n)
{
	size_t i;

	if (n == 0)
		return 0;
	if (n >= 7 && strncasecmp(u, "http://", 7) == 0)
		return 1;
	if (n >= 8 && strncasecmp(u, "https://", 8) == 0)
		return 1;
	for (i = 0; i < n; i++) {
		if (u[i] == ':')
			return 0; /* a scheme this browser can not use */
		if (u[i] == '/' || u[i] == '?' || u[i] == '#')
			break;
	}
	return 1;
}

static void inline_md(Buf *o, const char *s, size_t n);

/* [text](url "title") - the title is dropped. */
static void out_link(Buf *o, const char *text, size_t tn,
		     const char *url, size_t un)
{
	size_t i;

	while (tn > 0 && (text[0] == ' ' || text[0] == '\t')) {
		text++;
		tn--;
	}
	while (tn > 0 && (text[tn - 1] == ' ' || text[tn - 1] == '\t'))
		tn--;
	for (i = 0; i < un; i++) {
		if (url[i] == ' ' || url[i] == '\t')
			break;
	}
	un = i;
	if (!url_ok(url, un) || tn == 0)
		return; /* an empty link says nothing on the page */
	bstr(o, "<a href=\"");
	esc_attr(o, url, un);
	bstr(o, "\">");
	inline_md(o, text, tn);
	bstr(o, "</a>");
}

static void out_image(Buf *o, const char *alt, size_t an,
		      const char *url, size_t un)
{
	size_t i;

	for (i = 0; i < un; i++) {
		if (url[i] == ' ' || url[i] == '\t')
			break;
	}
	un = i;
	if (!url_ok(url, un))
		return;
	bstr(o, "<img src=\"");
	esc_attr(o, url, un);
	if (an > 0) {
		bstr(o, "\" alt=\"");
		esc_attr(o, alt, an);
	}
	bstr(o, "\">");
}

/* The index of the ] that closes the [ at open, or 0. */
static int close_bracket(const char *s, size_t n, size_t open, size_t *at)
{
	size_t i;
	int depth = 0;

	for (i = open; i < n && i < open + 400; i++) {
		if (s[i] == '[')
			depth++;
		else if (s[i] == ']') {
			depth--;
			if (depth == 0) {
				*at = i;
				return 1;
			}
		}
	}
	return 0;
}

static int close_paren(const char *s, size_t n, size_t open, size_t *at)
{
	size_t i;
	int depth = 1;

	for (i = open + 1; i < n; i++) {
		if (s[i] == '(')
			depth++;
		else if (s[i] == ')') {
			depth--;
			if (depth == 0) {
				*at = i;
				return 1;
			}
		}
	}
	return 0;
}

void md_set_images(int on)
{
	sKeepImages = on ? 1 : 0;
}

void md_free(void)
{
	free(sOutP);
	free(sParaP);
	free(sInP);
	sOutP = NULL;
	sOutCap = 0;
	sParaP = NULL;
	sParaCap = 0;
	sInP = NULL;
	sInCap = 0;
}

static void inline_md(Buf *o, const char *s, size_t n)
{
	size_t i = 0;

	while (i < n) {
		char c = s[i];

		if (c == '\\' && i + 1 < n) {
			esc(o, s + i + 1, 1);
			i += 2;
			continue;
		}
		if (c == '!' && i + 1 < n && s[i + 1] == '[') {
			size_t te, uc;

			if (close_bracket(s, n, i + 1, &te) &&
			    te + 1 < n && s[te + 1] == '(' &&
			    close_paren(s, n, te + 1, &uc)) {
				if (!sKeepImages) {
					/* text mode: the words, not the pictures */
					i = uc + 1;
					continue;
				}
				out_image(o, s + i + 2, te - (i + 2),
					  s + te + 2, uc - (te + 2));
				i = uc + 1;
				continue;
			}
		}
		if (c == '[') {
			size_t te, uc;

			if (close_bracket(s, n, i, &te) &&
			    te + 1 < n && s[te + 1] == '(' &&
			    close_paren(s, n, te + 1, &uc)) {
				out_link(o, s + i + 1, te - (i + 1),
					 s + te + 2, uc - (te + 2));
				i = uc + 1;
				continue;
			}
		}
		if (c == '<') {
			size_t j = i + 1;

			while (j < n && j < i + 512 && s[j] != '>' &&
			       s[j] != ' ' && s[j] != '<')
				j++;
			if (j < n && s[j] == '>' &&
			    (j - i - 1) >= 7 &&
			    strncasecmp(s + i + 1, "http", 4) == 0 &&
			    url_ok(s + i + 1, j - i - 1)) {
				bstr(o, "<a href=\"");
				esc_attr(o, s + i + 1, j - i - 1);
				bstr(o, "\">");
				esc(o, s + i + 1, j - i - 1);
				bstr(o, "</a>");
				i = j + 1;
				continue;
			}
		}
		if ((c == '*' && i + 1 < n && s[i + 1] == '*') ||
		    (c == '_' && i + 1 < n && s[i + 1] == '_')) {
			size_t j = i + 2;

			while (j + 1 < n && !(s[j] == c && s[j + 1] == c))
				j++;
			if (j + 1 < n) {
				bstr(o, "<b>");
				inline_md(o, s + i + 2, j - (i + 2));
				bstr(o, "</b>");
				i = j + 2;
				continue;
			}
		}
		if (c == '`') {
			size_t j = i + 1;

			while (j < n && s[j] != '`')
				j++;
			if (j < n) {
				bstr(o, "<code>");
				esc(o, s + i + 1, j - (i + 1));
				bstr(o, "</code>");
				i = j + 1;
				continue;
			}
		}
		if (c == '*' || c == '_') {
			size_t j = i + 1;

			while (j < n && (s[j] != c || (j + 1 < n && s[j + 1] == c)))
				j++;
			if (j < n && j > i + 1) {
				bstr(o, "<i>");
				inline_md(o, s + i + 1, j - (i + 1));
				bstr(o, "</i>");
				i = j + 1;
				continue;
			}
		}
		esc(o, s + i, 1);
		i++;
	}
}

/* ------------------------------------------------------------------ */
/* blocks                                                              */
/* ------------------------------------------------------------------ */

static size_t line_end(const char *s, size_t len, size_t i)
{
	while (i < len && s[i] != '\n')
		i++;
	return i;
}

static int blank_line(const char *s, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (s[i] != ' ' && s[i] != '\t' && s[i] != '\r')
			return 0;
	}
	return 1;
}

/* "---", "***", "___" and the spaced forms: a rule. */
static int is_rule(const char *s, size_t n)
{
	size_t i, count = 0;
	char mark = 0;

	for (i = 0; i < n; i++) {
		if (s[i] == ' ' || s[i] == '\t' || s[i] == '\r')
			continue;
		if (!mark)
			mark = s[i];
		if (s[i] != mark)
			return 0;
		if (mark != '-' && mark != '*' && mark != '_')
			return 0;
		count++;
	}
	return count >= 3;
}

static int is_fence(const char *s, size_t n)
{
	size_t i = 0;

	while (i < n && i < 4 && s[i] == ' ')
		i++;
	return (n - i) >= 3 &&
	       ((s[i] == '`' && s[i + 1] == '`' && s[i + 2] == '`') ||
		(s[i] == '~' && s[i + 1] == '~' && s[i + 2] == '~'));
}

/* A table row: the cells go on one line, so a narrow screen can read them. */
static void out_table_row(Buf *o, const char *l, size_t n)
{
	size_t i = 0, start;
	int cells = 0;

	bstr(o, "<p>");
	while (i < n) {
		size_t e;

		while (i < n && (l[i] == ' ' || l[i] == '|'))
			i++;
		start = i;
		e = i;
		while (e < n && l[e] != '|')
			e++;
		i = e;
		while (start < e && (l[start] == ' ' || l[start] == '\t'))
			start++;
		while (e > start && (l[e - 1] == ' ' || l[e - 1] == '\t' ||
				     l[e - 1] == '\r'))
			e--;
		if (e == start)
			continue;
		if (cells++ > 0)
			bstr(o, " - ");
		inline_md(o, l + start, e - start);
	}
	bstr(o, "</p>\n");
}

static int table_rule_row(const char *l, size_t n)
{
	size_t i;
	int dashes = 0;

	for (i = 0; i < n; i++) {
		if (l[i] == '-' || l[i] == ':')
			dashes++;
		else if (l[i] != '|' && l[i] != ' ' && l[i] != '\t' &&
			 l[i] != '\r')
			return 0;
	}
	return dashes > 0;
}

/* One paragraph from the text lines that came together. An empty result
 * (only an empty link, say) leaves no blank line on the page. */
static void flush_para(Buf *o, Buf *para)
{
	size_t start;

	if (!para->len)
		return;
	start = o->len;
	bstr(o, "<p>");
	inline_md(o, para->p, para->len);
	if (o->len == start + 3) {
		o->len = start;
		o->p[start] = 0;
	} else {
		bstr(o, "</p>\n");
	}
	breset(para);
}

static int starts(const char *s, size_t n, const char *what)
{
	size_t m = strlen(what);

	return n >= m && strncasecmp(s, what, m) == 0;
}

static char *convert(const char *md, size_t len, size_t *outLen)
{
	Buf o;
	Buf para;
	char title[MD_TITLE_MAX + 1];
	size_t i = 0;
	int in_fence = 0;
	int list = 0; /* 0 none, 1 ul, 2 ol */

	memset(&o, 0, sizeof(o));
	memset(&para, 0, sizeof(para));
	/* the last answer's buffers come back for this one */
	if (sOutCap > MD_KEEP) {
		free(sOutP);
		sOutP = NULL;
		sOutCap = 0;
	}
	if (sParaCap > MD_KEEP) {
		free(sParaP);
		sParaP = NULL;
		sParaCap = 0;
	}
	o.p = sOutP;
	o.cap = sOutCap;
	if (o.p)
		o.p[0] = 0;
	para.p = sParaP;
	para.cap = sParaCap;
	if (para.p)
		para.p[0] = 0;
	title[0] = 0;

	/* The reader sends a few header lines first. */
	while (i < len) {
		size_t e = line_end(md, len, i);
		size_t ln = e - i;

		while (ln > 0 && md[i + ln - 1] == '\r')
			ln--;
		if (starts(md + i, ln, "Title:")) {
			size_t t = 6;
			size_t tl;

			while (t < ln && (md[i + t] == ' ' || md[i + t] == '\t'))
				t++;
			tl = ln - t;
			if (tl > MD_TITLE_MAX)
				tl = MD_TITLE_MAX;
			memcpy(title, md + i + t, tl);
			title[tl] = 0;
		} else if (starts(md + i, ln, "URL Source:") ||
			   starts(md + i, ln, "Final URL:") ||
			   starts(md + i, ln, "Published Time:") ||
			   starts(md + i, ln, "Markdown Content:") ||
			   starts(md + i, ln, "Warning:") ||
			   blank_line(md + i, ln)) {
			/* skip */
		} else {
			break;
		}
		i = e + 1;
	}

	bstr(&o, "<html><head><title>");
	if (title[0])
		esc(&o, title, strlen(title));
	else
		bstr(&o, "Cloud text");
	bstr(&o, "</title></head><body>\n");

	while (i < len) {
		size_t e = line_end(md, len, i);
		size_t ln = e - i;
		const char *l = md + i;
		size_t k = 0;

		while (ln > 0 && l[ln - 1] == '\r')
			ln--;

		if (in_fence) {
			if (is_fence(l, ln)) {
				bstr(&o, "</pre>\n");
				in_fence = 0;
			} else {
				esc(&o, l, ln);
				bch(&o, '\n');
			}
			i = e + 1;
			continue;
		}
		if (blank_line(l, ln)) {
			flush_para(&o, &para);
			if (list) {
				bstr(&o, list == 1 ? "</ul>\n" : "</ol>\n");
				list = 0;
			}
			i = e + 1;
			continue;
		}
		if (is_fence(l, ln)) {
			flush_para(&o, &para);
			if (list) {
				bstr(&o, list == 1 ? "</ul>\n" : "</ol>\n");
				list = 0;
			}
			bstr(&o, "<pre>");
			in_fence = 1;
			i = e + 1;
			continue;
		}
		if (is_rule(l, ln)) {
			flush_para(&o, &para);
			if (list && para.len == 0) {
				bstr(&o, list == 1 ? "</ul>\n" : "</ol>\n");
				list = 0;
			}
			bstr(&o, "<hr>\n");
			i = e + 1;
			continue;
		}
		/* heading */
		while (k < ln && k < 6 && l[k] == '#')
			k++;
		if (k > 0 && k < ln && (l[k] == ' ' || l[k] == '\t')) {
			size_t t = k;

			flush_para(&o, &para);
			if (list) {
				bstr(&o, list == 1 ? "</ul>\n" : "</ol>\n");
				list = 0;
			}
			while (t < ln && (l[t] == ' ' || l[t] == '\t'))
				t++;
			if (k == 1)
				bstr(&o, "<h2>");
			else if (k == 2)
				bstr(&o, "<h3>");
			else
				bstr(&o, "<h4>");
			inline_md(&o, l + t, ln - t);
			bstr(&o, k == 1 ? "</h2>\n" : (k == 2 ? "</h3>\n" : "</h4>\n"));
			i = e + 1;
			continue;
		}
		/* quote */
		if (l[0] == '>') {
			size_t t = 1;

			flush_para(&o, &para);
			if (list) {
				bstr(&o, list == 1 ? "</ul>\n" : "</ol>\n");
				list = 0;
			}
			while (t < ln && (l[t] == ' ' || l[t] == '\t'))
				t++;
			bstr(&o, "<blockquote>");
			inline_md(&o, l + t, ln - t);
			bstr(&o, "</blockquote>\n");
			i = e + 1;
			continue;
		}
		/* a link definition line: [id]: url */
		if (l[0] == '[') {
			size_t j = 1;

			while (j < ln && l[j] != ']' && l[j] != ' ')
				j++;
			if (j + 1 < ln && l[j] == ']' && l[j + 1] == ':') {
				i = e + 1;
				continue;
			}
		}
		/* list item */
		{
			size_t t = 0;
			int kind = 0;
			size_t s0 = 0;

			while (s0 < ln && s0 < 3 && l[s0] == ' ')
				s0++;
			/* "- ", "* ", "+ ": a bullet */
			if (s0 + 1 < ln &&
			    (l[s0] == '-' || l[s0] == '*' || l[s0] == '+') &&
			    (l[s0 + 1] == ' ' || l[s0 + 1] == '\t')) {
				kind = 1;
				t = s0 + 1;
			}
			if (!kind) {
				/* "1. ", "1) ": a numbered item */
				t = s0;
				while (t < ln && t < s0 + 6 && l[t] >= '0' && l[t] <= '9')
					t++;
				if (t > s0 && t + 1 < ln &&
				    (l[t] == '.' || l[t] == ')') &&
				    (l[t + 1] == ' ' || l[t + 1] == '\t')) {
					kind = 2;
					t++;
				}
			}
			if (kind) {
				size_t s = t;

				flush_para(&o, &para);
				if (list != kind) {
					if (list)
						bstr(&o, list == 1 ? "</ul>\n" : "</ol>\n");
					bstr(&o, kind == 1 ? "<ul>\n" : "<ol>\n");
					list = kind;
				}
				while (s < ln && (l[s] == ' ' || l[s] == '\t'))
					s++;
				{
					size_t before = o.len;

					bstr(&o, "<li>");
					inline_md(&o, l + s, ln - s);
					if (o.len > before + 4) {
						bstr(&o, "</li>\n");
					} else {
						/* only an empty link: no bullet */
						o.len = before;
						o.p[before] = 0;
					}
				}
				i = e + 1;
				continue;
			}
		}
		/* table row */
		if (l[0] == '|' || (ln > 0 && l[0] == ' ' && l[1] == '|')) {
			size_t skip = l[0] == '|' ? 0 : 1;

			flush_para(&o, &para);
			if (list) {
				bstr(&o, list == 1 ? "</ul>\n" : "</ol>\n");
				list = 0;
			}
			if (!table_rule_row(l, ln))
				out_table_row(&o, l + skip, ln - skip);
			i = e + 1;
			continue;
		}
		/* plain text: lines join into one paragraph */
		if (list) {
			bstr(&o, list == 1 ? "</ul>\n" : "</ol>\n");
			list = 0;
		}
		{
			size_t t = 0;

			while (t < ln && (l[t] == ' ' || l[t] == '\t'))
				t++;
			if (para.len)
				bch(&para, ' ');
			bput(&para, l + t, ln - t);
		}
		i = e + 1;
	}
	flush_para(&o, &para);
	if (list)
		bstr(&o, list == 1 ? "</ul>\n" : "</ol>\n");
	if (in_fence)
		bstr(&o, "</pre>\n");
	bstr(&o, "</body></html>\n");
	sParaP = para.p;
	sParaCap = para.cap;

	if (o.bad) {
		free(o.p);
		sOutP = NULL;
		sOutCap = 0;
		return NULL;
	}
	if (!o.p) {
		o.p = (char *)malloc(1);
		if (!o.p)
			return NULL;
		o.p[0] = 0;
		o.cap = 1;
	}
	sOutP = o.p;
	sOutCap = o.cap;
	*outLen = o.len;
	return o.p;
}

char *md_to_html(const char *md, size_t len, size_t *outLen)
{
	size_t i;

	if (!md || len == 0)
		return NULL;
	/* An error answer from the reader: JSON, or a warning line. */
	for (i = 0; i < len && i < 64; i++) {
		if (md[i] != ' ' && md[i] != '\n' && md[i] != '\r') {
			if (md[i] == '{')
				return NULL;
			break;
		}
	}
	if (len > 40) {
		size_t scan = len < 4096 ? len : 4096;
		size_t j;

		for (j = 0; j + 34 <= scan; j++) {
			if (memcmp(md + j, "Warning: Target URL returned error", 34) == 0)
				return NULL;
			if (j + 43 <= scan &&
			    memcmp(md + j, "Warning: This page maybe requiring CAPTCHA", 43) == 0)
				return NULL;
		}
	}
	return convert(md, len, outLen);
}

int md_to_html_file(const char *inPath, const char *outPath)
{
	FILE *f;
	char *in;
	long size;
	size_t outLen = 0;
	char *html;
	int rc = 0;

	f = fopen(inPath, "rb");
	if (!f)
		return -1;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return -1;
	}
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (size <= 0 || (size_t)size > MD_MAX_IN) {
		fclose(f);
		return -1;
	}
	{
		size_t need = (size_t)size + 1;
		int temp = 0;

		/* one input buffer for every answer: it grows only when a
		 * page needs more room, and a huge one goes back to the heap */
		if (need <= MD_KEEP) {
			if (sInCap < need) {
				char *np = (char *)realloc(sInP, need);

				if (!np) {
					fclose(f);
					return -1;
				}
				sInP = np;
				sInCap = need;
			}
			in = sInP;
		} else {
			in = (char *)malloc(need);
			temp = 1;
			if (!in) {
				fclose(f);
				return -1;
			}
		}
		if (fread(in, 1, (size_t)size, f) != (size_t)size) {
			if (temp)
				free(in);
			fclose(f);
			return -1;
		}
		fclose(f);
		in[size] = 0;
		html = md_to_html(in, (size_t)size, &outLen);
		if (temp)
			free(in);
	}
	if (!html)
		return 2;

	f = fopen(outPath, "wb");
	if (!f)
		return -1;
	if (fwrite(html, 1, outLen, f) != outLen)
		rc = -1;
	fclose(f);
	if (rc != 0)
		remove(outPath);
	return rc;
}
