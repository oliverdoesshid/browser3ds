/*
 * js.h - a very small part of JavaScript.
 *
 * The browser has no script engine and no page boxes. What a small script on
 * a plain page does is often only this: write some text, hide a part, set a
 * title or move to another address. This module runs that part of the
 * language: numbers, strings, variables, if, for, while, functions and a
 * small document object. No 3DS dependency: it also builds on a PC.
 */
#ifndef BROWSER3DS_JS_H
#define BROWSER3DS_JS_H

#include <stddef.h>

typedef struct {
	int scripts;        /* script blocks that ran */
	int changed;        /* the page text changed: read outPath */
	char outPath[128];  /* the page file to read */
	char redirect[512]; /* an address a script asked for, else empty */
	char title[256];    /* a title a script set, else empty */
	int error;          /* a script stopped on an error */
} JsPage;

/* Run the inline scripts of a page on the card. outPath names the file that
 * holds the page after the scripts, when one is needed. */
void js_run_file(const char *path, const char *outPath, JsPage *out);

#endif
