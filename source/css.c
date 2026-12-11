/*
 * css.c - read <style> blocks and answer the look of one element.
 *
 * The selectors are simple ones: a tag, a class, an id, or a mix of a tag
 * with one class or id. A rule with a child or a descendant selector is
 * skipped. The declarations kept here are display, visibility, font-weight,
 * font-size, color, background-color, border (solid), padding, margin,
 * max-width and text-align; the rest is ignored.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "css.h"

#define CSS_MAX_RULES 160
#define CSS_BLOCK_MAX (64 * 1024)   /* one <style> block */
#define CSS_TOTAL_MAX (128 * 1024)  /* all blocks of a page */

/* The width of the text column in pixels, for a max-width in percent. */
#define CSS_PAGE_W 378.0

typedef struct {
	char tag[12];
	char cls[40];
	char id[40];
	CssBox box;
} Rule;

static Rule sRules[CSS_MAX_RULES];
static int sRuleCount;

void css_reset(void)
{
	sRuleCount = 0;
}

static void copy_low(char *out, size_t cap, const char *s, size_t n)
{
	size_t i;

	if (!cap)
		return;
	if (n > cap - 1)
		n = cap - 1;
	for (i = 0; i < n; i++)
		out[i] = (char)tolower((unsigned char)s[i]);
	out[n] = 0;
}

static const char *skip_space(const char *p)
{
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
		p++;
	return p;
}

static int starts_with(const char *p, const char *word)
{
	while (*word) {
		if (tolower((unsigned char)*p) != *word)
			return 0;
		p++;
		word++;
	}
	return 1;
}

/* A length such as 18px, 1.2em or 120% in the words this browser knows. */
static int size_flags(const char *v)
{
	char *end = NULL;
	double n = strtod(v, &end);
	const char *unit;

	if (end == v)
		return 0;
	unit = skip_space(end);
	if (starts_with(unit, "px")) {
		if (n < 12.0)
			return CSS_SMALL;
		if (n >= 18.0)
			return CSS_BIG;
		return 0;
	}
	if (starts_with(unit, "pt")) {
		if (n < 9.0)
			return CSS_SMALL;
		if (n >= 14.0)
			return CSS_BIG;
		return 0;
	}
	if (starts_with(unit, "em") || starts_with(unit, "rem")) {
		if (n < 0.9)
			return CSS_SMALL;
		if (n >= 1.15)
			return CSS_BIG;
		return 0;
	}
	if (starts_with(unit, "%")) {
		if (n < 90.0)
			return CSS_SMALL;
		if (n >= 115.0)
			return CSS_BIG;
		return 0;
	}
	return 0;
}

/* One length as pixels on this screen. -1 when it is no length. */
int css_length(const char *s, size_t len)
{
	char tmp[24];
	char *end = NULL;
	double n;
	const char *unit;

	if (!s || len == 0 || len >= sizeof(tmp))
		return -1;
	memcpy(tmp, s, len);
	tmp[len] = 0;
	n = strtod(tmp, &end);
	if (end == tmp)
		return -1;
	unit = skip_space(end);
	if (starts_with(unit, "px") || *unit == 0)
		return (int)(n + 0.5);
	if (starts_with(unit, "pt"))
		return (int)(n * 1.333 + 0.5);
	if (starts_with(unit, "em") || starts_with(unit, "rem"))
		return (int)(n * 7.0 + 0.5);
	if (starts_with(unit, "%"))
		return (int)(n * CSS_PAGE_W / 100.0 + 0.5);
	if (starts_with(unit, "rem"))
		return (int)(n * 7.0 + 0.5);
	return -1;
}

/* 1 when the element class list (lower case) holds the word. */
int css_class_has(const char *classes, const char *word)
{
	const char *p = classes;

	if (!classes || !word)
		return 0;
	while (*p) {
		size_t n;

		while (*p == ' ' || *p == '\t')
			p++;
		n = strcspn(p, " \t");
		if (n == strlen(word) && strncmp(p, word, n) == 0)
			return 1;
		p += n;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* colours                                                             */
/* ------------------------------------------------------------------ */

static const struct {
	const char *name;
	unsigned int rgb;
} kColors[] = {
	{ "black", 0x000000 }, { "white", 0xFFFFFF }, { "red", 0xD32F2F },
	{ "green", 0x2E7D32 }, { "blue", 0x1565C0 }, { "yellow", 0xF9A825 },
	{ "orange", 0xEF6C00 }, { "purple", 0x6A1B9A }, { "gray", 0x808080 },
	{ "grey", 0x808080 }, { "silver", 0xC0C0C0 }, { "navy", 0x1A237E },
	{ "teal", 0x00695C }, { "maroon", 0x880E4F }, { "olive", 0x827717 },
	{ "lime", 0x9CCC65 }, { "aqua", 0x26C6DA }, { "cyan", 0x26C6DA },
	{ "fuchsia", 0xAB47BC }, { "magenta", 0xAB47BC }, { "pink", 0xEC407A },
	{ "brown", 0x6D4C41 }, { "beige", 0xF5F5DC }, { "gold", 0xFFD700 },
	{ "crimson", 0xC62828 }, { "indigo", 0x283593 }, { "violet", 0x8E24AA },
	{ "transparent", 0xFFFFFFFF }, { NULL, 0 }
};

/* #rgb, #rrggbb, rgb(r,g,b) or a name. */
static int parse_color(const char *s, size_t n, unsigned int *out)
{
	char tmp[40];
	size_t i;

	if (n == 0 || n >= sizeof(tmp))
		return 0;
	memcpy(tmp, s, n);
	tmp[n] = 0;
	if (tmp[0] == '#') {
		size_t k = n - 1;

		if (k == 3) {
			for (i = 0; i < 3; i++) {
				if (!isxdigit((unsigned char)tmp[1 + i]))
					return 0;
			}
			{
				int r = (int)strtol((char[]){ tmp[1], tmp[1], 0 }, NULL, 16);
				int g = (int)strtol((char[]){ tmp[2], tmp[2], 0 }, NULL, 16);
				int b = (int)strtol((char[]){ tmp[3], tmp[3], 0 }, NULL, 16);

				*out = ((unsigned int)r << 16) | ((unsigned int)g << 8) |
				       (unsigned int)b;
			}
			return 1;
		}
		if (k != 6)
			return 0;
		for (i = 1; i < n; i++) {
			if (!isxdigit((unsigned char)tmp[i]))
				return 0;
		}
		*out = (unsigned int)strtoul(tmp + 1, NULL, 16);
		return 1;
	}
	if (strncmp(tmp, "rgb(", 4) == 0) {
		int r, g, b;

		if (sscanf(tmp + 4, "%d , %d , %d", &r, &g, &b) != 3 &&
		    sscanf(tmp + 4, "%d,%d,%d", &r, &g, &b) != 3)
			return 0;
		if (r < 0) r = 0;
		if (g < 0) g = 0;
		if (b < 0) b = 0;
		if (r > 255) r = 255;
		if (g > 255) g = 255;
		if (b > 255) b = 255;
		*out = ((unsigned int)r << 16) | ((unsigned int)g << 8) |
		       (unsigned int)b;
		return 1;
	}
	for (i = 0; kColors[i].name; i++) {
		if (strcmp(tmp, kColors[i].name) == 0) {
			*out = kColors[i].rgb;
			return 1;
		}
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* declarations                                                        */
/* ------------------------------------------------------------------ */

/* The first word of a value, in tmp. */
static size_t first_word(const char *v, size_t n, char *out, size_t cap)
{
	size_t i = 0;

	while (i < n && !isspace((unsigned char)v[i]))
		i++;
	copy_low(out, cap, v, i);
	return i;
}

/* The first colour in a value such as "1px solid #404050". */
static int value_color(const char *v, size_t n, unsigned int *out)
{
	size_t i = 0;

	while (i < n) {
		size_t start;

		while (i < n && isspace((unsigned char)v[i]))
			i++;
		start = i;
		while (i < n && !isspace((unsigned char)v[i]))
			i++;
		if (i > start && parse_color(v + start, i - start, out))
			return 1;
	}
	return 0;
}

/* padding or margin: one to four lengths. The horizontal one is used. */
static int box_len(const char *v, size_t n)
{
	size_t i = 0;
	int vals[4];
	int count = 0;
	int px;

	while (i < n && count < 4) {
		size_t start = i;

		while (i < n && isspace((unsigned char)v[i]))
			i++;
		start = i;
		while (i < n && !isspace((unsigned char)v[i]))
			i++;
		if (i == start)
			break;
		px = css_length(v + start, i - start);
		if (px < 0)
			return 0;
		vals[count++] = px;
	}
	if (count == 0)
		return 0;
	/* one value is every side, two are vertical and horizontal */
	px = count == 1 ? vals[0] : vals[1];
	if (px < 0)
		px = 0;
	if (px > 12)
		px = 12;
	return px + 1; /* 0 means "not set", so a 0 length is 1 */
}

static void decl_parse(CssBox *b, const char *s, size_t len)
{
	char prop[32];
	char val[96];
	size_t i = 0;

	while (i < len) {
		size_t start = i;
		size_t colon;
		size_t end;
		const char *p;
		size_t n;

		while (i < len && s[i] != ';' && s[i] != '}')
			i++;
		end = i;
		if (i < len)
			i++; /* the ';' or '}' */

		while (start < end && isspace((unsigned char)s[start]))
			start++;
		while (end > start && isspace((unsigned char)s[end - 1]))
			end--;
		colon = start;
		while (colon < end && s[colon] != ':')
			colon++;
		if (colon == end)
			continue;
		copy_low(prop, sizeof(prop), s + start, colon - start);
		p = s + colon + 1;
		n = end - colon - 1;
		while (n > 0 && isspace((unsigned char)*p)) {
			p++;
			n--;
		}
		while (n > 0 && isspace((unsigned char)p[n - 1]))
			n--;
		copy_low(val, sizeof(val), p, n);

		if (strcmp(prop, "display") == 0) {
			if (strcmp(val, "none") == 0)
				b->flags |= CSS_HIDE;
			else if (strcmp(val, "block") == 0 ||
				 strcmp(val, "flex") == 0 ||
				 strcmp(val, "grid") == 0 ||
				 strcmp(val, "table") == 0)
				b->set |= CSS_SET_DISPLAY;
		} else if (strcmp(prop, "visibility") == 0) {
			if (strcmp(val, "hidden") == 0)
				b->flags |= CSS_HIDE;
		} else if (strcmp(prop, "font-weight") == 0) {
			if (strcmp(val, "bold") == 0 || strcmp(val, "bolder") == 0 ||
			    val[0] >= '6')
				b->flags |= CSS_BOLD;
		} else if (strcmp(prop, "font-size") == 0) {
			if (strcmp(val, "small") == 0 || strcmp(val, "x-small") == 0 ||
			    strcmp(val, "smaller") == 0)
				b->flags |= CSS_SMALL;
			else if (strcmp(val, "large") == 0 ||
				 strcmp(val, "x-large") == 0 ||
				 strcmp(val, "larger") == 0)
				b->flags |= CSS_BIG;
			else
				b->flags |= size_flags(val);
		} else if (strcmp(prop, "color") == 0) {
			unsigned int c;

			if (parse_color(p, n, &c)) {
				b->fg = c;
				b->set |= CSS_SET_FG;
			}
		} else if (strcmp(prop, "background") == 0 ||
			   strcmp(prop, "background-color") == 0) {
			unsigned int c;

			if (strcmp(val, "none") == 0) {
				/* no background */
			} else if (value_color(val, strlen(val), &c)) {
				b->bg = c; /* "background: #fff url(...)" keeps the colour */
				b->set |= CSS_SET_BG;
			}
		} else if (strcmp(prop, "border") == 0 ||
			   strcmp(prop, "border-color") == 0 ||
			   strcmp(prop, "border-top") == 0 ||
			   strcmp(prop, "border-bottom") == 0 ||
			   strcmp(prop, "border-left") == 0) {
			int bw = 1;
			unsigned int c;
			char word[16];
			size_t len = strlen(val);
			size_t dp = 0;
			size_t w;
			int px;

			/* "1px solid #123" and "solid 1px #123" both hold a size */
			while (dp < len && (val[dp] < '0' || val[dp] > '9'))
				dp++;
			w = first_word(val, len, word, sizeof(word));
			px = dp < len ? css_length(val + dp, len - dp) : css_length(val, w);

			if (px >= 0) {
				bw = px;
				if (value_color(val, strlen(val), &c))
					b->border = c;
				else if (!(b->set & CSS_SET_BORDER))
					b->border = 0x8A8A96;
			} else if (strcmp(val, "none") == 0) {
				bw = 0;
			} else if (parse_color(p, n, &c)) {
				b->border = c;
				bw = b->bw ? b->bw : 1;
			}
			if (strstr(val, "dashed") || strstr(val, "dotted"))
				; /* drawn as a solid line */
			if (bw > 2)
				bw = 2;
			b->bw = (unsigned char)bw;
			if (bw > 0)
				b->set |= CSS_SET_BORDER;
		} else if (strcmp(prop, "padding") == 0 ||
			   strcmp(prop, "padding-left") == 0 ||
			   strcmp(prop, "padding-inline-start") == 0) {
			int px = box_len(p, n);

			if (px > 0) {
				b->pad = (unsigned char)(px - 1);
				b->set |= CSS_SET_PAD;
			}
		} else if (strcmp(prop, "margin") == 0 ||
			   strcmp(prop, "margin-left") == 0) {
			int px = box_len(p, n);

			if (px > 0) {
				b->margin = (unsigned char)(px - 1);
				b->set |= CSS_SET_MARGIN;
			}
		} else if (strcmp(prop, "max-width") == 0 ||
			   strcmp(prop, "width") == 0) {
			if (strcmp(val, "100%") == 0 ||
			    strcmp(val, "auto") == 0 ||
			    strcmp(val, "none") == 0) {
				/* the full column */
			} else {
				int px = css_length(p, n);
				int pct = 0;

				if (strstr(val, "%"))
					pct = atoi(val);
				else if (px > 0)
					pct = (int)(px * 100.0 / CSS_PAGE_W + 0.5);
				if (pct > 0) {
					if (pct > 100)
						pct = 100;
					if (pct < 25)
						pct = 25;
					b->maxW = (unsigned char)pct;
					b->set |= CSS_SET_MAXW;
				}
			}
		} else if (strcmp(prop, "text-align") == 0) {
			if (strcmp(val, "center") == 0) {
				b->align = 1;
				b->set |= CSS_SET_ALIGN;
			} else if (strcmp(val, "right") == 0) {
				b->align = 2;
				b->set |= CSS_SET_ALIGN;
			} else if (strcmp(val, "left") == 0 ||
				   strcmp(val, "justify") == 0 ||
				   strcmp(val, "start") == 0) {
				b->align = 0;
				b->set |= CSS_SET_ALIGN;
			}
		}
	}
}

int css_declarations(const char *s, size_t len)
{
	CssBox b;

	memset(&b, 0, sizeof(b));
	decl_parse(&b, s, len);
	return b.flags;
}

/* One simple selector into a rule. 0 when it needs a page layout we lack. */
static int selector_add(Rule *r, const char *s, size_t n)
{
	char low[64];
	size_t i = 0;
	int any = 0;

	copy_low(low, sizeof(low), s, n);
	if (!low[0])
		return 0;

	if (low[0] == '*' && low[1] == 0)
		return 1; /* every element */
	while (i < n) {
		size_t j = i;
		char kind;

		while (j < n && (isalnum((unsigned char)low[j]) || low[j] == '-' ||
				 low[j] == '_'))
			j++;
		if (j == i) {
			kind = low[j];
			j++;
			if (kind != '#' && kind != '.')
				return 0; /* a space, a > or a : is too much */
			any = 1;
			/* the value follows */
			{
				size_t k = j;

				while (k < n && (isalnum((unsigned char)low[k]) ||
						 low[k] == '-' || low[k] == '_'))
					k++;
				if (k == j)
					return 0;
				if (kind == '#')
					copy_low(r->id, sizeof(r->id), low + j, k - j);
				else
					copy_low(r->cls, sizeof(r->cls), low + j, k - j);
				j = k;
			}
		} else {
			copy_low(r->tag, sizeof(r->tag), low + i, j - i);
			if (r->tag[0] == 0)
				return 0;
		}
		any = 1;
		i = j;
	}
	return any;
}

static void block_add(const char *css, size_t len)
{
	size_t i = 0;

	while (i < len && sRuleCount < CSS_MAX_RULES) {
		size_t selStart, selEnd, bodyStart, bodyEnd;
		char sel[256];
		char *part;
		Rule base;

		/* selector up to '{' */
		selStart = i;
		while (i < len && css[i] != '{' && css[i] != '}')
			i++;
		selEnd = i;
		if (i >= len)
			break;
		if (css[i] == '}') {
			i++;
			continue;
		}
		i++; /* the '{' */

		if (selEnd > selStart) {
			size_t k = selStart;

			while (k < selEnd && isspace((unsigned char)css[k]))
				k++;
			if (k < selEnd && css[k] == '@') {
				/* @media and friends: skip the whole block */
				int depth = 1;

				while (i < len && depth > 0) {
					if (css[i] == '{')
						depth++;
					else if (css[i] == '}')
						depth--;
					i++;
				}
				continue;
			}
		}

		bodyStart = i;
		while (i < len && css[i] != '}')
			i++;
		bodyEnd = i;
		if (i < len)
			i++;

		if (selEnd <= selStart)
			continue;

		memset(&base, 0, sizeof(base));
		copy_low(sel, sizeof(sel), css + selStart, selEnd - selStart);

		/* one rule may list many selectors, split by ',' */
		part = sel;
		while (part && sRuleCount < CSS_MAX_RULES) {
			char *comma = strchr(part, ',');
			size_t pn;
			Rule r;

			if (comma)
				*comma = 0;
			pn = strlen(part);
			while (pn > 0 && isspace((unsigned char)part[pn - 1]))
				part[--pn] = 0;
			{
				char *q = part;

				while (*q && isspace((unsigned char)*q))
					q++;
				r = base;
				if (selector_add(&r, q, strlen(q))) {
					CssBox box;

					memset(&box, 0, sizeof(box));
					decl_parse(&box, css + bodyStart,
						   bodyEnd - bodyStart);
					if (box.flags || box.set) {
						r.box = box;
						sRules[sRuleCount] = r;
						sRuleCount++;
					}
				}
			}
			part = comma ? comma + 1 : NULL;
		}
	}
}

/* Find one word in a page window; returns index or npos. */
static size_t find_ci(const char *h, size_t n, const char *word, size_t from)
{
	size_t wl = strlen(word);
	size_t i;

	if (wl == 0 || n < wl)
		return (size_t)-1;
	for (i = from; i + wl <= n; i++) {
		size_t k;

		for (k = 0; k < wl; k++) {
			if (tolower((unsigned char)h[i + k]) !=
			    tolower((unsigned char)word[k]))
				break;
		}
		if (k == wl)
			return i;
	}
	return (size_t)-1;
}

void css_load_file(const char *path)
{
	FILE *f;
	char *buf;
	size_t cap = 256 * 1024;
	size_t n = 0;
	size_t i;
	char *block = (char *)malloc(CSS_BLOCK_MAX + 1);
	size_t blockLen = 0;
	int inStyle = 0;
	size_t total = 0;

	if (!path || !block)
		return;
	f = fopen(path, "rb");
	if (!f) {
		free(block);
		return;
	}
	buf = (char *)malloc(cap + 1);
	if (!buf) {
		fclose(f);
		free(block);
		return;
	}
	while (n < cap) {
		size_t got = fread(buf + n, 1, cap - n, f);

		if (got == 0)
			break;
		n += got;
	}
	buf[n] = 0;
	fclose(f);

	i = 0;
	while (i < n) {
		if (!inStyle) {
			size_t at = find_ci(buf, n, "<style", i);

			if (at == (size_t)-1)
				break;
			i = at + 6;
			while (i < n && buf[i] != '>')
				i++;
			if (i < n)
				i++;
			inStyle = 1;
			blockLen = 0;
			block[0] = 0;
		} else {
			size_t at = find_ci(buf, n, "</style", i);

			if (at == (size_t)-1)
				at = n;
			{
				size_t take = at - i;
				size_t room = CSS_BLOCK_MAX - blockLen;

				if (take > room)
					take = room;
				memcpy(block + blockLen, buf + i, take);
				blockLen += take;
				block[blockLen] = 0;
				if (total + blockLen <= CSS_TOTAL_MAX)
					block_add(block, blockLen);
				total += blockLen;
			}
			i = at + 7;
			/* skip the '>' of the close tag */
			while (i < n && buf[i] != '>')
				i++;
			if (i < n)
				i++;
			inStyle = 0;
			blockLen = 0;
		}
		if (total >= CSS_TOTAL_MAX)
			break;
	}
	free(buf);
	free(block);
}

/* The value of key="..." inside a start tag, in small letters. */
static int attr_get(const char *t, size_t len, const char *key, char *out,
		    size_t cap)
{
	size_t klen = strlen(key);
	size_t i = 0;

	out[0] = 0;
	while (i + klen < len) {
		size_t j;
		size_t n = 0;
		char quote = 0;

		if (!(t[i] == ' ' || t[i] == '\t' || t[i] == '\n' || t[i] == '\r') &&
		    i != 0) {
			i++;
			continue;
		}
		j = i;
		while (j < len && (t[j] == ' ' || t[j] == '\t' || t[j] == '\n' ||
				   t[j] == '\r'))
			j++;
		{
			size_t k;

			if (j + klen >= len)
				break;
			for (k = 0; k < klen; k++) {
				if (tolower((unsigned char)t[j + k]) != key[k])
					break;
			}
			if (k != klen) {
				i = j + 1;
				continue;
			}
			j += klen;
			while (j < len && (t[j] == ' ' || t[j] == '\t'))
				j++;
			if (j >= len || t[j] != '=') {
				i = j;
				continue;
			}
			j++;
			while (j < len && (t[j] == ' ' || t[j] == '\t'))
				j++;
			if (j < len && (t[j] == '"' || t[j] == '\''))
				quote = t[j++];
			while (j < len && n + 1 < cap) {
				if (quote && t[j] == quote)
					break;
				if (!quote && (t[j] == ' ' || t[j] == '\t' ||
					       t[j] == '>' || t[j] == '\n' ||
					       t[j] == '\r'))
					break;
				out[n++] = (char)tolower((unsigned char)t[j++]);
			}
			out[n] = 0;
			return 1;
		}
	}
	return 0;
}

/* 1 when the rule names this element. */
static int rule_matches(const Rule *r, const char *name, const char *id,
			const char *cls)
{
	if (r->tag[0] && strcmp(r->tag, name) != 0)
		return 0;
	if (r->id[0] && strcmp(r->id, id) != 0)
		return 0;
	if (r->cls[0] && !css_class_has(cls, r->cls))
		return 0;
	return 1;
}

/* Add the parts that the page set. A later rule or the style attribute
 * replaces an earlier value. */
static void box_merge(CssBox *dst, const CssBox *src)
{
	dst->flags |= src->flags;
	if (src->set & CSS_SET_FG) {
		dst->fg = src->fg;
		dst->set |= CSS_SET_FG;
	}
	if (src->set & CSS_SET_BG) {
		dst->bg = src->bg;
		dst->set |= CSS_SET_BG;
	}
	if (src->set & CSS_SET_BORDER) {
		dst->border = src->border;
		dst->bw = src->bw;
		dst->set |= CSS_SET_BORDER;
	}
	if (src->set & CSS_SET_PAD) {
		dst->pad = src->pad;
		dst->set |= CSS_SET_PAD;
	}
	if (src->set & CSS_SET_MARGIN) {
		dst->margin = src->margin;
		dst->set |= CSS_SET_MARGIN;
	}
	if (src->set & CSS_SET_ALIGN) {
		dst->align = src->align;
		dst->set |= CSS_SET_ALIGN;
	}
	if (src->set & CSS_SET_MAXW) {
		dst->maxW = src->maxW;
		dst->set |= CSS_SET_MAXW;
	}
	if (src->set & CSS_SET_DISPLAY)
		dst->set |= CSS_SET_DISPLAY;
}

void css_element_box(const char *name, const char *attrs, size_t len, CssBox *out)
{
	char id[64];
	char cls[128];
	char style[512];
	int i;

	memset(out, 0, sizeof(*out));
	if (!name)
		return;
	id[0] = 0;
	cls[0] = 0;
	style[0] = 0;
	attr_get(attrs, len, "id", id, sizeof(id));
	attr_get(attrs, len, "class", cls, sizeof(cls));
	attr_get(attrs, len, "style", style, sizeof(style));

	for (i = 0; i < sRuleCount; i++) {
		if (rule_matches(&sRules[i], name, id, cls))
			box_merge(out, &sRules[i].box);
	}
	if (style[0]) {
		CssBox own;

		memset(&own, 0, sizeof(own));
		decl_parse(&own, style, strlen(style));
		box_merge(out, &own);
	}
}

int css_element(const char *name, const char *attrs, size_t len)
{
	CssBox b;

	css_element_box(name, attrs, len, &b);
	return b.flags;
}
