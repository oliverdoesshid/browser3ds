/*
 * html.h - HTML to text, link collection, search forms and line layout.
 *
 * This module has no 3DS dependency, so it also builds on a PC.
 */
#ifndef BROWSER3DS_HTML_H
#define BROWSER3DS_HTML_H

#include <stddef.h>

#define HTML_MAX_LINKS   20000
#define HTML_MAX_LINES   750000
#define HTML_MAX_FIELDS  16
/* One style byte for each source line of the plain text. */
#define HTML_ST_HEAD1  0x01
#define HTML_ST_HEAD2  0x02
#define HTML_ST_HEAD3  0x03
#define HTML_ST_HEAD4  0x04
#define HTML_ST_HEAD5  0x05
#define HTML_ST_HEAD6  0x06
#define HTML_ST_HEADMASK 0x07
#define HTML_ST_PRE    0x08
/* CSS gives a part of the page a larger, a smaller or a bolder text. */
#define HTML_ST_BOLD   0x10
#define HTML_ST_BIG    0x20
#define HTML_ST_SMALL  0x40

/* A visual container: a block with a background, a border, padding, a
 * maximum width or a text alignment, from the page's CSS. */
#define HTML_MAX_BOXES 200

typedef struct {
	int startLine;      /* first line of the box, -1 until the layout sees it */
	int endLine;        /* last line, -1 while the box is open */
	float x;            /* left edge of the box, in page pixels */
	float w;            /* width of the box, in page pixels */
	float pad;          /* padding inside the border */
	unsigned int fg;    /* text colour, 0 = page default */
	unsigned int bg;    /* background colour, 0 = none */
	unsigned int border;/* border colour, 0 = none */
	unsigned char bw;   /* border width, 0 to 2 */
	unsigned char align;/* 0 left, 1 centre, 2 right */
	unsigned char hasFg;/* 1 when the page set a text colour */
} HtmlBox;

/* Pictures on a page. A picture that the page declares as small flows in
 * the text; the others get a line of their own. */
#define HTML_MAX_IMGS 128
#define HTML_IMG_LINE_H 124.0f  /* the biggest space a picture may take */
#define HTML_IMG_BOX_W  256.0f
#define HTML_IMG_FLOW    32     /* a picture this small stays in the text */

typedef struct {
	int link;      /* link that opens the picture, or -1 */
	const char *src; /* the address, interned by the document */
	size_t pos;    /* where the picture sits in the plain text */
	size_t end;    /* just past the picture text */
	char alt[64];
	int boxW, boxH; /* size the picture takes on the screen */
	int line;      /* screen line, -1 until the layout sets it */
	int x;         /* pixel offset in that line */
	int flow;      /* 1 when the picture sits in the text, not on a line */
	int declared;  /* 1 when the page gave a width or a height */
} HtmlImage;

#define HTML_MAX_ANCHORS 8000
#define HTML_NAME_MAX    96 /* longest section name we keep */

typedef struct {
	int startLine;        /* line where the link text starts */
	unsigned short startX; /* pixel offset in that line */
	unsigned short endX;   /* pixel offset in the last line */
	int endLine;          /* line where the link text ends */
	size_t textStart;     /* byte range of the link text in the page text */
	size_t textEnd;
	/* The address is kept once per document, so a page with 200 links to
	 * the same site does not hold 200 copies of its base. Owned by the
	 * document, valid until html_free(). */
	const char *url;
	unsigned char media;  /* 1 when the link is a video or audio file */
} HtmlLink;

typedef struct {
	char name[64];
	char value[128];
} HtmlField;

/* A heading of the page, for the section list on the touch screen. */
#define HTML_MAX_HEADS 200

typedef struct {
	char text[72];  /* the words of the heading, spaces collapsed */
	int level;      /* 1 for h1, 6 for h6 */
	int line;       /* screen line, -1 until the layout finds it */
	size_t textPos; /* byte offset of the heading in the plain text */
} HtmlHead;

/* An id or a name that a "#section" link on this page points at. */
typedef struct {
	char name[HTML_NAME_MAX];
	size_t textPos; /* byte offset in the page text */
	int line;       /* screen line, -1 until the layout finds it */
} HtmlAnchor;

/* The search form of a page, if it has a usable one. */
typedef struct {
	char action[512];   /* absolute address to send the data to */
	int field;          /* index of the field the user fills in */
	int fieldCount;
	int is_search;      /* the field was declared as type="search" */
	HtmlField fields[HTML_MAX_FIELDS];
} HtmlForm;

typedef struct {
	char *title;      /* page title, or NULL */
	unsigned char *styles;     /* style byte for each source line */
	int styleCount;
	unsigned char *lineStyle;  /* style byte for each line on screen */
	unsigned char *lineScale;  /* text size of each line, 100 = normal */
	short *lineImg;            /* picture on the line, or -1 */
	float *lineY;              /* top of each line, in pixels */
	float *lineH;              /* height of each line, in pixels */
	unsigned char *lineBox;    /* box of each line, 0 = none (index + 1) */
	unsigned short *lineX;     /* left edge of each line, in page pixels */
	HtmlBox *boxes;            /* the containers of the page, in order */
	int boxCount;
	HtmlImage *imgs;           /* pictures found while the page is read */
	int imgCount;
	int imgCap;                /* slots in imgs, grows as the page needs */
	char *storage;    /* the line strings live in this buffer, owned */
	char **lines;     /* pointers into storage, owned */
	int lineCount;
	HtmlLink *links;    /* this array grows as the page needs it */
	int linkCount;
	/* The interned addresses: one copy of each, plus a chained hash so a
	 * repeated address costs a short compare, not a new string. */
	char **urls;
	int *urlNext;
	int urlCount;
	int urlCap;
	int *urlBucket;
	int linkCap;        /* slots in links, at most HTML_MAX_LINKS */
	HtmlHead *heads;    /* the headings of the page, in order */
	int headCount;
	int headCap;        /* slots in heads, at most HTML_MAX_HEADS */
	HtmlAnchor *anchors; /* this array grows as the page needs it */
	int anchorCount;
	int anchorCap;      /* slots in anchors, at most HTML_MAX_ANCHORS */
	HtmlForm form;    /* valid when hasForm is set */
	int hasForm;
	int truncated;    /* 1 when text, links or section targets were dropped */
	int blockedCount; /* links dropped by the adblocker */
} HtmlDoc;

/* Remember the decoded size of a picture that the page gave no size for.
 * The next read of the page gives it the right box. */
int html_add_image_size(const char *url, int w, int h);
void html_clear_image_sizes(void);

/* Tell the line wrapper how wide a line may be (pixels). */
void html_set_metrics(float maxWidth);

/* Tell the line wrapper the advance width of one ASCII character. */
void html_set_char_width(unsigned char ch, float width);

/* Which adblock mode the parser uses (0-2, see block.h). */
void html_set_block(int mode);

/* Where the plain text of a page is kept while it is cut into lines. The
 * app points this at the SD card; a test can leave the default. */
void html_set_tmp_path(const char *path);

/* Convert HTML to a laid out HtmlDoc. Returns 0 on success. */
int html_parse(const char *html, const char *baseUrl, HtmlDoc *doc);

/* 1 when the last parse failed for want of heap, not for a bad file. */
int html_out_of_memory(void);

/* The same, for a page already on the SD card. The file is read in parts, so
 * the page size does not grow the memory use. contentType picks the charset. */
int html_parse_file(const char *path, const char *baseUrl, const char *contentType,
		    HtmlDoc *doc);

/* The same, for the part [start, end) of the file. Reader mode uses this to
 * read only the main article of a page. */
int html_parse_file_range(const char *path, size_t start, size_t end,
			  const char *baseUrl, const char *contentType, HtmlDoc *doc);

/* Drop menus, sidebars and footers while a page is read. 0 is off. */
void html_set_reader(int on);

/* Find a meta refresh target. Returns 1 and writes the absolute address. */
int html_find_meta_redirect(const char *html, const char *baseUrl, char *out,
			    size_t outSize);

/* Find where a page sends the reader: a meta refresh or a simple
 * JavaScript redirect (location.href / replace / window.location).
 * Returns 1 and writes the absolute address when one is found. */
int html_find_redirect(const char *html, const char *baseUrl, char *out, size_t outSize);

/* The same, for the first 32 KB of a file on the SD card. */
int html_file_meta_redirect(const char *path, const char *baseUrl, char *out,
			    size_t outSize);

/* Meta refresh or simple script redirect, same file cap. */
int html_file_redirect(const char *path, const char *baseUrl, char *out, size_t outSize);

/* Find query in the laid out lines (ASCII case-insensitive, byte-safe for
 * UTF-8). Writes up to cap line numbers into outLines. Returns matches. */
int html_find_lines(const HtmlDoc *doc, const char *query, int *outLines, int cap);

void html_free(HtmlDoc *doc);

/* Build the GET address for a form, with the user's text in the main field.
 * Returns 0 when the result does not fit in the output buffer. */
int html_form_submit(const HtmlForm *form, const char *text, char *out, size_t outSize);

#endif
