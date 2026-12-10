/*
 * main.c - Browser 3DS, a small text-mode web browser for the Nintendo 3DS.
 *
 * Top screen   : the page, laid out as text.
 * Bottom screen: address box, status, buttons and link navigation.
 *
 * Controls
 *   D-pad up/down      scroll one line
 *   D-pad left/right   pick the previous / next link
 *   A                  open the picked link
 *   B / Y              back / forward
 *   X                  reload
 *   L / R              pick the previous / next link
 *   ZL / ZR            page up / page down
 *   START              type an address or search words
 *   SELECT             quit
 *   Touch SEARCH       fill the page search box and send it
 */
#include <3ds.h>
#include <citro2d.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "html.h"
#include "block.h"
#include "net.h"
#include "text.h"
#include "url.h"

#define TOP_W 400
#define TOP_H 240
#define BOT_W 320
#define BOT_H 240

#define TEXT_X      4.0f
#define PAGE_TEXT_W 378.0f
#define TEXT_SCALE  0.62f
#define SMALL_SCALE 0.50f
#define URL_SCALE   0.55f
#define LINE_H      15.0f
#define FIRST_Y     1.0f

#define VISIBLE_LINES 14
#define HISTORY_MAX   32
#define STATUS_MAX    512

/* Where saved video and audio files go, and how big one may be. */
#define MEDIA_DIR       "sdmc:/3ds/browser3ds/media"
#define MEDIA_MAX_BYTES ((size_t)200 * 1024 * 1024)

/* The saved adblock mode (0-2, see block.h). */
#define SETTINGS_PATH   "sdmc:/3ds/browser3ds/settings.txt"

#define C_BG      C2D_Color32(16, 16, 20, 255)
#define C_BG2     C2D_Color32(24, 24, 30, 255)
#define C_BAR     C2D_Color32(40, 40, 52, 255)
#define C_TEXT    C2D_Color32(235, 235, 235, 255)
#define C_DIM     C2D_Color32(150, 150, 165, 255)
#define C_LINK    C2D_Color32(120, 190, 255, 255)
#define C_SEL     C2D_Color32(60, 120, 200, 255)
#define C_BOX     C2D_Color32(38, 38, 48, 255)
#define C_BTN     C2D_Color32(52, 52, 66, 255)
#define C_BTN_OFF C2D_Color32(34, 34, 42, 255)

enum {
	ACT_BACK = 0,
	ACT_FWD,
	ACT_RELOAD,
	ACT_TOP,
	ACT_PREVLINK,
	ACT_OPEN,
	ACT_NEXTLINK,
	ACT_URL,
	ACT_UP,
	ACT_DOWN,
	ACT_SEARCH,
	ACT_EXIT
};

typedef struct {
	int x, y, w, h;
	const char *label;
	int action;
} Button;

static const Button gButtons[] = {
	{ 6,  64, 74, 26, "BACK",   ACT_BACK },
	{ 84, 64, 74, 26, "NEXT",   ACT_FWD },
	{ 162, 64, 74, 26, "RELOAD", ACT_RELOAD },
	{ 240, 64, 74, 26, "TOP",   ACT_TOP },
	{ 6,  94, 74, 26, "< LINK", ACT_PREVLINK },
	{ 84, 94, 74, 26, "OPEN",   ACT_OPEN },
	{ 162, 94, 74, 26, "LINK >", ACT_NEXTLINK },
	{ 240, 94, 74, 26, "ADDR",  ACT_URL },
	{ 6, 124, 96, 26, "UP",     ACT_UP },
	{ 106, 124, 96, 26, "DOWN",  ACT_DOWN },
	{ 206, 124, 104, 26, "SEARCH", ACT_SEARCH },
	{ 6, 208, 308, 24, "EXIT",  ACT_EXIT }
};

#define BUTTON_COUNT ((int)(sizeof(gButtons) / sizeof(gButtons[0])))

static const char *HOME_HTML =
	"<title>Browser 3DS</title>"
	"<h3>Browser 3DS</h3>"
	"<p>Press START to type an address or some search words.</p>"
	"<p>D-pad up and down scrolls the page. Left and right pick a link. "
	"A opens the link. A video or music link saves the file to the SD card. "
	"B goes back.</p>"
	"<p>If a page has a search box, touch SEARCH, type the words, then "
	"touch Search in the keyboard.</p>"
	"<h3>Try these</h3>"
	"<ul>"
	"<li><a href=\"https://example.com/\">example.com</a> (plain test page)</li>"
	"<li><a href=\"https://lite.duckduckgo.com/lite/\">DuckDuckGo Lite</a> (search)</li>"
	"<li><a href=\"https://en.m.wikipedia.org/wiki/Nintendo_3DS\">Wikipedia: Nintendo 3DS</a></li>"
	"<li><a href=\"https://news.ycombinator.com/\">Hacker News</a></li>"
	"<li><a href=\"https://lite.cnn.com/\">CNN Lite</a></li>"
	"<li><a href=\"https://gbatemp.net/\">GBAtemp</a> (homebrew forum)</li>"
	"<li><a href=\"https://www.gutenberg.org/\">Project Gutenberg</a></li>"
	/* an external sample file, so the media download can be tried out */
	"<li><a href=\"https://www.w3schools.com/html/mov_bbb.mp4\">Sample video</a> "
	"(saves a small MP4 file)</li>"
	"<li><a href=\"about:adblock\">Adblock settings</a> (blocks ads and trackers)</li>"
	"</ul>"
	"<p>This browser shows text and links only. Pages that need JavaScript "
	"to build their content stay largely empty.</p>";

static C3D_RenderTarget *gTop = NULL;
static C3D_RenderTarget *gBot = NULL;
static C2D_TextBuf gFrameBuf = NULL;
static C2D_TextBuf gMeasureBuf = NULL;

static HtmlDoc gDoc;
static char gUrl[512] = "";
static char gTitle[256] = "";
static char gStatus[STATUS_MAX] = "";
static int gPageCut = 0; /* the download or the layout dropped something */
static int gScroll = 0;
static int gSel = -1;
static int gQuit = 0;
static int gAdMode = BLOCK_BASIC;
static int gAdAllowOnce = 0; /* "open it anyway" skips the block check once */

static const char modePrefix[] = "about:adblock?mode=";
static const char allowPrefix[] = "about:adblock-allow?url=";

static char *gHist[HISTORY_MAX];
static int gHistLen = 0;
static int gHistPos = -1;

/* ------------------------------------------------------------------ */
/* text helpers                                                        */
/* ------------------------------------------------------------------ */

static float text_width(const char *s, float scale)
{
	C2D_Text t;
	float w = 0.0f;
	float h = 0.0f;

	if (!s || !*s)
		return 0.0f;
	C2D_TextBufClear(gMeasureBuf);
	C2D_TextParse(&t, gMeasureBuf, s);
	C2D_TextGetDimensions(&t, scale, scale, &w, &h);
	return w;
}

static void draw_text(const char *s, float x, float y, float scale, u32 color)
{
	C2D_Text t;

	if (!s || !*s)
		return;
	C2D_TextParse(&t, gFrameBuf, s);
	C2D_TextOptimize(&t);
	C2D_DrawText(&t, C2D_WithColor, x, y, 0.5f, scale, scale, color);
}

/* Copy "in" to "out" and cut it with "..." until it fits in maxW pixels. */
static void fit_text(char *out, size_t cap, const char *in, float maxW, float scale)
{
	size_t n;
	int guard = 0;

	if (!out || cap < 12)
		return;
	if (!in)
		in = "";
	n = strlen(in);
	if (n > cap - 5)
		n = cap - 5;
	memcpy(out, in, n);
	out[n] = 0;
	if (text_width(out, scale) <= maxW)
		return;
	while (n > 2 && guard < 300) {
		n -= 2;
		out[n] = 0;
		strcat(out, "...");
		if (text_width(out, scale) <= maxW)
			return;
		guard++;
	}
}

static void set_status(const char *text)
{
	snprintf(gStatus, sizeof(gStatus), "%s", text ? text : "");
}

/* ------------------------------------------------------------------ */
/* history                                                             */
/* ------------------------------------------------------------------ */

static void history_push(const char *url)
{
	int i;

	if (!url || !url[0])
		return;
	if (gHistPos >= 0 && strcmp(gHist[gHistPos], url) == 0)
		return;

	for (i = gHistPos + 1; i < gHistLen; i++) {
		free(gHist[i]);
		gHist[i] = NULL;
	}
	if (gHistPos + 1 < gHistLen)
		gHistLen = gHistPos + 1;

	if (gHistLen == HISTORY_MAX) {
		free(gHist[0]);
		memmove(&gHist[0], &gHist[1], sizeof(char *) * (HISTORY_MAX - 1));
		gHistLen--;
		gHistPos--;
	}

	gHist[gHistLen] = (char *)malloc(strlen(url) + 1);
	if (!gHist[gHistLen])
		return;
	strcpy(gHist[gHistLen], url);
	gHistLen++;
	gHistPos = gHistLen - 1;
}

/* ------------------------------------------------------------------ */
/* page state                                                          */
/* ------------------------------------------------------------------ */

static void clamp_scroll(void)
{
	int maxScroll = gDoc.lineCount - VISIBLE_LINES;

	if (maxScroll < 0)
		maxScroll = 0;
	if (gScroll < 0)
		gScroll = 0;
	if (gScroll > maxScroll)
		gScroll = maxScroll;
}

static void ensure_link_visible(void)
{
	HtmlLink *L;

	if (gSel < 0 || gSel >= gDoc.linkCount)
		return;
	L = &gDoc.links[gSel];
	if (L->startLine < gScroll)
		gScroll = L->startLine;
	if (L->endLine > gScroll + VISIBLE_LINES - 1)
		gScroll = L->endLine - VISIBLE_LINES + 1;
	clamp_scroll();
}

/* Title, status and scroll for a document that is ready. */
static void page_ready(const char *fallbackTitle, const char *status)
{
	if (gDoc.title && gDoc.title[0])
		snprintf(gTitle, sizeof(gTitle), "%s", gDoc.title);
	else
		snprintf(gTitle, sizeof(gTitle), "%s", fallbackTitle ? fallbackTitle : "");

	if (gDoc.truncated)
		gPageCut = 1;
	set_status(status ? status : "");
	gScroll = 0;
	gSel = -1;
}

/* Replace the page on screen. This is the only place that swaps the document. */
static void set_page_from_html(const char *html, const char *baseUrl,
			       const char *fallbackTitle, const char *status)
{
	html_free(&gDoc);
	gPageCut = 0;
	html_parse(html ? html : "", (baseUrl && baseUrl[0]) ? baseUrl : "about:blank", &gDoc);
	page_ready(fallbackTitle, status);
}

/* A page that was downloaded to the SD card. The file is read in parts, so
 * a large page needs no large block of memory. */
static void set_page_from_file(const char *path, const char *baseUrl,
			       const char *contentType, const char *fallbackTitle,
			       const char *status)
{
	const char *base = (baseUrl && baseUrl[0]) ? baseUrl : "about:blank";

	html_free(&gDoc);
	gPageCut = 0;
	if (html_parse_file(path, base, contentType, &gDoc) != 0) {
		html_free(&gDoc); /* a half built document stays behind on failure */
		html_parse("(empty page)", base, &gDoc);
	}
	page_ready(fallbackTitle, status);
}

static void show_message(const char *title, const char *body)
{
	char html[2600];
	size_t o = 0;
	size_t i;

	o += (size_t)snprintf(html + o, sizeof(html) - o, "<title>%s</title><h3>%s</h3><p>",
			      title, title);
	for (i = 0; body[i] && o + 8 < sizeof(html); i++) {
		if (body[i] == '\n') {
			memcpy(html + o, "<br>", 4);
			o += 4;
		} else {
			html[o++] = body[i];
		}
	}
	html[o] = 0;
	set_page_from_html(html, "about:blank", title, title);
}

static void show_home(void)
{
	set_page_from_html(HOME_HTML, "https://example.com/", "Browser 3DS",
			   "Press START to type an address.");
	snprintf(gUrl, sizeof(gUrl), "%s", "");
}

/* ------------------------------------------------------------------ */
/* drawing                                                             */
/* ------------------------------------------------------------------ */

static void draw_loading_screen(void)
{
	char line[128];

	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	C2D_TextBufClear(gFrameBuf);

	C2D_TargetClear(gTop, C_BG);
	C2D_SceneBegin(gTop);
	draw_text("Loading ...", 16, 100, 0.9f, C_TEXT);
	fit_text(line, sizeof(line), gUrl, 360.0f, SMALL_SCALE);
	draw_text(line, 16, 126, SMALL_SCALE, C_DIM);

	C2D_TargetClear(gBot, C_BG2);
	C2D_SceneBegin(gBot);
	draw_text("Loading ... press B to stop", 8, 16, URL_SCALE, C_DIM);

	C3D_FrameEnd(0);
}

static void draw_top(void)
{
	int row;
	int i;
	char foot[160];

	C2D_TargetClear(gTop, C_BG);
	C2D_SceneBegin(gTop);

	/* underline every link, fill the picked one */
	for (i = 0; i < gDoc.linkCount; i++) {
		HtmlLink *L = &gDoc.links[i];
		int k;

		for (k = L->startLine; k <= L->endLine; k++) {
			int r = k - gScroll;
			float x0;
			float x1;
			float y;

			if (r < 0 || r >= VISIBLE_LINES)
				continue;
			x0 = (k == L->startLine) ? (float)L->startX : 0.0f;
			x1 = (k == L->endLine) ? (float)L->endX : PAGE_TEXT_W;
			if (x1 < x0 + 3.0f)
				continue;
			y = FIRST_Y + (float)r * LINE_H;
			if (i == gSel)
				C2D_DrawRectSolid(TEXT_X + x0, y, 0.4f, x1 - x0, LINE_H - 2.0f, C_SEL);
			else
				C2D_DrawRectSolid(TEXT_X + x0, y + LINE_H - 3.0f, 0.4f, x1 - x0, 1.0f, C_LINK);
		}
	}

	for (row = 0; row < VISIBLE_LINES; row++) {
		int idx = gScroll + row;
		if (idx >= gDoc.lineCount)
			break;
		draw_text(gDoc.lines[idx], TEXT_X, FIRST_Y + (float)row * LINE_H, TEXT_SCALE, C_TEXT);
	}

	/* footer */
	C2D_DrawRectSolid(0.0f, 218.0f, 0.5f, TOP_W, 22.0f, C_BAR);
	fit_text(foot, sizeof(foot), gTitle[0] ? gTitle : gUrl, 290.0f, SMALL_SCALE);
	draw_text(foot, 6.0f, 224.0f, SMALL_SCALE, C_TEXT);
	{
		char pos[32];
		int total = gDoc.lineCount > 0 ? gDoc.lineCount : 1;
		int pct = (int)((long)(gScroll + VISIBLE_LINES) * 100L / (long)total);
		if (pct > 100)
			pct = 100;
		snprintf(pos, sizeof(pos), "%d%%", pct);
		draw_text(pos, 376.0f - text_width(pos, SMALL_SCALE), 224.0f, SMALL_SCALE, C_DIM);
	}
}

static void draw_bottom(void)
{
	char tmp[640];
	char tmp2[640];
	int i;

	C2D_TargetClear(gBot, C_BG2);
	C2D_SceneBegin(gBot);

	/* address box */
	C2D_DrawRectSolid(6.0f, 8.0f, 0.1f, 308.0f, 34.0f, C_BOX);
	fit_text(tmp, sizeof(tmp), gUrl[0] ? gUrl : "about:start", 292.0f, URL_SCALE);
	draw_text(tmp, 12.0f, 16.0f, URL_SCALE, C_TEXT);

	/* status line */
	{
		const char *st = gStatus;
		if (gSel >= 0 && gSel < gDoc.linkCount) {
			snprintf(tmp2, sizeof(tmp2), "Link: %s", gDoc.links[gSel].url);
			st = tmp2;
		}
		fit_text(tmp, sizeof(tmp), st, 302.0f, SMALL_SCALE);
		draw_text(tmp, 8.0f, 46.0f, SMALL_SCALE, C_DIM);
	}

	/* buttons */
	for (i = 0; i < BUTTON_COUNT; i++) {
		const Button *b = &gButtons[i];
		int enabled = 1;
		float tw;

		switch (b->action) {
		case ACT_BACK:
			enabled = gHistPos > 0;
			break;
		case ACT_FWD:
			enabled = gHistPos + 1 < gHistLen;
			break;
		case ACT_OPEN:
		case ACT_PREVLINK:
		case ACT_NEXTLINK:
			enabled = gDoc.linkCount > 0;
			break;
		case ACT_SEARCH:
			enabled = gDoc.hasForm;
			break;
		default:
			break;
		}

		C2D_DrawRectSolid((float)b->x, (float)b->y, 0.1f, (float)b->w, (float)b->h,
				  enabled ? C_BTN : C_BTN_OFF);
		tw = text_width(b->label, SMALL_SCALE);
		draw_text(b->label, (float)b->x + ((float)b->w - tw) / 2.0f, (float)b->y + 7.0f,
			  SMALL_SCALE, enabled ? C_TEXT : C_DIM);
	}

	snprintf(tmp, sizeof(tmp), "Line %d of %d    Links %d%s%s",
		 gDoc.lineCount ? gScroll + 1 : 0, gDoc.lineCount, gDoc.linkCount,
		 gDoc.hasForm ? "    Search box" : "",
		 gDoc.blockedCount > 0 ? "    Blocked: on" : "");
	draw_text(tmp, 8.0f, 158.0f, SMALL_SCALE, C_DIM);
	draw_text("A open   B back   START address", 8.0f, 176.0f, SMALL_SCALE, C_DIM);
	draw_text("L / R pick link   SEARCH: page search", 8.0f, 192.0f, SMALL_SCALE, C_DIM);
}

static void draw_frame(void)
{
	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	C2D_TextBufClear(gFrameBuf);
	draw_top();
	draw_bottom();
	C3D_FrameEnd(0);
}

/* ------------------------------------------------------------------ */
/* navigation                                                          */
/* ------------------------------------------------------------------ */

/* Percent-encode a URL so it can ride inside an about: link. */
static void url_encode_component(const char *s, char *out, size_t outSize)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t o = 0;

	if (!out || outSize == 0)
		return;
	out[0] = 0;
	for (; s && *s && o + 4 < outSize; s++) {
		unsigned char c = (unsigned char)*s;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
			out[o++] = (char)c;
		else {
			out[o++] = '%';
			out[o++] = hex[(c >> 4) & 0xF];
			out[o++] = hex[c & 0xF];
		}
	}
}

static int url_decode_component(const char *s, char *out, size_t outSize)
{
	size_t o = 0;

	if (!out || outSize == 0)
		return 0;
	out[0] = 0;
	while (s && *s && o + 1 < outSize) {
		if (*s == '%' && isxdigit((unsigned char)s[1]) &&
		    isxdigit((unsigned char)s[2])) {
			char hx[3] = { s[1], s[2], 0 };
			out[o++] = (char)strtol(hx, NULL, 16);
			s += 3;
		} else {
			out[o++] = *s++;
		}
	}
	out[o] = 0;
	return o > 0;
}

static void show_adblock_settings(void)
{
	char html[1600];
	const char *modeName =
		gAdMode == BLOCK_OFF ? "Off" : gAdMode == BLOCK_COMPLETE ? "Complete" : "Basic";

	snprintf(html, sizeof(html),
		 "<title>Adblock settings</title><h3>Adblock</h3>"
		 "<p>Blocks ad and tracker addresses before they load. "
		 "Basic blocks ad servers. Complete also cuts tracking tags "
		 "from links.</p>"
		 "<p>Mode: %s</p>"
		 "<ul>"
		 "<li><a href=\"about:adblock?mode=0\">Off</a></li>"
		 "<li><a href=\"about:adblock?mode=1\">Basic</a></li>"
		 "<li><a href=\"about:adblock?mode=2\">Complete</a></li>"
		 "</ul>"
		 "<p>Blocked on the open page: %d</p>",
		 modeName, gDoc.blockedCount);
	set_page_from_html(html, "about:adblock", "Adblock settings",
			   "Adblock settings.");
}

static void show_blocked(const char *url)
{
	char html[1400];
	char enc[1024];

	url_encode_component(url, enc, sizeof(enc));
	snprintf(html, sizeof(html),
		 "<h3>Blocked</h3><p>Adblock stopped this address:</p><p>%s</p>"
		 "<p><a href=\"about:adblock-allow?url=%s\">Open it anyway</a></p>"
		 "<p><a href=\"about:adblock\">Adblock settings</a></p>",
		 url, enc);
	snprintf(gUrl, sizeof(gUrl), "%s", url);
	set_page_from_html(html, "about:adblock", "Blocked", "Blocked by adblock.");
}

/* Settings pages and their buttons. Returns 1 when it showed one. */
static void navigate(const char *url, int addHistory);

static int handle_about(const char *url)
{
	if (strcmp(url, "about:start") == 0 || strcmp(url, "about:home") == 0 ||
	    strcmp(url, "about:blank") == 0) {
		show_home();
		return 1;
	}
	if (strcmp(url, "about:adblock") == 0) {
		show_adblock_settings();
		return 1;
	}
	if (strncmp(url, modePrefix, sizeof(modePrefix) - 1) == 0) {
		int m = atoi(url + sizeof(modePrefix) - 1);
		if (m < BLOCK_OFF || m > BLOCK_COMPLETE)
			m = BLOCK_BASIC;
		gAdMode = m;
		html_set_block(m);
		block_save(SETTINGS_PATH, m);
		show_adblock_settings();
		return 1;
	}
	if (strncmp(url, allowPrefix, sizeof(allowPrefix) - 1) == 0) {
		char target[512];
		if (url_decode_component(url + sizeof(allowPrefix) - 1,
				       target, sizeof(target))) {
			gAdAllowOnce = 1;
			navigate(target, 1);
		}
		return 1;
	}
	return 0;
}

static void scroll_by(int lines)
{
	gScroll += lines;
	clamp_scroll();
}

static void select_link(int dir)
{
	if (gDoc.linkCount == 0) {
		gSel = -1;
		return;
	}
	if (gSel < 0 || gSel >= gDoc.linkCount) {
		gSel = (dir > 0) ? 0 : gDoc.linkCount - 1;
	} else {
		gSel += dir;
		if (gSel < 0)
			gSel = gDoc.linkCount - 1;
		if (gSel >= gDoc.linkCount)
			gSel = 0;
	}
	ensure_link_visible();
}

/* Jump to a "#section" on the page that is already open. */
static int scroll_to_anchor(const char *name)
{
	int i;

	for (i = 0; i < gDoc.anchorCount; i++) {
		/* a target below the line cut has no line: treat it as missing */
		if (gDoc.anchors[i].line >= 0 &&
		    strcmp(gDoc.anchors[i].name, name) == 0) {
			gScroll = gDoc.anchors[i].line;
			clamp_scroll();
			return 1;
		}
	}
	return 0;
}

/* A "#section" link found no target. Say why when the page lost its tail. */
static void report_missing_section(void)
{
	if (gPageCut)
		set_status("The section is missing. The page was cut.");
	else
		set_status("No section with that name on this page.");
}

/* A link to "#section" of this page needs no download, only a scroll. */
static int jump_in_page(const char *url)
{
	char frag[HTML_NAME_MAX];
	char page[512];
	char here[512];

	if (!url_fragment(url, frag, sizeof(frag)))
		return 0;
	if (!url_without_fragment(url, page, sizeof(page)) ||
	    !url_without_fragment(gUrl, here, sizeof(here)) ||
	    strcmp(page, here) != 0)
		return 0;
	if (frag[0] == 0) {
		gScroll = 0;
		return 1;
	}
	if (scroll_to_anchor(frag)) {
		set_status(gDoc.hasForm ? "Search box ready. Press SEARCH." :
			   "Page loaded.");
		return 1;
	}
	report_missing_section();
	return 1;
}

static void download_link(const char *url)
{
	NetResult res;
	char path[160];
	char name[96];
	char html[1400];

	url_media_filename(url, name, sizeof(name));
	snprintf(path, sizeof(path), "%s/%s", MEDIA_DIR, name);

	/* the loading screen shows the address and answers to B */
	snprintf(gUrl, sizeof(gUrl), "%s", url);
	set_status("Saving file ...");
	draw_loading_screen();

	if (net_download(url, path, MEDIA_MAX_BYTES, &res) == 0) {
		snprintf(html, sizeof(html),
			 "<h3>Saved</h3><p>%s</p><p>%lu bytes</p>"
			 "<p>Find it in sdmc:/3ds/browser3ds/media/.</p>",
			 name, (unsigned long)res.len);
		set_page_from_html(html, "about:blank", "Saved", "File saved.");
	} else {
		snprintf(html, sizeof(html), "<h3>Can not save the file</h3><p>%s</p><p>%s</p>",
			 res.error[0] ? res.error : "Unknown network error.", url);
		set_page_from_html(html, "about:blank", "Not saved",
				   "The file was not saved.");
	}
	net_result_free(&res);
}

static void open_selected(void)
{
	char url[512];
	int media;

	if (gDoc.linkCount == 0)
		return;
	if (gSel < 0 || gSel >= gDoc.linkCount) {
		select_link(1);
		return;
	}
	snprintf(url, sizeof(url), "%s", gDoc.links[gSel].url);
	media = gDoc.links[gSel].media;
	/* let the status line show the result, not the opened link */
	gSel = -1;
	if (jump_in_page(url))
		return;
	if (media || url_is_media(url))
		download_link(url);
	else
		navigate(url, 1);
}

static void go_history(int delta)
{
	int pos = gHistPos + delta;

	if (pos < 0 || pos >= gHistLen)
		return;
	gHistPos = pos;
	navigate(gHist[pos], 0);
}

static void load_input(const char *raw)
{
	char url[768];
	char enc[512];
	size_t o = 0;
	const char *p;
	int isUrl = 0;

	while (*raw == ' ' || *raw == '\t')
		raw++;
	if (!*raw)
		return;
	if (strlen(raw) > 700) {
		show_message("Address too long",
			     "The address can not be longer than 700 characters.");
		return;
	}

	if (strstr(raw, "://")) {
		isUrl = 1;
	} else if (strncmp(raw, "about:", 6) == 0) {
		isUrl = 1;
	} else {
		int dots = 0;
		int spaces = 0;
		for (p = raw; *p; p++) {
			if (*p == '.')
				dots++;
			if (*p == ' ')
				spaces++;
		}
		if (dots > 0 && spaces == 0)
			isUrl = 1;
	}

	if (isUrl) {
		if (strstr(raw, "://") || strncmp(raw, "about:", 6) == 0)
			snprintf(url, sizeof(url), "%s", raw);
		else
			snprintf(url, sizeof(url), "https://%s", raw);
		navigate(url, 1);
		return;
	}

	for (p = raw; *p && o + 4 < sizeof(enc); p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			enc[o++] = (char)c;
		} else if (c == ' ') {
			enc[o++] = '+';
		} else {
			char hx[8];
			snprintf(hx, sizeof(hx), "%%%02X", c);
			enc[o++] = hx[0];
			enc[o++] = hx[1];
			enc[o++] = hx[2];
		}
	}
	enc[o] = 0;
	snprintf(url, sizeof(url), "https://lite.duckduckgo.com/lite/?q=%s", enc);
	navigate(url, 1);
}

static void ask_address(void)
{
	SwkbdState kbd;
	SwkbdButton button;
	char buf[512];

	buf[0] = 0;
	swkbdInit(&kbd, SWKBD_TYPE_NORMAL, 2, -1);
	swkbdSetHintText(&kbd, "Address or search words");
	if (gUrl[0])
		swkbdSetInitialText(&kbd, gUrl);
	swkbdSetButton(&kbd, SWKBD_BUTTON_LEFT, "Cancel", false);
	swkbdSetButton(&kbd, SWKBD_BUTTON_RIGHT, "Open", true);

	button = swkbdInputText(&kbd, buf, sizeof(buf));
	if (button == SWKBD_BUTTON_RIGHT && buf[0])
		load_input(buf);
}

static void ask_form(void)
{
	SwkbdState kbd;
	SwkbdButton button;
	char buf[256];
	char url[512];

	if (!gDoc.hasForm)
		return;

	buf[0] = 0;
	swkbdInit(&kbd, SWKBD_TYPE_NORMAL, 2, -1);
	swkbdSetHintText(&kbd, "Search words");
	swkbdSetButton(&kbd, SWKBD_BUTTON_LEFT, "Cancel", false);
	swkbdSetButton(&kbd, SWKBD_BUTTON_RIGHT, "Search", true);

	button = swkbdInputText(&kbd, buf, sizeof(buf));
	if (button != SWKBD_BUTTON_RIGHT || !buf[0])
		return;

	if (!html_form_submit(&gDoc.form, buf, url, sizeof(url))) {
		show_message("Search address too long",
			     "The page search box gives an address that is too long to send.");
		return;
	}
	navigate(url, 1);
}

static void navigate(const char *url, int addHistory)
{
	NetResult res;
	char html[1400];
	char wantFrag[128];
	int hasFrag;
	char finalUrl[768];

	if (!url || !url[0])
		return;

	/* Order: settings pages, blocked hosts, media downloads, tracking
	 * tags, then the page fetch. */
	if (handle_about(url))
		return;
	if (block_url_blocked(url, gAdMode)) {
		if (gAdAllowOnce) {
			gAdAllowOnce = 0;
		} else {
			show_blocked(url);
			return;
		}
	}

	/* a video or audio file saves to the SD card instead of opening */
	if (url_is_media(url)) {
		download_link(url);
		return;
	}

	/* Complete mode cuts tracking tags before the page loads */
	snprintf(finalUrl, sizeof(finalUrl), "%s", url);
	if (gAdMode == BLOCK_COMPLETE)
		block_clean_url(finalUrl, finalUrl, sizeof(finalUrl));
	url = finalUrl;

	hasFrag = url_fragment(url, wantFrag, sizeof(wantFrag));

	/* url may already be gUrl (reload), so do not copy onto itself */
	if (url != gUrl)
		snprintf(gUrl, sizeof(gUrl), "%s", url);
	snprintf(gTitle, sizeof(gTitle), "%s", "");
	if (addHistory)
		history_push(gUrl);

	set_status("Loading ...");
	draw_loading_screen();

	net_fetch(gUrl, &res);

	if (res.status > 0 && res.status < 400) {
		const char *ct = res.contentType;
		int printable = 1;

		if (ct[0] && strncmp(ct, "text/", 5) != 0 &&
		    strncmp(ct, "application/xhtml", 17) != 0)
			printable = 0;

		if (!printable) {
			snprintf(html, sizeof(html),
				 "<h3>Can not show this file</h3><p>Type: %s</p>"
				 "<p>This browser shows text only.</p>", ct);
			set_page_from_html(html, res.url[0] ? res.url : gUrl,
					   "Unsupported file", "File type not supported.");
		} else {
			if (res.url[0])
				snprintf(gUrl, sizeof(gUrl), "%s", res.url);
			set_page_from_file(res.path, gUrl, res.contentType, NULL, "Page loaded.");
			if (res.truncated)
				gPageCut = 1;
			if (gDoc.hasForm)
				set_status("Search box ready. Press SEARCH.");
			if (hasFrag && wantFrag[0] && !scroll_to_anchor(wantFrag))
				report_missing_section();
		}
	} else if (res.status >= 400) {
		snprintf(html, sizeof(html), "<h3>Server error %ld</h3><p>%s</p>",
			 res.status, gUrl);
		set_page_from_html(html, gUrl, NULL, "The server sent an error.");
	} else {
		snprintf(html, sizeof(html), "<h3>Can not load the page</h3><p>%s</p><p>%s</p>",
			 res.error[0] ? res.error : "Unknown network error.", gUrl);
		set_page_from_html(html, gUrl, NULL, "The page did not load.");
	}

	net_result_free(&res);
}

/* ------------------------------------------------------------------ */
/* input                                                               */
/* ------------------------------------------------------------------ */

static void do_action(int action)
{
	switch (action) {
	case ACT_BACK:
		go_history(-1);
		break;
	case ACT_FWD:
		go_history(1);
		break;
	case ACT_RELOAD:
		if (gUrl[0])
			navigate(gUrl, 0);
		else
			show_home();
		break;
	case ACT_TOP:
		gScroll = 0;
		break;
	case ACT_UP:
		scroll_by(-VISIBLE_LINES);
		break;
	case ACT_DOWN:
		scroll_by(VISIBLE_LINES);
		break;
	case ACT_SEARCH:
		ask_form();
		break;
	case ACT_PREVLINK:
		select_link(-1);
		break;
	case ACT_NEXTLINK:
		select_link(1);
		break;
	case ACT_OPEN:
		open_selected();
		break;
	case ACT_URL:
		ask_address();
		break;
	case ACT_EXIT:
		gQuit = 1;
		break;
	default:
		break;
	}
}

static void handle_touch(const touchPosition *tp)
{
	int x = tp->px;
	int y = tp->py;
	int i;

	if (x >= 6 && x <= 314 && y >= 8 && y <= 42) {
		ask_address();
		return;
	}
	for (i = 0; i < BUTTON_COUNT; i++) {
		const Button *b = &gButtons[i];
		if (x >= b->x && x <= b->x + b->w && y >= b->y && y <= b->y + b->h) {
			do_action(b->action);
			return;
		}
	}
}

static void handle_input(void)
{
	u32 down = hidKeysDown();
	u32 repeat = hidKeysDownRepeat();

	if (down & KEY_SELECT) {
		gQuit = 1;
		return;
	}
	if (down & KEY_TOUCH) {
		touchPosition tp;
		hidTouchRead(&tp);
		handle_touch(&tp);
	}
	if (gQuit)
		return;

	if (down & KEY_START)
		ask_address();
	if (gQuit)
		return;

	if (down & KEY_B)
		go_history(-1);
	if (down & KEY_Y)
		go_history(1);
	if (down & KEY_X) {
		if (gUrl[0])
			navigate(gUrl, 0);
		else
			show_home();
	}
	if (down & KEY_A)
		open_selected();
	if (down & KEY_L)
		select_link(-1);
	if (down & KEY_R)
		select_link(1);
	if (down & KEY_LEFT)
		select_link(-1);
	if (down & KEY_RIGHT)
		select_link(1);
	if (down & KEY_ZL)
		scroll_by(-VISIBLE_LINES);
	if (down & KEY_ZR)
		scroll_by(VISIBLE_LINES);

	if (repeat & KEY_DOWN) {
		gScroll++;
		clamp_scroll();
	}
	if (repeat & KEY_UP) {
		gScroll--;
		clamp_scroll();
	}
}

/* ------------------------------------------------------------------ */
/* startup                                                             */
/* ------------------------------------------------------------------ */

static void init_metrics(void)
{
	int i;
	char s[8];

	for (i = 32; i < 127; i++) {
		s[0] = (char)i;
		s[1] = (char)i;
		s[2] = (char)i;
		s[3] = (char)i;
		s[4] = 0;
		html_set_char_width((unsigned char)i, text_width(s, TEXT_SCALE) / 4.0f);
	}
	html_set_metrics(PAGE_TEXT_W);
}

int main(int argc, char **argv)
{
	int netError;
	int i;

	(void)argc;
	(void)argv;

	gfxInitDefault();
	C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
	C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
	C2D_Prepare();

	gTop = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
	gBot = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);

	gFrameBuf = C2D_TextBufNew(4096);
	gMeasureBuf = C2D_TextBufNew(1024);
	if (!gFrameBuf || !gMeasureBuf) {
		C2D_Fini();
		C3D_Fini();
		gfxExit();
		return 1;
	}

	/* New 3DS and New 2DS XL: run the faster CPU mode for this app. On the
	 * older models the call does nothing. */
	osSetSpeedupEnable(true);

	memset(&gDoc, 0, sizeof(gDoc));
	init_metrics();

	netError = net_init();
	gAdMode = BLOCK_BASIC;
	block_load(SETTINGS_PATH, &gAdMode);
	html_set_block(gAdMode);
	if (netError != 0) {
		show_message("No network",
			     "The console could not start the network.\n"
			     "Connect to Wi-Fi and start the app again.");
	} else {
		show_home();
	}

	while (aptMainLoop() && !gQuit) {
		hidScanInput();
		handle_input();
		draw_frame();
	}

	html_free(&gDoc);
	for (i = 0; i < gHistLen; i++)
		free(gHist[i]);
	net_exit();

	C2D_TextBufDelete(gFrameBuf);
	C2D_TextBufDelete(gMeasureBuf);
	C2D_Fini();
	C3D_Fini();
	gfxExit();
	return 0;
}
