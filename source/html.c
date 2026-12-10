/*
 * html.c - HTML to text and line layout.
 *
 * Pipeline:
 *   1. strip_html() turns a document into plain text plus a link table.
 *      Each link stores the byte range of its own text.
 *   2. layout_doc() walks that text once and builds screen lines, recording
 *      the pixel box of every link on the way.
 *
 * Text decoding lives in text.c, URL rules in url.c. This file only does
 * HTML and layout, so it stays testable on a PC.
 */
#include "html.h"

#include "block.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "text.h"
#include "url.h"


#define LINE_CAP     512
#define NON_ASCII_W  11.0f

static float sCharW[128];
static float sMaxW = 378.0f;
static int sBlockMode = 0;

void html_set_block(int mode)
{
	if (mode >= 0 && mode <= 2)
		sBlockMode = mode;
}

/* ------------------------------------------------------------------ */
/* metrics                                                             */
/* ------------------------------------------------------------------ */

void html_set_metrics(float maxWidth)
{
	if (maxWidth > 20.0f)
		sMaxW = maxWidth;
}

void html_set_char_width(unsigned char ch, float width)
{
	if (ch < 128 && width > 0.0f)
		sCharW[ch] = width;
}

static float char_width(unsigned char c)
{
	float w = (c < 128) ? sCharW[c] : 0.0f;
	return (w > 0.1f) ? w : 6.0f;
}

/* Advance one character and return its width in pixels. */
static float advance(const char *s, size_t n, size_t *i)
{
	unsigned char c = (unsigned char)s[*i];
	int len;

	if (c < 0x80) {
		(*i)++;
		return char_width(c);
	}
	len = text_utf8_len(c);
	if (*i + (size_t)len > n)
		len = (int)(n - *i);
	*i += (size_t)len;
	return NON_ASCII_W;
}

/* ------------------------------------------------------------------ */
/* byte buffer                                                         */
/* ------------------------------------------------------------------ */

typedef struct {
	char *p;
	size_t len;
	size_t cap;
} Buf;

static void buf_putc(Buf *b, char c)
{
	if (b->len + 2 > b->cap) {
		size_t nc = b->cap ? b->cap * 2 : 4096;
		char *np = (char *)realloc(b->p, nc);
		if (!np)
			return;
		b->p = np;
		b->cap = nc;
	}
	b->p[b->len++] = c;
	b->p[b->len] = 0;
}

static void buf_puts(Buf *b, const char *s)
{
	while (*s)
		buf_putc(b, *s++);
}

/* ------------------------------------------------------------------ */
/* html to text                                                        */
/* ------------------------------------------------------------------ */

/* The form that is currently open in the document. */
typedef struct {
	int active;
	int method_get;
	int has_password;
	HtmlForm data;   /* built while the form is read; field is -1 until a text field shows */
} FormState;

typedef struct {
	Buf text;
	Buf title;
	HtmlDoc *doc;
	const char *base;
	int link;      /* index of the open link, or -1 */
	int lastSpace;
	FormState form;
	int formScore; /* score of the form already kept in the document */
	char (*want)[HTML_NAME_MAX]; /* section names this page links to */
	int wantCount;
	int skip;      /* 0 none, 1 raw text element, 2 comment */
	char skipName[12];
	int latin1;    /* the page charset converts bytes over 0x7F */
	int first;     /* the next part starts the file, so drop a BOM */
} Ctx;

static void emit_space(Ctx *c)
{
	size_t n = c->text.len;

	if (c->lastSpace || n == 0)
		return;
	if (c->text.p[n - 1] == '\n')
		return;
	buf_putc(&c->text, ' ');
	c->lastSpace = 1;
}

static void emit_run(Ctx *c, const char *s, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)s[i];
		if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' ||
		    ch == '\f' || ch == '\v') {
			emit_space(c);
			continue;
		}
		buf_putc(&c->text, (char)ch);
		c->lastSpace = 0;
	}
}

/* End the current line. At most one blank line between blocks. */
static void emit_break(Ctx *c)
{
	size_t n = c->text.len;

	if (n == 0)
		return;
	if (n >= 2 && c->text.p[n - 1] == '\n' && c->text.p[n - 2] == '\n')
		return;
	buf_putc(&c->text, '\n');
	c->lastSpace = 1;
}

static void link_close(Ctx *c)
{
	HtmlLink *L;

	if (c->link < 0)
		return;
	L = &c->doc->links[c->link];
	L->textEnd = c->text.len;

	/* keep the box around the words, not around the spaces */
	while (L->textStart < L->textEnd &&
	       (c->text.p[L->textStart] == ' ' || c->text.p[L->textStart] == '\n'))
		L->textStart++;
	while (L->textEnd > L->textStart &&
	       (c->text.p[L->textEnd - 1] == ' ' || c->text.p[L->textEnd - 1] == '\n'))
		L->textEnd--;

	if (L->textEnd <= L->textStart)
		c->doc->linkCount--; /* an empty link is no link */
	c->link = -1;
}

static void link_open(Ctx *c, const char *href, int media)
{
	char url[512];
	HtmlLink *L;

	link_close(c);
	if (c->doc->linkCount >= HTML_MAX_LINKS)
		return;
	if (!url_resolve(c->base, href, url, sizeof(url)))
		return;
	if (block_url_blocked(url, sBlockMode)) {
		c->doc->blockedCount++;
		return;
	}

	L = &c->doc->links[c->doc->linkCount];
	memset(L, 0, sizeof(*L));
	snprintf(L->url, sizeof(L->url), "%s", url);
	L->media = media;
	L->startLine = -1;
	L->endLine = -1;
	L->textStart = c->text.len;
	c->link = c->doc->linkCount;
	c->doc->linkCount++;
}

/* Pick one attribute out of a tag body, with entities decoded. */
static int attr_get(const char *t, size_t len, const char *attr, char *out, size_t outSize)
{
	size_t i = 0;
	size_t alen = strlen(attr);

	if (!out || outSize == 0)
		return 0;
	out[0] = 0;

	while (i < len) {
		size_t ns, ne, k;

		while (i < len && (isspace((unsigned char)t[i]) || t[i] == '/'))
			i++;
		ns = i;
		while (i < len && (isalnum((unsigned char)t[i]) || t[i] == '-' ||
				   t[i] == '_' || t[i] == ':'))
			i++;
		ne = i;
		if (ne == ns) {
			i++;
			continue;
		}
		while (i < len && isspace((unsigned char)t[i]))
			i++;
		if (i >= len || t[i] != '=')
			continue;
		i++;
		while (i < len && isspace((unsigned char)t[i]))
			i++;
		{
			char quote = 0;
			size_t vs;

			if (i < len && (t[i] == '"' || t[i] == '\''))
				quote = t[i++];
			vs = i;
			if (quote) {
				while (i < len && t[i] != quote)
					i++;
			} else {
				while (i < len && !isspace((unsigned char)t[i]) && t[i] != '>')
					i++;
			}
			for (k = 0; k < alen && ns + k < ne; k++) {
				if (tolower((unsigned char)t[ns + k]) != tolower((unsigned char)attr[k]))
					break;
			}
			if (k == alen && ns + alen == ne) {
				size_t n = i - vs;
				if (n >= outSize)
					n = outSize - 1;
				memcpy(out, t + vs, n);
				out[n] = 0;
				text_entity_decode_inplace(out);
				return 1;
			}
			if (quote && i < len)
				i++;
		}
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* forms                                                               */
/* ------------------------------------------------------------------ */

static void lower_in_place(char *s)
{
	for (; *s; s++)
		*s = (char)tolower((unsigned char)*s);
}

/* Every input type except these carries words the user can type. */
static int is_text_input(const char *type)
{
	static const char *skip[] = {
		"hidden", "password", "checkbox", "radio", "submit", "reset",
		"button", "file", "image", "color", "date", "datetime-local",
		"month", "week", "time", "range", NULL
	};
	int i;

	if (!type[0])
		return 1;
	for (i = 0; skip[i]; i++) {
		if (strcmp(type, skip[i]) == 0)
			return 0;
	}
	return 1;
}

static void form_add_field(Ctx *c, const char *name, const char *value)
{
	HtmlField *f;

	if (!name[0] || c->form.data.fieldCount >= HTML_MAX_FIELDS)
		return;
	f = &c->form.data.fields[c->form.data.fieldCount++];
	snprintf(f->name, sizeof(f->name), "%s", name);
	snprintf(f->value, sizeof(f->value), "%s", value);
}

static int is_web_url(const char *url)
{
	return strncmp(url, "http://", 7) == 0 || strncmp(url, "https://", 8) == 0;
}

/* A colon before any separator is a scheme, and only http and https are pages. */
static int has_other_scheme(const char *url)
{
	const char *colon = strchr(url, ':');
	const char *sep = strpbrk(url, "/?#");

	if (!colon || !isalpha((unsigned char)url[0]))
		return 0;
	if (sep && sep < colon)
		return 0;
	if ((size_t)(colon - url) == 4 && strncmp(url, "http", 4) == 0)
		return 0;
	if ((size_t)(colon - url) == 5 && strncmp(url, "https", 5) == 0)
		return 0;
	return 1;
}

/* Prefer a search box over a mail sign-up, a comment box or a login. */
static int form_score(const HtmlForm *f)
{
	static const char *query_names[] = {
		"q", "s", "query", "search", "keyword", "keywords", NULL
	};
	char name[64];
	char action[512];
	int score = 0;
	int i;

	snprintf(name, sizeof(name), "%s", f->fields[f->field].name);
	lower_in_place(name);
	for (i = 0; query_names[i]; i++) {
		if (strcmp(name, query_names[i]) == 0) {
			score += 3;
			break;
		}
	}
	if (f->is_search)
		score += 4;
	snprintf(action, sizeof(action), "%s", f->action);
	lower_in_place(action);
	if (strstr(action, "search"))
		score += 2;
	return score;
}

/* Keep the best form only when GET can carry it: a text field, no password. */
static void finish_form(Ctx *c)
{
	FormState *f = &c->form;
	int score;

	if (!f->active)
		return;
	f->active = 0;

	if (!f->method_get || f->has_password)
		return;
	if (f->data.field < 0 || f->data.field >= f->data.fieldCount)
		return;
	if (!is_web_url(f->data.action))
		return;

	score = form_score(&f->data);
	if (c->doc->hasForm && score <= c->formScore)
		return;

	c->doc->form = f->data;
	c->doc->hasForm = 1;
	c->formScore = score;
}

static void start_form(Ctx *c, const char *attrs, size_t len)
{
	char action[512];
	char method[16];

	finish_form(c);
	memset(&c->form, 0, sizeof(c->form));
	c->form.active = 1;
	c->form.data.field = -1;

	/* anything except post and dialog is sent as GET, as browsers do */
	method[0] = 0;
	attr_get(attrs, len, "method", method, sizeof(method));
	lower_in_place(method);
	c->form.method_get = (strcmp(method, "post") != 0 && strcmp(method, "dialog") != 0);

	action[0] = 0;
	if (attr_get(attrs, len, "action", action, sizeof(action)) && action[0]) {
		char abs_url[512];

		/* javascript:, mailto: and data: are not pages, so leave it empty */
		if (!has_other_scheme(action) &&
		    url_resolve(c->base, action, abs_url, sizeof(abs_url)))
			snprintf(c->form.data.action, sizeof(c->form.data.action), "%s", abs_url);
	} else {
		snprintf(c->form.data.action, sizeof(c->form.data.action), "%s", c->base);
	}
}

static void input_tag(Ctx *c, const char *attrs, size_t len)
{
	char type[20];
	char fname[64];
	char fvalue[128];
	int is_text;

	fname[0] = 0;
	fvalue[0] = 0;
	if (!attr_get(attrs, len, "type", type, sizeof(type)))
		type[0] = 0;
	lower_in_place(type);
	attr_get(attrs, len, "name", fname, sizeof(fname));
	attr_get(attrs, len, "value", fvalue, sizeof(fvalue));

	is_text = is_text_input(type);

	if (!c->form.active) {
		if (strcmp(type, "text") == 0) {
			emit_space(c);
			emit_run(c, "[input]", 7);
		}
		return;
	}

	if (strcmp(type, "password") == 0)
		c->form.has_password = 1;

	/* the first named text field is the one the user fills in */
	if (is_text && c->form.data.field < 0 && fname[0]) {
		c->form.data.field = c->form.data.fieldCount;
		c->form.data.is_search = (strcmp(type, "search") == 0);
		form_add_field(c, fname, fvalue);
		return;
	}

	if (is_text || strcmp(type, "hidden") == 0 || strcmp(type, "submit") == 0)
		form_add_field(c, fname, fvalue);
}

static int has_target(char (*want)[HTML_NAME_MAX], int count, const char *name)
{
	int i;

	for (i = 0; i < count; i++) {
		if (strcmp(want[i], name) == 0)
			return 1;
	}
	return 0;
}

/* Remember an id or a name that a "#section" link on this page points at.
 * Only those are kept: a big page can carry thousands of other ids. */
static void add_anchor(Ctx *c, const char *name)
{
	HtmlAnchor *a;
	size_t len;

	if (!name || !name[0])
		return;
	if (c->wantCount == 0 || !has_target(c->want, c->wantCount, name))
		return;
	if (c->doc->anchorCount >= HTML_MAX_ANCHORS) {
		c->doc->truncated = 1;
		return;
	}
	while (*name == ' ')
		name++;
	a = &c->doc->anchors[c->doc->anchorCount];
	snprintf(a->name, sizeof(a->name), "%s", name);
	len = strlen(a->name);
	while (len > 0 && a->name[len - 1] == ' ')
		a->name[--len] = 0;
	if (len == 0)
		return;
	a->textPos = c->text.len;
	a->line = -1;
	c->doc->anchorCount++;
}

/* First pass: the section names that the page's own links point at.
 * Both "#top" and the full address of this page plus "#top" count. */
static void collect_targets(const char *h, size_t n, const char *base,
			    char (*want)[HTML_NAME_MAX], int *count)
{
	size_t blen = base ? strcspn(base, "#") : 0;
	char base_page[512];
	size_t i = 0;

	base_page[0] = 0;
	if (base)
		url_without_fragment(base, base_page, sizeof(base_page));

	while (i < n && *count < HTML_MAX_ANCHORS) {
		size_t j, tag_end, next, attr_start, attr_len;
		size_t nl = 0;
		int closing;
		char *gt;

		if (h[i] != '<') {
			i++;
			continue;
		}
		if (n - i >= 4 && strncmp(h + i, "<!--", 4) == 0) {
			i = text_skip_past(h, n, i + 4, "-->");
			continue;
		}
		j = i + 1;
		closing = (j < n && h[j] == '/');
		if (closing)
			j++;
		while (j < n && nl < 11 && isalnum((unsigned char)h[j])) {
			nl++;
			j++;
		}
		gt = (char *)memchr(h + j, '>', n - j);
		tag_end = gt ? (size_t)(gt - h) : n;
		next = gt ? tag_end + 1 : n;

		if (nl > 0 && !closing) {
			char href[512];
			char frag[HTML_NAME_MAX];
			const char *at = NULL;

			attr_start = i + 1;
			attr_len = tag_end > attr_start ? tag_end - attr_start : 0;
			if (!attr_get(h + attr_start, attr_len, "href", href, sizeof(href)))
				at = NULL;
			else if (href[0] == '#')
				at = href;
			else if (blen > 0 && strncmp(href, base, blen) == 0 && href[blen] == '#')
				at = href + blen;

			/* a relative or full link back to this page: /wiki/X#part */
			if (!at && base_page[0] && strchr(href, '#')) {
				char abs_url[512];
				char apage[512];

				if (url_resolve(base, href, abs_url, sizeof(abs_url)) &&
				    url_without_fragment(abs_url, apage, sizeof(apage)) &&
				    strcmp(apage, base_page) == 0)
					at = href;
			}

			if (at && url_fragment(at, frag, sizeof(frag)) && frag[0] &&
			    !has_target(want, *count, frag)) {
				snprintf(want[*count], HTML_NAME_MAX, "%s", frag);
				(*count)++;
			}
		}
		i = next > i ? next : i + 1;
	}
}

static int is_block_tag(const char *n)
{
	static const char *blocks[] = {
		"p", "div", "br", "li", "tr", "td", "th", "h1", "h2", "h3", "h4",
		"h5", "h6", "ul", "ol", "dl", "dt", "dd", "table", "tbody", "thead",
		"tfoot", "section", "article", "header", "footer", "nav", "aside",
		"blockquote", "pre", "hr", "fieldset", "figure", "figcaption",
		"main", "body", "html", "head", "caption", "details", "summary", "center",
		NULL
	};
	int i;

	for (i = 0; blocks[i]; i++) {
		if (strcmp(n, blocks[i]) == 0)
			return 1;
	}
	return 0;
}

static int is_raw_tag(const char *n)
{
	return strcmp(n, "script") == 0 || strcmp(n, "style") == 0 ||
	       strcmp(n, "template") == 0 || strcmp(n, "svg") == 0;
}

/* The title text: entities decoded, runs of spaces folded to one. */
static void capture_title(Ctx *c, const char *s, size_t n)
{
	size_t i = 0;
	int space = 0;

	if (c->title.len)
		return;
	while (i < n) {
		if (s[i] == '&') {
			char rep[16];
			size_t used = 0;
			if (text_entity(s + i, n - i, &used, rep, sizeof(rep))) {
				buf_puts(&c->title, rep);
				i += used;
				space = 0;
				continue;
			}
		}
		if (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r') {
			if (!space && c->title.len) {
				buf_putc(&c->title, ' ');
				space = 1;
			}
			i++;
			continue;
		}
		buf_putc(&c->title, s[i]);
		space = 0;
		i++;
	}
	while (c->title.len && c->title.p[c->title.len - 1] == ' ') {
		c->title.len--;
		c->title.p[c->title.len] = 0;
	}
}

static void strip_html(const char *h, size_t n, Ctx *c)
{
	size_t i = 0;

	while (i < n) {
		size_t j, tag_end, next, attr_start, attr_len;
		char name[12];
		size_t nl = 0;
		char *gt;
		int closing;

		/* A script, a style or a comment ran into the next part: keep
		 * skipping until its end tag shows up. */
		if (c->skip) {
			const char *end_mark = (c->skip == 2) ? "-->" : NULL;
			char close_tag[24];
			char *p;

			if (c->skip == 1)
				snprintf(close_tag, sizeof(close_tag), "</%s", c->skipName);
			p = end_mark ? text_find_ci(h + i, n - i, end_mark)
				     : text_find_ci(h + i, n - i, close_tag);
			if (p) {
				char *end_gt = (char *)memchr(p, '>', n - (size_t)(p - h));
				i = end_gt ? (size_t)(end_gt - h) + 1 : n;
				c->skip = 0;
			} else {
				i = n;
			}
			continue;
		}

		if (h[i] != '<') {
			if (h[i] == '&') {
				char rep[16];
				size_t used = 0;
				if (text_entity(h + i, n - i, &used, rep, sizeof(rep))) {
					emit_run(c, rep, strlen(rep));
					i += used;
					continue;
				}
			}
			emit_run(c, h + i, 1);
			i++;
			continue;
		}

		if (n - i >= 4 && strncmp(h + i, "<!--", 4) == 0) {
			char *end = text_find_ci(h + i + 4, n - i - 4, "-->");
			if (end)
				i = (size_t)(end - h) + 3;
			else {
				c->skip = 2;
				i = n;
			}
			continue;
		}

		j = i + 1;
		closing = (j < n && h[j] == '/');
		if (closing)
			j++;
		while (j < n && nl < 11 && isalnum((unsigned char)h[j]))
			name[nl++] = (char)tolower((unsigned char)h[j++]);
		name[nl] = 0;

		if (nl == 0) {
			/* doctype, xml declaration, or a stray '<' */
			gt = (char *)memchr(h + j, '>', n - j);
			i = gt ? (size_t)(gt - h) + 1 : n;
			continue;
		}

		gt = (char *)memchr(h + j, '>', n - j);
		tag_end = gt ? (size_t)(gt - h) : n;
		next = gt ? tag_end + 1 : n;
		attr_start = i + 1 + (closing ? 1 : 0);
		attr_len = tag_end > attr_start ? tag_end - attr_start : 0;

		if (!closing && is_raw_tag(name)) {
			char close_tag[24];
			char *end;

			snprintf(close_tag, sizeof(close_tag), "</%s", name);
			end = text_find_ci(h + next, n - next, close_tag);
			if (end) {
				char *end_gt = (char *)memchr(end, '>', n - (size_t)(end - h));
				i = end_gt ? (size_t)(end_gt - h) + 1 : n;
			} else {
				/* the element runs into the next part */
				snprintf(c->skipName, sizeof(c->skipName), "%s", name);
				c->skip = 1;
				i = n;
			}
			emit_break(c);
			continue;
		}

		if (strcmp(name, "title") == 0) {
			if (!closing) {
				char *end = text_find_ci(h + next, n - next, "</title");
				if (end) {
					capture_title(c, h + next, (size_t)(end - (h + next)));
					i = text_skip_past(h, n, (size_t)(end - h), ">");
				} else {
					/* the title runs into the next part */
					snprintf(c->skipName, sizeof(c->skipName), "title");
					c->skip = 1;
					i = n;
				}
			} else {
				i = next;
			}
			continue;
		}

		if (strcmp(name, "a") == 0) {
			if (closing) {
				link_close(c);
			} else {
				char href[512];
				char aname[96];

				/* <a id="x"> and the old <a name="x"> are both jump targets */
				if (attr_get(h + attr_start, attr_len, "id", aname, sizeof(aname)))
					add_anchor(c, aname);
				else if (attr_get(h + attr_start, attr_len, "name", aname, sizeof(aname)))
					add_anchor(c, aname);
				if (attr_get(h + attr_start, attr_len, "href", href, sizeof(href)))
					link_open(c, href, 0);
			}
			i = next;
			continue;
		}

		/* A video or audio file is a link too: opening it saves the file
		 * to the SD card, because the browser can not play it. */
		if (!closing && (strcmp(name, "video") == 0 || strcmp(name, "audio") == 0 ||
			       strcmp(name, "source") == 0 || strcmp(name, "embed") == 0)) {
			char src[512];

			if (attr_get(h + attr_start, attr_len, "src", src, sizeof(src)) &&
			    src[0] && !has_other_scheme(src)) {
				link_open(c, src, 1);
				emit_space(c);
				if (strcmp(name, "audio") == 0)
					emit_run(c, "[audio]", 7);
				else if (strcmp(name, "video") == 0)
					emit_run(c, "[video]", 7);
				else
					emit_run(c, "[media]", 7);
				link_close(c);
			}
			i = next;
			continue;
		}

		/* <a> is handled above, so this only has to look at id */
		if (!closing) {
			char id[HTML_NAME_MAX];

			if (attr_get(h + attr_start, attr_len, "id", id, sizeof(id)))
				add_anchor(c, id);
		}

		if (!closing && strcmp(name, "img") == 0) {
			char alt[96];
			alt[0] = 0;
			attr_get(h + attr_start, attr_len, "alt", alt, sizeof(alt));
			if (alt[0]) {
				emit_space(c);
				emit_run(c, "[", 1);
				emit_run(c, alt, strlen(alt));
				emit_run(c, "]", 1);
			}
			i = next;
			continue;
		}

		if (!closing && strcmp(name, "input") == 0) {
			input_tag(c, h + attr_start, attr_len);
			i = next;
			continue;
		}

		if (strcmp(name, "form") == 0) {
			if (closing)
				finish_form(c);
			else
				start_form(c, h + attr_start, attr_len);
			emit_break(c);
			i = next;
			continue;
		}

		if (!closing && strcmp(name, "li") == 0) {
			emit_break(c);
			emit_run(c, "\xE2\x80\xA2", 3);
			emit_space(c);
			i = next;
			continue;
		}

		if (is_block_tag(name))
			emit_break(c);
		i = next;
	}

	/* No form or link is finished here: a part of the file may end in the
	 * middle of one. ctx_finish() closes them after the last part. */
}

/* ------------------------------------------------------------------ */
/* layout                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
	HtmlDoc *doc;
	char *store;
	size_t storeCap;
	size_t storeLen;
	char **lines;
	int lineCount;
	char cur[LINE_CAP];
	size_t curLen;
	float x;
	float spaceW;
	int pendingSpace;
	int lastWasText;
	int openLink;
	int nextLink;
	int linkPending; /* open link has no box yet */
	int nextAnchor;
} Lay;

static void lay_put(Lay *L, char ch)
{
	if (L->curLen + 2 < LINE_CAP)
		L->cur[L->curLen++] = ch;
}

static void lay_flush(Lay *L)
{
	size_t len = L->curLen;

	while (len > 0 && L->cur[len - 1] == ' ')
		len--;

	if (len == 0) {
		/* one blank line between blocks, never more, never at the start */
		if (L->lineCount > 0 && L->lastWasText && L->lineCount < HTML_MAX_LINES &&
		    L->storeLen + 1 <= L->storeCap) {
			L->lines[L->lineCount] = L->store + L->storeLen;
			L->store[L->storeLen++] = 0;
			L->lineCount++;
			L->lastWasText = 0;
		}
	} else if (L->lineCount < HTML_MAX_LINES &&
		   L->storeLen + len + 1 <= L->storeCap) {
		memcpy(L->store + L->storeLen, L->cur, len);
		L->store[L->storeLen + len] = 0;
		L->lines[L->lineCount] = L->store + L->storeLen;
		L->storeLen += len + 1;
		L->lineCount++;
		L->lastWasText = 1;
	}

	L->curLen = 0;
	L->x = 0.0f;
	L->pendingSpace = 0;
}

/* Give every anchor that starts at or before "upto" the current line. */
static void lay_anchors(Lay *L, size_t upto)
{
	HtmlDoc *doc = L->doc;

	while (L->nextAnchor < doc->anchorCount &&
	       doc->anchors[L->nextAnchor].textPos <= upto) {
		doc->anchors[L->nextAnchor].line = L->lineCount;
		L->nextAnchor++;
	}
}

static void lay_segment(Lay *L, const char *s, size_t from, size_t to)
{
	size_t i = from;

	while (i < to) {
		size_t start = i;
		size_t k;
		float w = advance(s, to, &i);

		if (L->curLen > 0 && L->x + w > sMaxW)
			lay_flush(L);

		/* the link box starts where its first glyph is really drawn, so a
		 * link that wraps gets its box on the new line, not on the old one */
		if (L->linkPending && L->openLink >= 0) {
			HtmlLink *Lk = &L->doc->links[L->openLink];
			Lk->startLine = L->lineCount;
			Lk->startX = (int)(L->x + 0.5f);
			L->linkPending = 0;
		}

		for (k = start; k < i; k++)
			lay_put(L, s[k]);
		L->x += w;
	}
}

static void lay_document(Lay *L, const char *s, size_t n)
{
	HtmlDoc *doc = L->doc;
	size_t i = 0;

	while (i < n && L->lineCount < HTML_MAX_LINES) {
		if (L->openLink >= 0 && i >= doc->links[L->openLink].textEnd) {
			if (L->linkPending) {
				doc->links[L->openLink].startLine = L->lineCount;
				doc->links[L->openLink].startX = (int)(L->x + 0.5f);
				L->linkPending = 0;
			}
			doc->links[L->openLink].endLine = L->lineCount;
			doc->links[L->openLink].endX = (int)(L->x + 0.5f);
			L->nextLink = L->openLink + 1;
			L->openLink = -1;
			continue;
		}
		if (L->openLink < 0 && L->nextLink < doc->linkCount &&
		    i >= doc->links[L->nextLink].textStart) {
			L->openLink = L->nextLink;
			L->linkPending = 1;
			continue;
		}

		if (s[i] == '\n') {
			lay_flush(L);
			i++;
			continue;
		}
		if (s[i] == ' ') {
			i++;
			if (L->curLen > 0)
				L->pendingSpace = 1;
			continue;
		}

		{
			size_t start = i;
			size_t end = i;
			size_t stop = n;
			float w = 0.0f;

			if (L->openLink >= 0)
				stop = doc->links[L->openLink].textEnd;
			else if (L->nextLink < doc->linkCount)
				stop = doc->links[L->nextLink].textStart;

			while (end < n && end < stop && s[end] != ' ' && s[end] != '\n') {
				size_t k = end;
				w += advance(s, n, &k);
				end = k;
			}
			if (end == start) {
				/* a link boundary sits on i: take one character */
				size_t k = start;
				advance(s, n, &k);
				end = k;
			}

			if (L->curLen > 0 &&
			    L->x + (L->pendingSpace ? L->spaceW : 0.0f) + w > sMaxW)
				lay_flush(L);
			lay_anchors(L, start);
			if (L->pendingSpace && L->curLen > 0) {
				lay_put(L, ' ');
				L->x += L->spaceW;
			}
			L->pendingSpace = 0;
			lay_segment(L, s, start, end);
			i = end;
		}
	}

	if (L->curLen > 0)
		lay_flush(L);

	/* The loop stops early only at the line cap: that loses text and the
	 * section targets in it. Stopping on the last byte loses nothing. */
	if (i < n)
		doc->truncated = 1;

	/* An anchor with no text after it points at the last line, but only
	 * when the layout saw the whole page. Past the line cut there is no
	 * line to jump to, so those targets stay missing. */
	if (i >= n) {
		while (L->nextAnchor < doc->anchorCount) {
			doc->anchors[L->nextAnchor].line = L->lineCount > 0 ? L->lineCount - 1 : 0;
			L->nextAnchor++;
		}
	}
}

static int layout_doc(HtmlDoc *doc)
{
	Lay L;
	const char *plain = doc->plain ? doc->plain : "";
	size_t n = strlen(plain);
	int i;

	memset(&L, 0, sizeof(L));
	L.doc = doc;
	L.openLink = -1;
	L.spaceW = char_width(' ');
	L.storeCap = n + (size_t)HTML_MAX_LINES + 8;
	L.store = (char *)malloc(L.storeCap);
	L.lines = (char **)malloc(sizeof(char *) * (HTML_MAX_LINES + 1));
	if (!L.store || !L.lines) {
		free(L.store);
		free(L.lines);
		return -1;
	}

	lay_document(&L, plain, n);

	if (L.lineCount == 0) {
		L.store[0] = 0;
		L.lines[0] = L.store;
		L.lineCount = 1;
	}
	L.lines[L.lineCount] = NULL;

	doc->lines = L.lines;
	doc->lineCount = L.lineCount;
	doc->storage = L.store;

	/* drop links that never got text on screen, and close the rest */
	for (i = 0; i < doc->linkCount; i++) {
		HtmlLink *Lk = &doc->links[i];
		if (Lk->startLine < 0) {
			doc->linkCount = i;
			break;
		}
		if (Lk->endLine < 0) {
			Lk->endLine = doc->lineCount - 1;
			Lk->endX = (int)sMaxW;
		}
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* public                                                              */
/* ------------------------------------------------------------------ */

static int doc_begin(HtmlDoc *doc)
{
	memset(doc, 0, sizeof(*doc));
	doc->links = (HtmlLink *)calloc(HTML_MAX_LINKS, sizeof(HtmlLink));
	doc->anchors = (HtmlAnchor *)calloc(HTML_MAX_ANCHORS, sizeof(HtmlAnchor));
	if (!doc->links || !doc->anchors) {
		html_free(doc);
		return -1;
	}
	return 0;
}

static void ctx_begin(Ctx *c, HtmlDoc *doc, const char *baseUrl)
{
	memset(c, 0, sizeof(*c));
	c->doc = doc;
	c->base = (baseUrl && baseUrl[0]) ? baseUrl : "about:blank";
	c->link = -1;
	c->first = 1;
	c->want = (char (*)[HTML_NAME_MAX])calloc(HTML_MAX_ANCHORS, HTML_NAME_MAX);
}

static void ctx_scan(Ctx *c, const char *p, size_t n)
{
	char *u;

	if (n == 0)
		return;
	u = text_decode_chunk(p, n, c->latin1, c->first);
	c->first = 0;
	if (!u)
		return;
	if (c->want)
		collect_targets(u, strlen(u), c->base, c->want, &c->wantCount);
	free(u);
}

static void ctx_strip(Ctx *c, const char *p, size_t n)
{
	char *u;

	if (n == 0)
		return;
	u = text_decode_chunk(p, n, c->latin1, c->first);
	c->first = 0;
	if (!u)
		return;
	strip_html(u, strlen(u), c);
	free(u);
}

static int ctx_finish(Ctx *c)
{
	HtmlDoc *doc = c->doc;

	link_close(c);
	finish_form(c);

	if (c->wantCount >= HTML_MAX_ANCHORS)
		doc->truncated = 1;
	free(c->want);
	c->want = NULL;

	if (c->title.p && c->title.len)
		doc->title = c->title.p;
	else
		free(c->title.p);

	if (!c->text.p || c->text.len == 0)
		buf_puts(&c->text, "(empty page)");
	doc->plain = c->text.p;

	return layout_doc(doc) == 0 ? 0 : -1;
}

int html_parse(const char *html, const char *baseUrl, HtmlDoc *doc)
{
	Ctx c;

	if (!doc)
		return -1;
	if (doc_begin(doc) != 0)
		return -1;
	ctx_begin(&c, doc, baseUrl);

	if (!html)
		html = "";
	if (c.want)
		collect_targets(html, strlen(html), c.base, c.want, &c.wantCount);
	c.first = 0;
	strip_html(html, strlen(html), &c);

	return ctx_finish(&c);
}

/* ------------------------------------------------------------------ */
/* pages on the SD card                                                */
/* ------------------------------------------------------------------ */

#define CHUNK_SIZE (64 * 1024)
#define CARRY_MAX  (512 * 1024)

typedef void (*ChunkFn)(Ctx *c, const char *p, size_t n);

/* Index just after the last tag in the buffer that ends outside quotes. A part
 * ends there, so no tag can be cut in two, even when an attribute value holds
 * a '<', a '>' or an '&'. Returns 0 when the buffer has no such tag end. */
static size_t last_tag_end(const char *buf, size_t n)
{
	size_t i, end = 0;
	int in_tag = 0;
	char quote = 0;

	for (i = 0; i < n; i++) {
		char c = buf[i];

		if (!in_tag) {
			if (c == '<')
				in_tag = 1;
			continue;
		}
		if (quote) {
			if (c == quote)
				quote = 0;
		} else if (c == '"' || c == '\'') {
			quote = c;
		} else if (c == '>') {
			in_tag = 0;
			end = i + 1;
		}
	}
	return end;
}

/* Give the file to fn in parts that end before the next tag. */
static int walk_file(FILE *f, Ctx *c, ChunkFn fn)
{
	char *buf = (char *)malloc(CHUNK_SIZE + CARRY_MAX + 1);
	size_t keep = 0;

	if (!buf)
		return -1;
	for (;;) {
		size_t n = fread(buf + keep, 1, CHUNK_SIZE, f);
		size_t all, cut;

		if (n == 0)
			break;
		all = keep + n;
		cut = last_tag_end(buf, all);
		if (cut == 0) {
			if (all <= CARRY_MAX) {
				keep = all;
				continue;
			}
			cut = all; /* a long run without a tag end: take it as text */
		}
		fn(c, buf, cut);
		keep = all - cut;
		if (keep)
			memmove(buf, buf + cut, keep);
	}
	if (keep)
		fn(c, buf, keep);
	free(buf);
	return 0;
}

int html_parse_file(const char *path, const char *baseUrl, const char *contentType,
		    HtmlDoc *doc)
{
	FILE *f;
	Ctx c;
	char head[1025];
	size_t hn;

	if (!doc || !path)
		return -1;
	f = fopen(path, "rb");
	if (!f)
		return -1;
	if (doc_begin(doc) != 0) {
		fclose(f);
		return -1;
	}
	ctx_begin(&c, doc, baseUrl);

	hn = fread(head, 1, sizeof(head) - 1, f);
	head[hn] = 0;
	c.latin1 = text_page_is_latin1(contentType, head, hn);

	rewind(f);
	c.first = 1;
	if (walk_file(f, &c, ctx_scan) != 0) {
		fclose(f);
		free(c.want);
		free(c.text.p);
		free(c.title.p);
		html_free(doc);
		return -1;
	}
	rewind(f);
	c.first = 1;
	if (walk_file(f, &c, ctx_strip) != 0) {
		fclose(f);
		free(c.want);
		free(c.text.p);
		free(c.title.p);
		html_free(doc);
		return -1;
	}
	fclose(f);

	return ctx_finish(&c);
}

void html_free(HtmlDoc *doc)
{
	if (!doc)
		return;
	free(doc->title);
	free(doc->plain);
	free(doc->storage);
	free(doc->lines);
	free(doc->links);
	free(doc->anchors);
	memset(doc, 0, sizeof(*doc));
}

/* ------------------------------------------------------------------ */
/* form submit                                                         */
/* ------------------------------------------------------------------ */

static int form_put_encoded(char *out, size_t outSize, size_t *o, const char *s)
{
	static const char hex[] = "0123456789ABCDEF";

	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;

		if (*o + 4 >= outSize)
			return 0;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			out[(*o)++] = (char)c;
		} else if (c == ' ') {
			out[(*o)++] = '+';
		} else {
			out[(*o)++] = '%';
			out[(*o)++] = hex[(c >> 4) & 0xF];
			out[(*o)++] = hex[c & 0xF];
		}
	}
	return 1;
}

int html_form_submit(const HtmlForm *form, const char *text, char *out, size_t outSize)
{
	size_t o = 0;
	int i;
	int first = 1;

	if (!form || !out || outSize < 16 || form->action[0] == 0)
		return 0;

	/* the form data replaces any query the action carries */
	for (i = 0; form->action[i]; i++) {
		char ch = form->action[i];

		if (ch == '?' || ch == '#')
			break;
		if (o + 2 >= outSize)
			return 0;
		out[o++] = ch;
	}
	if (o + 2 >= outSize)
		return 0;
	out[o++] = '?';

	for (i = 0; i < form->fieldCount; i++) {
		const char *name = form->fields[i].name;
		const char *val;

		if (!name[0])
			continue;
		val = (i == form->field && text) ? text : form->fields[i].value;

		if (!first) {
			if (o + 1 >= outSize)
				return 0;
			out[o++] = '&';
		}
		first = 0;

		if (!form_put_encoded(out, outSize, &o, name))
			return 0;
		if (o + 1 >= outSize)
			return 0;
		out[o++] = '=';
		if (!form_put_encoded(out, outSize, &o, val ? val : ""))
			return 0;
	}

	out[o] = 0;
	return 1;
}
