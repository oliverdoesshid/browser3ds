/*
 * reader.h - find the main article of a page.
 *
 * Many pages put their text between menus, sidebars and footers. This module
 * looks for the part that holds the text: <main>, <article>, or an element
 * with a name that pages use for the text. It has no 3DS dependency, so it
 * also builds on a PC.
 */
#ifndef BROWSER3DS_READER_H
#define BROWSER3DS_READER_H

#include <stddef.h>

typedef struct {
	size_t start;    /* first byte of the main part in the file */
	size_t end;      /* the byte just past it */
	size_t textAll;  /* text bytes in the whole page */
	size_t textMain; /* text bytes in the main part */
} ReaderRange;

/* Find the main part of a page that is already on the card. Returns 1 and
 * fills out when the page has one. Returns 0 when it has none; the whole
 * page is then the best text. */
int reader_find_main(const char *path, ReaderRange *out);

#endif
