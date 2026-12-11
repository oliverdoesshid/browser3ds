/*
 * css.h - a small part of CSS: the styles that this browser can show.
 *
 * The text keeps one column, but a block can now bring a box: a background,
 * a border, padding and margin, a maximum width, and a text alignment. The
 * colours of the text and of the box come from the page too. This module
 * reads the <style> blocks of a page and answers that question for one
 * element. No 3DS dependency: it also builds on a PC.
 */
#ifndef BROWSER3DS_CSS_H
#define BROWSER3DS_CSS_H

#include <stddef.h>

#define CSS_HIDE  0x01 /* display: none, visibility: hidden */
#define CSS_BOLD  0x02 /* font-weight: bold or 600 and up */
#define CSS_BIG   0x04 /* font-size larger than the page text */
#define CSS_SMALL 0x08 /* font-size smaller than the page text */

/* Which parts of a CssBox are set by the page. */
#define CSS_SET_FG      0x01
#define CSS_SET_BG      0x02
#define CSS_SET_BORDER  0x04
#define CSS_SET_PAD     0x08
#define CSS_SET_MARGIN  0x10
#define CSS_SET_ALIGN   0x20
#define CSS_SET_MAXW    0x40
#define CSS_SET_DISPLAY 0x80 /* a block: div, p, table and the like */

/* The look of one element. Colour values are 0xRRGGBB. */
typedef struct {
	int flags;          /* CSS_HIDE, CSS_BOLD, CSS_BIG, CSS_SMALL */
	unsigned int set;   /* CSS_SET_* bits that the page wrote */
	unsigned int fg;    /* text colour */
	unsigned int bg;    /* background colour */
	unsigned int border;/* border colour */
	unsigned char bw;   /* border width in pixels, 0 to 2 */
	unsigned char pad;  /* padding in pixels, 0 to 12 */
	unsigned char margin; /* margin in pixels, 0 to 12 */
	unsigned char align;  /* 0 left, 1 centre, 2 right */
	unsigned char maxW;   /* max width in percent, 0 = no limit */
} CssBox;

/* Forget the rules of the last page. */
void css_reset(void);

/* Read the <style> blocks of a page on the card and keep its rules. */
void css_load_file(const char *path);

/* The look of one element. name is the tag name in small letters, attrs
 * points at the start tag text after the name and len counts it. The
 * element's own style="..." attribute counts too. */
void css_element_box(const char *name, const char *attrs, size_t len, CssBox *out);

/* The flags of one element (a shorter form of css_element_box). */
int css_element(const char *name, const char *attrs, size_t len);

/* The flags of one declaration list, as in style="...". */
int css_declarations(const char *s, size_t len);

/* A length such as 16px, 1.5em or 90% as pixels for this screen, or -1
 * when the text does not name a length. */
int css_length(const char *s, size_t len);

/* 1 when the element class list (lower case) holds one of the given words. */
int css_class_has(const char *classes, const char *word);

#endif
