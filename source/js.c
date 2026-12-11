/*
 * js.c - a very small JavaScript engine, made for plain text pages.
 *
 * It reads the page from the card into one buffer, finds each inline
 * <script>, runs it against that buffer, and puts what document.write()
 * wrote in place of the script. The parts of the language are: numbers,
 * strings, true/false, var/let/const, if/else, for, while, functions with
 * return, and a small document object:
 *
 *   document.write, document.writeln, document.title
 *   document.getElementById(id), document.querySelector("#id")
 *   el.style.display = "none", el.hidden = true
 *   el.innerHTML / el.textContent / el.innerText = "..."
 *   location.href = "..."
 *
 * Every step costs one, and a script that runs too long stops. A page above
 * 2 MB keeps its scripts off, because the buffer would cost too much RAM.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#include "js.h"

#define JS_FILE_MAX  (512 * 1024)          /* page size that runs scripts */
#define JS_BUF_MAX   (3 * 1024 * 1024)     /* page after the scripts */
#define JS_ARENA_MAX (4 * 1024 * 1024)     /* all strings of one page */
#define JS_STEPS     200000                /* work one script may do */
#define JS_CODE_MAX  (12 * 1024)           /* one script block, at most */
#define JS_MAX_PROGRAMS 64                 /* script blocks on one page */
#define JS_DEPTH_MAX 24
#define JS_STR_MAX   (256 * 1024)
#define JS_OUT_MAX   (1024 * 1024)

/* ------------------------------------------------------------------ */
/* values                                                             */
/* ------------------------------------------------------------------ */

enum { V_UNDEF, V_NULL, V_BOOL, V_NUM, V_STR, V_OBJ, V_FUNC };
enum { O_DOC, O_EL, O_STYLE, O_LOC, O_WIN, O_CONSOLE, O_MATH, O_ARR };

typedef struct Expr Expr;
typedef struct Stmt Stmt;

typedef struct {
	int t;
	double n;
	int b;
	const char *s;
	int obj;
	Expr *fn;
} Val;

typedef struct {
	int kind;
	int node;   /* O_EL: index in the node table */
	int arr;    /* O_ARR: index in the array table */
} Obj;

typedef struct {
	Val *v;
	int n;
	int cap;
} Arr;

static int arr_push(Arr *a, Val v);

typedef struct {
	Val v[40];
	int n;
} Var;

/* ------------------------------------------------------------------ */
/* page state                                                         */
/* ------------------------------------------------------------------ */

static char *sBuf;          /* the page HTML */
static size_t sLen;
static size_t sCap;
static int sDirty;          /* the page text changed */
static long sAnchor = -1;   /* this offset moves with edits before it */
/* a function of one script can be called from a later script: keep them all */
static Stmt *sPrograms[JS_MAX_PROGRAMS];
static int sProgramCount;

static char *sArena;
static size_t sArenaLen;
static size_t sArenaCap;

static char *sOut;          /* what document.write wrote for this script */
static size_t sOutLen;
static size_t sOutCap;

static JsPage *sPage;
static const char *sScript; /* the script text */
static size_t sScriptLen;
static size_t sScriptPos;
static int sSteps;
static int sDead;

static Val sGlobals[96];
static char sGlobalNames[96][32];
static int sGlobalCount;
static Val sLocals[48];
static char sLocalNames[48][32];
static int sLocalCount;

static Obj sObjs[64];
static int sObjCount;
static Arr sArrs[16];
static int sArrCount;

typedef struct {
	size_t tagStart;   /* the '<' of the start tag */
	size_t contentStart;
	size_t contentEnd; /* set when the close tag is known */
	size_t tagEnd;
	char name[12];
	int closed;
} Node;

static Node sNodes[32];
static int sNodeCount;

/* ------------------------------------------------------------------ */
/* small helpers                                                      */
/* ------------------------------------------------------------------ */

static Val v_undef(void)
{
	Val v;

	memset(&v, 0, sizeof(v));
	v.t = V_UNDEF;
	return v;
}

static Val v_null(void)
{
	Val v;

	memset(&v, 0, sizeof(v));
	v.t = V_NULL;
	return v;
}

static Val v_num(double n)
{
	Val v;

	memset(&v, 0, sizeof(v));
	v.t = V_NUM;
	v.n = n;
	return v;
}

static Val v_bool(int b)
{
	Val v;

	memset(&v, 0, sizeof(v));
	v.t = V_BOOL;
	v.b = b ? 1 : 0;
	return v;
}

/* All strings of a page live in one block and go away together. */
static const char *arena_put(const char *s, size_t n)
{
	char *p;

	if (n > JS_STR_MAX)
		n = JS_STR_MAX;
	if (sArenaLen + n + 1 > sArenaCap) {
		size_t nc = sArenaCap ? sArenaCap * 2 : 16384;

		while (nc < sArenaLen + n + 1)
			nc *= 2;
		if (nc > JS_ARENA_MAX)
			nc = JS_ARENA_MAX;
		if (sArenaLen + n + 1 > nc)
			return ""; /* the script is too big for this browser */
		{
			char *np = (char *)realloc(sArena, nc);

			if (!np)
				return "";
			sArena = np;
			sArenaCap = nc;
		}
	}
	p = sArena + sArenaLen;
	if (n)
		memcpy(p, s, n);
	p[n] = 0;
	sArenaLen += n + 1;
	return p;
}

static const char *arena_str(const char *s)
{
	return arena_put(s, strlen(s));
}

static Val v_str(const char *s)
{
	Val v;

	memset(&v, 0, sizeof(v));
	v.t = V_STR;
	v.s = s ? s : "";
	return v;
}

static int arr_push(Arr *a, Val v)
{
	if (a->n >= 64)
		return 0;
	if (a->n >= a->cap) {
		int nc = a->cap ? a->cap * 2 : 8;
		Val *nv;

		if (nc > 64)
			nc = 64;
		nv = (Val *)realloc(a->v, sizeof(Val) * (size_t)nc);
		if (!nv)
			return 0;
		a->v = nv;
		a->cap = nc;
	}
	a->v[a->n++] = v;
	return 1;
}

static Val v_obj(int kind)
{
	Val v;
	Obj *o;

	memset(&v, 0, sizeof(v));
	if (sObjCount >= (int)(sizeof(sObjs) / sizeof(sObjs[0])))
		return v_null();
	o = &sObjs[sObjCount];
	memset(o, 0, sizeof(*o));
	o->kind = kind;
	o->node = -1;
	o->arr = -1;
	v.t = V_OBJ;
	v.obj = sObjCount++;
	return v;
}

static void num_text(double n, char *out, size_t cap)
{
	if (n == (double)(long)n && fabs(n) < 1e15)
		snprintf(out, cap, "%ld", (long)n);
	else
		snprintf(out, cap, "%g", n);
}

static const char *to_text(Val v, char *tmp, size_t cap)
{
	switch (v.t) {
	case V_STR:
		return v.s;
	case V_NUM:
		num_text(v.n, tmp, cap);
		return tmp;
	case V_BOOL:
		return v.b ? "true" : "false";
	case V_NULL:
		return "null";
	case V_UNDEF:
		return "undefined";
	case V_OBJ:
		return "[object]";
	case V_FUNC:
		return "function";
	}
	return "";
}

static double to_num(Val v)
{
	char tmp[64];

	if (v.t == V_NUM)
		return v.n;
	if (v.t == V_BOOL)
		return v.b ? 1.0 : 0.0;
	if (v.t == V_STR)
		return strtod(v.s, NULL);
	(void)tmp;
	return 0.0;
}

static int truthy(Val v)
{
	switch (v.t) {
	case V_BOOL:
		return v.b;
	case V_NUM:
		return v.n != 0.0;
	case V_STR:
		return v.s[0] != 0;
	case V_NULL:
	case V_UNDEF:
		return 0;
	default:
		return 1;
	}
}

/* ------------------------------------------------------------------ */
/* the page buffer                                                    */
/* ------------------------------------------------------------------ */

static int buf_reserve(size_t need)
{
	char *np;
	size_t nc;

	if (need <= sCap)
		return 1;
	nc = sCap ? sCap : 65536;
	while (nc < need)
		nc *= 2;
	if (nc > JS_BUF_MAX)
		nc = JS_BUF_MAX;
	if (need > nc)
		return 0;
	np = (char *)realloc(sBuf, nc);
	if (!np)
		return 0;
	sBuf = np;
	sCap = nc;
	return 1;
}

/* Put ins in place of [start, end). */
static int buf_edit(size_t start, size_t end, const char *ins, size_t inlen)
{
	size_t tail;

	if (start > sLen || end > sLen || start > end)
		return 0;
	if (sAnchor >= 0 && (long)start < sAnchor)
		sAnchor += (long)inlen - (long)(end - start);
	tail = sLen - end;
	if (sLen - (end - start) + inlen + 1 > JS_BUF_MAX)
		return 0;
	if (!buf_reserve(sLen - (end - start) + inlen + 1))
		return 0;
	memmove(sBuf + start + inlen, sBuf + end, tail);
	if (inlen)
		memcpy(sBuf + start, ins, inlen);
	sLen = sLen - (end - start) + inlen;
	sBuf[sLen] = 0;
	sDirty = 1;
	/* the elements found earlier move with the text */
	{
		long delta = (long)inlen - (long)(end - start);
		int i;

		if (delta != 0) {
			for (i = 0; i < sNodeCount; i++) {
				Node *nd = &sNodes[i];

				if (delta > 0) {
					if (nd->tagStart >= end)
						nd->tagStart += (size_t)delta;
					if (nd->contentStart >= end)
						nd->contentStart += (size_t)delta;
				} else {
					if (nd->tagStart >= end)
						nd->tagStart -= (size_t)(-delta);
					if (nd->contentStart >= end)
						nd->contentStart -= (size_t)(-delta);
				}
				nd->tagEnd = nd->tagStart;
				nd->closed = 0;
			}
		}
	}
	return 1;
}

/* Find word in buf[start..), small letters only. -1 when it is not there. */
static long find_word(size_t from, const char *word)
{
	size_t wl = strlen(word);
	size_t i;

	for (i = from; i + wl <= sLen; i++) {
		size_t k;

		for (k = 0; k < wl; k++) {
			if (tolower((unsigned char)sBuf[i + k]) !=
			    (unsigned char)word[k])
				break;
		}
		if (k == wl)
			return (long)i;
	}
	return -1;
}

/* The tag that starts at '<' at pos: its name and the end of the tag. */
static int tag_at(size_t pos, char *name, size_t ncap, size_t *tagEnd,
		  size_t *afterName)
{
	size_t i = pos + 1;
	size_t n = 0;

	if (pos >= sLen || sBuf[pos] != '<')
		return 0;
	if (i < sLen && sBuf[i] == '/')
		i++;
	while (i < sLen && n + 1 < ncap &&
	       (isalnum((unsigned char)sBuf[i]) || sBuf[i] == '-' || sBuf[i] == ':'))
		name[n++] = (char)tolower((unsigned char)sBuf[i++]);
	name[n] = 0;
	if (!n)
		return 0;
	if (afterName)
		*afterName = i;
	while (i < sLen && sBuf[i] != '>')
		i++;
	if (i >= sLen)
		return 0;
	*tagEnd = i + 1;
	return 1;
}

static int is_void_name(const char *n)
{
	static const char *voids[] = {
		"br", "img", "hr", "input", "meta", "link", "source", "area",
		"base", "col", "embed", "param", "track", "wbr", NULL
	};
	int i;

	for (i = 0; voids[i]; i++) {
		if (strcmp(n, voids[i]) == 0)
			return 1;
	}
	return 0;
}

/* Find the element with this id. Returns a node index or -1. */
static int node_by_id(const char *id)
{
	size_t i = 0;
	size_t idl = strlen(id);

	while (i < sLen) {
		long at = find_word(i, "<");
		char name[12];
		size_t tagEnd, afterName;

		if (at < 0)
			break;
		i = (size_t)at;
		if (!tag_at(i, name, sizeof(name), &tagEnd, &afterName) ||
		    (i + 1 < sLen && sBuf[i + 1] == '/')) {
			i++;
			continue;
		}
		/* look for id="..." inside the tag */
		{
			size_t k = afterName;
			int hit = 0;

			while (k < tagEnd) {
				/* a whole attribute name: not "data-id" */
				if ((k == afterName ||
				     isspace((unsigned char)sBuf[k - 1])) &&
				    (sBuf[k] == 'i' || sBuf[k] == 'I') &&
				    (k + 2 < tagEnd) &&
				    (sBuf[k + 1] == 'd' || sBuf[k + 1] == 'D') &&
				    sBuf[k + 2] == '=') {
					size_t v = k + 3;
					char quote = 0;
					size_t n = 0;

					if (v < tagEnd && (sBuf[v] == '"' || sBuf[v] == '\''))
						quote = sBuf[v++];
					while (v < tagEnd && n < idl) {
						if (quote && sBuf[v] == quote)
							break;
						if (!quote && (sBuf[v] == ' ' || sBuf[v] == '>'))
							break;
						if (sBuf[v] != id[n])
							break;
						v++;
						n++;
					}
					if (n == idl && (v >= tagEnd || sBuf[v] == quote ||
							 sBuf[v] == ' ' || sBuf[v] == '>'))
						hit = 1;
					break;
				}
				k++;
			}
			if (hit) {
				Node *nd;

				if (sNodeCount >= (int)(sizeof(sNodes) / sizeof(sNodes[0])))
					return -1;
				nd = &sNodes[sNodeCount];
				nd->tagStart = i;
				nd->tagEnd = tagEnd;
				nd->contentStart = tagEnd;
				nd->contentEnd = tagEnd;
				nd->closed = 0;
				snprintf(nd->name, sizeof(nd->name), "%s", name);
				return sNodeCount++;
			}
		}
		i = tagEnd;
	}
	return -1;
}

/* Where the content of this element ends: the '<' of its close tag. */
static size_t node_content_end(Node *nd)
{
	size_t i;
	size_t depth = 1;
	size_t end = sLen;

	if (nd->closed)
		return nd->contentEnd;
	nd->closed = 1;
	if (is_void_name(nd->name)) {
		nd->contentEnd = nd->contentStart;
		return nd->contentEnd;
	}
	i = nd->contentStart;
	while (i < sLen) {
		long at = find_word(i, "<");

		if (at < 0)
			break;
		i = (size_t)at;
		if (i + 1 < sLen && sBuf[i + 1] == '/') {
			char name[12];
			size_t tagEnd, afterName;

			if (!tag_at(i, name, sizeof(name), &tagEnd, &afterName))
				break;
			if (strcmp(name, nd->name) == 0) {
				if (--depth == 0) {
					end = i;
					break;
				}
			}
			i = tagEnd;
		} else {
			char name[12];
			size_t tagEnd, afterName;

			if (!tag_at(i, name, sizeof(name), &tagEnd, &afterName)) {
				i++;
				continue;
			}
			if (strcmp(name, nd->name) == 0)
				depth++;
			i = tagEnd;
		}
	}
	nd->contentEnd = end;
	return end;
}

/* Hide the element: the parser drops the part with this attribute. */
static void node_hide(Node *nd)
{
	size_t tagEnd, afterName;
	char name[12];

	if (!tag_at(nd->tagStart, name, sizeof(name), &tagEnd, &afterName))
		return;
	static const char mark[] = " data-js-hide=\"1\"";

	buf_edit(afterName, afterName, mark, strlen(mark));
}

static void node_set_content(Node *nd, const char *text)
{
	size_t end = node_content_end(nd);

	buf_edit(nd->contentStart, end, text, strlen(text));
}

/* The text of the page so far, for innerHTML reads. */
static const char *node_inner(Node *nd)
{
	size_t end = node_content_end(nd);

	if (end < nd->contentStart)
		end = nd->contentStart;
	return arena_put(sBuf + nd->contentStart, end - nd->contentStart);
}

static const char *buf_slice(size_t start, size_t end)
{
	if (end > sLen)
		end = sLen;
	if (start > end)
		start = end;
	return arena_put(sBuf + start, end - start);
}

/* ------------------------------------------------------------------ */
/* errors                                                             */
/* ------------------------------------------------------------------ */

static void js_fail(const char *why)
{
	(void)why;
	if (!sDead) {
		sDead = 1;
		if (sPage)
			sPage->error = 1;
	}
}

/* ------------------------------------------------------------------ */
/* tokens                                                             */
/* ------------------------------------------------------------------ */

enum { TK_EOF, TK_NUM, TK_STR, TK_ID, TK_PUNC };

static int sTokType;
static double sTokNum;
static const char *sTokStr;
static char sTokPunc[4];
static int sTokPuncLen;

static int is_id_start(int c)
{
	return isalpha(c) || c == '_' || c == '$';
}

static int is_id_char(int c)
{
	return isalnum(c) || c == '_' || c == '$';
}

static void js_skip_space(void)
{
	for (;;) {
		while (sScriptPos < sScriptLen &&
		       isspace((unsigned char)sScript[sScriptPos]))
			sScriptPos++;
		if (sScriptPos + 1 < sScriptLen && sScript[sScriptPos] == '/' &&
		    sScript[sScriptPos + 1] == '/') {
			while (sScriptPos < sScriptLen && sScript[sScriptPos] != '\n')
				sScriptPos++;
			continue;
		}
		if (sScriptPos + 1 < sScriptLen && sScript[sScriptPos] == '/' &&
		    sScript[sScriptPos + 1] == '*') {
			sScriptPos += 2;
			while (sScriptPos + 1 < sScriptLen &&
			       !(sScript[sScriptPos] == '*' && sScript[sScriptPos + 1] == '/'))
				sScriptPos++;
			sScriptPos = (sScriptPos + 2 < sScriptLen) ? sScriptPos + 2 : sScriptLen;
			continue;
		}
		return;
	}
}

static void next_token(void)
{
	char c;
	size_t start;

	sTokType = TK_EOF;
	sTokStr = "";
	sTokPuncLen = 0;
	js_skip_space();
	if (sScriptPos >= sScriptLen)
		return;
	c = sScript[sScriptPos];
	if (isdigit((unsigned char)c) ||
	    (c == '.' && sScriptPos + 1 < sScriptLen &&
	     isdigit((unsigned char)sScript[sScriptPos + 1]))) {
		char *end = NULL;

		sTokNum = strtod(sScript + sScriptPos, &end);
		if (end)
			sScriptPos = (size_t)(end - sScript);
		sTokType = TK_NUM;
		return;
	}
	if (c == '"' || c == '\'') {
		char quote = c;
		char *tmp = (char *)malloc(4096);
		size_t n = 0;
		size_t cap = 4096;

		sScriptPos++;
		while (sScriptPos < sScriptLen && sScript[sScriptPos] != quote) {
			char ch = sScript[sScriptPos++];

			if (ch == '\\' && sScriptPos < sScriptLen) {
				char e = sScript[sScriptPos++];

				if (e == 'n')
					ch = '\n';
				else if (e == 't')
					ch = '\t';
				else if (e == 'r')
					ch = '\r';
				else if (e == 'u' && sScriptPos + 3 < sScriptLen) {
					char hex[8];

					memcpy(hex, sScript + sScriptPos, 4);
					hex[4] = 0;
					ch = (char)strtol(hex, NULL, 16);
					sScriptPos += 4;
				} else
					ch = e;
			}
			if (n + 2 > cap) {
				char *np = (char *)realloc(tmp, cap * 2);

				if (!np)
					break;
				tmp = np;
				cap *= 2;
			}
			tmp[n++] = ch;
		}
		if (sScriptPos < sScriptLen)
			sScriptPos++; /* the closing quote */
		if (!tmp) {
			js_fail("out of memory");
			return;
		}
		sTokStr = arena_put(tmp, n);
		free(tmp);
		sTokType = TK_STR;
		return;
	}
	if (is_id_start((unsigned char)c)) {
		start = sScriptPos;
		while (sScriptPos < sScriptLen &&
		       is_id_char((unsigned char)sScript[sScriptPos]))
			sScriptPos++;
		sTokStr = arena_put(sScript + start, sScriptPos - start);
		sTokType = TK_ID;
		return;
	}
	/* punctuation, longest first */
	{
		static const char *punct[] = {
			"===", "!==", "==", "!=", "<=", ">=", "&&", "||", "++",
			"--", "+=", "-=", "*=", "/=", "=>", NULL
		};
		int i;

		for (i = 0; punct[i]; i++) {
			size_t pl = strlen(punct[i]);

			if (sScriptPos + pl <= sScriptLen &&
			    strncmp(sScript + sScriptPos, punct[i], pl) == 0) {
				memcpy(sTokPunc, punct[i], pl);
				sTokPuncLen = (int)pl;
				sScriptPos += pl;
				sTokType = TK_PUNC;
				return;
			}
		}
		sTokPunc[0] = c;
		sTokPunc[1] = 0;
		sTokPuncLen = 1;
		sScriptPos++;
		sTokType = TK_PUNC;
	}
}

static int tok_is(const char *p)
{
	return sTokType == TK_PUNC && sTokPuncLen == (int)strlen(p) &&
	       strcmp(sTokPunc, p) == 0;
}

static int tok_kw(const char *w)
{
	return sTokType == TK_ID && strcmp(sTokStr, w) == 0;
}

static int tok_accept(const char *p)
{
	if (tok_is(p)) {
		next_token();
		return 1;
	}
	return 0;
}

static int tok_accept_kw(const char *w)
{
	if (tok_kw(w)) {
		next_token();
		return 1;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* syntax tree                                                        */
/* ------------------------------------------------------------------ */

enum {
	X_NUM, X_STR, X_BOOL, X_NULL, X_VAR,
	X_ASSIGN, X_BIN, X_UN, X_CALL, X_MEMBER, X_INDEX, X_TERN,
	X_INC, X_DEC, X_ARR, X_FUNC
};

struct Expr {
	int k;
	double num;
	const char *s;      /* string literal, variable name, member name, op */
	Expr *a, *b, *c;
	Expr **args;
	int nargs;
	Expr **items;       /* array literal */
	int nitems;
	char **params;      /* function */
	int nparams;
	Stmt *body;
	int post;           /* ++ and -- written after the name */
};

enum {
	S_EXPR, S_VAR, S_IF, S_FOR, S_WHILE, S_FUNC, S_RETURN, S_BREAK,
	S_CONTINUE, S_BLOCK, S_EMPTY
};

struct Stmt {
	int k;
	Expr *e;
	Stmt *a, *b;        /* then / else, init / body */
	Stmt **list;
	int n;
	const char *name;
	Expr *init;         /* for: init, cond, step */
	Expr *cond;
	Expr *step;
};

static Expr *ex_new(int k)
{
	Expr *e = (Expr *)calloc(1, sizeof(*e));

	if (!e) {
		js_fail("out of memory");
		return NULL;
	}
	e->k = k;
	return e;
}

static Stmt *st_new(int k)
{
	Stmt *s = (Stmt *)calloc(1, sizeof(*s));

	if (!s) {
		js_fail("out of memory");
		return NULL;
	}
	s->k = k;
	return s;
}

static void ex_free(Expr *e);
static void st_free(Stmt *s);

static void ex_free(Expr *e)
{
	int i;

	if (!e)
		return;
	ex_free(e->a);
	ex_free(e->b);
	ex_free(e->c);
	for (i = 0; i < e->nargs; i++)
		ex_free(e->args[i]);
	free(e->args);
	for (i = 0; i < e->nitems; i++)
		ex_free(e->items[i]);
	free(e->items);
	for (i = 0; i < e->nparams; i++)
		free(e->params[i]);
	free(e->params);
	st_free(e->body);
	free(e);
}

static void st_free(Stmt *s)
{
	int i;

	if (!s)
		return;
	ex_free(s->e);
	ex_free(s->init);
	ex_free(s->cond);
	ex_free(s->step);
	st_free(s->a);
	st_free(s->b);
	for (i = 0; i < s->n; i++)
		st_free(s->list[i]);
	free(s->list);
	free(s);
}

/* ------------------------------------------------------------------ */
/* parser                                                             */
/* ------------------------------------------------------------------ */

static Expr *parse_expr(void);
static Stmt *parse_stmt(void);

static Expr *parse_primary(void)
{
	Expr *e;

	if (sDead)
		return NULL;
	if (sTokType == TK_NUM) {
		e = ex_new(X_NUM);
		if (e)
			e->num = sTokNum;
		next_token();
		return e;
	}
	if (sTokType == TK_STR) {
		e = ex_new(X_STR);
		if (e)
			e->s = sTokStr;
		next_token();
		return e;
	}
	if (tok_kw("true") || tok_kw("false")) {
		e = ex_new(X_BOOL);
		if (e)
			e->num = tok_kw("true") ? 1 : 0;
		next_token();
		return e;
	}
	if (tok_kw("null") || tok_kw("undefined")) {
		e = ex_new(X_NULL);
		next_token();
		return e;
	}
	if (tok_kw("function")) {
		/* function () { ... } as a value: not needed on plain pages */
		js_fail("function value");
		return NULL;
	}
	if (tok_accept("(")) {
		e = parse_expr();
		tok_accept(")");
		return e;
	}
	if (tok_accept("[")) {
		Expr **items = NULL;
		int n = 0;
		int cap = 0;

		e = ex_new(X_ARR);
		if (!e)
			return NULL;
		while (!sDead && sTokType != TK_EOF && !tok_is("]")) {
			Expr *it = parse_expr();

			/* one flat array, grown by doubling: not one malloc a
			 * node */
			if (n >= cap) {
				int nc = cap ? cap * 2 : 8;
				Expr **np = (Expr **)realloc(
					items, sizeof(Expr *) * (size_t)nc);

				if (!np) {
					js_fail("out of memory");
					break;
				}
				items = np;
				cap = nc;
			}
			items[n++] = it;
			if (!tok_accept(","))
				break;
		}
		tok_accept("]");
		e->items = items;
		e->nitems = n;
		return e;
	}
	if (sTokType == TK_ID) {
		e = ex_new(X_VAR);
		if (e)
			e->s = sTokStr;
		next_token();
		return e;
	}
	js_fail("unexpected token");
	return NULL;
}

static Expr *parse_postfix(void)
{
	Expr *e = parse_primary();

	while (e && !sDead) {
		if (tok_accept(".")) {
			Expr *m;

			if (sTokType != TK_ID) {
				js_fail("name after .");
				break;
			}
			m = ex_new(X_MEMBER);
			if (!m)
				break;
			m->a = e;
			m->s = sTokStr;
			next_token();
			e = m;
			continue;
		}
		if (tok_accept("[")) {
			Expr *ix = parse_expr();
			Expr *m = ex_new(X_INDEX);

			tok_accept("]");
			if (!m)
				break;
			m->a = e;
			m->b = ix;
			e = m;
			continue;
		}
		if (tok_accept("(")) {
			Expr **args = NULL;
			int n = 0;
			int cap = 0;
			Expr *c = ex_new(X_CALL);

			if (!c)
				break;
			while (!sDead && sTokType != TK_EOF && !tok_is(")")) {
				Expr *a = parse_expr();

				if (n >= cap) {
					int nc = cap ? cap * 2 : 8;
					Expr **np = (Expr **)realloc(
						args, sizeof(Expr *) * (size_t)nc);

					if (!np) {
						js_fail("out of memory");
						break;
					}
					args = np;
					cap = nc;
				}
				args[n++] = a;
				if (!tok_accept(","))
					break;
			}
			tok_accept(")");
			c->a = e;
			c->args = args;
			c->nargs = n;
			e = c;
			continue;
		}
		if (tok_is("++") || tok_is("--")) {
			Expr *u = ex_new(tok_is("++") ? X_INC : X_DEC);

			if (!u)
				break;
			u->a = e;
			u->post = 1;
			next_token();
			e = u;
			continue;
		}
		break;
	}
	return e;
}

static Expr *parse_unary(void)
{
	if (sDead)
		return NULL;
	if (tok_accept("!")) {
		Expr *e = ex_new(X_UN);

		if (!e)
			return NULL;
		e->s = "!";
		e->a = parse_unary();
		return e;
	}
	if (tok_accept("-")) {
		Expr *e = ex_new(X_UN);

		if (!e)
			return NULL;
		e->s = "-";
		e->a = parse_unary();
		return e;
	}
	if (tok_accept("+")) {
		Expr *e = ex_new(X_UN);

		if (!e)
			return NULL;
		e->s = "+";
		e->a = parse_unary();
		return e;
	}
	if (tok_is("++") || tok_is("--")) {
		int inc = tok_is("++");
		Expr *e = ex_new(inc ? X_INC : X_DEC);

		if (!e)
			return NULL;
		next_token();
		e->a = parse_unary();
		e->post = 0;
		return e;
	}
	return parse_postfix();
}

static Expr *parse_mul(void)
{
	Expr *e = parse_unary();

	while (e && !sDead && (tok_is("*") || tok_is("/") || tok_is("%"))) {
		Expr *b = ex_new(X_BIN);

		if (!b)
			return e;
		b->s = tok_is("*") ? "*" : tok_is("/") ? "/" : "%";
		b->a = e;
		next_token();
		b->b = parse_unary();
		e = b;
	}
	return e;
}

static Expr *parse_add(void)
{
	Expr *e = parse_mul();

	while (e && !sDead && (tok_is("+") || tok_is("-"))) {
		Expr *b = ex_new(X_BIN);

		if (!b)
			return e;
		b->s = tok_is("+") ? "+" : "-";
		b->a = e;
		next_token();
		b->b = parse_mul();
		e = b;
	}
	return e;
}

static Expr *parse_rel(void)
{
	Expr *e = parse_add();

	while (e && !sDead && (tok_is("<") || tok_is(">") || tok_is("<=") ||
			       tok_is(">="))) {
		Expr *b = ex_new(X_BIN);
		char op[3];

		memcpy(op, sTokPunc, sizeof(op));
		op[2] = 0;
		if (!b)
			return e;
		b->s = arena_str(op);
		b->a = e;
		next_token();
		b->b = parse_add();
		e = b;
	}
	return e;
}

static Expr *parse_eq(void)
{
	Expr *e = parse_rel();

	while (e && !sDead && (tok_is("==") || tok_is("!=") || tok_is("===") ||
			       tok_is("!=="))) {
		Expr *b = ex_new(X_BIN);
		char op[4];

		memcpy(op, sTokPunc, sizeof(op));
		op[3] = 0;
		if (!b)
			return e;
		b->s = arena_str(op);
		b->a = e;
		next_token();
		b->b = parse_rel();
		e = b;
	}
	return e;
}

static Expr *parse_and(void)
{
	Expr *e = parse_eq();

	while (e && !sDead && tok_is("&&")) {
		Expr *b = ex_new(X_BIN);

		if (!b)
			return e;
		b->s = "&&";
		b->a = e;
		next_token();
		b->b = parse_eq();
		e = b;
	}
	return e;
}

static Expr *parse_or(void)
{
	Expr *e = parse_and();

	while (e && !sDead && tok_is("||")) {
		Expr *b = ex_new(X_BIN);

		if (!b)
			return e;
		b->s = "||";
		b->a = e;
		next_token();
		b->b = parse_and();
		e = b;
	}
	return e;
}

static Expr *parse_ternary(void)
{
	Expr *e = parse_or();

	if (e && !sDead && tok_accept("?")) {
		Expr *t = ex_new(X_TERN);

		if (!t)
			return e;
		t->a = e;
		t->b = parse_expr();
		tok_accept(":");
		t->c = parse_expr();
		return t;
	}
	return e;
}

static Expr *parse_assign(void)
{
	Expr *e = parse_ternary();

	if (!e || sDead)
		return e;
	if (tok_is("=") || tok_is("+=") || tok_is("-=") || tok_is("*=") ||
	    tok_is("/=")) {
		Expr *a = ex_new(X_ASSIGN);
		char op[3];

		memcpy(op, sTokPunc, sizeof(op));
		op[2] = 0;
		if (!a)
			return e;
		a->s = arena_str(op);
		a->a = e;
		next_token();
		a->b = parse_assign();
		return a;
	}
	return e;
}

static Expr *parse_expr(void)
{
	return parse_assign();
}

/* Skip a ';' when the code has one. */
static void maybe_semi(void)
{
	tok_accept(";");
}

static Stmt *parse_block(void)
{
	Stmt *s = st_new(S_BLOCK);
	Stmt **list = NULL;
	int n = 0;
	int cap = 0;

	if (!s)
		return NULL;
	if (!tok_accept("{")) {
		st_free(s);
		return parse_stmt();
	}
	while (!sDead && sTokType != TK_EOF && !tok_is("}")) {
		Stmt *one = parse_stmt();

		if (n >= cap) {
			int nc = cap ? cap * 2 : 8;
			Stmt **np = (Stmt **)realloc(list,
						     sizeof(Stmt *) * (size_t)nc);

			if (!np) {
				js_fail("out of memory");
				break;
			}
			list = np;
			cap = nc;
		}
		list[n++] = one;
		if (sDead)
			break;
	}
	tok_accept("}");
	s->list = list;
	s->n = n;
	return s;
}

static Stmt *parse_stmt(void)
{
	if (sDead)
		return NULL;
	if (tok_is("{"))
		return parse_block();
	if (tok_accept(";"))
		return st_new(S_EMPTY);
	if (tok_accept_kw("var") || tok_accept_kw("let") || tok_accept_kw("const")) {
		Stmt *s = st_new(S_VAR);

		if (!s)
			return NULL;
		if (sTokType != TK_ID) {
			js_fail("name after var");
			return s;
		}
		s->name = sTokStr;
		next_token();
		if (tok_accept("="))
			s->e = parse_assign();
		maybe_semi();
		return s;
	}
	if (tok_accept_kw("if")) {
		Stmt *s = st_new(S_IF);

		if (!s)
			return NULL;
		tok_accept("(");
		s->e = parse_expr();
		tok_accept(")");
		s->a = parse_stmt();
		if (tok_accept_kw("else"))
			s->b = parse_stmt();
		return s;
	}
	if (tok_accept_kw("for")) {
		Stmt *s = st_new(S_FOR);

		if (!s)
			return NULL;
		tok_accept("(");
		if (!tok_is(";")) {
			if (tok_kw("var") || tok_kw("let") || tok_kw("const")) {
				next_token();
				if (sTokType == TK_ID) {
					Expr *v = ex_new(X_VAR);

					if (v)
						v->s = sTokStr;
					next_token();
					if (tok_accept("=")) {
						Expr *as = ex_new(X_ASSIGN);

						if (as) {
							as->s = "=";
							as->a = v;
							as->b = parse_assign();
							v = as;
						}
					}
					s->init = v;
				}
			} else {
				s->init = parse_expr();
			}
		}
		tok_accept(";");
		if (!tok_is(";"))
			s->cond = parse_expr();
		tok_accept(";");
		if (!tok_is(")"))
			s->step = parse_expr();
		tok_accept(")");
		s->a = parse_stmt();
		return s;
	}
	if (tok_accept_kw("while")) {
		Stmt *s = st_new(S_WHILE);

		if (!s)
			return NULL;
		tok_accept("(");
		s->e = parse_expr();
		tok_accept(")");
		s->a = parse_stmt();
		return s;
	}
	if (tok_accept_kw("function")) {
		Stmt *s = st_new(S_FUNC);

		if (!s)
			return NULL;
		if (sTokType != TK_ID) {
			js_fail("name after function");
			return s;
		}
		s->name = sTokStr;
		next_token();
		/* parameters */
		if (tok_accept("(")) {
			char **ps = NULL;
			int n = 0;

			while (!sDead && sTokType != TK_EOF && !tok_is(")")) {
				char **np;

				if (sTokType != TK_ID)
					break;
				np = (char **)realloc(ps, sizeof(char *) * (size_t)(n + 1));
				if (!np) {
					js_fail("out of memory");
					break;
				}
				ps = np;
				ps[n++] = strdup(sTokStr);
				next_token();
				if (!tok_accept(","))
					break;
			}
			tok_accept(")");
			s->list = NULL;
			s->n = 0;
			{
				Stmt *body = parse_block();
				Expr *f = ex_new(X_FUNC);

				if (f) {
					f->params = ps;
					f->nparams = n;
					f->body = body;
					s->e = f;
				}
			}
		}
		return s;
	}
	if (tok_accept_kw("return")) {
		Stmt *s = st_new(S_RETURN);

		if (!s)
			return NULL;
		if (!tok_is(";") && !tok_is("}") && sTokType != TK_EOF)
			s->e = parse_expr();
		maybe_semi();
		return s;
	}
	if (tok_accept_kw("break")) {
		maybe_semi();
		return st_new(S_BREAK);
	}
	if (tok_accept_kw("continue")) {
		maybe_semi();
		return st_new(S_CONTINUE);
	}
	{
		Stmt *s = st_new(S_EXPR);

		if (!s)
			return NULL;
		s->e = parse_expr();
		maybe_semi();
		return s;
	}
}

static Stmt *parse_program(void)
{
	Stmt *s = st_new(S_BLOCK);
	Stmt **list = NULL;
	int n = 0;
	int cap = 0;

	if (!s)
		return NULL;
	sScriptPos = 0;
	next_token();
	while (!sDead && sTokType != TK_EOF) {
		size_t before = sScriptPos;
		Stmt *one = parse_stmt();

		if (n >= cap) {
			int nc = cap ? cap * 2 : 8;
			Stmt **np = (Stmt **)realloc(list,
						     sizeof(Stmt *) * (size_t)nc);

			if (!np) {
				js_fail("out of memory");
				break;
			}
			list = np;
			cap = nc;
		}
		list[n++] = one;
		if (sScriptPos == before && !sDead) {
			/* no progress: skip one token so the loop ends */
			next_token();
		}
	}
	s->list = list;
	s->n = n;
	return s;
}

/* ------------------------------------------------------------------ */
/* variables and calls                                                */
/* ------------------------------------------------------------------ */

static Val *var_find(const char *name)
{
	int i;

	for (i = sLocalCount - 1; i >= 0; i--) {
		if (strcmp(sLocalNames[i], name) == 0)
			return &sLocals[i];
	}
	for (i = sGlobalCount - 1; i >= 0; i--) {
		if (strcmp(sGlobalNames[i], name) == 0)
			return &sGlobals[i];
	}
	return NULL;
}

static Val *var_declare(const char *name)
{
	int i;

	for (i = sLocalCount - 1; i >= 0; i--) {
		if (strcmp(sLocalNames[i], name) == 0)
			return &sLocals[i];
	}
	for (i = sGlobalCount - 1; i >= 0; i--) {
		if (strcmp(sGlobalNames[i], name) == 0)
			return &sGlobals[i];
	}
	if (sLocalCount > 0 && sLocalCount < (int)(sizeof(sLocals) / sizeof(sLocals[0]))) {
		if (strlen(name) >= sizeof(sLocalNames[0]))
			return NULL;
		snprintf(sLocalNames[sLocalCount], sizeof(sLocalNames[0]), "%s", name);
		sLocals[sLocalCount] = v_undef();
		return &sLocals[sLocalCount++];
	}
	if (sGlobalCount >= (int)(sizeof(sGlobals) / sizeof(sGlobals[0])))
		return NULL;
	if (strlen(name) >= sizeof(sGlobalNames[0]))
		return NULL;
	snprintf(sGlobalNames[sGlobalCount], sizeof(sGlobalNames[0]), "%s", name);
	sGlobals[sGlobalCount] = v_undef();
	return &sGlobals[sGlobalCount++];
}

static Val sReturn;

static Val call_user(Expr *fn, Val *args, int nargs);
static Val call_method(Val obj, const char *name, Val *args, int nargs);
static Val get_member(Val obj, const char *name);
static int set_member(Val obj, const char *name, Val v);
static Val eval(Expr *e);
static int run(Stmt *s);

static Val call_name(const char *name, Val *args, int nargs)
{
	Val *v = var_find(name);

	if (v && v->t == V_FUNC)
		return call_user(v->fn, args, nargs);
	if (strcmp(name, "parseInt") == 0) {
		char tmp[128];
		const char *s = nargs > 0 ? to_text(args[0], tmp, sizeof(tmp)) : "";

		return v_num((double)strtol(s, NULL, 10));
	}
	if (strcmp(name, "parseFloat") == 0) {
		char tmp[128];
		const char *s = nargs > 0 ? to_text(args[0], tmp, sizeof(tmp)) : "";

		return v_num(strtod(s, NULL));
	}
	if (strcmp(name, "String") == 0) {
		char tmp[128];

		return v_str(arena_str(nargs > 0 ? to_text(args[0], tmp, sizeof(tmp)) : ""));
	}
	if (strcmp(name, "Number") == 0)
		return v_num(nargs > 0 ? to_num(args[0]) : 0.0);
	if (strcmp(name, "alert") == 0 || strcmp(name, "isNaN") == 0)
		return v_undef();
	return v_undef();
}

static Val call_user(Expr *fn, Val *args, int nargs)
{
	int base = sLocalCount;
	int i;
	int code;

	if (!fn || fn->k != X_FUNC)
		return v_undef();
	if (sLocalCount > 36) {
		js_fail("too deep");
		return v_undef();
	}
	for (i = 0; i < fn->nparams && sLocalCount < 48; i++) {
		const char *pn = fn->params[i];

		if (strlen(pn) >= sizeof(sLocalNames[0]))
			continue;
		snprintf(sLocalNames[sLocalCount], sizeof(sLocalNames[0]), "%s", pn);
		sLocals[sLocalCount] = i < nargs ? args[i] : v_undef();
		sLocalCount++;
	}
	sReturn = v_undef();
	code = run(fn->body);
	sLocalCount = base;
	return code == 3 ? sReturn : v_undef();
}

/* ------------------------------------------------------------------ */
/* values of members                                                  */
/* ------------------------------------------------------------------ */

static Val get_member(Val obj, const char *name)
{
	if (obj.t == V_STR) {
		if (strcmp(name, "length") == 0)
			return v_num((double)strlen(obj.s));
		return v_undef();
	}
	if (obj.t != V_OBJ || obj.obj < 0 || obj.obj >= sObjCount)
		return v_undef();
	{
		Obj *o = &sObjs[obj.obj];

		if (o->kind == O_EL && o->node >= 0 && o->node < sNodeCount) {
			Node *nd = &sNodes[o->node];

			if (strcmp(name, "innerHTML") == 0 ||
			    strcmp(name, "textContent") == 0 ||
			    strcmp(name, "innerText") == 0)
				return v_str(node_inner(nd));
			if (strcmp(name, "id") == 0)
				return v_str("");
			if (strcmp(name, "tagName") == 0) {
				char up[16];
				size_t i;

				for (i = 0; i < sizeof(up) - 1 && nd->name[i]; i++)
					up[i] = (char)toupper((unsigned char)nd->name[i]);
				up[i] = 0;
				return v_str(arena_str(up));
			}
			if (strcmp(name, "style") == 0) {
				Val s = v_obj(O_STYLE);

				if (s.t == V_OBJ)
					sObjs[s.obj].node = o->node;
				return s;
			}
			if (strcmp(name, "hidden") == 0) {
				long at = find_word(nd->tagStart, "data-js-hide");

				return v_bool(at >= 0 && (size_t)at < nd->tagEnd);
			}
			return v_undef();
		}
		if (o->kind == O_DOC) {
			if (strcmp(name, "title") == 0) {
				long at = find_word(0, "<title");
				size_t tagEnd, afterName;
				char t[12];

				if (at >= 0 && tag_at((size_t)at, t, sizeof(t), &tagEnd, &afterName)) {
					long close = find_word(tagEnd, "</title");

					if (close > 0)
						return v_str(buf_slice(tagEnd, (size_t)close));
				}
				return v_str("");
			}
			return v_undef();
		}
		if (o->kind == O_LOC) {
			if (strcmp(name, "href") == 0)
				return v_str("");
			return v_undef();
		}
		if (o->kind == O_WIN) {
			if (strcmp(name, "location") == 0)
				return v_obj(O_LOC);
			if (strcmp(name, "document") == 0)
				return v_obj(O_DOC);
			return v_undef();
		}
		if (o->kind == O_ARR && o->arr >= 0 && o->arr < sArrCount) {
			Arr *a = &sArrs[o->arr];

			if (strcmp(name, "length") == 0)
				return v_num((double)a->n);
			return v_undef();
		}
	}
	return v_undef();
}

/* Set the title of the page in the buffer. */
static void set_title(const char *text)
{
	long at = find_word(0, "<title");
	size_t tagEnd, afterName;
	char t[12];

	if (at >= 0 && tag_at((size_t)at, t, sizeof(t), &tagEnd, &afterName)) {
		long close = find_word(tagEnd, "</title");

		if (close > 0)
			buf_edit(tagEnd, (size_t)close, text, strlen(text));
	}
	if (sPage)
		snprintf(sPage->title, sizeof(sPage->title), "%s", text);
}

static int set_member(Val obj, const char *name, Val v)
{
	char tmp[256];

	if (obj.t != V_OBJ || obj.obj < 0 || obj.obj >= sObjCount)
		return 0;
	{
		Obj *o = &sObjs[obj.obj];

		if (o->kind == O_EL && o->node >= 0 && o->node < sNodeCount) {
			Node *nd = &sNodes[o->node];

			if (strcmp(name, "innerHTML") == 0 ||
			    strcmp(name, "textContent") == 0 ||
			    strcmp(name, "innerText") == 0) {
				node_set_content(nd, to_text(v, tmp, sizeof(tmp)));
				return 1;
			}
			if (strcmp(name, "hidden") == 0) {
				if (truthy(v))
					node_hide(nd);
				return 1;
			}
			return 0;
		}
		if (o->kind == O_STYLE) {
			if (strcmp(name, "display") == 0) {
				const char *s = to_text(v, tmp, sizeof(tmp));

				if (o->node >= 0 && o->node < sNodeCount) {
					if (strcmp(s, "none") == 0)
						node_hide(&sNodes[o->node]);
				}
				return 1;
			}
			return 0;
		}
		if (o->kind == O_DOC && strcmp(name, "title") == 0) {
			set_title(to_text(v, tmp, sizeof(tmp)));
			return 1;
		}
		if ((o->kind == O_LOC || o->kind == O_WIN) &&
		    strcmp(name, "href") == 0) {
			const char *s = to_text(v, tmp, sizeof(tmp));

			if (sPage && s[0])
				snprintf(sPage->redirect, sizeof(sPage->redirect), "%s", s);
			js_fail("moved to another page");
			return 1;
		}
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* methods                                                            */
/* ------------------------------------------------------------------ */

static Val call_method(Val obj, const char *name, Val *args, int nargs)
{
	char tmp[256];
	char tmp2[256];

	if (obj.t == V_STR) {
		const char *s = obj.s;
		size_t sl = strlen(s);

		if (strcmp(name, "indexOf") == 0) {
			const char *needle = to_text(nargs > 0 ? args[0] : v_str(""),
						     tmp, sizeof(tmp));
			const char *at;

			if (!needle[0])
				return v_num(0);
			at = strstr(s, needle);
			return v_num(at ? (double)(at - s) : -1.0);
		}
		if (strcmp(name, "substring") == 0 || strcmp(name, "slice") == 0) {
			int a = nargs > 0 ? (int)to_num(args[0]) : 0;
			int b = nargs > 1 ? (int)to_num(args[1]) : (int)sl;

			if (a < 0)
				a = 0;
			if (b < 0)
				b = (int)sl + b;
			if (a > (int)sl)
				a = (int)sl;
			if (b > (int)sl)
				b = (int)sl;
			if (b < a)
				b = a;
			return v_str(arena_put(s + a, (size_t)(b - a)));
		}
		if (strcmp(name, "toLowerCase") == 0) {
			char *low = (char *)malloc(sl + 1);
			size_t i;
			Val r;

			if (!low)
				return v_str(s);
			for (i = 0; i < sl; i++)
				low[i] = (char)tolower((unsigned char)s[i]);
			low[sl] = 0;
			r = v_str(arena_put(low, sl));
			free(low);
			return r;
		}
		if (strcmp(name, "toUpperCase") == 0) {
			char *up = (char *)malloc(sl + 1);
			size_t i;
			Val r;

			if (!up)
				return v_str(s);
			for (i = 0; i < sl; i++)
				up[i] = (char)toupper((unsigned char)s[i]);
			up[sl] = 0;
			r = v_str(arena_put(up, sl));
			free(up);
			return r;
		}
		if (strcmp(name, "trim") == 0) {
			size_t a = 0, b = sl;

			while (a < b && isspace((unsigned char)s[a]))
				a++;
			while (b > a && isspace((unsigned char)s[b - 1]))
				b--;
			return v_str(arena_put(s + a, b - a));
		}
		if (strcmp(name, "replace") == 0 && nargs >= 2) {
			const char *a = to_text(args[0], tmp, sizeof(tmp));
			const char *b = to_text(args[1], tmp2, sizeof(tmp2));
			const char *at = strstr(s, a);

			if (!a[0] || !at)
				return v_str(s);
			{
				char *res = (char *)malloc(sl + strlen(b) + 1);
				size_t pre = (size_t)(at - s);
				Val out;

				if (!res)
					return v_str(s);
				memcpy(res, s, pre);
				strcpy(res + pre, b);
				strcat(res, at + strlen(a));
				out = v_str(arena_str(res));
				free(res);
				return out;
			}
		}
		if (strcmp(name, "charAt") == 0) {
			int a = nargs > 0 ? (int)to_num(args[0]) : 0;

			if (a < 0 || a >= (int)sl)
				return v_str("");
			return v_str(arena_put(s + a, 1));
		}
		if (strcmp(name, "split") == 0) {
			const char *sep = nargs > 0 ? to_text(args[0], tmp, sizeof(tmp)) : ",";
			Val out = v_obj(O_ARR);

			if (out.t == V_OBJ && sArrCount < (int)(sizeof(sArrs) / sizeof(sArrs[0]))) {
				Arr *a = &sArrs[sArrCount];

				memset(a, 0, sizeof(*a));
				sObjs[out.obj].arr = sArrCount++;
				if (strlen(sep) <= 1) {
					const char *p = s;

					for (;;) {
						const char *at = sep[0] ? strchr(p, sep[0]) : NULL;

						arr_push(a, v_str(arena_put(p, at ? (size_t)(at - p) : strlen(p))));
						if (!at)
							break;
						p = at + 1;
					}
				}
			}
			return out;
		}
		return v_undef();
	}
	if (obj.t == V_OBJ && obj.obj >= 0 && obj.obj < sObjCount) {
		Obj *o = &sObjs[obj.obj];

		if (o->kind == O_ARR && o->arr >= 0 && o->arr < sArrCount) {
			Arr *a = &sArrs[o->arr];

			if (strcmp(name, "join") == 0) {
				const char *sep = nargs > 0 ? to_text(args[0], tmp, sizeof(tmp)) : ",";
				char *res = (char *)malloc(JS_STR_MAX);
				size_t n = 0;
				int i;

				if (!res)
					return v_str("");
				for (i = 0; i < a->n; i++) {
					char one[256];
					const char *t = to_text(a->v[i], one, sizeof(one));
					size_t tl = strlen(t);

					if (n + tl + 2 > JS_STR_MAX)
						break;
					if (i && sep[0]) {
						size_t sl = strlen(sep);

						if (n + sl < JS_STR_MAX) {
							memcpy(res + n, sep, sl);
							n += sl;
						}
					}
					memcpy(res + n, t, tl);
					n += tl;
				}
				{
					Val out = v_str(arena_put(res, n));

					free(res);
					return out;
				}
			}
			if (strcmp(name, "push") == 0 && nargs > 0) {
				arr_push(a, args[0]);
				return v_num((double)a->n);
			}
			return v_undef();
		}
		if (o->kind == O_DOC) {
			if (strcmp(name, "write") == 0 || strcmp(name, "writeln") == 0) {
				char one[256];
				const char *t = nargs > 0 ? to_text(args[0], one, sizeof(one)) : "";
				size_t tl = strlen(t);

				if (sOutLen + tl + 2 > JS_OUT_MAX)
					tl = JS_OUT_MAX > sOutLen + 2 ? JS_OUT_MAX - sOutLen - 2 : 0;
				if (sOutLen + tl + 2 > sOutCap) {
					size_t nc = sOutCap ? sOutCap : 4096;
					char *np;

					while (nc < sOutLen + tl + 2)
						nc *= 2;
					np = (char *)realloc(sOut, nc);
					if (np) {
						sOut = np;
						sOutCap = nc;
					} else {
						tl = 0;
					}
				}
				if (tl) {
					memcpy(sOut + sOutLen, t, tl);
					sOutLen += tl;
				}
				if (strcmp(name, "writeln") == 0 && sOutLen + 1 < sOutCap) {
					sOut[sOutLen++] = '\n';
				}
				return v_undef();
			}
			if (strcmp(name, "getElementById") == 0 && nargs > 0) {
				char one[256];
				const char *id = to_text(args[0], one, sizeof(one));
				int nd = node_by_id(id);

				if (nd < 0)
					return v_null();
				{
					Val v = v_obj(O_EL);

					if (v.t == V_OBJ)
						sObjs[v.obj].node = nd;
					return v;
				}
			}
			if (strcmp(name, "querySelector") == 0 && nargs > 0) {
				char one[256];
				const char *q = to_text(args[0], one, sizeof(one));
				int nd = -1;

				if (q[0] == '#')
					nd = node_by_id(q + 1);
				if (nd < 0)
					return v_null();
				{
					Val v = v_obj(O_EL);

					if (v.t == V_OBJ)
						sObjs[v.obj].node = nd;
					return v;
				}
			}
			return v_undef();
		}
		if (o->kind == O_CONSOLE || o->kind == O_MATH) {
			if (o->kind == O_MATH) {
				if (strcmp(name, "floor") == 0 && nargs > 0)
					return v_num(floor(to_num(args[0])));
				if (strcmp(name, "ceil") == 0 && nargs > 0)
					return v_num(ceil(to_num(args[0])));
				if (strcmp(name, "round") == 0 && nargs > 0)
					return v_num(floor(to_num(args[0]) + 0.5));
				if (strcmp(name, "max") == 0) {
					double m = -1e300;
					int i;

					for (i = 0; i < nargs; i++) {
						double d = to_num(args[i]);

						if (d > m)
							m = d;
					}
					return v_num(m);
				}
				if (strcmp(name, "min") == 0) {
					double m = 1e300;
					int i;

					for (i = 0; i < nargs; i++) {
						double d = to_num(args[i]);

						if (d < m)
							m = d;
					}
					return v_num(m);
				}
			}
			return v_undef(); /* console.log and friends say nothing */
		}
		if (o->kind == O_EL) {
			if (strcmp(name, "setAttribute") == 0 && nargs >= 2) {
				char a[64], b[128];

				to_text(args[0], a, sizeof(a));
				to_text(args[1], b, sizeof(b));
				if (strcmp(a, "style") == 0 && strstr(b, "display:none") &&
				    o->node >= 0 && o->node < sNodeCount)
					node_hide(&sNodes[o->node]);
				return v_undef();
			}
			return v_undef();
		}
	}
	return v_undef();
}

/* ------------------------------------------------------------------ */
/* evaluation                                                         */
/* ------------------------------------------------------------------ */

static int step(void)
{
	if (sDead)
		return 0;
	if (++sSteps > JS_STEPS) {
		js_fail("the script runs too long");
		return 0;
	}
	if (sArenaLen > JS_ARENA_MAX - 1024) {
		js_fail("the script uses too much text");
		return 0;
	}
	return 1;
}

static Val eval(Expr *e)
{
	if (!e || !step())
		return v_undef();

	switch (e->k) {
	case X_NUM:
		return v_num(e->num);
	case X_STR:
		return v_str(e->s);
	case X_BOOL:
		return v_bool(e->num != 0);
	case X_NULL:
		return v_null();
	case X_VAR: {
		Val *v = var_find(e->s);

		if (v)
			return *v;
		if (strcmp(e->s, "document") == 0)
			return v_obj(O_DOC);
		if (strcmp(e->s, "window") == 0)
			return v_obj(O_WIN);
		if (strcmp(e->s, "location") == 0)
			return v_obj(O_LOC);
		if (strcmp(e->s, "console") == 0)
			return v_obj(O_CONSOLE);
		if (strcmp(e->s, "Math") == 0)
			return v_obj(O_MATH);
		return v_undef();
	}
	case X_ARR: {
		Val v = v_obj(O_ARR);
		int i;

		if (v.t != V_OBJ)
			return v_null();
		if (sArrCount < (int)(sizeof(sArrs) / sizeof(sArrs[0]))) {
			Arr *a = &sArrs[sArrCount];

			memset(a, 0, sizeof(*a));
			sObjs[v.obj].arr = sArrCount++;
			for (i = 0; i < e->nitems; i++)
				arr_push(a, eval(e->items[i]));
		}
		return v;
	}
	case X_MEMBER:
		return get_member(eval(e->a), e->s);
	case X_INDEX: {
		Val obj = eval(e->a);
		Val ix = eval(e->b);

		if (obj.t == V_STR) {
			int i = (int)to_num(ix);
			size_t sl = strlen(obj.s);

			if (i < 0 || (size_t)i >= sl)
				return v_str("");
			return v_str(arena_put(obj.s + i, 1));
		}
		if (obj.t == V_OBJ && obj.obj >= 0 && obj.obj < sObjCount) {
			Obj *o = &sObjs[obj.obj];

			if (o->kind == O_ARR && o->arr >= 0 && o->arr < sArrCount) {
				Arr *a = &sArrs[o->arr];
				int i = (int)to_num(ix);

				if (i < 0 || i >= a->n)
					return v_undef();
				return a->v[i];
			}
		}
		return v_undef();
	}
	case X_UN: {
		Val v = eval(e->a);

		if (strcmp(e->s, "!") == 0)
			return v_bool(!truthy(v));
		if (strcmp(e->s, "-") == 0)
			return v_num(-to_num(v));
		return v_num(to_num(v));
	}
	case X_BIN: {
		Val a, b;

		if (strcmp(e->s, "&&") == 0) {
			a = eval(e->a);
			if (!truthy(a))
				return a;
			return eval(e->b);
		}
		if (strcmp(e->s, "||") == 0) {
			a = eval(e->a);
			if (truthy(a))
				return a;
			return eval(e->b);
		}
		a = eval(e->a);
		b = eval(e->b);
		if (strcmp(e->s, "+") == 0) {
			if (a.t == V_STR || b.t == V_STR) {
				char t1[256], t2[256];
				const char *s1 = to_text(a, t1, sizeof(t1));
				const char *s2 = to_text(b, t2, sizeof(t2));
				size_t l1 = strlen(s1), l2 = strlen(s2);
				char *r = (char *)malloc(l1 + l2 + 1);
				Val out;

				if (!r)
					return v_str(s1);
				memcpy(r, s1, l1);
				memcpy(r + l1, s2, l2);
				r[l1 + l2] = 0;
				out = v_str(arena_put(r, l1 + l2));
				free(r);
				return out;
			}
			return v_num(to_num(a) + to_num(b));
		}
		if (strcmp(e->s, "-") == 0)
			return v_num(to_num(a) - to_num(b));
		if (strcmp(e->s, "*") == 0)
			return v_num(to_num(a) * to_num(b));
		if (strcmp(e->s, "/") == 0) {
			double d = to_num(b);

			if (d == 0)
				return v_num(0);
			return v_num(to_num(a) / d);
		}
		if (strcmp(e->s, "%") == 0) {
			double d = to_num(b);

			if (d == 0)
				return v_num(0);
			return v_num(fmod(to_num(a), d));
		}
		if (strcmp(e->s, "<") == 0 || strcmp(e->s, ">") == 0 ||
		    strcmp(e->s, "<=") == 0 || strcmp(e->s, ">=") == 0) {
			if (a.t == V_STR && b.t == V_STR) {
				int c = strcmp(a.s, b.s);

				if (e->s[0] == '<')
					return v_bool(e->s[1] == '=' ? c <= 0 : c < 0);
				return v_bool(e->s[1] == '=' ? c >= 0 : c > 0);
			}
			{
				double x = to_num(a), y = to_num(b);

				if (e->s[0] == '<')
					return v_bool(e->s[1] == '=' ? x <= y : x < y);
				return v_bool(e->s[1] == '=' ? x >= y : x > y);
			}
		}
		if (strcmp(e->s, "===") == 0 || strcmp(e->s, "!==") == 0) {
			int same = 0;

			if (a.t == b.t) {
				if (a.t == V_STR)
					same = strcmp(a.s, b.s) == 0;
				else if (a.t == V_NUM)
					same = a.n == b.n;
				else if (a.t == V_BOOL)
					same = a.b == b.b;
				else
					same = 1;
			}
			if (e->s[0] == '!')
				return v_bool(!same);
			return v_bool(same);
		}
		/* == and != */
		{
			int same = 0;

			if (a.t == V_STR && b.t == V_STR)
				same = strcmp(a.s, b.s) == 0;
			else if (a.t == V_NULL || a.t == V_UNDEF)
				same = (b.t == V_NULL || b.t == V_UNDEF);
			else if (b.t == V_NULL || b.t == V_UNDEF)
				same = 0;
			else
				same = to_num(a) == to_num(b);
			if (e->s[0] == '!')
				return v_bool(!same);
			return v_bool(same);
		}
	}
	case X_TERN:
		return truthy(eval(e->a)) ? eval(e->b) : eval(e->c);
	case X_ASSIGN: {
		Val v = eval(e->b);
		Val cur;
		const char *op = e->s;

		if (op[0] != '=') {
			Val target;

			if (e->a->k == X_VAR) {
				Val *p = var_find(e->a->s);

				target = p ? *p : v_undef();
			} else if (e->a->k == X_MEMBER) {
				target = get_member(eval(e->a->a), e->a->s);
			} else if (e->a->k == X_INDEX) {
				Val o = eval(e->a->a);
				Val ix = eval(e->a->b);

				if (o.t == V_OBJ && o.obj >= 0 && o.obj < sObjCount &&
				    sObjs[o.obj].kind == O_ARR && sObjs[o.obj].arr >= 0) {
					Arr *a = &sArrs[sObjs[o.obj].arr];
					int i = (int)to_num(ix);

					target = (i >= 0 && i < a->n) ? a->v[i] : v_undef();
				} else
					target = v_undef();
			} else
				target = v_undef();
			if (op[0] == '+') {
				if (target.t == V_STR || v.t == V_STR) {
					char t1[256], t2[256];
					const char *s1 = to_text(target, t1, sizeof(t1));
					const char *s2 = to_text(v, t2, sizeof(t2));
					char *r = (char *)malloc(strlen(s1) + strlen(s2) + 1);
					Val out;

					if (r) {
						strcpy(r, s1);
						strcat(r, s2);
						out = v_str(arena_str(r));
						free(r);
						v = out;
					}
				} else
					v = v_num(to_num(target) + to_num(v));
			} else if (op[0] == '-')
				v = v_num(to_num(target) - to_num(v));
			else if (op[0] == '*')
				v = v_num(to_num(target) * to_num(v));
			else if (op[0] == '/') {
				double d = to_num(v);

				v = v_num(d == 0 ? 0 : to_num(target) / d);
			}
		}
		if (e->a->k == X_VAR) {
			Val *p = var_declare(e->a->s);

			if (p)
				*p = v;
		} else if (e->a->k == X_MEMBER) {
			set_member(eval(e->a->a), e->a->s, v);
		} else if (e->a->k == X_INDEX) {
			Val o = eval(e->a->a);
			Val ix = eval(e->a->b);

			if (o.t == V_OBJ && o.obj >= 0 && o.obj < sObjCount &&
			    sObjs[o.obj].kind == O_ARR && sObjs[o.obj].arr >= 0) {
				Arr *a = &sArrs[sObjs[o.obj].arr];
				int i = (int)to_num(ix);

				if (i >= 0 && i < 64) {
					if (i >= a->n) {
						while (a->n <= i && a->n < a->cap) {
							a->v[a->n++] = v_undef();
						}
					}
					if (i < a->n)
						a->v[i] = v;
				}
			}
		}
		cur = v;
		(void)cur;
		return v;
	}
	case X_INC:
	case X_DEC: {
		Val old;
		Val now;

		if (e->a->k == X_VAR) {
			Val *p = var_find(e->a->s);

			old = p ? *p : v_undef();
			now = v_num(to_num(old) + (e->k == X_INC ? 1 : -1));
			if (!p)
				p = var_declare(e->a->s);
			if (p)
				*p = now;
		} else {
			Val obj = eval(e->a->a);
			const char *name = e->a->s;

			old = get_member(obj, name);
			now = v_num(to_num(old) + (e->k == X_INC ? 1 : -1));
			set_member(obj, name, now);
		}
		return e->post ? old : now;
	}
	case X_CALL: {
		Val argv[8];
		int i;
		int n = e->nargs < 8 ? e->nargs : 8;

		for (i = 0; i < n; i++)
			argv[i] = eval(e->args[i]);
		if (e->a->k == X_MEMBER) {
			Val obj = eval(e->a->a);

			return call_method(obj, e->a->s, argv, n);
		}
		if (e->a->k == X_VAR)
			return call_name(e->a->s, argv, n);
		return v_undef();
	}
	case X_FUNC:
	{
		Val v;

		memset(&v, 0, sizeof(v));
		v.t = V_FUNC;
		v.fn = e;
		return v;
	}
	}
	return v_undef();
}

/* ------------------------------------------------------------------ */
/* statements                                                         */
/* ------------------------------------------------------------------ */

static int run(Stmt *s)
{
	if (!s || !step())
		return 0;
	switch (s->k) {
	case S_EMPTY:
		return 0;
	case S_EXPR:
		eval(s->e);
		return 0;
	case S_VAR: {
		Val v = s->e ? eval(s->e) : v_undef();
		Val *p = var_declare(s->name);

		if (p)
			*p = v;
		return 0;
	}
	case S_BLOCK: {
		int i;

		for (i = 0; i < s->n; i++) {
			int c = run(s->list[i]);

			if (c)
				return c;
		}
		return 0;
	}
	case S_IF:
		if (truthy(eval(s->e)))
			return run(s->a);
		if (s->b)
			return run(s->b);
		return 0;
	case S_FOR: {
		int guard = 0;

		if (s->init)
			eval(s->init);
		while (!sDead) {
			int c;

			if (s->cond && !truthy(eval(s->cond)))
				break;
			c = run(s->a);
			if (c == 1)
				break;
			if (c == 3)
				return c;
			if (s->step)
				eval(s->step);
			if (++guard > JS_STEPS) {
				js_fail("the script runs too long");
				break;
			}
		}
		return 0;
	}
	case S_WHILE: {
		int guard = 0;

		while (!sDead && truthy(eval(s->e))) {
			int c = run(s->a);

			if (c == 1)
				break;
			if (c == 3)
				return c;
			if (++guard > JS_STEPS) {
				js_fail("the script runs too long");
				break;
			}
		}
		return 0;
	}
	case S_FUNC:
		if (s->name && s->e) {
			Val *p = var_declare(s->name);

			if (p) {
				memset(p, 0, sizeof(*p));
				p->t = V_FUNC;
				p->fn = s->e;
			}
		}
		return 0;
	case S_RETURN:
		sReturn = s->e ? eval(s->e) : v_undef();
		return 3;
	case S_BREAK:
		return 1;
	case S_CONTINUE:
		return 2;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* scripts                                                            */
/* ------------------------------------------------------------------ */


/* Run one script body. Returns 0 when it must not run. */
static int run_script(const char *body, size_t len)
{
	Stmt *prog;

	if (len == 0 || len > 200 * 1024)
		return 0;
	sScript = body;
	sScriptLen = len;
	sScriptPos = 0;
	sSteps = 0;
	sOutLen = 0;
	sLocalCount = 0;
	sObjCount = 0;
	prog = parse_program();
	if (prog && !sDead) {
		sReturn = v_undef();
		run(prog);
	}
	/* the syntax tree stays: a later script may call this one's functions */
	if (prog && sProgramCount < JS_MAX_PROGRAMS)
		sPrograms[sProgramCount++] = prog;
	else
		st_free(prog);
	return 1;
}

void js_run_file(const char *path, const char *outPath, JsPage *out)
{
	FILE *f;
	size_t size;
	int dirty = 0;
	size_t pos = 0;

	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	if (outPath)
		snprintf(out->outPath, sizeof(out->outPath), "%s", outPath);
	if (!path)
		return;
	f = fopen(path, "rb");
	if (!f)
		return;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return;
	}
	size = (size_t)ftell(f);
	rewind(f);
	if (size == 0 || size > JS_FILE_MAX) {
		fclose(f);
		return; /* too big for a script pass */
	}
	sArena = NULL;
	sArenaLen = 0;
	sArenaCap = 0;
	sBuf = NULL;
	sLen = 0;
	sCap = 0;
	sOut = NULL;
	sOutLen = 0;
	sOutCap = 0;
	if (!buf_reserve(size + 1)) {
		fclose(f);
		return;
	}
	sLen = fread(sBuf, 1, size, f);
	fclose(f);
	if (sLen == 0) {
		free(sBuf);
		sBuf = NULL;
		return;
	}
	sBuf[sLen] = 0;

	sPage = out;
	sDead = 0;
	sDirty = 0;
	sGlobalCount = 0;
	sLocalCount = 0;
	sObjCount = 0;
	sNodeCount = 0;
	sArrCount = 0;
	sProgramCount = 0;

	while (!sDead && pos < sLen) {
		long at = find_word(pos, "<script");
		size_t tagEnd, afterName;
		char name[12];
		size_t bodyStart, bodyEnd;
		long close;

		if (at < 0)
			break;
		pos = (size_t)at;
		if (!tag_at(pos, name, sizeof(name), &tagEnd, &afterName)) {
			pos++;
			continue;
		}
		if (strcmp(name, "script") != 0) {
			pos = tagEnd;
			continue;
		}
		/* attributes: src and type decide */
		{
			int skip = 0;
			size_t k = afterName;

			while (k + 4 < tagEnd) {
				if ((sBuf[k] == 's' || sBuf[k] == 'S') &&
				    (sBuf[k + 1] == 'r' || sBuf[k + 1] == 'R') &&
				    (sBuf[k + 2] == 'c' || sBuf[k + 2] == 'C') &&
				    sBuf[k + 3] == '=') {
					skip = 1;
					break;
				}
				if ((sBuf[k] == 't' || sBuf[k] == 'T') &&
				    (sBuf[k + 1] == 'y' || sBuf[k + 1] == 'Y') &&
				    (sBuf[k + 2] == 'p' || sBuf[k + 2] == 'P') &&
				    (sBuf[k + 3] == 'e' || sBuf[k + 3] == 'E')) {
					size_t v = k + 4;
					char val[48];
					size_t n = 0;

					while (v < tagEnd && sBuf[v] != '=' && sBuf[v] != ' ')
						v++;
					if (v < tagEnd && sBuf[v] == '=') {
						v++;
						if (v < tagEnd && (sBuf[v] == '"' || sBuf[v] == '\''))
							v++;
						while (v < tagEnd && n + 1 < sizeof(val) &&
						       sBuf[v] != '"' && sBuf[v] != '\'' &&
						       sBuf[v] != '>' && sBuf[v] != ' ') {
							val[n++] = (char)tolower((unsigned char)sBuf[v++]);
						}
						val[n] = 0;
						if (val[0] &&
						    strcmp(val, "javascript") != 0 &&
						    strcmp(val, "text/javascript") != 0 &&
						    strcmp(val, "application/javascript") != 0 &&
						    strcmp(val, "module") != 0)
							skip = 1;
					}
					break;
				}
				k++;
			}
			if (skip) {
				/* the reader drops script text: the block can stay */
				pos = tagEnd;
				continue;
			}
		}
		bodyStart = tagEnd;
		close = find_word(tagEnd, "</script");
		if (close < 0)
			break;
		bodyEnd = (size_t)close;
		if (bodyEnd - bodyStart > JS_CODE_MAX) {
			pos = tagEnd;
			continue;
		}
		/* an HTML comment around the code: <!-- ... --> */
		{
			size_t bs = bodyStart;

			while (bs < bodyEnd && isspace((unsigned char)sBuf[bs]))
				bs++;
			if (bs + 3 < bodyEnd && sBuf[bs] == '<' && sBuf[bs + 1] == '!' &&
			    sBuf[bs + 2] == '-' && sBuf[bs + 3] == '-') {
				/* keep the comment text as it is: the parser drops it */
			}
		}
		sPage = out;
		sOutLen = 0;
		sAnchor = (long)pos;
		{
			int ran = 0;
			char *code;

			/* the code is copied: a script can move the page buffer */
			code = (char *)malloc(bodyEnd - bodyStart + 1);
			if (code) {
				memcpy(code, sBuf + bodyStart, bodyEnd - bodyStart);
				code[bodyEnd - bodyStart] = 0;
				ran = run_script(code, bodyEnd - bodyStart);
				free(code);
			}
			pos = sAnchor >= 0 ? (size_t)sAnchor : pos;
			sAnchor = -1;
			/* one script can fail: the next one still runs */
			sDead = 0;
			/* a script can change the page before its own tag */
			close = ran ? find_word(pos, "</script") : -1;
			if (close >= 0 && (size_t)close == pos) {
				/* the tag itself moved: it must start the script block */
			}
			if (close >= 0 && (size_t)close > pos) {
				size_t scriptEnd = (size_t)close;

				while (scriptEnd < sLen && sBuf[scriptEnd] != '>')
					scriptEnd++;
				if (scriptEnd < sLen)
					scriptEnd++;
				out->scripts++;
				if (sOutLen > 0) {
					if (buf_edit(pos, scriptEnd, sOut, sOutLen)) {
						dirty = 1;
						pos = pos + sOutLen;
					} else {
						pos = scriptEnd;
					}
				} else {
					pos = scriptEnd;
				}
			} else {
				pos = tagEnd;
			}
		}
		if (out->redirect[0])
			break;
	}

	if ((dirty || sDirty) && outPath && !out->redirect[0]) {
		FILE *o = fopen(outPath, "wb");

		if (o) {
			fwrite(sBuf, 1, sLen, o);
			fclose(o);
			out->changed = 1;
		}
	}
	while (sProgramCount > 0)
		st_free(sPrograms[--sProgramCount]);
	free(sBuf);
	sBuf = NULL;
	sLen = 0;
	sCap = 0;
	free(sArena);
	sArena = NULL;
	sArenaLen = 0;
	free(sOut);
	sOut = NULL;
}
