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

/* Set when a page could not be built because the heap is full: the caller
 * shows a memory message, not an SD card message. */
static int sOom;
/* the address pool is defined below the picture reader */
static const char *url_intern(HtmlDoc *doc, const char *url);

int html_out_of_memory(void)
{
	return sOom;
}
#include "css.h"

#include "block.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "text.h"
#include "url.h"


#define LINE_CAP     512
#define NON_ASCII_W  11.0f

static float sCharW[128];
static float sMaxW = 378.0f;
static int sBlockMode = 0;
static int sReader = 0;

void html_set_reader(int on)
{
	sReader = on ? 1 : 0;
}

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
		char *np;

		/* a very long line grows by 1 MB steps, not by doubling to 16 MB */
		if (b->cap >= (1u << 20))
			nc = b->cap + (1u << 20);
		np = (char *)realloc(b->p, nc);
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
	FILE *out;      /* the plain text goes to this file, not to the RAM */
	size_t outLen;  /* bytes written */
	int outErr;     /* a write failed: the card is full or gone */
	char lastOut;   /* the last byte written */
	char prevOut;   /* the byte before that */
	Buf title;
	HtmlDoc *doc;
	const char *base;
	int link;      /* index of the open link, or -1 */
	int lastSpace;
	FormState form;
	int formScore; /* score of the form already kept in the document */
	char (*want)[HTML_NAME_MAX]; /* section names this page links to */
	int wantCount;
	int wantCap;   /* slots in want, at most HTML_MAX_ANCHORS */
	int skip;      /* 0 none, 1 raw text element, 2 comment */
	char skipName[12];
	int latin1;    /* the page charset converts bytes over 0x7F */
	int first;     /* the next part starts the file, so drop a BOM */
	int pre;       /* inside <pre>: spaces and line breaks stay */
	int indent;    /* list, quote and table depth, 0..3 */
	int cells;     /* cells already written on this table row */
	unsigned char curStyle;
	int reader;    /* 1 when menus, sidebars and footers are dropped */
	char dropName[4][12]; /* open parts that are being dropped */
	int dropCount[4];
	int dropTop;   /* -1 when nothing is dropped */
	/* CSS text styles of the open elements, combined down the tree */
	char cssName[20][12];
	unsigned char cssBits[20];
	int cssTop;
	unsigned char *styles; /* one style byte for each line of text */
	int styleLen;
	int styleCap;
	/* visual containers that are open, so a close tag ends the right one */
	char boxName[16][12];
	int boxIdx[16];
	float boxX[16];   /* left edge of the content inside the box */
	float boxR[16];   /* right edge of the content inside the box */
	int boxTop;
	int boxFresh;     /* the line after a box start takes no extra break */
	int headLevel;    /* 1..6 while the words of a heading are read */
	int headLen;
	char headText[72];
	size_t headPos;   /* where the heading starts in the plain text */
} Ctx;

/* Grow the style array so one more line fits. */
static void style_room(Ctx *c)
{
	unsigned char *p;
	int nc;

	if (c->styleLen < c->styleCap)
		return;
	nc = c->styleCap ? c->styleCap * 2 : 256;
	if (nc > HTML_MAX_LINES + 1)
		nc = HTML_MAX_LINES + 1;
	if (nc <= c->styleCap)
		return;
	p = (unsigned char *)realloc(c->styles, (size_t)nc);
	if (!p)
		return;
	c->styles = p;
	c->styleCap = nc;
}

/* The text size and weight that CSS gives the open part of the page. */
static unsigned char css_bits(const Ctx *c)
{
	if (c->cssTop > 0)
		return c->cssBits[c->cssTop - 1];
	return 0;
}

static void style_push(Ctx *c)
{
	style_room(c);
	if (c->styleLen < c->styleCap)
		c->styles[c->styleLen++] = (unsigned char)(c->curStyle | css_bits(c));
}

/* Set the style of the line that is being written. A break may not have
 * added the line yet, so the last line is changed too. */
static void style_set(Ctx *c, unsigned char st)
{
	c->curStyle = st;
	if (c->styleLen > 0)
		c->styles[c->styleLen - 1] = (unsigned char)(st | css_bits(c));
}

static char sTmpPath[96] = "plain.tmp";

void html_set_tmp_path(const char *path)
{
	if (path && path[0])
		snprintf(sTmpPath, sizeof(sTmpPath), "%s", path);
}

static void emit_putc(Ctx *c, char ch)
{
	if (!c->out) {
		c->outErr = 1;
		return;
	}
	if (fputc((unsigned char)ch, c->out) == EOF) {
		c->outErr = 1;
		return;
	}
	c->prevOut = c->lastOut;
	c->lastOut = ch;
	c->outLen++;
	if (c->headLevel > 0 && (unsigned char)ch >= 32 &&
	    c->headLen + 1 < (int)sizeof(c->headText))
		c->headText[c->headLen++] = ch;
}

/* One byte of the text already written, for the link trims. */
static int emit_get(Ctx *c, size_t pos)
{
	int ch;

	if (!c->out || fseek(c->out, (long)pos, SEEK_SET) != 0)
		return -1;
	ch = fgetc(c->out);
	fseek(c->out, 0, SEEK_END);
	return ch;
}

static void emit_space(Ctx *c)
{
	if (c->lastSpace || c->outLen == 0)
		return;
	if (c->lastOut == '\n')
		return;
	emit_putc(c, ' ');
	c->lastSpace = 1;
}

/* A line break that stays, used inside <pre>. */
/* Remember a picture so the layout can give it a line of its own. */
/* Sizes that the browser learned from the decoded picture itself. */
#define IMG_SIZE_CACHE 24
static struct {
	char url[512];
	int w, h;
} sImgSize[IMG_SIZE_CACHE];
static int sImgSizeCount;

void html_clear_image_sizes(void)
{
	sImgSizeCount = 0;
}

int html_add_image_size(const char *url, int w, int h)
{
	int i;

	if (!url || !url[0] || w <= 0 || h <= 0)
		return 0;
	for (i = 0; i < sImgSizeCount; i++) {
		if (strcmp(sImgSize[i].url, url) == 0) {
			int changed = sImgSize[i].w != w || sImgSize[i].h != h;

			sImgSize[i].w = w;
			sImgSize[i].h = h;
			return changed;
		}
	}
	if (sImgSizeCount == IMG_SIZE_CACHE) {
		memmove(&sImgSize[0], &sImgSize[1],
			sizeof(sImgSize[0]) * (IMG_SIZE_CACHE - 1));
		sImgSizeCount--;
	}
	memset(&sImgSize[sImgSizeCount], 0, sizeof(sImgSize[0]));
	snprintf(sImgSize[sImgSizeCount].url, sizeof(sImgSize[0].url), "%s", url);
	sImgSize[sImgSizeCount].w = w;
	sImgSize[sImgSizeCount].h = h;
	sImgSizeCount++;
	return 1;
}

static int cached_size(const char *url, int *w, int *h)
{
	int i;

	if (!url || !url[0])
		return 0;
	for (i = 0; i < sImgSizeCount; i++) {
		if (strcmp(sImgSize[i].url, url) == 0) {
			*w = sImgSize[i].w;
			*h = sImgSize[i].h;
			return 1;
		}
	}
	return 0;
}

static void add_image(Ctx *c, int link, size_t pos, size_t end, const char *alt,
		      int w, int h, const char *src)
{
	HtmlDoc *doc = c->doc;
	HtmlImage *im;

	if (link < 0 || doc->imgCount >= HTML_MAX_IMGS)
		return;
	/* The picture table starts small: a page with two pictures must
	 * not pay for the 128 a big page may use. */
	if (doc->imgCount >= doc->imgCap) {
		int nc = doc->imgCap ? doc->imgCap * 2 : 8;
		HtmlImage *ni;

		if (nc > HTML_MAX_IMGS)
			nc = HTML_MAX_IMGS;
		ni = (HtmlImage *)realloc(doc->imgs,
					  sizeof(HtmlImage) * (size_t)nc);
		if (!ni)
			return;
		doc->imgs = ni;
		doc->imgCap = nc;
	}
	im = &doc->imgs[doc->imgCount];
	memset(im, 0, sizeof(*im));
	im->link = link;
	/* the same picture on a page is one address, held by the pool */
	im->src = url_intern(doc, src ? src : "");
	if (!im->src)
		return;
	doc->imgCount++;
	im->pos = pos;
	im->end = end;
	im->line = -1;
	snprintf(im->alt, sizeof(im->alt), "%s", (alt && alt[0]) ? alt : "image");
	im->declared = (w > 0 || h > 0) ? 1 : 0;
	if (w <= 0 && h <= 0) {
		int cw = 0, ch = 0;

		/* a picture that was decoded before keeps its real shape */
		if (cached_size(src, &cw, &ch)) {
			w = cw;
			h = ch;
		}
	}

	/* A small picture, such as an icon, takes its own small place in the
	 * text. A big picture keeps a line of its own, but the line is only
	 * as tall as the picture, not more. A page often gives only one side;
	 * for a small picture the other side is most likely the same, because
	 * an icon is square. */
	if (w > 0 && h > 0) {
		if (w <= HTML_IMG_FLOW && h <= HTML_IMG_FLOW) {
			im->flow = 1;
			im->boxW = w;
			im->boxH = h;
		} else {
			float sc = 1.0f;

			if ((float)w > HTML_IMG_BOX_W)
				sc = HTML_IMG_BOX_W / (float)w;
			if ((float)h * sc > HTML_IMG_LINE_H)
				sc = HTML_IMG_LINE_H / (float)h;
			im->boxW = (int)((float)w * sc + 0.5f);
			im->boxH = (int)((float)h * sc + 0.5f);
		}
	} else if (w > 0 && w <= HTML_IMG_FLOW) {
		im->flow = 1;
		im->boxW = w;
		im->boxH = w;
	} else if (h > 0 && h <= HTML_IMG_FLOW) {
		im->flow = 1;
		im->boxW = h;
		im->boxH = h;
	} else {
		/* one big side or no size: the picture gets the wide box, and
		 * the picture itself keeps its shape inside it */
		im->boxW = (w > 0 && w < (int)HTML_IMG_BOX_W) ? w : (int)HTML_IMG_BOX_W;
		im->boxH = (h > 0 && h < (int)HTML_IMG_LINE_H) ? h : (int)HTML_IMG_LINE_H;
	}
	if (im->boxW < 4)
		im->boxW = 4;
	if (im->boxH < 4)
		im->boxH = 4;
}

static void emit_hard_break(Ctx *c)
{
	emit_putc(c, '\n');
	style_push(c);
	c->lastSpace = 1;
}

static void emit_run(Ctx *c, const char *s, size_t n)
{
	size_t i;

	/* A line may already hold text of another part: the style of the part
	 * that writes now counts too. */
	if (c->styleLen > 0 && n > 0)
		c->styles[c->styleLen - 1] |= css_bits(c);

	if (c->pre) {
		for (i = 0; i < n; i++) {
			unsigned char ch = (unsigned char)s[i];

			if (ch == '\r')
				continue;
			if (ch == '\n') {
				emit_hard_break(c);
				continue;
			}
			if (ch == '\t') {
				emit_putc(c, ' ');
				emit_putc(c, ' ');
				c->lastSpace = 1;
				continue;
			}
			emit_putc(c, (char)ch);
			c->lastSpace = (ch == ' ');
		}
		return;
	}

	for (i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)s[i];
		if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' ||
		    ch == '\f' || ch == '\v') {
			emit_space(c);
			continue;
		}
		emit_putc(c, (char)ch);
		c->lastSpace = 0;
	}
}

/* End the current line. At most one blank line between blocks. */
static void emit_break(Ctx *c)
{
	size_t n = c->outLen;

	if (n == 0)
		return;
	if (c->boxFresh) {
		/* the tag that follows the box start needs no second break */
		c->boxFresh = 0;
		return;
	}
	if (n >= 2 && c->lastOut == '\n' && c->prevOut == '\n')
		return;
	/* a heading that runs across a <br> keeps a space between words */
	if (c->headLevel > 0 && c->headLen > 0 &&
	    c->headLen + 1 < (int)sizeof(c->headText) &&
	    c->headText[c->headLen - 1] != ' ')
		c->headText[c->headLen++] = ' ';
	emit_putc(c, '\n');
	style_push(c);
	{
		int k;

		for (k = 0; k < c->indent * 2; k++)
			emit_putc(c, ' ');
	}
	c->lastSpace = 1;
}

/* Add one container to the document and return its index. */
static int doc_add_box(HtmlDoc *doc, const CssBox *css, float x, float w)
{
	HtmlBox *nb;
	HtmlBox *b;

	if (doc->boxCount >= HTML_MAX_BOXES)
		return -1;
	nb = (HtmlBox *)realloc(doc->boxes,
				 sizeof(HtmlBox) * (size_t)(doc->boxCount + 1));
	if (!nb)
		return -1;
	doc->boxes = nb;
	b = &doc->boxes[doc->boxCount];
	memset(b, 0, sizeof(*b));
	b->startLine = -1;
	b->endLine = -1;
	b->x = x;
	b->w = w;
	b->pad = (float)css->pad;
	b->fg = (css->set & CSS_SET_FG) ? css->fg : 0;
	b->hasFg = (css->set & CSS_SET_FG) ? 1 : 0;
	b->bg = (css->set & CSS_SET_BG) ? css->bg : 0;
	b->border = (css->set & CSS_SET_BORDER) ? css->border : 0;
	b->bw = (css->set & CSS_SET_BORDER) ? css->bw : 0;
	b->align = (css->set & CSS_SET_ALIGN) ? css->align : 0;
	return doc->boxCount++;
}

/* A box start or end marker in the text: 0x01 and 0x02 never start a
 * UTF-8 character, so the layout can tell them apart. */
static void emit_marker(Ctx *c, int kind, int idx)
{
	if (!c->out)
		return;
	fputc(kind, c->out);
	fputc(idx & 0xFF, c->out);
	c->outLen += 2;
}

/* The padding and margin that a block gets by default. */
static void default_box(const char *name, CssBox *b)
{
	if (strcmp(name, "pre") == 0) {
		if (!(b->set & CSS_SET_BG)) {
			b->bg = 0x15151D;
			b->set |= CSS_SET_BG;
		}
		if (!(b->set & CSS_SET_BORDER)) {
			b->border = 0x33333F;
			b->bw = 1;
			b->set |= CSS_SET_BORDER;
		}
		if (!(b->set & CSS_SET_PAD)) {
			b->pad = 5;
			b->set |= CSS_SET_PAD;
		}
	} else if (strcmp(name, "blockquote") == 0) {
		if (!(b->set & CSS_SET_BORDER)) {
			b->border = 0x3C3C4A;
			b->bw = 2;
			b->set |= CSS_SET_BORDER;
		}
		if (!(b->set & CSS_SET_PAD)) {
			b->pad = 6;
			b->set |= CSS_SET_PAD;
		}
	} else if (strcmp(name, "th") == 0) {
		if (!(b->set & CSS_SET_BG)) {
			b->bg = 0x20202A;
			b->set |= CSS_SET_BG;
		}
	} else if (strcmp(name, "td") == 0) {
		if (!(b->set & CSS_SET_BG)) {
			b->bg = 0x171720;
			b->set |= CSS_SET_BG;
		}
	} else if (strcmp(name, "tr") == 0) {
		if (!(b->set & CSS_SET_BORDER)) {
			b->border = 0x3A3A46;
			b->bw = 1;
			b->set |= CSS_SET_BORDER;
		}
		if (!(b->set & CSS_SET_PAD)) {
			b->pad = 2;
			b->set |= CSS_SET_PAD;
		}
	} else if (strcmp(name, "button") == 0) {
		if (!(b->set & CSS_SET_BG)) {
			b->bg = 0x2B3260;
			b->set |= CSS_SET_BG;
		}
		if (!(b->set & CSS_SET_BORDER)) {
			b->border = 0x5766B0;
			b->bw = 1;
			b->set |= CSS_SET_BORDER;
		}
		if (!(b->set & CSS_SET_PAD)) {
			b->pad = 4;
			b->set |= CSS_SET_PAD;
		}
	}
}

/* Every tag the reader cares about has a small number. One hash of the
 * name then replaces the long chains of strcmp that the parser ran for
 * every tag of the page. */
enum {
	T_NONE = 0, T_A, T_ASIDE, T_ARTICLE, T_BODY, T_BLOCKQUOTE, T_BR,
	T_BUTTON, T_CAPTION, T_CENTER, T_DD, T_DETAILS, T_DIV, T_DL, T_DT,
	T_FIELDSET, T_FIGCAPTION, T_FIGURE, T_FOOTER, T_FORM, T_H1, T_H2,
	T_H3, T_H4, T_H5, T_H6, T_HEAD, T_HEADER, T_HR, T_HTML, T_LI, T_MAIN,
	T_NAV, T_OL, T_P, T_PRE, T_SECTION, T_SCRIPT, T_STYLE, T_SUMMARY,
	T_SVG, T_TABLE, T_TBODY, T_TD, T_TEMPLATE, T_TFOOT, T_TH, T_THEAD,
	T_TITLE, T_TR, T_UL
};

/* FNV-1a over the lower case tag name, then a jump table. */
static int tag_id(const char *n)
{
	unsigned int h = 2166136261u;

	while (*n) {
		h ^= (unsigned char)*n++;
		h *= 16777619u;
	}
	switch (h) {
	case 0xE40C292Cu: return T_A;
	case 0xDBC0DCC7u: return T_ASIDE;
	case 0x17676759u: return T_ARTICLE;
	case 0xDBAA7975u: return T_BODY;
	case 0xE18D189Eu: return T_BLOCKQUOTE;
	case 0x4F2BC4B5u: return T_BR;
	case 0x43B27471u: return T_BUTTON;
	case 0xEF131C65u: return T_CAPTION;
	case 0x058C4484u: return T_CENTER;
	case 0x5D1CD035u: return T_DD;
	case 0x5967F3A5u: return T_DETAILS;
	case 0xE562AB48u: return T_DIV;
	case 0x651CDCCDu: return T_DL;
	case 0x4D1CB705u: return T_DT;
	case 0x94C91BFDu: return T_FIELDSET;
	case 0xB72FCA95u: return T_FIGCAPTION;
	case 0x61A6D509u: return T_FIGURE;
	case 0x114985B2u: return T_FOOTER;
	case 0x4058C747u: return T_FORM;
	case 0x903B3592u: return T_H1;
	case 0x8F3B33FFu: return T_H2;
	case 0x8E3B326Cu: return T_H3;
	case 0x8D3B30D9u: return T_H4;
	case 0x8C3B2F46u: return T_H5;
	case 0x8B3B2DB3u: return T_H6;
	case 0x32694BC3u: return T_HEAD;
	case 0xE488D460u: return T_HEADER;
	case 0x4F3ACF3Fu: return T_HR;
	case 0xD775A7D0u: return T_HTML;
	case 0x4031BD46u: return T_LI;
	case 0xEA90E208u: return T_MAIN;
	case 0x178EEDF2u: return T_NAV;
	case 0x633432F6u: return T_OL;
	case 0xF50C43EFu: return T_P;
	case 0x4A7AB7E6u: return T_PRE;
	case 0xFCDD0CCCu: return T_SECTION;
	case 0x203E6FAAu: return T_SCRIPT;
	case 0xAC307ED6u: return T_STYLE;
	case 0x10A44713u: return T_SUMMARY;
	case 0xE7478EA1u: return T_SVG;
	case 0x4A9C9BDFu: return T_TABLE;
	case 0x8B7CD36Bu: return T_TBODY;
	case 0x3D454045u: return T_TD;
	case 0x694AAA0Bu: return T_TEMPLATE;
	case 0xBFB4741Bu: return T_TFOOT;
	case 0x41454691u: return T_TH;
	case 0xAA108E99u: return T_THEAD;
	case 0x9865B509u: return T_TITLE;
	case 0x47455003u: return T_TR;
	case 0x5F433734u: return T_UL;
	default: return T_NONE;
	}
}

static int is_block_tag(const char *n);

/* 1 when the open box ends at this tag, because HTML lets the page leave
 * the close tag out. */
static int box_ends_here(const char *open, const char *tag)
{
	int t = tag_id(tag);

	switch (tag_id(open)) {
	case T_P:
	case T_A:
		return is_block_tag(tag);
	case T_LI:
		return t == T_LI || t == T_UL || t == T_OL;
	case T_TD:
	case T_TH:
		return t == T_TD || t == T_TH || t == T_TR || t == T_TABLE;
	case T_TR:
		return t == T_TR || t == T_TABLE;
	case T_DT:
	case T_DD:
		return t == T_DT || t == T_DD || t == T_DL;
	default:
		return 0;
	}
}

/* The tags that may bring a box. */
static int is_box_tag(const char *n)
{
	switch (tag_id(n)) {
	case T_DIV: case T_SECTION: case T_HEADER: case T_FOOTER: case T_NAV:
	case T_ARTICLE: case T_ASIDE: case T_MAIN: case T_BLOCKQUOTE:
	case T_PRE: case T_TABLE: case T_FORM: case T_FIELDSET: case T_FIGURE:
	case T_FIGCAPTION: case T_UL: case T_OL: case T_LI: case T_DL: case T_DT:
	case T_DD: case T_P: case T_H1: case T_H2: case T_H3: case T_H4:
	case T_H5: case T_H6: case T_TR: case T_BUTTON:
		return 1;
	default:
		return 0;
	}
}

/* 1 when the box changes what the reader sees. */
static int box_visible(const CssBox *b)
{
	return (b->set & (CSS_SET_BG | CSS_SET_BORDER | CSS_SET_PAD |
			  CSS_SET_MARGIN | CSS_SET_ALIGN | CSS_SET_MAXW |
			  CSS_SET_FG)) != 0;
}

/* Start or end the visual box of one tag. Returns 1 when the tag closed a
 * box, so the caller skips its own handling of the tag. */
static int attr_get(const char *t, size_t len, const char *attr, char *out,
		    size_t outSize);
static void link_close(Ctx *c);

/* A link with class btn, button or badge draws as a small button. */
static int is_badge_link(const char *name, const char *attrs, size_t attrLen)
{
	char cls[256];

	if (strcmp(name, "a") != 0)
		return 0;
	if (!attr_get(attrs, attrLen, "class", cls, sizeof(cls)))
		return 0;
	return css_class_has(cls, "btn") || css_class_has(cls, "button") ||
	       css_class_has(cls, "badge");
}

/* Close the innermost box. A badge box also holds its link, so the link
 * ends here and not at the end of the page. */
static void box_close_one(Ctx *c)
{
	c->boxTop--;
	if (strcmp(c->boxName[c->boxTop], "a") == 0)
		link_close(c);
	emit_marker(c, 2, c->boxIdx[c->boxTop]);
	emit_break(c);
	if (strcmp(c->boxName[c->boxTop], "tr") == 0)
		c->cells = 0; /* the next row counts its cells again */
}

static int box_tag(Ctx *c, const char *name, const char *attrs, size_t attrLen,
		   int closing)
{
	int badge = is_badge_link(name, attrs, attrLen);

	if (!is_box_tag(name) && !badge) {
		/* a badge link closes the box that its open tag made */
		if (!closing || c->boxTop <= 0 ||
		    strcmp(c->boxName[c->boxTop - 1], name) != 0)
			return 0;
	}
	if (!closing) {
		CssBox css;
		float left = c->boxTop ? c->boxX[c->boxTop - 1] : 0.0f;
		float right = c->boxTop ? c->boxR[c->boxTop - 1] : sMaxW;
		float x, w;
		int idx;

		/* a block tag ends a paragraph or a cell left open */
		while (c->boxTop > 0 && c->boxTop < 16 &&
		       box_ends_here(c->boxName[c->boxTop - 1], name))
			box_close_one(c);
		css_element_box(name, attrs, attrLen, &css);
		default_box(name, &css);
		if (badge) {
			/* the same look as a button element */
			if (!(css.set & CSS_SET_BG)) {
				css.bg = 0x2B3260;
				css.set |= CSS_SET_BG;
			}
			if (!(css.set & CSS_SET_BORDER)) {
				css.border = 0x5766B0;
				css.bw = 1;
				css.set |= CSS_SET_BORDER;
			}
			if (!(css.set & CSS_SET_PAD)) {
				css.pad = 4;
				css.set |= CSS_SET_PAD;
			}
		}
		if (!box_visible(&css))
			return 0;
		x = left + (float)css.margin;
		w = right - x;
		if ((css.set & CSS_SET_MAXW) && css.maxW) {
			float mw = sMaxW * (float)css.maxW / 100.0f;

			if (mw < w)
				w = mw;
		}
		if (w < 80.0f) {
			w = right - left;
			x = left;
		}
		if (w < 40.0f || c->boxTop >= 16)
			return 0;
		idx = doc_add_box(c->doc, &css, x, w);
		if (idx < 0)
			return 0;
		emit_break(c);
		emit_marker(c, 1, idx);
		c->boxFresh = 1;
		snprintf(c->boxName[c->boxTop], sizeof(c->boxName[0]), "%s", name);
		c->boxIdx[c->boxTop] = idx;
		c->boxX[c->boxTop] = x + (float)css.bw + (float)css.pad;
		c->boxR[c->boxTop] = x + w - (float)css.bw - (float)css.pad;
		c->boxTop++;
		return 0;
	}
	/* the close tag ends its box and any box that a stray open tag left
	 * above it, so one missing close tag does not swallow the page */
	{
		int d;

		for (d = c->boxTop - 1; d >= 0; d--) {
			if (strcmp(c->boxName[d], name) == 0)
				break;
		}
		if (d < 0)
			return 0;
		while (c->boxTop > d)
			box_close_one(c);
		return 1;
	}
}

static void link_close(Ctx *c)
{
	HtmlLink *L;

	if (c->link < 0)
		return;
	L = &c->doc->links[c->link];
	L->textEnd = c->outLen;

	/* keep the box around the words, not around the spaces */
	while (L->textStart < L->textEnd) {
		int ch = emit_get(c, L->textStart);

		if (ch != ' ' && ch != '\n')
			break;
		L->textStart++;
	}
	while (L->textEnd > L->textStart) {
		int ch = emit_get(c, L->textEnd - 1);

		if (ch != ' ' && ch != '\n')
			break;
		L->textEnd--;
	}

	if (L->textEnd <= L->textStart)
		c->doc->linkCount--; /* an empty link is no link */
	c->link = -1;
}

/* One copy of each address in a document. The hash is FNV-1a over the
 * whole string; a bucket chain holds the entries with the same low bits. */
#define URL_BUCKETS 1024
/* A page with more different addresses than this is cut: the table is
 * bounded, so a hostile page can not grow it without end. */
#define HTML_MAX_URLS 8192

static unsigned url_hash(const char *s)
{
	unsigned h = 2166136261u;

	while (*s) {
		h ^= (unsigned char)*s++;
		h *= 16777619u;
	}
	return h;
}

static const char *url_intern(HtmlDoc *doc, const char *url)
{
	unsigned b;
	int i;

	/* A page with no links and no pictures never pays for the table. */
	if (!doc->urlBucket) {
		doc->urlBucket = (int *)malloc(sizeof(int) * URL_BUCKETS);
		if (!doc->urlBucket)
			return NULL;
		for (i = 0; i < URL_BUCKETS; i++)
			doc->urlBucket[i] = -1;
	}
	b = url_hash(url) & (URL_BUCKETS - 1);
	for (i = doc->urlBucket[b]; i >= 0; i = doc->urlNext[i]) {
		if (strcmp(doc->urls[i], url) == 0)
			return doc->urls[i];
	}
	if (doc->urlCount >= HTML_MAX_URLS)
		return NULL;
	if (doc->urlCount >= doc->urlCap) {
		int nc = doc->urlCap ? doc->urlCap * 2 : 64;
		char **nu;
		int *nn;

		if (nc > HTML_MAX_URLS)
			nc = HTML_MAX_URLS;
		if (nc <= doc->urlCap)
			return NULL;
		nu = (char **)realloc(doc->urls, sizeof(*nu) * (size_t)nc);
		if (!nu)
			return NULL;
		doc->urls = nu;
		nn = (int *)realloc(doc->urlNext, sizeof(*nn) * (size_t)nc);
		if (!nn)
			return NULL;
		doc->urlNext = nn;
		doc->urlCap = nc;
	}
	{
		size_t len = strlen(url);
		char *copy = (char *)malloc(len + 1);

		if (!copy)
			return NULL;
		memcpy(copy, url, len + 1);
		doc->urls[doc->urlCount] = copy;
		doc->urlNext[doc->urlCount] = doc->urlBucket[b];
		doc->urlBucket[b] = doc->urlCount;
		doc->urlCount++;
	}
	return doc->urls[doc->urlCount - 1];
}

static void link_open(Ctx *c, const char *href, int media)
{
	char url[512];
	HtmlLink *L;

	link_close(c);
	if (c->doc->linkCount >= HTML_MAX_LINKS) {
		/* the page has more links than this build keeps: say so */
		c->doc->truncated = 1;
		return;
	}
	/* A page may link to the read-only built-in pages, but never to a
	 * built-in action that clears data (about:history-clear and the like).
	 * A built-in page itself may use every about: link: its own buttons
	 * need them. */
	if (strncasecmp(href, "about:", 6) == 0) {
		if (strncasecmp(c->base, "about:", 6) != 0 &&
		    strcasecmp(href, "about:start") != 0 &&
		    strcasecmp(href, "about:home") != 0 &&
		    strcasecmp(href, "about:blank") != 0 &&
		    strcasecmp(href, "about:memory") != 0 &&
		    strcasecmp(href, "about:downloads") != 0 &&
		    strcasecmp(href, "about:saved") != 0 &&
		    strcasecmp(href, "about:settings") != 0)
			return;
		snprintf(url, sizeof(url), "%s", href);
	} else if (!url_resolve(c->base, href, url, sizeof(url))) {
		return;
	}
	if (block_url_blocked(url, sBlockMode)) {
		c->doc->blockedCount++;
		return;
	}
	if (c->doc->linkCount >= c->doc->linkCap) {
		int nc = c->doc->linkCap * 2;
		HtmlLink *nl;

		if (nc > HTML_MAX_LINKS)
			nc = HTML_MAX_LINKS;
		if (nc <= c->doc->linkCap) {
			c->doc->truncated = 1;
			return;
		}
		nl = (HtmlLink *)realloc(c->doc->links,
					 sizeof(HtmlLink) * (size_t)nc);
		if (!nl) {
			c->doc->truncated = 1;
			return;
		}
		memset(nl + c->doc->linkCap, 0,
		       sizeof(HtmlLink) * (size_t)(nc - c->doc->linkCap));
		c->doc->links = nl;
		c->doc->linkCap = nc;
	}

	L = &c->doc->links[c->doc->linkCount];
	memset(L, 0, sizeof(*L));
	L->url = url_intern(c->doc, url);
	if (!L->url) {
		c->doc->truncated = 1;
		return;
	}
	L->media = media;
	L->startLine = -1;
	L->endLine = -1;
	L->textStart = c->outLen;
	c->link = c->doc->linkCount;
	c->doc->linkCount++;
}

/* Pick one attribute out of a tag body, with entities decoded. */
static int attr_get(const char *t, size_t len, const char *attr, char *out, size_t outSize);

/* A pixel size from an attribute: "16" or "16px". A share ("50%") is not
 * a size we can use, and 0 means the page gave none. */
static int attr_px(const char *t, size_t len, const char *attr)
{
	char v[32];
	char *end;
	long n;

	if (!attr_get(t, len, attr, v, sizeof(v)))
		return 0;
	if (strchr(v, '%'))
		return 0;
	n = strtol(v, &end, 10);
	if (end == v || n <= 0)
		return 0;
	if (n > 4096)
		n = 4096;
	return (int)n;
}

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
	if (c->doc->anchorCount >= c->doc->anchorCap) {
		int nc = c->doc->anchorCap * 2;
		HtmlAnchor *na;

		if (nc > HTML_MAX_ANCHORS)
			nc = HTML_MAX_ANCHORS;
		if (nc <= c->doc->anchorCap) {
			c->doc->truncated = 1;
			return;
		}
		na = (HtmlAnchor *)realloc(c->doc->anchors,
					   sizeof(HtmlAnchor) * (size_t)nc);
		if (!na) {
			c->doc->truncated = 1;
			return;
		}
		memset(na + c->doc->anchorCap, 0,
		       sizeof(HtmlAnchor) * (size_t)(nc - c->doc->anchorCap));
		c->doc->anchors = na;
		c->doc->anchorCap = nc;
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
	a->textPos = c->outLen;
	a->line = -1;
	c->doc->anchorCount++;
}

/* First pass: the section names that the page's own links point at.
 * Both "#top" and the full address of this page plus "#top" count. */
static void collect_targets(const char *h, size_t n, const char *base,
			    char (**want)[HTML_NAME_MAX], int *count, int *cap)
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
			    !has_target(*want, *count, frag)) {
				if (*count >= *cap) {
					int nc = *cap * 2;
					char (*nw)[HTML_NAME_MAX];

					if (nc > HTML_MAX_ANCHORS)
						nc = HTML_MAX_ANCHORS;
					if (nc <= *cap)
						return;
					nw = (char (*)[HTML_NAME_MAX])realloc(*want,
						HTML_NAME_MAX * (size_t)nc);
					if (!nw)
						return;
					*want = nw;
					*cap = nc;
				}
				snprintf((*want)[*count], HTML_NAME_MAX,
					 "%s", frag);
				(*count)++;
			}
		}
		i = next > i ? next : i + 1;
	}
}

/* Tags that hold no text and no children. */
static int is_void_tag(const char *name)
{
	static const char *voids[] = {
		"br", "img", "hr", "input", "meta", "link", "source", "area",
		"base", "col", "embed", "param", "track", "wbr", NULL
	};
	int i;

	for (i = 0; voids[i]; i++) {
		if (strcmp(name, voids[i]) == 0)
			return 1;
	}
	return 0;
}

/* 1 when the start tag holds this attribute name (a script added it). */
static int attrs_have(const char *attrs, size_t len, const char *word)
{
	size_t wl = strlen(word);
	size_t i;

	if (wl == 0 || len < wl)
		return 0;
	for (i = 0; i + wl <= len; i++) {
		size_t k;

		for (k = 0; k < wl; k++) {
			if (tolower((unsigned char)attrs[i + k]) !=
			    (unsigned char)word[k])
				break;
		}
		if (k == wl)
			return 1;
	}
	return 0;
}

/* Reader mode: a class or an id holds one of these words as a whole word. */
static int attr_has_word(const char *attrs, size_t len, const char *key,
			 const char *const *words)
{
	char val[256];
	char *p;
	int k;

	if (!attr_get(attrs, len, key, val, sizeof(val)))
		return 0;
	p = val;
	while (*p) {
		size_t n;
		size_t i;
		int same;

		while (*p == ' ' || *p == '	')
			p++;
		n = strcspn(p, " 	");
		if (n == 0)
			break;
		for (k = 0; words[k]; k++) {
			size_t wl = strlen(words[k]);

			if (n != wl)
				continue;
			same = 1;
			for (i = 0; i < n; i++) {
				if (tolower((unsigned char)p[i]) !=
				    tolower((unsigned char)words[k][i])) {
					same = 0;
					break;
				}
			}
			if (same)
				return 1;
		}
		p += n;
	}
	return 0;
}

static int value_is(const char *v, const char *want)
{
	while (*v && *want) {
		if (tolower((unsigned char)*v) != tolower((unsigned char)*want))
			return 0;
		v++;
		want++;
	}
	return *v == 0 && *want == 0;
}

/* Reader mode: a menu, a sidebar or a footer, by tag name, by role, or by
 * a class or id word that sites use for them. The word must stand alone:
 * "menu-content" is page text, "menu" is a menu. */
static int is_menu_part(const char *name, const char *attrs, size_t len)
{
	static const char *words[] = {
		"sidebar", "menu", "nav", "navbar", "navigation", "breadcrumb",
		"footer", NULL
	};
	char val[64];

	if (strcmp(name, "nav") == 0 || strcmp(name, "aside") == 0 ||
	    strcmp(name, "footer") == 0)
		return 1;

	if (attr_get(attrs, len, "role", val, sizeof(val)) &&
	    (value_is(val, "navigation") || value_is(val, "complementary") ||
	     value_is(val, "contentinfo")))
		return 1;

	return attr_has_word(attrs, len, "class", words) ||
	       attr_has_word(attrs, len, "id", words);
}

static int is_block_tag(const char *n)
{
	switch (tag_id(n)) {
	case T_P: case T_DIV: case T_BR: case T_LI: case T_TR: case T_TD:
	case T_TH: case T_H1: case T_H2: case T_H3: case T_H4: case T_H5:
	case T_H6: case T_UL: case T_OL: case T_DL: case T_DT: case T_DD:
	case T_TABLE: case T_TBODY: case T_THEAD: case T_TFOOT: case T_SECTION:
	case T_ARTICLE: case T_HEADER: case T_FOOTER: case T_NAV: case T_ASIDE:
	case T_BLOCKQUOTE: case T_PRE: case T_HR: case T_FIELDSET: case T_FIGURE:
	case T_FIGCAPTION: case T_MAIN: case T_BODY: case T_HTML: case T_HEAD:
	case T_CAPTION: case T_DETAILS: case T_SUMMARY: case T_CENTER:
		return 1;
	default:
		return 0;
	}
}

/* Script, style, template and SVG bodies are never shown: the parser jumps
 * over them in one search, so their tags and text cost no layout work. */
static int is_raw_tag(const char *n)
{
	int t = tag_id(n);

	return t == T_SCRIPT || t == T_STYLE || t == T_TEMPLATE || t == T_SVG;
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

/* <br> and the heading tags themselves do not end the words of a heading:
 * a news headline often uses <br> in the middle. */
static int heading_self_tag(const char *name)
{
	int t = tag_id(name);

	if (t == T_BR || t == T_HR)
		return 1;
	return t >= T_H1 && t <= T_H6;
}

/* Cut the label so a UTF-8 character never loses its last bytes. */
static void utf8_trim(char *t, int *len)
{
	int n = *len;
	int k = n;

	while (k > 0 && ((unsigned char)t[k - 1] & 0xC0) == 0x80)
		k--;
	if (k > 0) {
		unsigned char c = (unsigned char)t[k - 1];
		int need = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 :
			   (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;

		if (k - 1 + need > n)
			n = k - 1;
	}
	*len = n;
}

/* Keep the words of the heading that is open, with the place where it
 * starts in the plain text, so the section list can jump to it. */
static void head_commit(Ctx *c)
{
	HtmlDoc *doc = c->doc;
	HtmlHead *hd;
	int lv = c->headLevel;
	int n;
	int i;

	if (lv <= 0)
		return;
	n = c->headLen;
	while (n > 0 && c->headText[n - 1] == ' ')
		n--;
	for (i = 0; i < n && c->headText[i] == ' '; i++)
		;
	utf8_trim(c->headText, &n);
	c->headLevel = 0;
	c->headLen = 0;
	if (n <= i || doc->headCount >= HTML_MAX_HEADS)
		return;
	if (doc->headCount >= doc->headCap) {
		int nc = doc->headCap ? doc->headCap * 2 : 16;
		HtmlHead *nh;

		if (nc > HTML_MAX_HEADS)
			nc = HTML_MAX_HEADS;
		nh = (HtmlHead *)realloc(doc->heads,
					 sizeof(HtmlHead) * (size_t)nc);
		if (!nh)
			return;
		memset(nh + doc->headCap, 0,
		       sizeof(HtmlHead) * (size_t)(nc - doc->headCap));
		doc->heads = nh;
		doc->headCap = nc;
	}
	hd = &doc->heads[doc->headCount++];
	memset(hd, 0, sizeof(*hd));
	snprintf(hd->text, sizeof(hd->text), "%.*s", n - i, c->headText + i);
	/* a heading that only holds a picture has no words to show */
	if (strcasecmp(hd->text, "image") == 0 ||
	    strcasecmp(hd->text, "[image]") == 0 ||
	    strcasecmp(hd->text, "[video]") == 0 ||
	    strcasecmp(hd->text, "[audio]") == 0 ||
	    strcasecmp(hd->text, "[media]") == 0) {
		doc->headCount--;
		return;
	}
	hd->level = lv;
	hd->textPos = c->headPos;
	hd->line = -1;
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
			if (c->dropTop >= 0) {
				i++;
				continue;
			}
			if (h[i] == '&') {
				char rep[16];
				size_t used = 0;
				if (text_entity(h + i, n - i, &used, rep, sizeof(rep))) {
					emit_run(c, rep, strlen(rep));
					i += used;
					continue;
				}
			}
			/* A plain run goes in one call: no tag, no entity and no
			 * white space to fold inside. Text pages spend most of the
			 * parse here, so the call per byte was the cost. */
			if (h[i] != ' ' && h[i] != '\t' && h[i] != '\n' &&
			    h[i] != '\r' && h[i] != '\f' && h[i] != '\v') {
				size_t run = i + 1;

				while (run < n && h[run] != '<' && h[run] != '&' &&
				       h[run] != ' ' && h[run] != '\t' &&
				       h[run] != '\n' && h[run] != '\r' &&
				       h[run] != '\f' && h[run] != '\v')
					run++;
				emit_run(c, h + i, run - i);
				i = run;
				continue;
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

		/* a heading ends at its close tag or at the next block */
		if (c->headLevel > 0 && is_block_tag(name) &&
		    !heading_self_tag(name))
			head_commit(c);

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

		/* CSS and reader mode. A part that the page hides, and a menu in
		 * reader mode, are not the text. A part that CSS styles sets the
		 * size and the weight of its text. */
		{
			int part = 0;
			int fl = 0;

			if (c->dropTop >= 0) {
				/* inside a hidden part: only the tags of that
				 * part matter, so a nested part of the same name
				 * does not end it too soon */
				if (closing && strcmp(c->dropName[c->dropTop], name) == 0 &&
				    --c->dropCount[c->dropTop] == 0)
					c->dropTop--;
				else if (!closing &&
					 strcmp(c->dropName[c->dropTop], name) == 0 &&
					 !is_void_tag(name) && h[tag_end - 1] != '/')
					c->dropCount[c->dropTop]++;
				i = next;
				continue;
			}
			if (!closing) {
				fl = css_element(name, h + attr_start, attr_len);
				part = (fl & CSS_HIDE) != 0;
				/* a script asked for this part to be hidden */
				if (!part && attrs_have(h + attr_start, attr_len, "data-js-hide"))
					part = 1;
				if (!part && c->reader &&
				    is_menu_part(name, h + attr_start, attr_len))
					part = 1;
				if (part && c->dropTop < 3) {
					c->dropTop++;
					snprintf(c->dropName[c->dropTop],
						 sizeof(c->dropName[0]), "%s", name);
					c->dropCount[c->dropTop] = 1;
					i = next;
					continue;
				}
			}

			if (box_tag(c, name, h + attr_start, attr_len, closing)) {
				i = next;
				continue;
			}

			if (closing) {
				if (c->cssTop > 0 &&
				    strcmp(c->cssName[c->cssTop - 1], name) == 0)
					c->cssTop--;
			} else if (c->cssTop < 20 && (fl & (CSS_BOLD | CSS_BIG | CSS_SMALL)) &&
				   !is_void_tag(name) && h[tag_end - 1] != '/') {
				int bits = 0;

				if (fl & CSS_BOLD)
					bits |= HTML_ST_BOLD;
				if (fl & CSS_BIG)
					bits |= HTML_ST_BIG;
				if (fl & CSS_SMALL)
					bits |= HTML_ST_SMALL;
				snprintf(c->cssName[c->cssTop],
					 sizeof(c->cssName[0]), "%s", name);
				c->cssBits[c->cssTop] = (unsigned char)
					((c->cssTop ? c->cssBits[c->cssTop - 1] : 0) | bits);
				c->cssTop++;
			}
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

			if (!attr_get(h + attr_start, attr_len, "src", src, sizeof(src)) ||
			    !src[0]) {
				if (!attr_get(h + attr_start, attr_len, "data-src",
					       src, sizeof(src)))
					src[0] = 0;
			}
		if (src[0] && !has_other_scheme(src)) {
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
			char src[512];
			int iw = 0;
			int ih = 0;

			/* lazy pages keep the address in data-src or srcset */
			if (!attr_get(h + attr_start, attr_len, "src",
					     src, sizeof(src)) || !src[0]) {
				if ((!attr_get(h + attr_start, attr_len, "data-src",
					       src, sizeof(src)) || !src[0]) &&
				    (!attr_get(h + attr_start, attr_len, "data-original",
					       src, sizeof(src)) || !src[0]) &&
				    (!attr_get(h + attr_start, attr_len, "data-lazy-src",
					       src, sizeof(src)) || !src[0]))
					src[0] = 0;
			}
			if (!src[0]) {
				char set[512];

				if (attr_get(h + attr_start, attr_len, "srcset",
					      set, sizeof(set)) && set[0]) {
					size_t k = strcspn(set, " \t\r\n,");
					if (k > 0 && k < sizeof(src)) {
						memcpy(src, set, k);
						src[k] = 0;
					}
				}
			}
			alt[0] = 0;
			attr_get(h + attr_start, attr_len, "alt", alt, sizeof(alt));
			iw = attr_px(h + attr_start, attr_len, "width");
			ih = attr_px(h + attr_start, attr_len, "height");
			if (src[0] && !has_other_scheme(src)) {
				char abs[512];

				if (url_resolve(c->base, src, abs, sizeof(abs))) {
					size_t at = c->outLen;
					int li;

					int own = 0;

					if (c->link < 0) {
						/* A opens the picture */
						link_open(c, abs, 0);
						li = c->link;
						own = 1;
					} else {
						/* the link around the picture keeps it */
						li = c->link;
					}
					emit_space(c);
					emit_run(c, "[", 1);
					emit_run(c, alt[0] ? alt : "image",
					  alt[0] ? strlen(alt) : 5);
					emit_run(c, "]", 1);
					if (own)
						link_close(c);
					add_image(c, li, at, c->outLen, alt, iw, ih, abs);
					i = next;
					continue;
				}
			}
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

		/* Headings get a bigger text size, which the layout uses. */
		if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && name[2] == 0) {
			head_commit(c);
			if (closing) {
				emit_break(c);
				style_set(c, 0);
			} else {
				emit_break(c);
				style_set(c, (unsigned char)(HTML_ST_HEAD1 + (name[1] - '1')));
				c->headLevel = name[1] - '0';
				c->headLen = 0;
				c->headPos = c->outLen;
			}
			i = next;
			continue;
		}

		if (strcmp(name, "pre") == 0) {
			if (closing) {
				c->pre = 0;
				emit_break(c);
				style_set(c, 0);
			} else {
				emit_break(c);
				c->pre = 1;
				style_set(c, HTML_ST_PRE);
			}
			i = next;
			continue;
		}

		if (strcmp(name, "hr") == 0) {
			int k;

			emit_break(c);
			for (k = 0; k < 24; k++)
				emit_run(c, "\xE2\x94\x80", 3);
			emit_break(c);
			i = next;
			continue;
		}

		if (strcmp(name, "ul") == 0 || strcmp(name, "ol") == 0 ||
		    strcmp(name, "menu") == 0 || strcmp(name, "dl") == 0 ||
		    strcmp(name, "blockquote") == 0 || strcmp(name, "figure") == 0) {
			if (closing) {
				emit_break(c);
				if (c->indent > 0)
					c->indent--;
			} else {
				if (c->indent < 3)
					c->indent++;
				emit_break(c);
			}
			i = next;
			continue;
		}

		if (strcmp(name, "tr") == 0) {
			if (closing) {
				emit_break(c);
				c->cells = 0;
			}
			i = next;
			continue;
		}

		if (strcmp(name, "td") == 0 || strcmp(name, "th") == 0) {
			if (!closing) {
				if (c->cells > 0) {
					emit_space(c);
					emit_run(c, "|", 1);
					emit_space(c);
				}
				c->cells++;
			}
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
	int linesCap;  /* room in the arrays below */
	int lineCount;
	unsigned char *styleOf;  /* style of each line on screen */
	unsigned char *scaleOf;  /* text size of each line, 100 = normal */
	short *imgOf;            /* picture on the line, or -1 */
	char cur[LINE_CAP];
	size_t curLen;
	float x;
	float spaceW;
	float scale;
	int pendingSpace;
	int lastWasText;
	int lastTextLine; /* last stored line with words, -1 until one comes */
	int lastEndX;     /* right edge of the text on that line */
	int openLink;
	int nextLink;
	int linkPending; /* open link has no box yet */
	int nextAnchor;
	int nextHead;
	int srcLine;     /* line of the plain text being read */
	int pre;         /* the line is preformatted */
	int indentChars; /* spaces that start the line */
	int leadSpaces;  /* spaces written at the start of the line */
	int nextImg;
	unsigned char curStyle;
	float startX;    /* left edge of the text of the line */
	float limitX;    /* right edge that a line may reach */
	unsigned char boxOf; /* box of the line being written, 0 = none */
	float saveX[16];     /* text edges of the boxes that are open */
	float saveR[16];
	unsigned char saveOf[16];
	int boxTop;
	unsigned char *boxOfArr; /* box of each line, index + 1 */
	unsigned short *xOf;     /* left edge of each line, pixels */
} Lay;

/* The plain text sits on the SD card. It is read once, from the start to
 * the end, through a small window, so its size does not use the RAM. */
#define TXT_WIN (256 * 1024)

typedef struct {
	FILE *f;
	char *buf;
	size_t win;   /* size of buf */
	size_t base;  /* position of buf[0] in the text */
	size_t len;   /* bytes in buf */
	size_t size;  /* bytes in the text */
} Txt;

static int txt_at(Txt *t, size_t i)
{
	if (i >= t->size)
		return -1;
	if (i < t->base || i >= t->base + t->len) {
		if (fseek(t->f, (long)i, SEEK_SET) != 0)
			return -1;
		t->len = fread(t->buf, 1, t->win, t->f);
		t->base = i;
		if (t->len == 0)
			return -1;
	}
	return (unsigned char)t->buf[i - t->base];
}

/* Width of the character at i, and how many bytes it takes. */
static float txt_advance(Txt *t, size_t i, size_t *step)
{
	int ch = txt_at(t, i);
	int len = 1;
	int k;

	if (ch < 0) {
		*step = 1;
		return 0.0f;
	}
	if (ch >= 0x80) {
		len = text_utf8_len((unsigned char)ch);
		for (k = 1; k < len; k++) {
			if (txt_at(t, i + (size_t)k) < 0) {
				len = k;
				break;
			}
		}
	}
	*step = (size_t)len;
	return (ch < 128) ? char_width((unsigned char)ch) : NON_ASCII_W;
}

/* Text size of a style. Headings are bigger, code is smaller. */
static float style_scale(unsigned char st)
{
	int lv = st & HTML_ST_HEADMASK;

	if (st & HTML_ST_PRE)
		return 0.56f;
	switch (lv) {
	case 1:
		return 1.30f;
	case 2:
		return 1.18f;
	case 3:
		return 1.08f;
	default:
		break;
	}
	if (st & HTML_ST_BIG)
		return 1.18f;
	if (st & HTML_ST_SMALL)
		return 0.86f;
	return 1.0f;
}

/* Height of a line in pixels, so big text is not cut. */
static float style_height(unsigned char st)
{
	int lv = st & HTML_ST_HEADMASK;

	if (st & HTML_ST_PRE)
		return 13.0f;
	switch (lv) {
	case 1:
		return 22.0f;
	case 2:
		return 19.0f;
	case 3:
		return 17.0f;
	default:
		break;
	}
	if (st & HTML_ST_BIG)
		return 19.0f;
	if (st & HTML_ST_SMALL)
		return 13.0f;
	return 15.0f;
}

static unsigned char style_at(Lay *L, int line)
{
	HtmlDoc *doc = L->doc;

	if (!doc->styles || line < 0 || line >= doc->styleCount)
		return 0;
	return doc->styles[line];
}

static int count_indent(Txt *t, size_t i)
{
	int k = 0;

	while (txt_at(t, i) == ' ' && k < 8) {
		i++;
		k++;
	}
	return k;
}

/* Room for more lines. The arrays start small, so a short page does not
 * pay for the biggest page the browser can hold. Up to 32768 lines the
 * capacity doubles; above that it grows by 8192 lines, so the peak of a
 * very long page stays close to its final size. Each array is grown on
 * its own with realloc, not copied into a second set of six arrays while
 * the old ones are still held. */
#define LAY_GROW_FAST 32768
#define LAY_STEP      8192

static int lay_grow(Lay *L)
{
	int cap;
	int k;
	char **lines;
	unsigned char *p;
	short *im;
	unsigned short *lx;

	if (L->linesCap >= HTML_MAX_LINES + 1)
		return 0;
	cap = L->linesCap < LAY_GROW_FAST ? L->linesCap * 2
					     : L->linesCap + LAY_STEP;
	if (cap > HTML_MAX_LINES + 1)
		cap = HTML_MAX_LINES + 1;
	if (cap <= L->linesCap)
		return 0;
	/* A failed realloc keeps the old block and the old capacity, so a
	 * half grown set is still safe: lineCount is below the old cap. */
	lines = (char **)realloc(L->lines, sizeof(char *) * (size_t)cap);
	if (!lines)
		return 0;
	L->lines = lines;
	p = (unsigned char *)realloc(L->styleOf, (size_t)cap);
	if (!p)
		return 0;
	L->styleOf = p;
	p = (unsigned char *)realloc(L->scaleOf, (size_t)cap);
	if (!p)
		return 0;
	L->scaleOf = p;
	im = (short *)realloc(L->imgOf, sizeof(short) * (size_t)cap);
	if (!im)
		return 0;
	L->imgOf = im;
	p = (unsigned char *)realloc(L->boxOfArr, (size_t)cap);
	if (!p)
		return 0;
	L->boxOfArr = p;
	lx = (unsigned short *)realloc(L->xOf, sizeof(unsigned short) * (size_t)cap);
	if (!lx)
		return 0;
	L->xOf = lx;
	for (k = L->lineCount; k < cap; k++) {
		L->scaleOf[k] = 100;
		L->imgOf[k] = -1;
		L->boxOfArr[k] = 0;
		L->xOf[k] = 0;
	}
	L->linesCap = cap;
	return 1;
}

static void lay_put(Lay *L, char ch)
{
	if (L->curLen + 2 < LINE_CAP)
		L->cur[L->curLen++] = ch;
}

static void lay_flush(Lay *L, int keepIndent)
{
	size_t len = L->curLen;
	int stored = 0;

	while (len > 0 && L->cur[len - 1] == ' ')
		len--;

	if (len == 0) {
		/* one blank line between blocks, never more, never at the start,
		 * and never two in a row */
		if (L->lineCount > 0 && L->lines[L->lineCount - 1][0] != 0 &&
		    (L->lastWasText || L->pre) &&
		    L->lineCount < HTML_MAX_LINES && L->storeLen + 1 <= L->storeCap &&
		    (L->lineCount < L->linesCap || lay_grow(L))) {
			L->lines[L->lineCount] = L->store + L->storeLen;
			L->store[L->storeLen++] = 0;
			L->lineCount++;
			L->lastWasText = 0;
			stored = 1;
		}
	} else if (L->lineCount < HTML_MAX_LINES &&
		   L->storeLen + len + 1 <= L->storeCap &&
		   (L->lineCount < L->linesCap || lay_grow(L))) {
		memcpy(L->store + L->storeLen, L->cur, len);
		L->store[L->storeLen + len] = 0;
		L->lines[L->lineCount] = L->store + L->storeLen;
		L->storeLen += len + 1;
		L->lineCount++;
		L->lastWasText = 1;
		stored = 1;
	}

	if (stored) {
		int idx = L->lineCount - 1;

		if (len > 0) {
			L->lastTextLine = idx;
			L->lastEndX = (int)(L->x + 0.5f);
		}
		L->styleOf[idx] = L->curStyle;
		L->scaleOf[idx] = (unsigned char)(L->scale * 100.0f + 0.5f);
		L->imgOf[idx] = -1;
		L->boxOfArr[idx] = L->boxOf;
		L->xOf[idx] = (unsigned short)(L->startX + 0.5f);
	}

	L->curLen = 0;
	L->x = L->startX;
	L->pendingSpace = 0;
	L->leadSpaces = 0;
	if (keepIndent && stored && len > 0) {
		int k;

		for (k = 0; k < L->indentChars && L->curLen + 1 < LINE_CAP; k++) {
			L->cur[L->curLen++] = ' ';
			L->x += L->spaceW;
		}
		L->leadSpaces = L->indentChars;
	}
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
	while (L->nextHead < doc->headCount &&
	       doc->heads[L->nextHead].textPos <= upto) {
		doc->heads[L->nextHead].line = L->lineCount;
		L->nextHead++;
	}
}

static void lay_segment(Lay *L, Txt *t, size_t from, size_t to)
{
	size_t i = from;

	while (i < to) {
		size_t start = i;
		size_t step;
		size_t k;
		float w = txt_advance(t, i, &step) * L->scale;

		i += step;
		if (i > to)
			i = to;
		if (L->curLen > 0 && L->x + w > L->limitX)
			lay_flush(L, 1);

		/* the link box starts where its first glyph is really drawn, so a
		 * link that wraps gets its box on the new line, not on the old one */
		if (L->linkPending && L->openLink >= 0) {
			HtmlLink *Lk = &L->doc->links[L->openLink];
			Lk->startLine = L->lineCount;
			Lk->startX = (int)(L->x + 0.5f);
			L->linkPending = 0;
		}

		for (k = start; k < i; k++) {
			int ch = txt_at(t, k);

			if (ch >= 0)
				lay_put(L, (char)ch);
		}
		L->x += w;
	}
}

/* A picture gets a line of its own. It replaces the text of the picture. */
static void lay_image(Lay *L, int k, size_t *pi)
{
	HtmlDoc *doc = L->doc;
	HtmlImage *im = &doc->imgs[k];
	HtmlLink *Lk = (im->link >= 0 && im->link < doc->linkCount) ?
		       &doc->links[im->link] : NULL;
	int idx;

	/* A small picture sits in the text, like a big letter. */
	if (im->flow) {
		float w = (float)im->boxW;
		float gap = L->pendingSpace ? L->spaceW : 0.0f;
		int n;
		int q;

		if (L->curLen > 0 && L->x + gap + w > L->limitX)
			lay_flush(L, 1);
		if (L->curLen > 0 && gap > 0.0f) {
			lay_put(L, ' ');
			L->x += gap; /* keep the words apart from the picture */
		}
		im->line = L->lineCount;
		im->x = (int)(L->x + 0.5f);

		/* The line keeps the room of the picture as spaces, so the words
		 * after it start behind it and not under it. */
		n = (int)(w / (L->spaceW > 0.5f ? L->spaceW : 6.0f) + 0.5f);
		if (n < 1)
			n = 1;
		if (L->curLen + (size_t)n + 1 >= LINE_CAP)
			n = (int)(LINE_CAP - 1 - L->curLen);
		for (q = 0; q < n; q++)
			lay_put(L, ' ');
		if (n > 0)
			L->x += (float)n * L->spaceW;

		/* a link that starts on the picture gets its box here */
		if (Lk && L->linkPending && L->openLink == im->link) {
			Lk->startLine = L->lineCount;
			Lk->startX = im->x;
			L->linkPending = 0;
		}
		if (L->nextLink <= im->link && L->openLink != im->link)
			L->nextLink = im->link + 1;

		L->pendingSpace = 1;
		if (im->end > *pi)
			*pi = im->end;
		L->nextImg++;
		return;
	}

	/* the words before the picture stay, on their own line */
	lay_flush(L, 0);
	L->pendingSpace = 0;
	L->leadSpaces = 0;
	L->indentChars = 0;

	if (L->lineCount < HTML_MAX_LINES && L->storeLen + 1 <= L->storeCap &&
	    (L->lineCount < L->linesCap || lay_grow(L))) {
		idx = L->lineCount;
		L->lines[idx] = L->store + L->storeLen;
		L->store[L->storeLen++] = 0;
		L->styleOf[idx] = 0;
		L->scaleOf[idx] = 100;
		L->imgOf[idx] = k;
		L->lineCount++;
		L->lastWasText = 0;
		im->line = idx;
		im->x = 6;

		if (Lk) {
			int more = Lk->textEnd > im->end;

			/* the link belongs to the picture, not to its alt text */
			if (Lk->startLine < 0 || Lk->startLine > idx) {
				Lk->startLine = idx;
				Lk->startX = im->x;
			}
			if (Lk->endLine < idx)
				Lk->endLine = idx;
			if (!more)
				Lk->endX = im->x + im->boxW;
			/* A link with words on both sides of the picture stays one
			 * link: only the text end closes it, not the picture. */
			if (L->openLink == im->link) {
				L->linkPending = 0;
				if (!more) {
					/* the picture was the whole link: do not take
					 * the link up again at its empty text end */
					L->openLink = -1;
					L->nextLink = im->link + 1;
				}
			} else if (!more && L->nextLink <= im->link) {
				L->nextLink = im->link + 1;
			}
		}
	}

	if (im->end > *pi)
		*pi = im->end;
	L->nextImg++;

	/* the line that follows needs its own style again */
	L->curStyle = style_at(L, L->srcLine);
	L->scale = style_scale(L->curStyle);
	L->spaceW = char_width(' ') * L->scale;
	L->pre = (L->curStyle & HTML_ST_PRE) ? 1 : 0;
}

/* A box starts: its content moves right by the border and the padding,
 * and the lines wrap inside the box. */
static void lay_box_open(Lay *L, int idx)
{
	HtmlBox *b;

	if (idx < 0 || idx >= L->doc->boxCount || L->boxTop >= 16)
		return;
	lay_flush(L, 0);
	b = &L->doc->boxes[idx];
	b->startLine = L->lineCount;
	b->endLine = L->lineCount;
	L->saveX[L->boxTop] = L->startX;
	L->saveR[L->boxTop] = L->limitX;
	L->saveOf[L->boxTop] = L->boxOf;
	L->boxTop++;
	L->startX = b->x + (float)b->bw + b->pad;
	L->limitX = b->x + b->w - (float)b->bw - b->pad;
	if (L->limitX < L->startX + 40.0f)
		L->limitX = L->startX + 40.0f;
	L->boxOf = (unsigned char)(idx + 1);
	L->x = L->startX;
}

/* A box ends: the text returns to the edges of the outer part. */
static void lay_box_close(Lay *L, int idx)
{
	HtmlBox *b;

	if (idx < 0 || idx >= L->doc->boxCount)
		return;
	lay_flush(L, 0);
	b = &L->doc->boxes[idx];
	b->endLine = L->lineCount > 0 ? L->lineCount - 1 : 0;
	if (L->boxTop > 0) {
		L->boxTop--;
		L->startX = L->saveX[L->boxTop];
		L->limitX = L->saveR[L->boxTop];
		L->boxOf = L->saveOf[L->boxTop];
	}
	L->x = L->startX;
}

static void lay_document(Lay *L, Txt *t)
{
	HtmlDoc *doc = L->doc;
	size_t n = t->size;
	size_t i = 0;

	L->srcLine = 0;
	L->lastTextLine = -1;
	L->lastEndX = 0;
	L->curStyle = style_at(L, 0);
	L->scale = style_scale(L->curStyle);
	L->spaceW = char_width(' ') * L->scale;
	L->pre = (L->curStyle & HTML_ST_PRE) ? 1 : 0;
	L->indentChars = count_indent(t, 0);

	while (i < n && L->lineCount < HTML_MAX_LINES) {
		int ch;

		if (L->openLink >= 0 && i >= doc->links[L->openLink].textEnd) {
			if (L->linkPending) {
				doc->links[L->openLink].startLine = L->lineCount;
				doc->links[L->openLink].startX = (int)(L->x + 0.5f);
				L->linkPending = 0;
			}
			/* Text that ends on a line that a break or a box close
			 * already flushed must end on that line, not on the empty
			 * one that the flush made. */
			if (L->curLen > 0) {
				doc->links[L->openLink].endLine = L->lineCount;
				doc->links[L->openLink].endX = (int)(L->x + 0.5f);
			} else if (L->lastTextLine >= 0) {
				doc->links[L->openLink].endLine = L->lastTextLine;
				doc->links[L->openLink].endX = L->lastEndX;
			} else {
				doc->links[L->openLink].endLine =
					L->lineCount > 0 ? L->lineCount - 1 : 0;
				doc->links[L->openLink].endX = (int)(L->x + 0.5f);
			}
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

		/* a picture takes the place of its text */
		if (L->nextImg < doc->imgCount && i >= doc->imgs[L->nextImg].pos) {
			lay_image(L, L->nextImg, &i);
			continue;
		}

		ch = txt_at(t, i);
		if (ch < 0)
			break;
		if (ch == 1 || ch == 2) {
			int idx = txt_at(t, i + 1);

			i += 2;
			if (idx < 0)
				break;
			if (ch == 1)
				lay_box_open(L, idx);
			else
				lay_box_close(L, idx);
			continue;
		}
		if (ch == '\n') {
			lay_flush(L, 0);
			i++;
			L->srcLine++;
			L->curStyle = style_at(L, L->srcLine);
			L->scale = style_scale(L->curStyle);
			L->spaceW = char_width(' ') * L->scale;
			L->pre = (L->curStyle & HTML_ST_PRE) ? 1 : 0;
			L->indentChars = count_indent(t, i);
			continue;
		}
		if (ch == ' ') {
			i++;
			if (L->pre) {
				if (L->curLen + 1 < LINE_CAP) {
					lay_put(L, ' ');
					L->x += L->spaceW;
				}
				continue;
			}
			if (L->curLen == 0) {
				if (L->leadSpaces < L->indentChars) {
					lay_put(L, ' ');
					L->x += L->spaceW;
					L->leadSpaces++;
				}
			} else {
				L->pendingSpace = 1;
			}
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

			while (end < n && end < stop) {
				int wc = txt_at(t, end);
				size_t step;
				float cw;

				if (wc < 0 || wc == ' ' || wc == '\n' ||
				    wc == 1 || wc == 2)
					break;
				cw = txt_advance(t, end, &step);
				w += cw * L->scale;
				end += step;
			}
			if (end == start) {
				/* a link boundary sits on i: take one character */
				size_t step;

				txt_advance(t, start, &step);
				end = start + step;
			}

			if (L->curLen > 0 &&
			    L->x + (L->pendingSpace ? L->spaceW : 0.0f) + w > L->limitX)
				lay_flush(L, 1);
			lay_anchors(L, start);
			if (L->pendingSpace && L->curLen > 0) {
				lay_put(L, ' ');
				L->x += L->spaceW;
			}
			L->pendingSpace = 0;
			lay_segment(L, t, start, end);
			i = end;
		}
	}

	if (L->curLen > 0)
		lay_flush(L, 0);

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
		while (L->nextHead < doc->headCount) {
			doc->heads[L->nextHead].line = L->lineCount > 0 ? L->lineCount - 1 : 0;
			L->nextHead++;
		}
	}
}

static int layout_doc(HtmlDoc *doc, const char *path)
{
	Lay L;
	Txt t;
	long size;
	int i;
	int rc = -1;

	memset(&t, 0, sizeof(t));
	t.f = fopen(path, "rb");
	if (!t.f)
		return -1;
	if (fseek(t.f, 0, SEEK_END) != 0 || (size = ftell(t.f)) < 0)
		size = 0;
	if (fseek(t.f, 0, SEEK_SET) != 0)
		size = 0;
	t.size = (size_t)size;
	t.win = t.size < TXT_WIN ? t.size : TXT_WIN;
	if (t.win < 1)
		t.win = 1;
	t.buf = (char *)malloc(t.win);
	if (!t.buf) {
		sOom = 1;
		fclose(t.f);
		return -1;
	}

	memset(&L, 0, sizeof(L));
	L.doc = doc;
	L.openLink = -1;
	L.scale = 1.0f;
	L.spaceW = char_width(' ');
	L.startX = 0.0f;
	L.limitX = sMaxW;
	L.boxOf = 0;
	L.storeCap = t.size + (size_t)HTML_MAX_LINES + 8;
	L.store = (char *)malloc(L.storeCap);
	L.linesCap = 512;
	L.lines = (char **)malloc(sizeof(char *) * (size_t)L.linesCap);
	L.styleOf = (unsigned char *)calloc((size_t)L.linesCap, 1);
	L.scaleOf = (unsigned char *)malloc((size_t)L.linesCap);
	L.imgOf = (short *)malloc(sizeof(short) * (size_t)L.linesCap);
	L.boxOfArr = (unsigned char *)calloc((size_t)L.linesCap, 1);
	L.xOf = (unsigned short *)calloc((size_t)L.linesCap, sizeof(unsigned short));
	if (!L.store || !L.lines || !L.styleOf || !L.scaleOf || !L.imgOf ||
	    !L.boxOfArr || !L.xOf) {
		sOom = 1;
		goto done;
	}
	for (i = 0; i < L.linesCap; i++) {
		L.scaleOf[i] = 100;
		L.imgOf[i] = -1;
	}

	lay_document(&L, &t);

	if (L.lineCount == 0) {
		L.store[0] = 0;
		L.lines[0] = L.store;
		L.lineCount = 1;
		L.styleOf[0] = 0;
		L.scaleOf[0] = 100;
		L.imgOf[0] = -1;
	}
	/* one entry must stay free for the NULL that ends the list */
	if (L.lineCount >= L.linesCap && !lay_grow(&L)) {
		sOom = 1;
		goto done;
	}
	L.lines[L.lineCount] = NULL;

	doc->lines = L.lines;
	doc->lineCount = L.lineCount;
	doc->storage = L.store;
	doc->lineStyle = L.styleOf;
	doc->lineScale = L.scaleOf;
	doc->lineImg = L.imgOf;
	doc->lineBox = L.boxOfArr;
	doc->lineX = L.xOf;

	/* where each line starts and how tall it is */
	doc->lineY = (float *)malloc(sizeof(float) * (size_t)(L.lineCount + 1));
	doc->lineH = (float *)malloc(sizeof(float) * (size_t)(L.lineCount + 1));
	if (doc->lineY && doc->lineH) {
		float y = 0.0f;
		int flowN = 0;
		int fk;

		for (fk = 0; fk < doc->imgCount; fk++)
			if (doc->imgs[fk].flow)
				flowN++;

		for (i = 0; i < L.lineCount; i++) {
			float h;

			if (L.imgOf[i] >= 0 && L.imgOf[i] < doc->imgCount)
				h = (float)doc->imgs[L.imgOf[i]].boxH;
			else if (L.lines[i][0] == 0)
				h = 15.0f;
			else
				h = style_height(L.styleOf[i]);

			/* a small picture in the text may be taller than the words */
			if (flowN) {
				for (fk = 0; fk < doc->imgCount; fk++) {
					if (doc->imgs[fk].flow && doc->imgs[fk].line == i &&
					    (float)doc->imgs[fk].boxH > h)
						h = (float)doc->imgs[fk].boxH;
				}
			}

			doc->lineY[i] = y;
			doc->lineH[i] = h;
			y += h;
		}
		doc->lineY[L.lineCount] = y;
		doc->lineH[L.lineCount] = 0.0f;
	} else {
		free(doc->lineY);
		doc->lineY = NULL;
		free(doc->lineH);
		doc->lineH = NULL;
	}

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
	rc = 0;

done:
	if (rc != 0) {
		free(L.store);
		free(L.lines);
		free(L.styleOf);
		free(L.scaleOf);
		free(L.imgOf);
		free(L.boxOfArr);
		free(L.xOf);
	}
	free(t.buf);
	fclose(t.f);
	remove(path);
	return rc;
}

/* ------------------------------------------------------------------ */
/* public                                                              */
/* ------------------------------------------------------------------ */

/* The arrays start small and grow, so a short page does not pay for the
 * biggest page this build can read. */
#define HTML_LINKS_START   256
#define HTML_ANCHORS_START 128
#define HTML_WANT_START    64

static int doc_begin(HtmlDoc *doc)
{
	sOom = 0;
	memset(doc, 0, sizeof(*doc));
	doc->links = (HtmlLink *)calloc(HTML_LINKS_START, sizeof(HtmlLink));
	doc->anchors = (HtmlAnchor *)calloc(HTML_ANCHORS_START, sizeof(HtmlAnchor));
	doc->imgs = (HtmlImage *)calloc(8, sizeof(HtmlImage));
	doc->imgCap = doc->imgs ? 8 : 0;
	doc->linkCap = HTML_LINKS_START;
	doc->anchorCap = HTML_ANCHORS_START;
	if (!doc->links || !doc->anchors || !doc->imgs) {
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
	c->reader = sReader;
	c->dropTop = -1;
	c->out = fopen(sTmpPath, "wb");
	style_push(c); /* the first line has the plain style */
	c->curStyle = 0;
	c->wantCap = HTML_WANT_START;
	c->want = (char (*)[HTML_NAME_MAX])calloc(HTML_WANT_START,
						 HTML_NAME_MAX);
	if (!c->want)
		c->wantCap = 0;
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
		collect_targets(u, strlen(u), c->base, &c->want,
				&c->wantCount, &c->wantCap);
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

	head_commit(c);
	link_close(c);
	finish_form(c);
	/* every box that is still open ends here */
	while (c->boxTop > 0) {
		c->boxTop--;
		emit_marker(c, 2, c->boxIdx[c->boxTop]);
	}

	if (c->wantCount >= HTML_MAX_ANCHORS)
		doc->truncated = 1;
	free(c->want);
	c->want = NULL;

	if (c->title.p && c->title.len)
		doc->title = c->title.p;
	else
		free(c->title.p);

	if (c->outLen == 0) {
		const char *empty = "(empty page)";

		while (*empty)
			emit_putc(c, *empty++);
	}
	if (c->out) {
		fflush(c->out);
		fclose(c->out);
		c->out = NULL;
	} else {
		c->outErr = 1;
	}
	doc->styles = c->styles;
	doc->styleCount = c->styleLen;
	c->styles = NULL;

	if (layout_doc(doc, sTmpPath) != 0) {
		remove(sTmpPath); /* a half page leaves no temp file behind */
		return -1;
	}
	if (c->outErr)
		doc->truncated = 1; /* the card is full: the text stops */
	return 0;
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
		collect_targets(html, strlen(html), c.base, &c.want,
				&c.wantCount, &c.wantCap);
	c.first = 0;
	strip_html(html, strlen(html), &c);

	return ctx_finish(&c);
}

/* ------------------------------------------------------------------ */
/* pages on the SD card                                                */
/* ------------------------------------------------------------------ */

#define CHUNK_SIZE (256 * 1024)
#define CARRY_MAX  (1024 * 1024)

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

/* Give the part [start, end) of the file to fn in parts that end before the
 * next tag. The rest of the file is not read. */
static int walk_file(FILE *f, size_t start, size_t end, Ctx *c, ChunkFn fn)
{
	char *buf = (char *)malloc(CHUNK_SIZE + CARRY_MAX + 1);
	size_t keep = 0;
	size_t done = 0;
	size_t total = (end > start) ? end - start : 0;

	if (!buf)
		return -1;
	if (fseek(f, (long)start, SEEK_SET) != 0) {
		free(buf);
		return -1;
	}
	for (;;) {
		size_t want = CHUNK_SIZE;
		size_t n, all, cut;

		if (want > total - done)
			want = total - done;
		if (want == 0)
			break;
		n = fread(buf + keep, 1, want, f);
		if (n == 0)
			break;
		done += n;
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

/* Reader mode keeps only the part [start, end) of the page. */
int html_parse_file_range(const char *path, size_t start, size_t end,
			  const char *baseUrl, const char *contentType, HtmlDoc *doc)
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

	if (fseek(f, (long)start, SEEK_SET) != 0) {
		fclose(f);
		free(c.want);
		if (c.out)
			fclose(c.out);
		c.out = NULL;
		remove(sTmpPath);
		free(c.title.p);
		free(c.styles);
		html_free(doc);
		return -1;
	}
	hn = fread(head, 1, sizeof(head) - 1, f);
	head[hn] = 0;
	c.latin1 = text_page_is_latin1(contentType, head, hn);

	fseek(f, (long)start, SEEK_SET);
	c.first = 1;
	if (walk_file(f, start, end, &c, ctx_scan) != 0) {
		fclose(f);
		free(c.want);
		if (c.out)
			fclose(c.out);
		c.out = NULL;
		remove(sTmpPath);
		free(c.title.p);
		free(c.styles);
		html_free(doc);
		return -1;
	}
	fseek(f, (long)start, SEEK_SET);
	c.first = 1;
	if (walk_file(f, start, end, &c, ctx_strip) != 0) {
		fclose(f);
		free(c.want);
		if (c.out)
			fclose(c.out);
		c.out = NULL;
		remove(sTmpPath);
		free(c.title.p);
		free(c.styles);
		html_free(doc);
		return -1;
	}
	fclose(f);

	return ctx_finish(&c);
}

int html_parse_file(const char *path, const char *baseUrl, const char *contentType,
		    HtmlDoc *doc)
{
	return html_parse_file_range(path, 0, (size_t)-1, baseUrl, contentType, doc);
}

/* ------------------------------------------------------------------ */
/* redirects: meta refresh and simple script redirects                 */
/* ------------------------------------------------------------------ */

/* Case insensitive compare of n bytes. */
static int bytes_eq_ci(const char *a, const char *b, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
			return 0;
	}
	return 1;
}

/* Pull the address out of a meta refresh content value. Returns 1 on success. */
static int refresh_target(const char *content, char *out, size_t outSize)
{
	const char *p = content;
	long delay = 0;
	int haveDelay = 0;

	if (!content || !out || outSize < 8)
		return 0;
	/* The delay comes first: "5;url=...". A page that asks for a long
	 * wait is not sending the reader on now, so it is ignored. The count
	 * is not trusted: it stops growing at 100000. */
	{
		const char *d = content;

		while (*d == ' ' || *d == '\t')
			d++;
		while (*d >= '0' && *d <= '9') {
			if (delay < 100000)
				delay = delay * 10 + (*d - '0');
			d++;
			haveDelay = 1;
		}
	}
	if (haveDelay && delay > 5)
		return 0;
	while (*p) {
		size_t i = 0;

		while (p[i] && tolower((unsigned char)p[i]) != 'u')
			i++;
		if (p[i] == 0)
			return 0;
		if (bytes_eq_ci(p + i, "url", 3)) {
			const char *q = p + i + 3;

			while (*q == ' ' || *q == '\t')
				q++;
			if (*q != '=') {
				p += i + 1;
				continue;
			}
			q++;
			while (*q == ' ' || *q == '\t' || *q == '"' || *q == '\'')
				q++;
			if (!*q)
				return 0;
		{
				size_t k = strcspn(q, " \t\r\n\"'<");

				while (k > 0 && q[k - 1] == ';')
					k--;
				if (k == 0 || k >= outSize)
					return 0;
				memcpy(out, q, k);
				out[k] = 0;
				return 1;
			}
		}
		p += i + 1;
	}
	return 0;
}

/* Try one meta tag body: refresh http-equiv with a content address. */
static int meta_tag_redirect(const char *body, size_t len, const char *base,
			     char *out, size_t outSize)
{
	char equiv[32];
	char content[512];
	char raw[512];

	if (!attr_get(body, len, "http-equiv", equiv, sizeof(equiv)))
		return 0;
	lower_in_place(equiv);
	if (strcmp(equiv, "refresh") != 0)
		return 0;
	if (!attr_get(body, len, "content", content, sizeof(content)))
		return 0;
	if (!refresh_target(content, raw, sizeof(raw)))
		return 0;
	return url_resolve(base, raw, out, outSize);
}

/* Read a quoted or bare http(s) address at q. Returns 1 on success. */
static int js_url_at(const char *q, const char *base, char *out, size_t outSize)
{
	char raw[512];
	size_t k;

	while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n' ||
	       *q == '=' || *q == '(' || *q == '"' || *q == '\'')
		q++;
	if (!text_starts_ci(q, "http://") && !text_starts_ci(q, "https://"))
		return 0;
	k = strcspn(q, " \t\r\n\"'<>);");
	if (k == 0 || k >= sizeof(raw))
		return 0;
	memcpy(raw, q, k);
	raw[k] = 0;
	return url_resolve(base, raw, out, outSize);
}

/* Meta refresh: the official way to send the reader on. No link gate: even
 * a page with links means it when it carries one. */
int html_find_meta_redirect(const char *html, const char *baseUrl, char *out,
			    size_t outSize)
{
	size_t total;
	const char *p;

	if (!html || !baseUrl || !out || outSize < 8)
		return 0;
	out[0] = 0;
	total = strlen(html);
	p = html;
	while ((size_t)(p - html) < total) {
		char *tag;
		char *end;
		size_t bodyLen;

		tag = text_find_ci(p, total - (size_t)(p - html), "<meta");
		if (!tag)
			break;
		end = strchr(tag, '>');
		if (!end)
			break;
		bodyLen = (size_t)(end - (tag + 1));
		if (meta_tag_redirect(tag + 1, bodyLen, baseUrl, out, outSize))
			return 1;
		p = end + 1;
	}
	return 0;
}

int html_find_redirect(const char *html, const char *baseUrl, char *out, size_t outSize)
{
	static const char *jsMarks[] = {
		"location.href", "location.replace", "location.assign",
		"window.location", "top.location", "document.location",
		NULL
	};
	int i;

	if (!html || !baseUrl || !out || outSize < 8)
		return 0;
	out[0] = 0;

	if (html_find_meta_redirect(html, baseUrl, out, outSize))
		return 1;

	/* then the plain script moves that need no real script engine */
	for (i = 0; jsMarks[i]; i++) {
		const char *q = html;

		while ((q = strstr(q, jsMarks[i])) != NULL) {
			if (js_url_at(q + strlen(jsMarks[i]), baseUrl, out, outSize))
				return 1;
			q += strlen(jsMarks[i]);
		}
	}
	return 0;
}

/* Redirects live in <head>: the first 32 KB is plenty, and it keeps one
 * small buffer on a 128 MB machine. */
#define REDIR_SCAN_MAX ((size_t)32 * 1024)

int html_file_meta_redirect(const char *path, const char *baseUrl, char *out,
			    size_t outSize)
{
	FILE *f;
	char *buf;
	size_t n;
	int r;

	if (!path || !baseUrl || !out || outSize < 8)
		return 0;
	out[0] = 0;
	f = fopen(path, "rb");
	if (!f)
		return 0;
	buf = (char *)malloc(REDIR_SCAN_MAX + 1);
	if (!buf) {
		fclose(f);
		return 0;
	}
	n = fread(buf, 1, REDIR_SCAN_MAX, f);
	fclose(f);
	buf[n] = 0;
	r = html_find_meta_redirect(buf, baseUrl, out, outSize);
	free(buf);
	return r;
}

int html_file_redirect(const char *path, const char *baseUrl, char *out, size_t outSize)
{
	FILE *f;
	char *buf;
	size_t n;
	int r;

	if (!path || !baseUrl || !out || outSize < 8)
		return 0;
	out[0] = 0;
	f = fopen(path, "rb");
	if (!f)
		return 0;
	buf = (char *)malloc(REDIR_SCAN_MAX + 1);
	if (!buf) {
		fclose(f);
		return 0;
	}
	n = fread(buf, 1, REDIR_SCAN_MAX, f);
	fclose(f);
	buf[n] = 0;
	r = html_find_redirect(buf, baseUrl, out, outSize);
	free(buf);
	return r;
}

/* 1 when the line holds query, matching A-Z with a-z. Byte based, so
 * UTF-8 text stays intact and only ASCII letters fold. */
static int line_has(const char *line, const char *q, size_t qlen)
{
	const char *p;

	if (!qlen)
		return 0;
	for (p = line; *p; p++) {
		size_t k;

		for (k = 0; k < qlen; k++) {
			unsigned char a = (unsigned char)p[k];
			unsigned char b = (unsigned char)q[k];

			if (a == 0)
				break;
			if (a >= 'A' && a <= 'Z')
				a += (unsigned char)('a' - 'A');
			if (b >= 'A' && b <= 'Z')
				b += (unsigned char)('a' - 'A');
			if (a != b)
				break;
		}
		if (k == qlen)
			return 1;
	}
	return 0;
}

int html_find_lines(const HtmlDoc *doc, const char *query, int *outLines, int cap)
{
	size_t qlen;
	int n = 0;
	int i;

	if (!doc || !query || !outLines || cap <= 0)
		return 0;
	qlen = strlen(query);
	if (qlen == 0)
		return 0;
	for (i = 0; i < doc->lineCount && n < cap; i++) {
		if (doc->lines[i] && line_has(doc->lines[i], query, qlen))
			outLines[n++] = i;
	}
	return n;
}

void html_free(HtmlDoc *doc)
{
	if (!doc)
		return;
	free(doc->title);
	free(doc->storage);
	free(doc->lines);
	{
		int i;

		for (i = 0; i < doc->urlCount; i++)
			free(doc->urls[i]);
	}
	free(doc->urls);
	free(doc->urlNext);
	free(doc->urlBucket);
	free(doc->links);
	free(doc->heads);
	free(doc->anchors);
	free(doc->imgs);
	free(doc->styles);
	free(doc->lineStyle);
	free(doc->lineScale);
	free(doc->lineImg);
	free(doc->lineY);
	free(doc->lineH);
	free(doc->lineBox);
	free(doc->lineX);
	free(doc->boxes);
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
