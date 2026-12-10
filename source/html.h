/*
 * html.h - HTML to text, link collection, search forms and line layout.
 *
 * This module has no 3DS dependency, so it also builds on a PC.
 */
#ifndef BROWSER3DS_HTML_H
#define BROWSER3DS_HTML_H

#include <stddef.h>

#define HTML_MAX_LINKS   4000
#define HTML_MAX_LINES   40000
#define HTML_MAX_FIELDS  16
#define HTML_MAX_ANCHORS 4000
#define HTML_NAME_MAX    96 /* longest section name we keep */

typedef struct {
	int startLine;    /* line where the link text starts */
	int startX;       /* pixel offset in that line */
	int endLine;      /* line where the link text ends */
	int endX;         /* pixel offset in that line */
	size_t textStart; /* byte range of the link text in HtmlDoc.plain */
	size_t textEnd;
	char url[512];
	int media;      /* 1 when the link is a video or audio file */
} HtmlLink;

typedef struct {
	char name[64];
	char value[128];
} HtmlField;

/* An id or a name that a "#section" link on this page points at. */
typedef struct {
	char name[HTML_NAME_MAX];
	size_t textPos; /* byte offset in HtmlDoc.plain */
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
	char *plain;      /* filtered text, owned */
	char *storage;    /* the line strings live in this buffer, owned */
	char **lines;     /* pointers into storage, owned */
	int lineCount;
	HtmlLink *links;    /* array of HTML_MAX_LINKS entries, owned */
	int linkCount;
	HtmlAnchor *anchors; /* array of HTML_MAX_ANCHORS entries, owned */
	int anchorCount;
	HtmlForm form;    /* valid when hasForm is set */
	int hasForm;
	int truncated;    /* 1 when text, links or section targets were dropped */
	int blockedCount; /* links dropped by the adblocker */
} HtmlDoc;

/* Tell the line wrapper how wide a line may be (pixels). */
void html_set_metrics(float maxWidth);

/* Tell the line wrapper the advance width of one ASCII character. */
void html_set_char_width(unsigned char ch, float width);

/* Which adblock mode the parser uses (0-2, see block.h). */
void html_set_block(int mode);

/* Convert HTML to a laid out HtmlDoc. Returns 0 on success. */
int html_parse(const char *html, const char *baseUrl, HtmlDoc *doc);

/* The same, for a page already on the SD card. The file is read in parts, so
 * the page size does not grow the memory use. contentType picks the charset. */
int html_parse_file(const char *path, const char *baseUrl, const char *contentType,
		    HtmlDoc *doc);

void html_free(HtmlDoc *doc);

/* Build the GET address for a form, with the user's text in the main field.
 * Returns 0 when the result does not fit in the output buffer. */
int html_form_submit(const HtmlForm *form, const char *text, char *out, size_t outSize);

#endif
