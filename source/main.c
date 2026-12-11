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
 *   Touch BOOK / HIST  save the page / show visit history
 */
#include <3ds.h>
#include <malloc.h>
#include <citro2d.h>

#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "html.h"
#include "reader.h"
#include "css.h"
#include "feed.h"
#include "js.h"
#include "lite.h"
#include "md.h"
#include "block.h"
#include "img.h"
#include "audio.h"
#include "gpu.h"
#include "marks.h"
#include "player.h"
#include "saved.h"
#include "net.h"
#include "work.h"
#include "cache.h"
#include "text.h"
#include "url.h"
#include "yt.h"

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
#define TEXT_BOTTOM 218.0f

#define VISIBLE_LINES 14
#define OUTLINE_ROWS 6 /* heading rows on the bottom screen at a time */
#define HISTORY_MAX   32
#define STATUS_MAX    512

/* Where saved video and audio files go, and how big one may be. */
#define MEDIA_DIR       "sdmc:/3ds/browser3ds/media"
#define MEDIA_MAX_BYTES ((size_t)200 * 1024 * 1024)
#define VIDEO_PATH      "sdmc:/3ds/browser3ds/media/video.mp4"
#define AUDIO_PATH      "sdmc:/3ds/browser3ds/media/sound.m4a"
#define IMG_MAX_BYTES   ((size_t)16 * 1024 * 1024)
/* A page is held in RAM while it is laid out: the plain text, one style
 * byte for each of its lines, the line strings and three arrays of one
 * value per line. The text itself sits on the SD card while it is cut,
 * so a 12 MB page needs about 25 MB of RAM, which fits the app. */
#define PAGE_RAM_MAX    NET_PAGE_MAX

/* One API answer at a time. A search answer is the biggest. */
#define API_JSON_MAX    (200 * 1024)
#define SEARCH_JSON_MAX (256 * 1024)
#define OEMBED_JSON_MAX 4096

/* Saved bookmarks and visit history. Small text files, capped entries. */
#define MARKS_PATH      "sdmc:/3ds/browser3ds/bookmarks.txt"
#define HIST_PATH       "sdmc:/3ds/browser3ds/history.txt"
#define JS_PATH         "sdmc:/3ds/browser3ds/js.htm"
/* The cloud reader answer and the HTML that comes from it. */
#define CLOUD_MD        "sdmc:/3ds/browser3ds/cloud.md"
#define CLOUD_HTML      "sdmc:/3ds/browser3ds/cloud.htm"
#define CLOUD_MAX       ((size_t)8 * 1024 * 1024)

/* Offline copies of pages: an index file and one page file per entry. */
#define SAVED_PATH      "sdmc:/3ds/browser3ds/saved.txt"
#define SAVED_DIR       "sdmc:/3ds/browser3ds/saved"

/* The saved adblock mode (0-2, see block.h). */
#define SETTINGS_PATH   "sdmc:/3ds/browser3ds/settings.txt"

/* The colours of the browser. A theme sets them, so the reading area, the
 * bars and the buttons all change together. */
static u32 C_BG, C_BG2, C_BAR, C_TEXT, C_DIM, C_LINK, C_HEAD, C_IMG;
static u32 C_SEL, C_BOX, C_BTN, C_BTN_OFF;

enum { THEME_DARK = 0, THEME_LIGHT = 1, THEME_AMBER = 2 };
static int gTheme = THEME_DARK;
static void theme_apply(int t);
static int home_is_web(void);
static int cloud_is_web(void);

/* The settings file on the SD card. The browser reads it at start and
 * writes it when a setting changes. */
#define SETTINGS_PATH "sdmc:/3ds/browser3ds/settings.txt"
#define COOKIE_PATH   "sdmc:/3ds/browser3ds/cookies.txt"
#define CACHE_PAGE    "sdmc:/3ds/browser3ds/page.html"
#define CACHE_PLAIN   "sdmc:/3ds/browser3ds/plain.tmp"
#define CLOUD_CACHE   "sdmc:/3ds/browser3ds/cloud.htm"
#define CLOUD_MD_FILE "sdmc:/3ds/browser3ds/cloud.md"
#define JS_CACHE      "sdmc:/3ds/browser3ds/js.htm"

static char gHomeUrl[512];      /* the reader's own start page, or empty */
static char gCloudBase[256];    /* the reader's own cloud reader, or empty */
static char gReaders[512];      /* prefix readers, a comma list, or empty */
static int gMdImg = 0;          /* 1: reader text keeps its pictures */
static int gLite = 1;           /* open known sites on their light version */
static int gAutoImg = 1;        /* a picture in view loads without a touch */
static int gDebugLog = 0;       /* write a line per request to net.log */
static int gLivePage = 0;       /* the page shows live numbers: draw every frame */
static int gAutoSaid = 0;       /* the off state was told for this page */
static int gMemSaid = 0;        /* the tight memory state was told */
static int gLiteSkip = 0;       /* one load without the lite rewrite */
static int gFeedShown = 0;      /* the page on screen is a feed */
static char gFeedUrl[512];      /* the feed of the open page, or empty */
static int gSearchEngine = 0;   /* 0 DuckDuckGo, 1 Bing, 2 Google */
static char gSettingsBack[512]; /* the page that was open before settings */

/* YouTube mode: its own tabs, the saved lists and the API servers. */
#define YT_HIST_PATH "sdmc:/3ds/browser3ds/yt-hist.txt"
#define YT_SUBS_PATH "sdmc:/3ds/browser3ds/yt-subs.txt"
#define YT_API_PATH  "sdmc:/3ds/browser3ds/ytapi.txt"
#define YT_LIST_MAX  40

typedef struct {
	char id[YT_ID_MAX];
	char title[YT_TITLE_MAX];
	char author[YT_NAME_MAX];
} YtSaved;

static int gYtMode = 0;         /* the page on screen is a YouTube page */
static int gYtQuality = 1;      /* 0 = 480p, 1 = 360p, 2 = 240p */
static YtApi gYtApis[8];
static char gYtApiBase[8][256];
static int gYtApiN = 0;
static int gYtCustomApis = 0;
static YtSaved gYtHist[YT_LIST_MAX];
static int gYtHistN = 0;
static YtSaved gYtSubs[YT_LIST_MAX];
static int gYtSubsN = 0;

static void yt_apis_load(void);

static const char *const SEARCH_NAME[4] = {
	"DuckDuckGo Lite", "Bing", "Google", "FrogFind"
};
static const char *const SEARCH_PREFIX[4] = {
	"https://lite.duckduckgo.com/lite/?q=",
	"https://www.bing.com/search?q=",
	"https://www.google.com/search?q=",
	"http://frogfind.com/?q="
};

static int gSettingsDirty = 0;
static u64 gSettingsAt = 0;

/* Write the settings file now: the lines it does not own stay as they are. */
static void settings_write(void)
{
	char tmp[160];
	char line[512];
	FILE *in;
	FILE *out;
	int ok = 1;

	/* Keep the other lines, such as the adblock mode. */
	snprintf(tmp, sizeof(tmp), "%s.tmp", SETTINGS_PATH);
	out = fopen(tmp, "w");
	if (!out)
		return;
	in = fopen(SETTINGS_PATH, "r");
	if (in) {
		while (fgets(line, sizeof(line), in)) {
			if (strncmp(line, "home=", 5) == 0 ||
			    strncmp(line, "search=", 7) == 0 ||
			    strncmp(line, "theme=", 6) == 0 ||
			    strncmp(line, "cloud=", 6) == 0 ||
			    strncmp(line, "readers=", 8) == 0 ||
			    strncmp(line, "mdimg=", 6) == 0 ||
			    strncmp(line, "lite=", 5) == 0 ||
			    strncmp(line, "ytq=", 4) == 0 ||
			    strncmp(line, "debug=", 6) == 0 ||
			    strncmp(line, "autoimg=", 8) == 0)
				continue;
			if (fputs(line, out) == EOF)
				ok = 0;
		}
		fclose(in);
	}
	if (fprintf(out, "home=%s\n", gHomeUrl) < 0)
		ok = 0;
	if (fprintf(out, "search=%d\n", gSearchEngine) < 0)
		ok = 0;
	if (fprintf(out, "theme=%d\n", gTheme) < 0)
		ok = 0;
	if (fprintf(out, "cloud=%s\n", gCloudBase) < 0)
		ok = 0;
	if (fprintf(out, "readers=%s\n", gReaders) < 0)
		ok = 0;
	if (fprintf(out, "mdimg=%d\n", gMdImg) < 0)
		ok = 0;
	if (fprintf(out, "lite=%d\n", gLite) < 0)
		ok = 0;
	if (fprintf(out, "ytq=%d\n", gYtQuality) < 0)
		ok = 0;
	if (fprintf(out, "autoimg=%d\n", gAutoImg) < 0)
		ok = 0;
	if (fprintf(out, "debug=%d\n", gDebugLog) < 0)
		ok = 0;
	if (fclose(out) != 0)
		ok = 0;
	if (!ok) {
		remove(tmp);
		return;
	}
	remove(SETTINGS_PATH);
	if (rename(tmp, SETTINGS_PATH) != 0)
		remove(tmp);
}

/* A toggle marks the file: it goes to the card once, after a quiet moment,
 * so a row of taps makes one write. */
static void settings_save(void)
{
	gSettingsDirty = 1;
	gSettingsAt = osGetTime();
}

static void settings_tick(void)
{
	if (!gSettingsDirty)
		return;
	if (osGetTime() - gSettingsAt < 2000)
		return;
	settings_write();
	gSettingsDirty = 0;
}

/* Sleep, exit and the end of the run write the waiting settings first. */
static void settings_flush(void)
{
	if (!gSettingsDirty)
		return;
	settings_write();
	gSettingsDirty = 0;
}

static void settings_load(void)
{
	FILE *f = fopen(SETTINGS_PATH, "r");
	char line[600];

	if (f) {
		while (fgets(line, sizeof(line), f)) {
			char *nl = strchr(line, '\n');

			if (nl)
				*nl = 0;
			if (strncmp(line, "home=", 5) == 0)
				snprintf(gHomeUrl, sizeof(gHomeUrl), "%.511s", line + 5);
			else if (strncmp(line, "search=", 7) == 0)
				gSearchEngine = atoi(line + 7);
			else if (strncmp(line, "theme=", 6) == 0)
				gTheme = atoi(line + 6);
			else if (strncmp(line, "cloud=", 6) == 0)
				snprintf(gCloudBase, sizeof(gCloudBase), "%.255s",
					 line + 6);
			else if (strncmp(line, "readers=", 8) == 0)
				snprintf(gReaders, sizeof(gReaders), "%.511s",
					 line + 8);
			else if (strncmp(line, "mdimg=", 6) == 0)
				gMdImg = atoi(line + 6);
			else if (strncmp(line, "lite=", 5) == 0)
				gLite = atoi(line + 5);
			else if (strncmp(line, "ytq=", 4) == 0)
				gYtQuality = atoi(line + 4);
			else if (strncmp(line, "autoimg=", 8) == 0)
				gAutoImg = atoi(line + 8);
			else if (strncmp(line, "debug=", 6) == 0)
				gDebugLog = atoi(line + 6);
		}
		fclose(f);
	}
	if (!home_is_web())
		gHomeUrl[0] = 0;
	if (!cloud_is_web())
		gCloudBase[0] = 0;
	if (gSearchEngine < 0 || gSearchEngine > 3)
		gSearchEngine = 0;
	if (gLite != 0 && gLite != 1)
		gLite = 1;
	if (gYtQuality < 0 || gYtQuality > 2)
		gYtQuality = 1;
	if (gAutoImg != 0 && gAutoImg != 1)
		gAutoImg = 1;
	if (gDebugLog != 0 && gDebugLog != 1)
		gDebugLog = 0;
	if (gMdImg != 0 && gMdImg != 1)
		gMdImg = 0;
	md_set_images(gMdImg);
	net_set_debug(gDebugLog);
	if (gTheme < 0 || gTheme > 2)
		gTheme = THEME_DARK;
	theme_apply(gTheme);
}

static const char *theme_name(int t)
{
	if (t == THEME_LIGHT)
		return "light";
	if (t == THEME_AMBER)
		return "amber";
	return "dark";
}

static void theme_apply(int t)
{
	const u32 dark[12] = {
		C2D_Color32(16, 16, 20, 255), C2D_Color32(24, 24, 30, 255),
		C2D_Color32(40, 40, 52, 255), C2D_Color32(235, 235, 235, 255),
		C2D_Color32(150, 150, 165, 255), C2D_Color32(120, 190, 255, 255),
		C2D_Color32(255, 236, 170, 255), C2D_Color32(46, 46, 58, 255),
		C2D_Color32(60, 120, 200, 255), C2D_Color32(38, 38, 48, 255),
		C2D_Color32(52, 52, 66, 255), C2D_Color32(34, 34, 42, 255)
	};
	/* A paper theme for daytime reading. */
	const u32 light[12] = {
		C2D_Color32(246, 244, 238, 255), C2D_Color32(232, 230, 222, 255),
		C2D_Color32(214, 211, 200, 255), C2D_Color32(28, 28, 30, 255),
		C2D_Color32(96, 94, 88, 255), C2D_Color32(0, 84, 160, 255),
		C2D_Color32(128, 70, 0, 255), C2D_Color32(220, 216, 206, 255),
		C2D_Color32(180, 210, 245, 255), C2D_Color32(255, 255, 250, 255),
		C2D_Color32(222, 219, 210, 255), C2D_Color32(206, 203, 194, 255)
	};
	/* A warm theme for the evening. */
	const u32 amber[12] = {
		C2D_Color32(26, 18, 8, 255), C2D_Color32(36, 26, 12, 255),
		C2D_Color32(58, 42, 20, 255), C2D_Color32(240, 220, 170, 255),
		C2D_Color32(176, 148, 100, 255), C2D_Color32(255, 190, 90, 255),
		C2D_Color32(255, 224, 160, 255), C2D_Color32(58, 42, 20, 255),
		C2D_Color32(120, 84, 24, 255), C2D_Color32(46, 32, 14, 255),
		C2D_Color32(70, 50, 22, 255), C2D_Color32(44, 32, 16, 255)
	};
	const u32 *p = t == THEME_LIGHT ? light : t == THEME_AMBER ? amber : dark;

	C_BG = p[0]; C_BG2 = p[1]; C_BAR = p[2]; C_TEXT = p[3];
	C_DIM = p[4]; C_LINK = p[5]; C_HEAD = p[6]; C_IMG = p[7];
	C_SEL = p[8]; C_BOX = p[9]; C_BTN = p[10]; C_BTN_OFF = p[11];
}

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
	ACT_FIND,
	ACT_EXIT,
	ACT_BOOK,
	ACT_HIST,
	ACT_SAVE,
	ACT_IMAGES,
	ACT_READER,
	ACT_CLOUD,
	ACT_FEED,
	ACT_LITE,
	ACT_OUTLINE,
	ACT_SETTINGS,
	ACT_FILES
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
	{ 6, 124, 70, 26, "UP",     ACT_UP },
	{ 80, 124, 70, 26, "DOWN",   ACT_DOWN },
	{ 154, 124, 76, 26, "SEARCH", ACT_SEARCH },
	{ 234, 124, 80, 26, "FIND",   ACT_FIND },
	{ 6, 152, 74, 24, "IMAGES", ACT_IMAGES },
	{ 84, 152, 50, 24, "FEED",   ACT_FEED },
	{ 138, 152, 50, 24, "LITE",  ACT_LITE },
	{ 192, 152, 50, 24, "CLOUD", ACT_CLOUD },
	{ 246, 152, 68, 24, "READER", ACT_READER },
	{ 6, 208, 72, 24, "BOOK",  ACT_BOOK },
	{ 82, 208, 72, 24, "SAVE",  ACT_SAVE },
	{ 158, 208, 72, 24, "HIST",  ACT_HIST },
	{ 234, 208, 80, 24, "EXIT",  ACT_EXIT },
	{ 6, 178, 124, 24, "SECTIONS", ACT_OUTLINE },
	{ 134, 178, 100, 24, "SETTINGS", ACT_SETTINGS },
	{ 238, 178, 76, 24, "FILES", ACT_FILES }
};

#define BUTTON_COUNT ((int)(sizeof(gButtons) / sizeof(gButtons[0])))

static const char *HOME_HTML =
	"<title>Browser 3DS</title>"
	"<h3>Browser 3DS</h3>"
	"<p>Press START to type an address or some search words.</p>"
	"<p>D-pad up and down scrolls the page. Left and right pick a link. "
	"A opens the link. A picture link shows the picture. A video or music "
	"link saves the file to the SD card. B goes back.</p>"
	"<p>Headings are larger than the text, lists are indented and "
	"<b>pictures</b> have a place in the page. A picture loads when it "
	"scrolls into view; touch IMAGES to load every picture of the page "
	"at once. Settings turns the automatic load on and off.</p>"
	"<p>If a page has a search box, touch SEARCH, type the words, then "
	"touch Search in the keyboard. Touch READER to keep only the main "
	"text of a page: menus, sidebars and footers go away.</p>"
	"<h3>Try these</h3>"
	"<ul>"
	"<li><a href=\"https://example.com/\">example.com</a> (plain test page)</li>"
	"<li><a href=\"https://lite.duckduckgo.com/lite/\">DuckDuckGo Lite</a> (search)</li>"
	"<li><a href=\"https://en.m.wikipedia.org/wiki/Nintendo_3DS\">Wikipedia: Nintendo 3DS</a></li>"
	"<li><a href=\"https://news.ycombinator.com/\">Hacker News</a></li>"
	"<li><a href=\"https://lite.cnn.com/\">CNN Lite</a></li>"
	"<li><a href=\"http://68k.news/\">68k.news</a> (news for old browsers)</li>"
	"<li><a href=\"http://frogfind.com/\">FrogFind</a> (search for old browsers)</li>"
	"<li><a href=\"https://gbatemp.net/\">GBAtemp</a> (homebrew forum)</li>"
	"<li><a href=\"https://www.gutenberg.org/\">Project Gutenberg</a></li>"
	"<li><a href=\"about:youtube\">YouTube</a> (search and play, no script)</li>"
	/* an external sample file, so the media download can be tried out */
	"<li><a href=\"https://www.w3schools.com/html/mov_bbb.mp4\">Sample video</a> "
	"(saves a small MP4 file)</li>"
	"<li><a href=\"about:adblock\">Adblock settings</a> (blocks ads and trackers)</li>"
	"<li><a href=\"about:bookmarks\">Bookmarks</a> (pages you saved)</li>"
	"<li><a href=\"about:history\">History</a> (pages you visited)</li>"
	"<li><a href=\"about:saved\">Saved pages</a> (copies for offline)</li>"
	"<li><a href=\"about:downloads\">Downloads and media</a> (files on the SD card)</li>"
	"<li><a href=\"about:settings\">Settings</a> (start page, search, theme)</li>"
	"<li><a href=\"about:memory\">Memory and speed</a> (what this build uses)</li>"
	"</ul>"
	"<p>This browser shows text and links. Opening a picture shows it on "
	"the screen. YouTube addresses get a plain page with the video "
	"streams, and the picture plays with the built in player (no sound). "
	"Simple refresh and script moves are followed. Pages that need "
	"JavaScript to build their content stay largely empty.</p>";

static C3D_RenderTarget *gTop = NULL;
static C3D_RenderTarget *gBot = NULL;
static C2D_TextBuf gFrameBuf = NULL;
static C2D_TextBuf gMeasureBuf = NULL;
/* Parsed lines of the page and the fixed labels of the buttons. A line is
 * parsed once, not on every frame. */
static C2D_TextBuf gLineBuf = NULL;
static C2D_TextBuf gUiBuf = NULL;
#define LINE_TEXT_SLOTS 96
#define UI_LABELS 96
static C2D_Text gLineText[LINE_TEXT_SLOTS];
static int gLineTag[LINE_TEXT_SLOTS];
static C2D_Text gUiText[UI_LABELS];
static const char *gUiKey[UI_LABELS];
static int gUiCount;

static HtmlDoc gDoc;
static char gUrl[512] = "";
static char gPagePath[128] = ""; /* file of the shown page, else empty */

/* Find-in-page state: the last words and their matching lines. */
#define FIND_MAX 512
static char gFindQuery[128] = "";
static int gFindLines[FIND_MAX];
static int gFindCount = 0;
static int gFindPos = -1;
static char gTitle[256] = "";
static char gStatus[STATUS_MAX] = "";
static int gPageCut = 0; /* the download or the layout dropped something */
static int gPageMs = 0;  /* time the last page took to read and lay out */
static uint64_t gPageHash = 0;     /* hash of the body of the page on screen */
static char gPageHashUrl[512] = ""; /* address of that page */
static int gPageHashMode = -1;      /* adblock mode of that layout */
static long gFetchMs = 0;           /* time the last download took */
static int gReusedLayout = 0;       /* 1: the last load kept the layout */
static int gCachePage = 0;         /* 1: Back or Forward may use the cache */
static int gFromCache = 0;         /* 1: the page came from the cache */
/* keys pressed while a picture loaded: they run when it is done */
static u32 gDeferredKeys;
/* the file that net.c writes a page body to */
#define PAGE_STORE NET_PAGE_PATH

/* The last page that came from the network. The memory screen shows it,
 * so the numbers stay readable after the reader moves to another page. */
static struct {
	char url[128];
	int lines;
	int links;
	int pics;
	int layoutMs;
	long fetchMs;
	int reused; /* 1: the last load kept the layout of the page */
} gLastWeb = { "", 0, 0, 0, 0, 0, 0 };
static int gFrameMs10 = 0; /* last frame, in 1/10 ms */
static int gFrameAvg10 = 0; /* average of the last frames, in 1/10 ms */
static u32 gHeapPeakKiB = 0; /* the most heap seen, frames and page layout */

static void heap_note(void)
{
	u32 used = (u32)(mallinfo().uordblks / 1024u);

	if (used > gHeapPeakKiB)
		gHeapPeakKiB = used;
}
static int gDrawMs10 = 0;   /* time the last frame took to build, in 1/10 ms */
static int gDrawAvg10 = 0;
/* what the page on screen cost to draw, frame by frame */
static unsigned gPageDrawSum = 0;  /* ms of draw time on this page */
static unsigned gPageDrawFrames = 0;
static int gPageDrawMax = 0;       /* slowest frame, in 1/10 ms */
/* the same numbers, kept for the last web page after the user leaves it */
static int gLastDrawAvg10 = 0;
static int gLastDrawMax10 = 0;
static unsigned gLastDrawFrames = 0;

/* Keep the draw cost of the web page that is leaving the screen. */
static void record_page_draw(void)
{
	if (gPagePath[0] && gUrl[0] && strncmp(gUrl, "about:", 6) != 0 &&
	    gPageDrawFrames > 0) {
		gLastDrawAvg10 = (int)(gPageDrawSum / gPageDrawFrames);
		gLastDrawMax10 = gPageDrawMax;
		gLastDrawFrames = gPageDrawFrames;
	}
}
static int gAptOwn = 0;     /* 1 when this app started APT */
static int gReader = 0;  /* 1: show the main text of a page only */
static int gCloudShown = 0; /* 1: the page on screen is cloud reader text */
/* Pictures that the automatic loader tried for the page on screen. */
static unsigned char gImgTried[HTML_MAX_IMGS];
static int gImgRelayouts = 0; /* the page was read again after new sizes */
static int gKeepSlots = 0; /* a second read of the same page keeps pictures */
static int gImgSizeNew = 0;      /* a decoded picture has a new size */
static char gImgFail[24][512];   /* pictures that did not load */
static int gImgFailCount;
static char gPageType[64] = ""; /* type of the shown page, for another read */
static int gScroll = 0;
/* The section list on the bottom screen: on, and the first row shown. */
static int gOutline = 0;
static int gOutlinePick = 0;   /* heading under the outline pick */
static int gOutlineTop = 0;
static int gSel = -1;
static int gQuit = 0;
static int gAdMode = BLOCK_BASIC;
static int gAdAllowOnce = 0; /* "open it anyway" skips the block check once */

static const char modePrefix[] = "about:adblock?mode=";
static const char allowPrefix[] = "about:adblock-allow?url=";

static char *gHist[HISTORY_MAX];
static int gHistLen = 0;
static int gHistPos = -1;
static int gHistScroll[HISTORY_MAX];  /* the line each page was left on */
static int gRestoreScroll = -1;       /* line to show after this load */
static int gRestoreSel = -2;          /* link to pick after this load, -2 none */
static int gOpenSel = -1;             /* the link being opened, for history */
static int gHistSel[HISTORY_MAX];     /* the link each page was left on */
static u64 gHistWriteAt = 0;          /* when visits first waited to be saved */
static int gPendingTap = -1;          /* a tap a picture load pushed back */
static int sRedirDepth = 0; /* meta / script redirects followed for this page */

/* The YouTube video that is open, and the streams its page offers. The
 * page links them by number, because a stream address is far too long to
 * ride inside a link. */
static char gApiJson[API_JSON_MAX];
static char gSearchJson[SEARCH_JSON_MAX];
static char gOembedJson[OEMBED_JSON_MAX];
static YtStream gStreams[8];
static YtItem gItems[20];
static int gStreamCount = 0;
static char gStreamId[YT_ID_MAX] = "";
static char gStreamTitle[YT_TITLE_MAX] = "";
static char gAudioUrl[YT_URL_MAX] = "";

/* A parsed YouTube page, kept so going back to a video needs no network.
 * The page text is the built one, the streams are the play links. Two
 * entries cost about 56 KiB of static RAM, no heap. */
#define YT_CACHE_N 2
#define YT_CACHE_MS (30u * 60u * 1000u)
typedef struct {
	char id[YT_ID_MAX];
	char title[YT_TITLE_MAX];
	char author[YT_NAME_MAX];
	char audioUrl[YT_URL_MAX];
	char page[16384];
	YtStream streams[8];
	int count;
	int valid;
	u64 at;       /* osGetTime() of the fetch, ms */
	u32 used;     /* the larger, the newer */
} YtCached;
static YtCached gYtCache[YT_CACHE_N];
static u32 gYtClock = 0;

/* The last YouTube search result, for the same reason. */
static char gSearchWords[128];
static char gSearchPage[8192];
static int gSearchValid = 0;
static u64 gSearchAt;

/* The last channel page, which is the feed of a channel. */
static char gChanId[YT_ID_MAX];
static char gChanTitle[YT_NAME_MAX];
static char gChanPage[16384];
static u64 gChanAt;
static int gChanValid = 0;

/* A new quality or a new API server changes the stream list, so the
 * cached pages go. */
static void yt_cache_clear(void)
{
	memset(gYtCache, 0, sizeof(gYtCache));
	gSearchValid = 0;
	gSearchAt = 0;
	gChanValid = 0;
	gChanAt = 0;
}

/* The raw JSON answers are needed only while a page is built. The built
 * page and the stream list stay; these buffers go back to zero, and a
 * mode switch closes YouTube working state at once. */
static void yt_raw_clear(void)
{
	gApiJson[0] = 0;
	gOembedJson[0] = 0;
	gSearchJson[0] = 0;
}

/* A web page closes the YouTube page state. Back to the video page builds
 * it again from the RAM cache, streams included. */
static void yt_mode_clear(void)
{
	yt_raw_clear();
	gStreamCount = 0;
	gStreamId[0] = 0;
	gAudioUrl[0] = 0;
}

/* Touch state on the bottom screen: a tap acts when the finger lifts, a
 * drag scrolls the page, a quick drag keeps a small flick. */
static int gTouchBtn = -1;     /* button under the finger */
static int gTouchAddr = 0;     /* the address bar is under the finger */
static int gTouchTab = -1;     /* YouTube tab under the finger */
static int gTouchRow = -1;     /* outline row under the finger */
static int gTouchDrag = 0;     /* the finger moved: not a tap */
static int gTouchActive = 0;   /* this touch began in the frame loop */
static int gTouchY = 0;        /* the last y of the finger */
static int gTouchStartY = 0;
static int gTouchPix = 0;      /* pixels of a drag not used yet */
static int gFlickStep = 0;     /* lines a frame after a flick */
static int gFlickLeft = 0;     /* frames of the flick left */
static int gTouchQuiet = 0;    /* a drag counts, a tap waits: picture load */
static int gSlowSkip = 0;      /* frames the slow veto held the pictures */

/* The sleep hook. */
static aptHookCookie gAptCookie;
static volatile int gAsleep = 0;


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

/* The parsed lines of a page are kept until the page changes. The text of
 * a line does not move while the page is open, so a scroll only draws. */
static void line_text_reset(void)
{
	int i;

	if (gLineBuf)
		C2D_TextBufClear(gLineBuf);
	for (i = 0; i < LINE_TEXT_SLOTS; i++)
		gLineTag[i] = -1;
}

static void draw_line_text(int idx, const char *s, float x, float y, float scale,
			   u32 color)
{
	int slot;

	if (!s || !*s)
		return;
	if (!gLineBuf) {
		draw_text(s, x, y, scale, color);
		return;
	}
	/* every parse puts one entry for each character in the buffer, so a
	 * long scroll fills it. A parse that runs out of room tells where it
	 * stopped: start the buffer again and parse the line once more. */
	if (C2D_TextBufGetNumGlyphs(gLineBuf) > 2800)
		line_text_reset();
	slot = idx % LINE_TEXT_SLOTS;
	if (gLineTag[slot] != idx) {
		const char *end = C2D_TextParse(&gLineText[slot], gLineBuf, s);

		if (end && *end) {
			line_text_reset();
			C2D_TextParse(&gLineText[slot], gLineBuf, s);
		}
		C2D_TextOptimize(&gLineText[slot]);
		gLineTag[slot] = idx;
	}
	C2D_DrawText(&gLineText[slot], C2D_WithColor, x, y, 0.5f, scale, scale,
		     color);
}

/* A fixed label, such as a button name: parsed once and kept. The key is
 * the string itself, so a label is found by its address and parsed once
 * for the life of the app. */
static C2D_Text *ui_text(const char *s)
{
	int i;

	if (!gUiBuf || !s)
		return NULL;
	for (i = 0; i < gUiCount; i++) {
		if (gUiKey[i] == s)
			return &gUiText[i];
	}
	if (gUiCount >= UI_LABELS)
		return NULL;
	i = gUiCount++;
	C2D_TextParse(&gUiText[i], gUiBuf, s);
	C2D_TextOptimize(&gUiText[i]);
	gUiKey[i] = s;
	return &gUiText[i];
}

static float ui_text_width(const char *s, float scale)
{
	C2D_Text *t = ui_text(s);

	if (!t)
		return text_width(s, scale);
	return t->width * scale;
}

static void draw_ui_text(const char *s, float x, float y, float scale, u32 color)
{
	C2D_Text *t = ui_text(s);

	if (!t) {
		draw_text(s, x, y, scale, color);
		return;
	}
	C2D_DrawText(t, C2D_WithColor, x, y, 0.5f, scale, scale, color);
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
		memmove(&gHistScroll[0], &gHistScroll[1],
			sizeof(int) * (HISTORY_MAX - 1));
		memmove(&gHistSel[0], &gHistSel[1],
			sizeof(int) * (HISTORY_MAX - 1));
		gHistLen--;
		gHistPos--;
	}

	gHist[gHistLen] = (char *)malloc(strlen(url) + 1);
	if (!gHist[gHistLen])
		return;
	strcpy(gHist[gHistLen], url);
	gHistScroll[gHistLen] = 0;
	gHistSel[gHistLen] = -1;
	gHistLen++;
	gHistPos = gHistLen - 1;
}

/* ------------------------------------------------------------------ */
/* page state                                                          */
/* ------------------------------------------------------------------ */

/* Where a line starts, and how tall it is. Big headings and pictures make
 * the lines different sizes, so the page is measured in pixels. */
static float line_top(int idx)
{
	if (gDoc.lineY && idx >= 0 && idx <= gDoc.lineCount)
		return gDoc.lineY[idx];
	return (float)idx * LINE_H;
}

static float line_h(int idx)
{
	if (gDoc.lineH && idx >= 0 && idx < gDoc.lineCount)
		return gDoc.lineH[idx];
	return LINE_H;
}

static float line_scale(int idx)
{
	int sc = (gDoc.lineScale && idx >= 0 && idx < gDoc.lineCount) ?
		 (int)gDoc.lineScale[idx] : 100;

	if (sc < 40 || sc > 200)
		sc = 100;
	return TEXT_SCALE * (float)sc / 100.0f;
}

/* First line that is not on the screen, starting at gScroll. */
static int last_visible_line(void)
{
	float bottom = line_top(gScroll) + (TEXT_BOTTOM - FIRST_Y);
	int i;

	for (i = gScroll; i < gDoc.lineCount; i++) {
		if (line_top(i) + line_h(i) > bottom)
			return i;
	}
	return gDoc.lineCount;
}

static void clamp_scroll(void)
{
	float view = TEXT_BOTTOM - FIRST_Y;
	int s = gScroll;
	int i;

	if (s < 0)
		s = 0;
	if (s >= gDoc.lineCount)
		s = gDoc.lineCount > 0 ? gDoc.lineCount - 1 : 0;

	if (gDoc.lineY && gDoc.lineCount > 0) {
		float total = gDoc.lineY[gDoc.lineCount];
		int maxS = 0;

		for (i = gDoc.lineCount - 1; i >= 0; i--) {
			if (total - gDoc.lineY[i] <= view)
				maxS = i;
			else
				break;
		}
		if (s > maxS)
			s = maxS;
	}
	gScroll = s;
}

/* ------------------------------------------------------------------ */
/* background jobs                                                     */
/* ------------------------------------------------------------------ */

static void draw_loading_screen(void);
static void draw_frame(void);

/* Wait for a job while the app keeps drawing. B stops the job.
 *
 * loading: the top screen shows the loading text (a page is coming).
 * Without it the page stays on screen and the arrows still scroll, so a
 * picture never stops the reader. */
static void touch_scroll(u32 down, u32 held, u32 up);
static void touch_reset(void);

static void work_wait(WorkJob *job, int loading)
{
	while (work_state(job) != WORK_DONE) {
		u32 down;

		hidScanInput();
		down = hidKeysDown();
		if (!aptMainLoop() || gQuit) {
			work_cancel(job);
			break;
		}
		if (down & (KEY_B | KEY_SELECT)) {
			work_cancel(job);
			loading = 0;
		}
		/* a new address in the middle of a load stops the old request
		 * at once; the address box opens when the thread is free */
		if (loading && (down & KEY_START)) {
			work_cancel(job);
			loading = 0;
		}
		if (!loading) {
			/* A, X, Y and START wait for the picture; scrolling
			 * does not wait */
			gDeferredKeys |= down & (KEY_A | KEY_X | KEY_Y | KEY_START);
			/* X, START and A on a link mean a new view: a picture
			 * that still loads stops now, not after it */
			if ((down & (KEY_X | KEY_START)) ||
			    ((down & KEY_A) && gSel >= 0))
				work_cancel(job);
			/* scrolling keeps working while a picture loads */
			if (down & KEY_DOWN) {
				gScroll++;
				clamp_scroll();
			}
			if (down & KEY_UP) {
				gScroll--;
				clamp_scroll();
			}
			if (down & KEY_ZL) {
				gScroll -= VISIBLE_LINES;
				clamp_scroll();
			}
			if (down & KEY_ZR) {
				gScroll += VISIBLE_LINES;
				clamp_scroll();
			}
			/* A finger drags the page while the picture loads, so the
			 * scrolling stays smooth. A tap would open another page:
			 * it waits for the end of the load. */
			gTouchQuiet = 1;
			touch_scroll(down, hidKeysHeld(), hidKeysUp());
			/* a finger still down keeps the tap out when it lifts */
			if (!(hidKeysHeld() & KEY_TOUCH)) {
				gTouchQuiet = 0;
				/* a tap on a button or a tab is a new view: the
				 * picture download must not hold it back */
				if (gTouchTab >= 0 || gTouchBtn >= 0 || gTouchAddr) {
					gPendingTap = gTouchTab >= 0 ? gTouchTab :
						(gTouchBtn >= 0 ? 10 + gTouchBtn : 20);
					work_cancel(job);
					touch_reset();
					/* keep waiting: the job ends before its struct is
					 * read or reused by the tap that follows */
				}
			}
			draw_frame();
		} else {
			draw_loading_screen();
		}
		svcSleepThread(1000000ULL);
	}
}

/* Copy a file with 64 KB blocks. Returns the byte count, or -1. The copy
 * goes to a temp file first, so a cut run never leaves half a page. */
static long copy_path(const char *from, const char *to)
{
	static char buf[64 * 1024];
	char tmp[176];
	FILE *in;
	FILE *out;
	long total = 0;
	size_t n;

	snprintf(tmp, sizeof(tmp), "%s.tmp", to);
	in = fopen(from, "rb");
	if (!in)
		return -1;
	out = fopen(tmp, "wb");
	if (!out) {
		fclose(in);
		return -1;
	}
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		if (fwrite(buf, 1, n, out) != n) {
			fclose(in);
			fclose(out);
			remove(tmp);
			return -1;
		}
		total += (long)n;
	}
	fclose(in);
	if (fclose(out) != 0) {
		remove(tmp);
		return -1;
	}
	remove(to);
	if (rename(tmp, to) != 0) {
		remove(tmp);
		return -1;
	}
	return total;
}

/* A small answer (an API reply) from the worker, or from this thread when
 * the worker could not start. The loading screen keeps drawing while the
 * servers answer. Returns the byte count, or -1. */
static int api_get(const char *url, char *buf, size_t cap, long timeoutSec)
{
	WorkJob *job;
	int rc;

	/* a server that just failed is skipped, with a growing hold: the
	 * next one in the list answers sooner than a dead mirror would */
	if (net_host_blocked(url))
		return -1;
	if (!work_ready()) {
		rc = net_get(url, buf, cap, timeoutSec);
	} else {
		buf[0] = 0;
		job = work_job();
		memset(job, 0, sizeof(*job));
		job->kind = WORK_GET;
		job->buf = buf;
		job->cap = cap;
		job->timeoutSec = timeoutSec;
		snprintf(job->url, sizeof(job->url), "%.510s", url);
		work_post(job);
		work_wait(job, 1);
		rc = job->rc;
	}
	/* Only a request that got no answer, or a server error, says the
	 * host is bad. A 4xx answer means the host works and the request
	 * was wrong (a video that does not exist, for one). */
	if (rc <= 0 && !net_was_cancelled()) {
		int st = net_last_status();

		if (st == 0 || st >= 500)
			net_host_failed(url);
	}
	return rc;
}

/* A page body from the worker, or from this thread when the worker could
 * not start. Returns 1 when the body came. */
static int page_job(const char *url, NetResult *res)
{
	WorkJob *job;

	memset(res, 0, sizeof(*res));
	if (!work_ready()) {
		net_fetch(url, res);
		return res->status > 0 && res->error[0] == 0;
	}
	job = work_job();
	memset(job, 0, sizeof(*job));
	job->kind = WORK_PAGE;
	snprintf(job->url, sizeof(job->url), "%.510s", url);
	work_post(job);
	work_wait(job, 1);
	*res = job->res;
	memset(&job->res, 0, sizeof(job->res));
	return job->rc == 0;
}

/* A picture: the worker downloads it and fits it to the screen, this
 * thread puts the pixels on the GPU. Returns 0 when pic holds pixels. */
static int image_job(const char *url, const char *path, int isLocal,
		     int maxW, int maxH, Img *pic, NetResult *res, int *why)
{
	WorkJob *job;

	memset(pic, 0, sizeof(*pic));
	memset(res, 0, sizeof(*res));
	if (!work_ready()) {
		if (!isLocal && net_download(url, path, IMG_MAX_BYTES, res) != 0) {
			if (why)
				*why = 1;
			return -1;
		}
		if (img_load_fit_box(path, maxW, maxH, pic) != 0) {
			if (why)
				*why = 2;
			return -1;
		}
		return 0;
	}
	job = work_job();
	memset(job, 0, sizeof(*job));
	job->kind = WORK_IMAGE;
	job->isLocal = isLocal;
	job->maxBytes = IMG_MAX_BYTES;
	job->maxW = maxW;
	job->maxH = maxH;
	snprintf(job->url, sizeof(job->url), "%.510s", url);
	snprintf(job->path, sizeof(job->path), "%.150s", path);
	work_post(job);
	work_wait(job, 0);
	if (job->cancel) {
		/* the reader asked for another view: not a broken picture */
		if (why)
			*why = 3;
		memset(&job->res, 0, sizeof(job->res));
		return -1;
	}
	*res = job->res;
	memset(&job->res, 0, sizeof(job->res));
	if (job->rc != 0) {
		if (why)
			*why = job->rc == -1 ? 1 : 2;
		return -1;
	}
	*pic = job->pic; /* the pixels move to this thread */
	memset(&job->pic, 0, sizeof(job->pic));
	return 0;
}

static void ensure_link_visible(void)
{
	HtmlLink *L;

	if (gSel < 0 || gSel >= gDoc.linkCount)
		return;
	L = &gDoc.links[gSel];
	if (L->startLine < gScroll)
		gScroll = L->startLine;
	clamp_scroll();
	while (L->endLine >= last_visible_line() && gScroll < L->endLine)
		gScroll++;
	clamp_scroll();
}

/* Title, status and scroll for a document that is ready. */
/* Read the shown page again, from the card. No download. */
static void reader_toggle(void);
static int set_page_from_file(const char *path, const char *baseUrl,
			      const char *contentType, const char *fallbackTitle,
			      const char *status);

static void page_ready(const char *fallbackTitle, const char *status)
{
	if (gDoc.title && gDoc.title[0])
		snprintf(gTitle, sizeof(gTitle), "%s", gDoc.title);
	else
		snprintf(gTitle, sizeof(gTitle), "%s", fallbackTitle ? fallbackTitle : "");

	if (gDoc.truncated)
		gPageCut = 1;

	if (gDoc.lineCount == 0) {
		/* the text file on the card could not be read or written */
		gPageCut = 0;
		set_status("The page could not be read. Check the SD card.");
	} else if (gPageCut) {
		set_status("Page cut: the page is too big for this browser.");
	} else {
		set_status(status ? status : "");
	}
	if (gRestoreScroll >= 0) {
		/* Back, Forward or RELOAD: show the page where the reader left it */
		gScroll = gRestoreScroll;
		gRestoreScroll = -1;
		clamp_scroll();
	} else {
		gScroll = 0;
	}
	/* Back and Forward put the link pick back where it was */
	if (gRestoreSel >= -1) {
		gSel = (gRestoreSel >= 0 && gRestoreSel < gDoc.linkCount)
			? gRestoreSel : -1;
		gRestoreSel = -2;
	} else {
		gSel = -1;
	}
	gFindCount = 0;
	gFindPos = -1;
	gFindQuery[0] = 0;
	gOutline = 0;
	if (gUrl[0] && strncmp(gUrl, "about:", 6) != 0 && gPagePath[0]) {
		snprintf(gLastWeb.url, sizeof(gLastWeb.url), "%.120s", gUrl);
		gLastWeb.lines = gDoc.lineCount;
		gLastWeb.links = gDoc.linkCount;
		gLastWeb.pics = gDoc.imgCount;
		gLastWeb.layoutMs = gPageMs;
		gLastWeb.fetchMs = gFetchMs;
		gLastWeb.reused = gReusedLayout;
		gReusedLayout = 0;
	}
}

/* Replace the page on screen. This is the only place that swaps the document. */
static void set_page_from_html(const char *html, const char *baseUrl,
			       const char *fallbackTitle, const char *status)
{
	record_page_draw();
	gLivePage = 0;
	html_free(&gDoc);
	/* the picture slots keep their textures and addresses across pages */
	img_arena_free(); /* the decode buffer starts clean on a new page */
	gPageDrawSum = 0;
	gPageDrawFrames = 0;
	gPageDrawMax = 0;
	gPageCut = 0;
	gCloudShown = 0;
	gFeedUrl[0] = 0;
	gFeedShown = 0;
	memset(gImgTried, 0, sizeof(gImgTried));
	gAutoSaid = 0;
	gMemSaid = 0;
	gImgFailCount = 0;
	gImgRelayouts = 0;
	gImgSizeNew = 0;
	line_text_reset();
	gPagePath[0] = 0; /* built-in text: nothing to keep offline */
	gPageType[0] = 0;
	html_set_reader(0); /* a built-in page has no menus to drop */
	css_reset();       /* the rules of the last page do not apply here */
	html_parse(html ? html : "", (baseUrl && baseUrl[0]) ? baseUrl : "about:blank", &gDoc);
	heap_note();
	page_ready(fallbackTitle, status);
}

/* A page that was downloaded to the SD card. The file is read in parts, so
 * a large page needs no large block of memory. */
static int set_page_from_file(const char *path, const char *baseUrl,
			      const char *contentType, const char *fallbackTitle,
			      const char *status)
{
	const char *base = (baseUrl && baseUrl[0]) ? baseUrl : "about:blank";
	char type[64];
	char note[128];
	ReaderRange r;
	int main_only = 0;
	int rc = 0;
	u64 t0 = osGetTime();

	record_page_draw();
	line_text_reset();
	gLivePage = 0;
	html_free(&gDoc);
	if (!gKeepSlots) {
		img_arena_free();
		gPageDrawSum = 0;
		gPageDrawFrames = 0;
		gPageDrawMax = 0;
	}
	gKeepSlots = 0;
	gPageCut = 0;
	memset(gImgTried, 0, sizeof(gImgTried));
	gAutoSaid = 0;
	gMemSaid = 0;
	gImgFailCount = 0;
	gImgRelayouts = 0;
	gImgSizeNew = 0;
	snprintf(type, sizeof(type), "%s", contentType ? contentType : "");
	snprintf(gPagePath, sizeof(gPagePath), "%s", path ? path : "");
	snprintf(gPageType, sizeof(gPageType), "%s", type);

	/* The styles of the page apply to any part of it. */
	css_load_file(path);
	/* Reader mode: read the main part only when the page has one. */
	html_set_reader(gReader);
	if (gReader && path && reader_find_main(path, &r))
		main_only = 1;
	if (main_only)
		rc = html_parse_file_range(path, r.start, r.end, base, type, &gDoc);
	else
		rc = html_parse_file(path, base, type, &gDoc);
	if (rc != 0) {
		int oom = html_out_of_memory();

		html_free(&gDoc); /* a half built document stays behind on failure */
		html_set_reader(0);
		html_parse(oom ?
			   "<p>Not enough memory for this page. Close the page "
			   "and try again.</p>" : "(empty page)", base, &gDoc);
		if (oom)
			set_status("Not enough memory for this page.");
	}
	html_set_reader(0);

	gPageMs = (int)(osGetTime() - t0);
	if (gReader) {
		if (main_only)
			snprintf(note, sizeof(note), "Reader: main text only.");
		else
			snprintf(note, sizeof(note), "Reader: no main part on this page.");
		page_ready(fallbackTitle, note);
	} else {
		page_ready(fallbackTitle, status);
	}
	return rc;
}

/* Reader mode: show the main text of the open page, or the whole page. */
static void reader_toggle(void)
{
	char path[128];
	char type[64];

	if (!gPagePath[0]) {
		set_status("Open a web page first.");
		return;
	}
	/* set_page_from_file() writes these buffers, so give it copies */
	snprintf(path, sizeof(path), "%s", gPagePath);
	snprintf(type, sizeof(type), "%s", gPageType);
	gReader = !gReader;
	gScroll = 0;
	set_page_from_file(path, gUrl, type, NULL, NULL);
	/* the lines moved: let the pictures near the screen load again */
	memset(gImgTried, 0, sizeof(gImgTried));
	gAutoSaid = 0;
	gMemSaid = 0;
	gImgFailCount = 0;
	/* the reader message tells more than the form hint */
	if (!gReader && gDoc.hasForm)
		set_status("Search box ready. Press SEARCH.");
	heap_note();
}

static void draw_loading_screen(void);
static void show_message(const char *title, const char *body);

/* Cloud reader: a reader opens the page with a full browser and answers
 * with its text (r.jina.ai, r.smry.ai, or the reader the user set). That
 * text becomes the page on screen, while the address stays the address of
 * the real page, so Back and Forward keep working.
 *
 * The readers are tried in order: the user's own reader first (cloud=),
 * then the prefix readers (readers=). A rate limited (429), broken, slow
 * or refused reader moves the next one in at once. */
#define READER_MAX  4
#define READER_BASE 128

/* Split the reader list. An empty list means the two built in readers. */
static int reader_bases(char bases[][READER_BASE], int max)
{
	const char *p = gReaders[0] ? gReaders :
		"https://r.jina.ai/,https://r.smry.ai/";
	int n = 0;

	while (*p && n < max) {
		const char *e = strchr(p, ',');
		size_t len = e ? (size_t)(e - p) : strlen(p);

		while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t'))
			len--;
		while (len > 0 && (*p == ' ' || *p == '\t')) {
			p++;
			len--;
		}
		if (len > 0 && len < READER_BASE) {
			memcpy(bases[n], p, len);
			bases[n][len] = 0;
			if ((strncmp(bases[n], "http://", 7) != 0 &&
			     strncmp(bases[n], "https://", 8) != 0))
				bases[n][0] = 0;
			/* a prefix reader carries the page address as its path: a
			 * base with a query can not do that */
			if (strchr(bases[n], '?'))
				bases[n][0] = 0;
			if (bases[n][0])
				n++;
		}
		if (!e)
			break;
		p = e + 1;
	}
	return n;
}

/* The host of a reader base, for the status line. */
static void reader_host(const char *base, char *out, size_t cap)
{
	const char *p = strstr(base, "://");

	p = p ? p + 3 : base;
	while (*p && *p != '/' && *p != '?' && cap > 1) {
		*out++ = *p++;
		cap--;
	}
	*out = 0;
}

/* One reader answer into CLOUD_HTML. A query reader takes ?url= and
 * answers HTML; a prefix reader takes the address and answers Markdown.
 * Returns 0 when the page is ready, 2 when the reader sent an error
 * answer, -1 on a card error, -2 when there was no answer at all. */
static int reader_fetch(const char *url, const char *base, int query,
			long *status)
{
	NetResult res;
	char req[2048];
	char enc[1600];
	int rc = -2;

	if (query) {
		/* the user's own proxy: it takes ?url= and answers HTML */
		url_encode_component(url, enc, sizeof(enc));
		snprintf(req, sizeof(req), "%s?url=%s", base, enc);
	} else if (base[strlen(base) - 1] == '/') {
		snprintf(req, sizeof(req), "%s%s", base, url);
	} else {
		snprintf(req, sizeof(req), "%s/%s", base, url);
	}
	memset(&res, 0, sizeof(res));
	net_download(req, query ? CLOUD_HTML : CLOUD_MD, CLOUD_MAX, &res);
	if (status)
		*status = res.status;
	if (res.status >= 200 && res.status < 300) {
		if (query) {
			/* an empty body or a tiny error page is no answer */
			FILE *f = fopen(CLOUD_HTML, "rb");
			long size = -1;

			if (f) {
				fseek(f, 0, SEEK_END);
				size = ftell(f);
				fclose(f);
			}
			rc = (size > 32) ? 0 : 2;
		} else {
			switch (md_to_html_file(CLOUD_MD, CLOUD_HTML)) {
			case 0:
				rc = 0;
				break;
			case 2:
				rc = 2;
				break;
			default:
				rc = -1;
				break;
			}
		}
	}
	net_result_free(&res);
	if (rc != 0)
		remove(query ? CLOUD_HTML : CLOUD_MD);
	return rc;
}

static void cloud_load(const char *url)
{
	char bases[READER_MAX][READER_BASE];
	char msg[320];
	char from[160];
	long status = 0;
	long lastErr = 0;
	int n;
	int i;
	int done = 0;
	u64 t0;

	if (!url || (strncmp(url, "http://", 7) != 0 &&
		     strncmp(url, "https://", 8) != 0)) {
		set_status("Open a web page first.");
		return;
	}
	n = reader_bases(bases, READER_MAX);
	set_status("Cloud reader: downloading the page text ...");
	draw_loading_screen();
	t0 = osGetTime();
	from[0] = 0;

	if (gCloudBase[0]) {
		int r = reader_fetch(url, gCloudBase, 1, &status);

		lastErr = status;
		if (r == 0) {
			done = 1;
			reader_host(gCloudBase, from, sizeof(from));
		} else if (r == -1) {
			set_status("Cloud text could not be saved. Check the SD card.");
			return;
		}
	}
	for (i = 0; i < n && !done; i++) {
		int r = reader_fetch(url, bases[i], 0, &status);

		lastErr = status;
		if (r == 0) {
			done = 1;
			reader_host(bases[i], from, sizeof(from));
		} else if (r == -1) {
			set_status("Cloud text could not be saved. Check the SD card.");
			return;
		}
	}
	if (!done) {
		/* keep the page on screen: the reason goes to the status line */
		if (lastErr == 429)
			snprintf(msg, sizeof(msg),
				 "All readers are busy (429). Try again soon.");
		else if (lastErr >= 400)
			snprintf(msg, sizeof(msg),
				 "The readers answered %ld. Try again later.",
				 lastErr);
		else
			snprintf(msg, sizeof(msg),
				 "No reader answered. Check the network.");
		remove(CLOUD_MD);
		remove(CLOUD_HTML);
		set_status(msg);
		return;
	}

	set_page_from_file(CLOUD_HTML, url, "text/html", gTitle, NULL);
	snprintf(msg, sizeof(msg),
		 "Cloud text from %s: %d lines, %d links in %d ms.",
		 from[0] ? from : "the reader", gDoc.lineCount, gDoc.linkCount,
		 (int)(osGetTime() - t0));
	set_status(msg);
	gCloudShown = 1;
}

/* Find what the page needs and what it shows: the number of script tags
 * and the length of the text that a reader sees. A page that loads its
 * text from scripts has many tags and almost no text. The scripts that
 * the small engine runs are not the test: most pages load files. */
static int find_ci(const char *s, size_t n, const char *what)
{
	size_t m = strlen(what);
	size_t i;

	for (i = 0; i + m <= n; i++) {
		if (strncasecmp(s + i, what, m) == 0)
			return (int)i;
	}
	return -1;
}

static void page_scan(const char *path, int *scripts, int *chars)
{
	FILE *f;
	char *buf = NULL;
	size_t len = 0, cap = 0, i = 0;
	int ch = 0, scr = 0;

	*scripts = 0;
	*chars = 0;
	if (!path || !path[0])
		return;
	f = fopen(path, "rb");
	if (!f)
		return;
	for (;;) {
		size_t n;

		if (len == cap) {
			size_t nc = cap ? cap * 2 : 65536;
			char *nb;

			if (nc > (size_t)1024 * 1024)
				nc = (size_t)1024 * 1024;
			if (nc == cap)
				break;
			nb = (char *)realloc(buf, nc);
			if (!nb)
				break;
			buf = nb;
			cap = nc;
		}
		n = fread(buf + len, 1, cap - len, f);
		if (n == 0)
			break;
		len += n;
	}
	fclose(f);
	if (len == 0) {
		free(buf);
		return;
	}

	while (i < len && ch < 400) {
		if (buf[i] == '<') {
			if (len - i >= 7 && strncasecmp(buf + i + 1, "script", 6) == 0) {
				int e = find_ci(buf + i, len - i, "</script");

				scr++;
				if (e < 0)
					break;
				i += (size_t)e + 8;
				continue;
			}
			if (len - i >= 6 && strncasecmp(buf + i + 1, "style", 5) == 0) {
				int e = find_ci(buf + i, len - i, "</style");

				if (e < 0)
					break;
				i += (size_t)e + 7;
				continue;
			}
			{
				const char *gt = (const char *)memchr(buf + i, '>', len - i);

				if (!gt)
					break;
				i = (size_t)(gt - buf) + 1;
			}
			continue;
		}
		if (buf[i] != ' ' && buf[i] != '\t' && buf[i] != '\n' &&
		    buf[i] != '\r')
			ch++;
		i++;
	}
	free(buf);
	*scripts = scr;
	*chars = ch;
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
	if (gDoc.lineCount == 0) {
		/* no page could be made: put the reason in the status bar */
		char first[96];
		size_t k;

		for (k = 0; body[k] && body[k] != '\n' && k + 1 < sizeof(first); k++)
			first[k] = body[k];
		first[k] = 0;
		set_status(first);
	}
}

static void show_home(void)
{
	/* The base is an about: address, so the settings links on this page
	 * are kept: a page on the web may not link to them. */
	set_page_from_html(HOME_HTML, "about:start", "Browser 3DS",
			   "Press START to type an address.");
	snprintf(gUrl, sizeof(gUrl), "%s", "");
}

/* ------------------------------------------------------------------ */
/* pictures on the page                                                */
/* ------------------------------------------------------------------ */

static void draw_loading_screen(void);

#define IMG_SLOTS   48
/* Linear RAM the picture pool leaves free. Below this the texture used
 * longest ago goes back before a new one is made, so a picture never
 * fails for want of a texture. */
#define POOL_LINEAR_RESERVE (4u * 1024u * 1024u)
#define IMG_DRAW_W 256.0f
#define IMG_DRAW_H 112.0f

typedef struct {
	char url[512];
	C3D_Tex tex;
	Tex3DS_SubTexture sub;
	int texUp;     /* the slot has its texture */
	int hasPic;    /* the slot holds a picture */
	int w, h;      /* size of the picture in the texture */
	u32 texBytes;  /* bytes the texture takes on the GPU side */
	u32 used;
	int onScreen;  /* drawn in the last frame: do not send it back */
} ImgSlot;

static ImgSlot gSlots[IMG_SLOTS];
/* the full screen viewer holds one texture of the pool as well */
static ImgSlot gViewer;
static u32 gSlotUsed;

/* The RAM ladder. 0: room for more. 1: tight, so no picture starts by
 * itself and no new cache entry is written. 2: critical, the next
 * texture only fits after pool_make_room() sends one back. */
static int mem_level(void)
{
	struct mallinfo mi = mallinfo();
	u32 lin = linearSpaceFree();
	u32 tex = (u32)GPU_CANVAS_W * GPU_CANVAS_H * 2;

	/* A normal heavy page runs with about 490 KiB of heap free (the page
	 * text sits on the card), so the tight line is 192 KiB: enough for
	 * one more cache entry, and well below the normal level. */
	if (lin < tex * 2 || mi.fordblks < 96u * 1024u)
		return 2;
	if (lin < POOL_LINEAR_RESERVE + tex * 2 ||
	    mi.fordblks < 192u * 1024u)
		return 1;
	return 0;
}

/* Give one texture back to linear RAM when it runs low: the slot used
 * longest ago goes first. The picture is dropped with the texture, so the
 * page shows the place again and loads it afresh when the user returns. */
static void pool_make_room(void)
{
	u32 need = (u32)GPU_CANVAS_W * GPU_CANVAS_H * 2;

	while (linearSpaceFree() < POOL_LINEAR_RESERVE + need) {
		int i;
		int victim = -1;

		/* a picture on the screen stays: it is the one the reader
		 * looks at. Only when every slot is on screen does the oldest
		 * one go anyway. */
		for (i = 0; i < IMG_SLOTS; i++) {
			if (!gSlots[i].texUp || gSlots[i].onScreen)
				continue;
			if (victim < 0 || gSlots[i].used < gSlots[victim].used)
				victim = i;
		}
		if (victim < 0)
			for (i = 0; i < IMG_SLOTS; i++) {
				if (!gSlots[i].texUp)
					continue;
				if (victim < 0 || gSlots[i].used < gSlots[victim].used)
					victim = i;
			}
		if (victim < 0)
			return;
		/* the picture is gone with its texture: its place on the page
		 * may load it again when it comes back into view */
		{
			char gone[512];
			int k;

			snprintf(gone, sizeof(gone), "%s", gSlots[victim].url);
			for (k = 0; k < gDoc.imgCount && k < HTML_MAX_IMGS; k++)
				if (gDoc.imgs[k].src[0] &&
				    strcmp(gDoc.imgs[k].src, gone) == 0)
					gImgTried[k] = 0;
		}
		C3D_TexDelete(&gSlots[victim].tex);
		gSlots[victim].texUp = 0;
		gSlots[victim].texBytes = 0;
		gSlots[victim].hasPic = 0;
		gSlots[victim].url[0] = 0;
	}
}

static int slot_find(const char *url)
{
	int i;

	if (!url || !url[0])
		return -1;
	for (i = 0; i < IMG_SLOTS; i++) {
		if (gSlots[i].hasPic && strcmp(gSlots[i].url, url) == 0) {
			gSlots[i].used = ++gSlotUsed;
			return i;
		}
	}
	return -1;
}

/* A page change keeps the decoded pictures in their slots. The slot is
 * keyed by the address, so a logo that every page shows, or a thumbnail
 * that Back brings back, is drawn from the same texture and no download
 * or decode starts again. pool_make_room() still sends a slot back when
 * linear RAM runs low, and the oldest slot goes first. */

/* Leaving the app gives the textures back. */
static void slots_destroy(void)
{
	int i;

	for (i = 0; i < IMG_SLOTS; i++) {
		if (gSlots[i].texUp) {
			C3D_TexDelete(&gSlots[i].tex);
			gSlots[i].texUp = 0;
		}
		gSlots[i].texBytes = 0;
		gSlots[i].hasPic = 0;
	}
	if (gViewer.texUp) {
		C3D_TexDelete(&gViewer.tex);
		gViewer.texUp = 0;
		gViewer.texBytes = 0;
	}
}

/* Why a picture could not be made. */
#define PIC_ERR_NETWORK 1 /* the download or the server failed */
#define PIC_ERR_FORMAT  2 /* the file is not a picture */
#define PIC_ERR_MEMORY  3 /* no room for the texture */

/* The texture box of a picture: 256 x 256 for a web picture, 128 x 128 for
 * a YouTube thumbnail. Both are RGB565, so a texture is 128 KiB or 32 KiB. */
static int pic_cap(const char *url)
{
	if (url && (strstr(url, "ytimg.com") || strstr(url, "img.youtube.com")))
		return IMG_THUMB;
	return IMG_TEX_W;
}

/* Download one picture, decode it and put it on the GPU. dst gets the
 * texture, the sub texture and the picture size. On failure err says why
 * and why says which kind of failure it was. Every picture in the app
 * comes through this one function. */
static int pic_make(const char *url, ImgSlot *dst, char *err, size_t errSize,
		    int *why)
{
	if (why)
		*why = PIC_ERR_FORMAT;
	char name[96];
	char path[160];
	Img pic;
	int rc = -1;
	int isLocal = url && strncmp(url, "file:", 5) == 0;

	if (err && errSize)
		err[0] = 0;
	if (why)
		*why = PIC_ERR_FORMAT;
	if (!url || !url[0] || !img_url_is_image(isLocal ? url + 5 : url)) {
		if (err && errSize)
			snprintf(err, errSize, "The address is not a picture.");
		return -1;
	}
	url_media_filename(isLocal ? url + 5 : url, name, sizeof(name));
	if (isLocal) {
		/* a file that is already on the card */
		snprintf(path, sizeof(path), "%.150s", url + 5);
	} else {
		snprintf(path, sizeof(path), "%s/%s", MEDIA_DIR, name);
	}
	{
		NetResult jr;
		int jwhy = 0;
		char ckey[600];
		int cached = 0;
		/* a web picture fits 256 x 256, a YouTube thumbnail 128 x 128 */
		int cap = pic_cap(isLocal ? url + 5 : url);

		snprintf(ckey, sizeof(ckey), "pic:%s", isLocal ? url + 5 : url);
		{
			size_t clen = 0;
			void *blob = cache_read_mem(ckey, &clen);

			if (blob) {
				/* width and height first, then the pixels */
				if (clen > 4 &&
				    clen <= (size_t)cap * (size_t)cap * 2 + 4) {
					unsigned short wh[2];
					size_t need;

					memcpy(wh, blob, 4);
					need = (size_t)wh[0] * wh[1] * 2 + 4;
					if (wh[0] > 0 && wh[1] > 0 &&
					    wh[0] <= (unsigned short)cap &&
					    wh[1] <= (unsigned short)cap &&
					    need == clen) {
						pic.width = wh[0];
						pic.height = wh[1];
						pic.pixels = malloc(clen - 4);
						if (pic.pixels) {
							memcpy(pic.pixels,
							       (char *)blob + 4,
							       clen - 4);
							cached = 1;
						}
					}
				}
				free(blob);
			}
		}
		if (cached)
			goto pic_ready;

		/* the worker downloads the file and fits it to the screen, so
		 * the frame loop and the scrolling keep going */
		if (image_job(isLocal ? path : url, path, isLocal, cap, cap,
			      &pic, &jr, &jwhy) != 0) {
			if (why)
				*why = jwhy == 1 ? PIC_ERR_NETWORK : PIC_ERR_FORMAT;
			if (jwhy == 3) {
				/* a load the reader replaced: no error word */
				net_result_free(&jr);
				return -2;
			}
			if (err && errSize) {
				if (jwhy == 1)
					snprintf(err, errSize, "%s",
						 jr.error[0] ? jr.error :
						 "The download failed.");
				else
					snprintf(err, errSize,
						 "The file is not a JPEG, PNG, "
						 "GIF or BMP picture, or it is "
						 "too big. It is saved in the "
						 "media folder.");
			}
			net_result_free(&jr);
			return -1;
		}
		net_result_free(&jr);
		if (mem_level() == 0) {
			/* keep the fitted picture for the next visit */
			size_t plen = (size_t)pic.width * pic.height * 2;
			unsigned char *blob = malloc(plen + 4);

			if (blob) {
				unsigned short wh[2];

				wh[0] = (unsigned short)pic.width;
				wh[1] = (unsigned short)pic.height;
				memcpy(blob, wh, 4);
				memcpy(blob + 4, pic.pixels, plen);
				cache_put_mem(ckey, blob, plen + 4);
				free(blob);
			}
		}
	}
pic_ready:

	/* One texture size for every slot: 256 x 256 pixels, 128 KiB. A slot
	 * makes its texture once and keeps it for the whole session, so the
	 * linear heap never has to look for a hole again. */
	if (!dst->texUp) {
		if (!C3D_TexInit(&dst->tex, GPU_CANVAS_W, GPU_CANVAS_H,
				 GPU_RGB565)) {
			if (why)
				*why = PIC_ERR_MEMORY;
			if (err && errSize)
				snprintf(err, errSize, "Out of memory.");
			goto done;
		}
		dst->texUp = 1;
		dst->texBytes = (u32)GPU_CANVAS_W * GPU_CANVAS_H * 2;
	}
	/* The GPU puts the picture in the tiled order with one hardware
	 * copy; the CPU only copies its rows into the staging canvas. */
	if (gpu_upload_rgb565(dst->tex.data, pic.pixels, pic.width,
			      pic.height) != 0) {
		/* no staging memory: tile on the CPU, as the old way */
		unsigned short *tiled = (unsigned short *)malloc(
			(size_t)GPU_CANVAS_W * GPU_CANVAS_H * 2);

		if (!tiled) {
			if (why)
				*why = PIC_ERR_MEMORY;
			if (err && errSize)
				snprintf(err, errSize, "Out of memory.");
			goto done;
		}
		memset(tiled, 0, (size_t)GPU_CANVAS_W * GPU_CANVAS_H * 2);
		img_tile_to(pic.pixels, pic.width, pic.height, tiled,
			    GPU_CANVAS_W, GPU_CANVAS_H);
		C3D_TexUpload(&dst->tex, tiled);
		free(tiled);
	}
	C3D_TexFlush(&dst->tex);
	dst->hasPic = 1;
	dst->sub.width = (u16)pic.width;
	dst->sub.height = (u16)pic.height;
	dst->sub.left = 0.0f;
	dst->sub.top = 1.0f;
	dst->sub.right = (float)pic.width / (float)GPU_CANVAS_W;
	dst->sub.bottom = 1.0f - (float)pic.height / (float)GPU_CANVAS_H;
	dst->w = pic.width;
	dst->h = pic.height;
	if (why)
		*why = 0;
	rc = 0;

done:
	img_free(&pic);
	return rc;
}

/* Fetch one page picture into a slot. Returns the slot, or -1. */
static const char *image_url(int k);

/* 1 when the page gave this picture a size, so the decoded size changes
 * nothing and the page needs no second read. */
static int img_size_declared(const char *url)
{
	int k;

	for (k = 0; k < gDoc.imgCount; k++) {
		const char *u = image_url(k);

		if (u && strcmp(u, url) == 0)
			return gDoc.imgs[k].declared;
	}
	return 1;
}

static int slot_load(const char *url)
{
	int i;
	int slot;

	i = slot_find(url);
	if (i >= 0)
		return i;

	/* take a free slot, or the one used longest ago; the texture of the
	 * slot stays where it is */
	slot = 0;
	for (i = 0; i < IMG_SLOTS; i++) {
		if (!gSlots[i].hasPic) {
			slot = i;
			break;
		}
		if (gSlots[i].used < gSlots[slot].used)
			slot = i;
	}
	gSlots[slot].hasPic = 0;
	gSlots[slot].w = 0;
	gSlots[slot].h = 0;
	if (!gSlots[slot].texUp)
		pool_make_room();
	if (pic_make(url, &gSlots[slot], NULL, 0, NULL) != 0) {
		gSlots[slot].url[0] = 0;
		return -1;
	}
	{
		int fresh = html_add_image_size(url, gSlots[slot].w,
						gSlots[slot].h);

		if (fresh && !img_size_declared(url))
			gImgSizeNew = 1;
	}
	snprintf(gSlots[slot].url, sizeof(gSlots[slot].url), "%s", url);
	gSlots[slot].used = ++gSlotUsed;
	return slot;
}

static const char *image_url(int k)
{
	if (k < 0 || k >= gDoc.imgCount)
		return NULL;
	if (gDoc.imgs[k].src[0])
		return gDoc.imgs[k].src;
	return NULL;
}

/* Load the pictures of the page, up to the number of slots. */
static void load_page_images(void)
{
	int k;
	int n = 0;

	for (k = 0; k < gDoc.imgCount && n < IMG_SLOTS; k++) {
		const char *url = image_url(k);

		if (!url || slot_find(url) >= 0)
			continue;
		set_status("Getting picture ...");
		draw_loading_screen();
		if (slot_load(url) >= 0)
			n++;
	}
	set_status(n > 0 ? "Pictures loaded." : "No new pictures on this page.");
}

/* Draw one picture on its line of the page. */
/* The space a picture takes on the page, from what the page declared. */
static void image_box(int k, float *w, float *h)
{
	*w = IMG_DRAW_W;
	*h = IMG_DRAW_H;
	if (k >= 0 && k < gDoc.imgCount) {
		*w = (float)(gDoc.imgs[k].boxW > 0 ? gDoc.imgs[k].boxW : (int)IMG_DRAW_W);
		*h = (float)(gDoc.imgs[k].boxH > 0 ? gDoc.imgs[k].boxH : (int)IMG_DRAW_H);
	}
}

/* Draw a loaded picture into a box, or a grey box while it is not loaded. */
/* 1 when the page tried this picture and it did not load. */
static int img_failed(const char *url)
{
	int i;

	if (!url || !url[0])
		return 0;
	for (i = 0; i < gImgFailCount; i++) {
		if (strcmp(gImgFail[i], url) == 0)
			return 1;
	}
	return 0;
}

static void draw_picture(int k, float x, float y, float w, float h, float z)
{
	const char *url = image_url(k);
	int si = url ? slot_find(url) : -1;

	if (si < 0) {
		C2D_DrawRectSolid(x, y, z, w, h, C_IMG);
		return;
	}
	gSlots[si].onScreen = 1;
	{
		C2D_Image im;
		float sw = (float)gSlots[si].w;
		float sh = (float)gSlots[si].h;
		float sc = 1.0f;

		if (sw > w)
			sc = w / sw;
		if (sh * sc > h)
			sc = h / sh;
		im.tex = &gSlots[si].tex;
		im.subtex = &gSlots[si].sub;
		C2D_DrawImageAt(im, x + (w - sw * sc) / 2.0f,
				y + (h - sh * sc) / 2.0f, z, NULL, sc, sc);
	}
}

/* 1 when a small picture sits on this line. */
static int line_has_flow(int idx)
{
	int j;

	for (j = 0; j < gDoc.imgCount; j++) {
		if (gDoc.imgs[j].flow && gDoc.imgs[j].line == idx)
			return 1;
	}
	return 0;
}

/* A small picture that sits in the text, with the line of words. */
static void draw_flow_images(int idx, float y)
{
	float h = line_h(idx);
	int j;

	for (j = 0; j < gDoc.imgCount; j++) {
		HtmlImage *im = &gDoc.imgs[j];

		if (!im->flow || im->line != idx)
			continue;
		draw_picture(j, TEXT_X + (float)im->x,
			     y + (h - (float)im->boxH) / 2.0f, (float)im->boxW,
			     (float)im->boxH, 0.45f);
	}
}

/* A picture on a line of its own: a box with its name, or the picture. */
static void draw_page_image(int k, float y)
{
	const char *url = image_url(k);
	float w, h;

	float ix = TEXT_X + 6.0f;

	image_box(k, &w, &h);
	if (k >= 0 && k < gDoc.imgCount && gDoc.imgs[k].line == 0)
		ix = TEXT_X + 6.0f;
	else if (k >= 0 && k < gDoc.imgCount && gDoc.imgs[k].x > 0)
		ix = TEXT_X + (float)gDoc.imgs[k].x;
	/* a small gap above and below, so the picture does not touch the text */
	draw_picture(k, ix, y + 2.0f, w, h > 8.0f ? h - 4.0f : h, 0.45f);
	if (w >= 120.0f && (!url || slot_find(url) < 0)) {
		const char *alt = (k >= 0 && k < gDoc.imgCount) ? gDoc.imgs[k].alt : "picture";
		char line[80];

		fit_text(line, sizeof(line), alt, w - 10.0f, SMALL_SCALE);
		draw_text(line, ix + 4.0f, y + h / 2.0f - 12.0f,
			  SMALL_SCALE, C_DIM);
		/* a picture in view loads by itself; only a failure needs a
		 * word here */
		if (img_failed(url))
			draw_text("Picture did not load", ix + 4.0f,
				  y + h / 2.0f + 2.0f, SMALL_SCALE, C_DIM);
	}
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

/* A page colour as a citro2d colour. */
static u32 css_color(unsigned int rgb)
{
	return C2D_Color32((uint8_t)((rgb >> 16) & 0xFF), (uint8_t)((rgb >> 8) & 0xFF),
			   (uint8_t)(rgb & 0xFF), 255);
}

/* Dark text on a light box, light text on a dark one. */
static u32 box_text_color(const HtmlBox *b)
{
	unsigned int r, g, bl;
	unsigned int l;

	if (b->hasFg)
		return css_color(b->fg);
	if (!b->bg)
		return C_TEXT;
	r = (b->bg >> 16) & 0xFF;
	g = (b->bg >> 8) & 0xFF;
	bl = b->bg & 0xFF;
	l = (r * 299 + g * 587 + bl * 114) / 1000;
	/* the page keeps its own colours, whatever theme is on */
	return l > 130 ? C2D_Color32(20, 20, 24, 255)
		       : C2D_Color32(235, 235, 235, 255);
}

/* The box of one line, or NULL. */
static const HtmlBox *line_box(int idx)
{
	int bi = (gDoc.lineBox && idx >= 0 && idx < gDoc.lineCount) ?
		 (int)gDoc.lineBox[idx] : 0;

	if (bi > 0 && bi <= gDoc.boxCount)
		return &gDoc.boxes[bi - 1];
	return NULL;
}

/* Where the text of one line starts: the left edge of its box, moved for
 * a centred or a right aligned line. */
static float line_text_x(int idx)
{
	float x = TEXT_X + ((gDoc.lineX && idx >= 0 && idx < gDoc.lineCount) ?
			    (float)gDoc.lineX[idx] : 0.0f);
	const HtmlBox *b = line_box(idx);

	if (b && b->align && gDoc.lines && gDoc.lines[idx]) {
		float cw = b->w - 2.0f * (float)b->bw - 2.0f * b->pad;
		float tw = text_width(gDoc.lines[idx], line_scale(idx));

		if (b->align == 1)
			x += (cw - tw) / 2.0f;
		else
			x += cw - tw;
	}
	return x;
}

/* The rectangles of the boxes that touch the screen. */
static void draw_boxes(float base)
{
	int i;

	for (i = 0; i < gDoc.boxCount; i++) {
		const HtmlBox *b = &gDoc.boxes[i];
		float x, y0, y1, w;

		if (b->startLine < 0 || b->endLine < b->startLine)
			continue;
		if (b->endLine < gScroll)
			continue;
		if (b->startLine > gScroll + VISIBLE_LINES + 6)
			break;
		/* the boxes on a page share the line grid; a small vertical
		 * padding keeps the text inside without covering the block above */
		{
			float vp = (float)(b->pad + b->bw);

			if (vp > 4.0f)
				vp = 4.0f;
			y0 = FIRST_Y + line_top(b->startLine) - base - vp;
			y1 = FIRST_Y + line_top(b->endLine + 1) - base + vp;
		}
		if (y1 < FIRST_Y || y0 > TEXT_BOTTOM)
			continue;
		x = TEXT_X + b->x;
		w = b->w;
		if (b->bg)
			C2D_DrawRectSolid(x, y0, 0.2f, w, y1 - y0, css_color(b->bg));
		if (b->border && b->bw) {
			u32 col = css_color(b->border);
			float t = (float)b->bw;

			C2D_DrawRectSolid(x, y0, 0.3f, w, t, col);
			C2D_DrawRectSolid(x, y1 - t, 0.3f, w, t, col);
			C2D_DrawRectSolid(x, y0, 0.3f, t, y1 - y0, col);
			C2D_DrawRectSolid(x + w - t, y0, 0.3f, t, y1 - y0, col);
		}
	}
}

static void draw_top(void)
{
	int idx;
	int i;
	float base = line_top(gScroll);
	char foot[160];

	C2D_TargetClear(gTop, C_BG);
	C2D_SceneBegin(gTop);

	/* every draw marks the pictures it shows again, so a texture that
	 * leaves the screen is the first to go when RAM runs low */
	for (i = 0; i < IMG_SLOTS; i++)
		gSlots[i].onScreen = 0;

	draw_boxes(base);

	/* Underline the links that the screen shows. The links are in page
	 * order, so two binary searches cut the list to a small window: a
	 * long page with 2000 links underlines only the few that can show. */
	if (gDoc.linkCount > 0) {
		int lo = 0;
		int hi = gDoc.linkCount;
		int first;
		int lastLine = gScroll + VISIBLE_LINES + 4;

		while (lo < hi) {
			int mid = (lo + hi) / 2;

			if (gDoc.links[mid].startLine < gScroll - 64)
				lo = mid + 1;
			else
				hi = mid;
		}
		/* a link around a big picture can start pages above the top
		 * and still end inside the screen */
		while (lo > 0 && gDoc.links[lo - 1].endLine >= gScroll)
			lo--;
		first = lo;
	for (i = first; i < gDoc.linkCount; i++) {
		HtmlLink *L = &gDoc.links[i];
		int k;

		if (L->startLine > lastLine)
			break;
		if (L->startLine < 0 || L->endLine < L->startLine)
			continue;
		for (k = L->startLine; k <= L->endLine; k++) {
			float x0;
			float x1;
			float y;
			float h;

			float delta;

			y = FIRST_Y + line_top(k) - base;
			h = line_h(k);
			if (y + h < FIRST_Y || y > TEXT_BOTTOM)
				continue;
			x0 = (k == L->startLine) ? (float)L->startX : 0.0f;
			x1 = (k == L->endLine) ? (float)L->endX : PAGE_TEXT_W;
			if (x1 < x0 + 3.0f)
				continue;
			/* a centred or an indented line moves its links with it */
			delta = line_text_x(k) - (TEXT_X + ((gDoc.lineX && k < gDoc.lineCount) ?
						 (float)gDoc.lineX[k] : 0.0f));
			if (i == gSel)
				C2D_DrawRectSolid(TEXT_X + x0 + delta, y, 0.4f, x1 - x0, h - 2.0f, C_SEL);
			else
				C2D_DrawRectSolid(TEXT_X + x0 + delta, y + h - 3.0f, 0.4f,
						  x1 - x0, 1.0f, C_LINK);
		}
	}
	}

	for (idx = gScroll; idx < gDoc.lineCount; idx++) {
		float y = FIRST_Y + line_top(idx) - base;
		int k;

		if (y > TEXT_BOTTOM - 10.0f)
			break;
		/* a line that ended above the screen needs no words; a picture
		 * line is still drawn, because its lower part may show */
		if (y + line_h(idx) < FIRST_Y - 4.0f &&
		    (!gDoc.lineImg || gDoc.lineImg[idx] < 0))
			continue;
		k = gDoc.lineImg ? gDoc.lineImg[idx] : -1;
		if (k >= 0) {
			draw_page_image(k, y);
			continue;
		}
		/* a heading is drawn twice, a little to the right, to look bold */
		{
			int st = gDoc.lineStyle ? gDoc.lineStyle[idx] : 0;
			int head = st & HTML_ST_HEADMASK;
			int bold = (st & HTML_ST_BOLD) != 0;
			const HtmlBox *bx = line_box(idx);
			u32 col;
			float ty = y;
			float tx;

			if (bx && (bx->hasFg || bx->bg))
				col = box_text_color(bx);
			else
				col = head ? C_HEAD : C_TEXT;
			tx = line_text_x(idx);

			/* on a line with a small picture the words sit in the middle */
			if (line_h(idx) > 15.5f && line_has_flow(idx))
				ty += (line_h(idx) - 15.0f) / 2.0f;

			draw_line_text(idx, gDoc.lines[idx], tx, ty,
				       line_scale(idx), col);
			if (head || bold)
				draw_line_text(idx, gDoc.lines[idx], tx + 0.7f,
					       ty, line_scale(idx), col);
		}
		draw_flow_images(idx, y);
	}

	/* footer: the title and the page percentage are parsed once and kept
	 * until one of them changes, so a still page parses no text here */
	C2D_DrawRectSolid(0.0f, 218.0f, 0.5f, TOP_W, 22.0f, C_BAR);
	{
		static C2D_TextBuf sFootBuf = NULL;
		static C2D_TextBuf sPctBuf = NULL;
		static C2D_Text sFootText;
		static C2D_Text sPctText;
		static char sFootSrc[512];
		static int sFootPct = -1;
		const char *src = gTitle[0] ? gTitle : gUrl;
		float total = gDoc.lineY ? gDoc.lineY[gDoc.lineCount] : 1.0f;
		float here = line_top(gScroll) + (TEXT_BOTTOM - FIRST_Y);
		int pct = total > 0.0f ? (int)(here * 100.0f / total) : 100;

		if (pct > 100)
			pct = 100;
		if (!sFootBuf)
			sFootBuf = C2D_TextBufNew(4096);
		if (!sPctBuf)
			sPctBuf = C2D_TextBufNew(512);
		if (sFootBuf && sPctBuf) {
			if (strcmp(sFootSrc, src) != 0) {
				snprintf(sFootSrc, sizeof(sFootSrc), "%s", src);
				C2D_TextBufClear(sFootBuf);
				fit_text(foot, sizeof(foot), src, 290.0f,
					 SMALL_SCALE);
				C2D_TextParse(&sFootText, sFootBuf, foot);
				C2D_TextOptimize(&sFootText);
			}
			if (sFootPct != pct) {
				char pos[16];

				sFootPct = pct;
				snprintf(pos, sizeof(pos), "%d%%", pct);
				C2D_TextBufClear(sPctBuf);
				C2D_TextParse(&sPctText, sPctBuf, pos);
				C2D_TextOptimize(&sPctText);
			}
			C2D_DrawText(&sFootText, C2D_WithColor, 6.0f, 224.0f, 0.5f,
				     SMALL_SCALE, SMALL_SCALE, C_TEXT);
			{
				float w = 0.0f;
				float h = 0.0f;

				C2D_TextGetDimensions(&sPctText, SMALL_SCALE,
						      SMALL_SCALE, &w, &h);
				C2D_DrawText(&sPctText, C2D_WithColor,
					     376.0f - w, 224.0f, 0.5f, SMALL_SCALE,
					     SMALL_SCALE, C_DIM);
			}
		} else {
			/* no room for the cache: draw the old way */
			char pos[16];

			fit_text(foot, sizeof(foot), src, 290.0f, SMALL_SCALE);
			draw_text(foot, 6.0f, 224.0f, SMALL_SCALE, C_TEXT);
			snprintf(pos, sizeof(pos), "%d%%", pct);
			draw_text(pos, 376.0f - text_width(pos, SMALL_SCALE),
				  224.0f, SMALL_SCALE, C_DIM);
		}
	}
}

/* The section whose heading is the last one above the top line. */
static int current_section(void)
{
	int i, best = -1;

	for (i = 0; i < gDoc.headCount; i++) {
		if (gDoc.heads[i].line >= 0 && gDoc.heads[i].line <= gScroll)
			best = i;
	}
	return best;
}

static void outline_open(void)
{
	int cur;

	if (gDoc.headCount == 0) {
		set_status("This page has no headings.");
		return;
	}
	cur = current_section();
	if (cur < 0)
		cur = 0;
	gOutlinePick = cur;
	/* the pick sits in the middle of the six rows */
	gOutlineTop = cur - 2;
	if (gOutlineTop > gDoc.headCount - OUTLINE_ROWS)
		gOutlineTop = gDoc.headCount - OUTLINE_ROWS;
	if (gOutlineTop < 0)
		gOutlineTop = 0;
	gOutline = 1;
}

/* The list of headings on the bottom screen, six rows at a time. */
static void draw_outline(void)
{
	char tmp[128];
	int cur = current_section();
	int i;

	snprintf(tmp, sizeof(tmp), "Sections %d-%d of %d  L/R page",
		 gOutlineTop + 1,
		 gOutlineTop + OUTLINE_ROWS > gDoc.headCount ? gDoc.headCount
							     : gOutlineTop + OUTLINE_ROWS,
		 gDoc.headCount);
	fit_text(tmp, sizeof(tmp), tmp, 306.0f, SMALL_SCALE);
	draw_text(tmp, 6.0f, 48.0f, SMALL_SCALE, C_DIM);

	for (i = 0; i < OUTLINE_ROWS; i++) {
		int idx = gOutlineTop + i;
		float y = (float)(62 + i * 28);
		const char *label;
		char line[96];
		int lv;

		if (idx >= gDoc.headCount)
			break;
		lv = gDoc.heads[idx].level;
		label = gDoc.heads[idx].text;
		snprintf(line, sizeof(line), "%*s%s", (lv - 1) * 2, "", label);
		C2D_DrawRectSolid(4.0f, y, 0.1f, 312.0f, 25.0f,
				  idx == gOutlinePick ? C_SEL : C_BTN);
		fit_text(tmp, sizeof(tmp), line, 300.0f, SMALL_SCALE);
		draw_text(tmp, 10.0f, y + 7.0f, SMALL_SCALE,
			  idx == 0 && cur < 0 ? C_HEAD : C_TEXT);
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

	if (gOutline) {
		draw_outline();
		return;
	}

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
		const char *label = b->label;
		int enabled = 1;
		float tw;

		/* the YouTube tabs take the first row */
		if (gYtMode && b->y == 64)
			continue;

		/* the reader button says when reader mode is on */
		if (b->action == ACT_READER && gReader)
			label = "READER ON";
		if (b->action == ACT_CLOUD && gCloudShown)
			label = "CLOUD ON";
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
		case ACT_CLOUD:
		case ACT_LITE:
			enabled = gUrl[0] != 0 &&
				  (strncmp(gUrl, "http://", 7) == 0 ||
				   strncmp(gUrl, "https://", 8) == 0);
			break;
		default:
			break;
		}

		/* a finger on the button shows at once; the action runs on lift */
		if (i == gTouchBtn && !gTouchDrag)
			C2D_DrawRectSolid((float)b->x, (float)b->y, 0.1f,
					  (float)b->w, (float)b->h, C_SEL);
		else
			C2D_DrawRectSolid((float)b->x, (float)b->y, 0.1f,
					  (float)b->w, (float)b->h,
					  enabled ? C_BTN : C_BTN_OFF);
		tw = ui_text_width(label, SMALL_SCALE);
		draw_ui_text(label, (float)b->x + ((float)b->w - tw) / 2.0f,
			     (float)b->y + 7.0f, SMALL_SCALE,
			     enabled ? C_TEXT : C_DIM);
	}

	if (gYtMode) {
		static const char *names[5] = { "BACK", "HOME", "SEARCH", "SUBS", "HIST" };
		int t;

		for (t = 0; t < 5; t++) {
			float tx = 6.0f + t * 60.0f;
			float twd = (t == 4) ? 68.0f : 60.0f;
			float lw;

			C2D_DrawRectSolid(tx, 64.0f, 0.1f, twd - 2.0f, 26.0f,
					  (t == gTouchTab && !gTouchDrag) ? C_SEL : C_BTN);
			lw = ui_text_width(names[t], SMALL_SCALE);
			draw_ui_text(names[t], tx + (twd - 2.0f - lw) / 2.0f,
				     71.0f, SMALL_SCALE, C_TEXT);
		}
	}

	snprintf(tmp, sizeof(tmp), "Line %d of %d  Links %d%s%s",
		 gDoc.lineCount ? gScroll + 1 : 0, gDoc.lineCount, gDoc.linkCount,
		 gDoc.hasForm ? "  Search box" : "",
		 gDoc.blockedCount > 0 ? "  Blocked" : "");
	fit_text(tmp, sizeof(tmp), tmp, 292.0f, SMALL_SCALE);
	/* below the address, so a long address stays readable */
	draw_text(tmp, 314.0f - text_width(tmp, SMALL_SCALE), 31.0f, SMALL_SCALE,
		  C_DIM);
}

/* A cheap signature of everything the two screens show. When it does not
 * change and no key is touched, the frame loop sleeps instead of drawing
 * the same picture again: an idle page costs no frame work. */
static unsigned long long screen_sig(void)
{
	unsigned long long h = 1469598103934665603ULL;
	const char *s;
	int i;

	for (s = gUrl; *s; s++)
		h = (h ^ (unsigned char)*s) * 1099511628211ULL;
	for (s = gStatus; *s; s++)
		h = (h ^ (unsigned char)*s) * 1099511628211ULL;
#define MIX(v) (h = (h ^ (unsigned long long)(v)) * 1099511628211ULL)
	MIX(gScroll);
	MIX(gSel);
	MIX(gOutline);
	MIX(gReader);
	MIX(gCloudShown);
	MIX(gYtMode);
	MIX(gTheme);
	MIX(gDoc.lineCount);
	MIX(gDoc.linkCount);
	MIX(gDoc.headCount);
	MIX(gDoc.imgCount);
	MIX(gTouchBtn);
	MIX(gTouchDrag);
	MIX((unsigned long long)(uintptr_t)gDoc.lines);
	MIX(gTouchTab);
	MIX(gTouchRow);
	MIX(gTouchAddr);
	MIX(gImgFailCount);
	for (i = 0; i < IMG_SLOTS; i++) {
		MIX(gSlots[i].hasPic);
		MIX(gSlots[i].texUp);
		MIX(gSlots[i].w);
		MIX(gSlots[i].h);
	}
#undef MIX
	return h;
}

static void draw_frame(void)
{
	u64 t0;

	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	C2D_TextBufClear(gFrameBuf);
	/* the system tick is much finer than a millisecond: the draw time of
	 * a frame reads in 1/10 ms */
	t0 = svcGetSystemTick();
	draw_top();
	draw_bottom();
	{
		u64 dt = svcGetSystemTick() - t0;

		if (dt < (u64)SYSCLOCK_ARM11 / 2) {
			gDrawMs10 = (int)(dt * 10000ULL / (u64)SYSCLOCK_ARM11);
			gDrawAvg10 = gDrawAvg10 > 0 ?
				(gDrawAvg10 * 9 + gDrawMs10) / 10 : gDrawMs10;
			if (gPagePath[0]) {
				gPageDrawSum += (unsigned long long)gDrawMs10;
				gPageDrawFrames++;
				if (gDrawMs10 > gPageDrawMax)
					gPageDrawMax = gDrawMs10;
			}
		}
	}
	C3D_FrameEnd(0);
	/* the heap peak between frames, sampled eight times a second */
	{
		static int tick;

		if ((++tick & 7) == 0)
			heap_note();
	}
}

/* ------------------------------------------------------------------ */
/* navigation                                                          */
/* ------------------------------------------------------------------ */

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

static void show_bookmarks(void)
{
	static const char head[] =
		"<title>Bookmarks</title><h3>Bookmarks</h3><ul>";
	char html[4608];
	size_t o;
	int n;

	o = (size_t)snprintf(html, sizeof(html), "%s", head);
	n = marks_list(MARKS_PATH, html + o, sizeof(html) - o, 40);
	o = strlen(html);
	if (n == 0) {
		o += (size_t)snprintf(html + o, sizeof(html) - o,
				      "<p>No bookmarks yet. Open a page and touch BOOK.</p>");
	} else {
		o += (size_t)snprintf(html + o, sizeof(html) - o,
				      "</ul><p>%d bookmark%s</p>"
				      "<p><a href=\"about:bookmarks-clear\">Clear bookmarks</a></p>",
				      n, n == 1 ? "" : "s");
	}
	set_page_from_html(html, "about:bookmarks", "Bookmarks", "Bookmarks.");
}

/* The visits wait in RAM and go to the card in one write after a quiet
 * moment, so a page that is left at once costs no card write. */
static void hist_tick(void)
{
	if (!hist_pending())
		return;
	if (!gHistWriteAt)
		gHistWriteAt = osGetTime();
	else if (osGetTime() - gHistWriteAt < 3000)
		return;
	if (hist_flush(HIST_PATH) >= 0)
		gHistWriteAt = 0;
	else
		gHistWriteAt = osGetTime(); /* a full card: try again in 3 s */
}

static void show_history(void)
{
	static const char head[] =
		"<title>History</title><h3>History</h3><ul>";
	char html[4608];
	size_t o;
	int n;

	/* the visits that wait in RAM go first, so the page is current */
	hist_flush(HIST_PATH);
	gHistWriteAt = 0;
	o = (size_t)snprintf(html, sizeof(html), "%s", head);
	n = hist_list(HIST_PATH, html + o, sizeof(html) - o, 60);
	o = strlen(html);
	if (n == 0) {
		o += (size_t)snprintf(html + o, sizeof(html) - o,
				      "<p>No visits yet. Open a page first.</p>");
	} else {
		o += (size_t)snprintf(html + o, sizeof(html) - o,
				      "</ul><p>%d visit%s, newest first</p>"
				      "<p><a href=\"about:history-clear\">Clear history</a></p>",
				      n, n == 1 ? "" : "s");
	}
	set_page_from_html(html, "about:history", "History", "History.");
}

/* Add one part to a page buffer and keep the count in range. */
static void addf(char *buf, size_t cap, size_t *o, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (*o >= cap - 1)
		return;
	va_start(ap, fmt);
	n = vsnprintf(buf + *o, cap - *o, fmt, ap);
	va_end(ap);
	if (n > 0)
		*o += (size_t)n;
	if (*o > cap - 1)
		*o = cap - 1;
}

/* Copy a name or an address into a page, with the page marks made safe. */
static void esc_html(const char *in, char *out, size_t outSize)
{
	size_t o = 0;

	if (!in || !out || outSize == 0)
		return;
	for (; *in && o + 7 < outSize; in++) {
		if (*in == '&')
			o += (size_t)snprintf(out + o, outSize - o, "&amp;");
		else if (*in == '<')
			o += (size_t)snprintf(out + o, outSize - o, "&lt;");
		else if (*in == '>')
			o += (size_t)snprintf(out + o, outSize - o, "&gt;");
		else if (*in == '"')
			o += (size_t)snprintf(out + o, outSize - o, "&quot;");
		else
			out[o++] = *in;
	}
	out[o] = 0;
}

/* The custom start page must be a web address: about:start would open
 * itself again and again. */
static int home_is_web(void)
{
	return strncmp(gHomeUrl, "http://", 7) == 0 ||
	       strncmp(gHomeUrl, "https://", 8) == 0;
}

/* The custom cloud reader is a base address: the browser adds ?url= to
 * it, so it must not hold a query of its own. */
static int cloud_is_web(void)
{
	if (strncmp(gCloudBase, "http://", 7) != 0 &&
	    strncmp(gCloudBase, "https://", 8) != 0)
		return 0;
	return strchr(gCloudBase, '?') == NULL;
}

/* 1 when the name ends with the given extension, in any case. */
static int name_ends_with(const char *name, const char *ext)
{
	size_t n = strlen(name);
	size_t m = strlen(ext);
	size_t i;

	if (n <= m)
		return 0;
	for (i = 0; i < m; i++) {
		if (tolower((unsigned char)name[n - m + i]) !=
		    tolower((unsigned char)ext[i]))
			return 0;
	}
	return 1;
}

/* The settings page: start page, search engine, theme, and the quick
 * clear buttons for cookies and the cache. */
static void show_settings(void)
{
	static char html[8192];
	size_t o = 0;
	char home[640];
	char cloudNow[300];
	char readersNow[560];
	int i;

	if (gUrl[0] && strncmp(gUrl, "about:settings", 14) != 0)
		snprintf(gSettingsBack, sizeof(gSettingsBack), "%s", gUrl);
	yt_apis_load();

	esc_html(gHomeUrl[0] ? gHomeUrl : "the built in start page", home,
		 sizeof(home));
	esc_html(gCloudBase[0] ? gCloudBase : "none (the prefix readers only)",
		 cloudNow, sizeof(cloudNow));
	esc_html(gReaders[0] ? gReaders :
		 "r.jina.ai, then r.smry.ai (built in)",
		 readersNow, sizeof(readersNow));
	addf(html, sizeof(html), &o,
	     "<title>Settings</title><h3>Settings</h3>"
	     "<div style=\"border: 1px solid #4a5a7a; padding: 6px\">"
	     "<p>Start page: <b>%s</b></p>"
	     "<p>Search: <b>%s</b></p>"
	     "<p>Theme: <b>%s</b></p></div>"
	     "<h3>Start page</h3>"
	     "<p><a href=\"about:settings-home\">Use the last page as the "
	     "start page</a></p>"
	     "<p><a href=\"about:settings-home-clear\">Use the built in "
	     "start page</a></p>"
	     "<p><a href=\"about:settings-home-68k\">Use 68k.news as the "
	     "start page</a></p>"
	     "<h3>Search engine</h3><p>",
	     home, SEARCH_NAME[gSearchEngine], theme_name(gTheme));
	for (i = 0; i < 4; i++)
		addf(html, sizeof(html), &o,
		     "<a href=\"about:settings-search?n=%d\">%s</a>%s%s", i,
		     SEARCH_NAME[i], i == gSearchEngine ? " (now)" : "",
		     i < 3 ? " | " : "");
	addf(html, sizeof(html), &o,
	     "</p><h3>Theme</h3>"
	     "<p><a href=\"about:settings-theme\">Change theme</a> (now "
	     "%s)</p>"
	     "<h3>Cloud reader</h3>"
	     "<p>Your own reader: <b>%s</b></p>"
	     "<p>Prefix readers: <b>%s</b></p>"
	     "<p><a href=\"about:settings-cloud-clear\">Clear your own "
	     "reader</a></p>"
	     "<p>A reader answers with clean text. The readers are tried in "
	     "order: a busy one (429), a broken one, a slow one or one that "
	     "blocks the page hands the page to the next. Set <b>cloud=</b> "
	     "(your own proxy, asked with <b>?url=</b>, answers HTML) and "
	     "<b>readers=</b> (a comma list of prefix readers) in the "
	     "settings file.</p>"
	     "<p>Pictures in reader text: <b>%s</b>. "
	     "<a href=\"about:settings-mdimg\">Turn them %s</a>. Without "
	     "them the text page has fewer items and keeps more RAM.</p>"
	     "<h3>Clear</h3>"
	     "<p><a href=\"about:cookies-clear\">Clear cookies</a> | "
	     "<a href=\"about:cache-clear\">Clear the cache</a></p>"
	     "<p>The cache holds %d page%s and pictures, about %lu KiB on "
	     "the card. It makes Back and a second visit fast.</p>"
	     "<p>Cookies log you in to a site. Saved pages and downloaded "
	     "pictures stay.</p>"
	     "<h3>Files</h3>"
	     "<p><a href=\"about:saved\">Saved pages</a> | "
	     "<a href=\"about:downloads\">Downloads and media</a></p>"
	     "<h3>The settings file</h3>"
	     "<p>You can also edit <b>sdmc:/3ds/browser3ds/settings.txt</b>:"
	     "</p><pre>home=https://example.com/\nsearch=0\ntheme=0\nlite=1\nytq=1\n"
	     "autoimg=1\ncloud=\nreaders=\nmdimg=0</pre>"
	     "<p>search: 0 DuckDuckGo, 1 Bing, 2 Google, 3 FrogFind.\n"
	     "theme: 0 dark, 1 light, 2 amber.\n"
	     "lite: 1 on, 0 off.\nytq: 0 480p, 1 360p, 2 240p.\n"
	     "autoimg: 1 on, 0 off.\n"
	     "readers: a comma list of prefix readers; empty means "
	     "r.jina.ai, then r.smry.ai.\n"
	     "mdimg: 1 keeps the pictures of reader text, 0 drops them.</p>",
	     theme_name(gTheme), cloudNow, readersNow,
	     gMdImg ? "on" : "off", gMdImg ? "off" : "on",
	     cache_count(),
	     cache_count() == 1 ? "" : "s",
	     (unsigned long)(cache_bytes() / 1024u));
	addf(html, sizeof(html), &o,
	     "<h3>Lite sites</h3>"
	     "<p>Now: <b>%s</b></p>"
	     "<p><a href=\"about:settings-lite\">Turn lite sites %s</a></p>"
	     "<p>Lite sites open the light version of a heavy site: "
	     "reddit.com goes to old.reddit.com, cnn.com to lite.cnn.com, "
	     "npr.org to text.npr.org, facebook.com to mbasic.facebook.com. "
	     "The LITE button opens the other version of the open page.</p>",
	     gLite ? "on" : "off", gLite ? "off" : "on");
	addf(html, sizeof(html), &o,
	     "<h3>Pictures</h3>"
	     "<p>Automatic pictures: <b>%s</b>. <a "
	     "href=\"about:settings-autoimg\">Turn them %s</a></p>"
	     "<p>A picture in view then loads with no touch, two at a time. "
	     "IMAGES always loads the pictures of the page.</p>",
	     gAutoImg ? "on" : "off",
	     gAutoImg ? "off" : "on");
	addf(html, sizeof(html), &o,
	     "<h3>Diagnostics</h3>"
	     "<p>Request log: <b>%s</b>. <a "
	     "href=\"about:settings-debug\">Turn it %s</a></p>"
	     "<p>When on, every request adds a line to "
	     "<b>sdmc:/3ds/browser3ds/net.log</b>: address, status, size, "
	     "time and error. Leave it off for normal use; a log line costs "
	     "a card write.</p>",
	     gDebugLog ? "on" : "off", gDebugLog ? "off" : "on");
	addf(html, sizeof(html), &o,
	     "<h3>This build</h3>"
	     "<p><a href=\"about:memory\">Memory and speed</a> and "
	     "<a href=\"about:downloads\">Downloads and media</a></p>");
	addf(html, sizeof(html), &o,
	     "<h3>YouTube</h3>"
	     "<p>Quality: <b>%s</b>. "
	     "<a href=\"about:settings-ytq?n=0\">480p</a> | "
	     "<a href=\"about:settings-ytq?n=1\">360p</a> | "
	     "<a href=\"about:settings-ytq?n=2\">240p</a></p>"
	     "<p>API servers: %d, %s.</p>"
	     "<p>The file <b>sdmc:/3ds/browser3ds/ytapi.txt</b> holds one "
	     "server on each line:<pre>piped https://server.example\ninvidious https://server.example</pre>"
	     "The browser tries them in order. <a href=\"about:settings-ytapi-clear\">"
	     "Use the built in servers</a></p>",
	     gYtQuality == 0 ? "480p" : (gYtQuality == 2 ? "240p" : "360p"),
	     gYtApiN, gYtCustomApis ? "from ytapi.txt" : "built in");
	set_page_from_html(html, "about:settings", "Settings", "Settings.");
}

static void show_saved(void)
{
	static const char head[] =
		"<title>Saved pages</title><h3>Saved pages</h3><ul>";
	char html[4608];
	size_t o;
	int n;

	o = (size_t)snprintf(html, sizeof(html), "%s", head);
	n = saved_list(SAVED_PATH, SAVED_DIR, html + o, sizeof(html) - o, 40);
	o = strlen(html);
	if (n == 0) {
		o += (size_t)snprintf(html + o, sizeof(html) - o,
				      "<p>No saved pages yet. Open a page and touch SAVE.</p>");
	} else {
		o += (size_t)snprintf(html + o, sizeof(html) - o,
				      "</ul><p>%d saved page%s, read with no network</p>"
				      "<p><a href=\"about:saved-clear\">Clear saved pages</a></p>",
				      n, n == 1 ? "" : "s");
	}
	set_page_from_html(html, "about:saved", "Saved pages", "Saved pages.");
}

/* Keep an offline copy of the open page. */
static void do_save(void)
{
	const char *t;
	int r;

	if (!marks_is_web(gUrl) || !gPagePath[0]) {
		set_status("Nothing to save.");
		return;
	}
	t = gTitle[0] ? gTitle : gUrl;
	r = saved_save(SAVED_PATH, SAVED_DIR, t, gUrl, gPagePath);
	if (r == 1)
		set_status("Saved page.");
	else if (r == 2)
		set_status("Updated saved copy.");
	else if (r == -2)
		set_status("Saved pages are full.");
	else if (r == -3)
		set_status("Page is too big to keep.");
	else
		set_status("Not saved.");
}

/* ------------------------------------------------------------------ */
/* YouTube and pictures                                                */
/* ------------------------------------------------------------------ */

static int ask_words(const char *hint, const char *initial,
		     const char *okLabel, char *out, size_t outSize);
static void go_history(int delta);

/* A download in progress. It runs inside the network callback, so it only
 * redraws a few times a second. */
static void draw_progress(size_t now, size_t total, void *ud)
{
	static u64 last = 0;
	char line[96];
	float frac = total ? (float)now / (float)total : 0.0f;
	u64 t = osGetTime();

	(void)ud;
	if (t - last < 200)
		return;
	last = t;

	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	C2D_TextBufClear(gFrameBuf);
	C2D_TargetClear(gTop, C_BG);
	C2D_SceneBegin(gTop);
	draw_text("Downloading ...", 16.0f, 88.0f, 0.8f, C_TEXT);
	if (total > 0)
		snprintf(line, sizeof(line), "%lu of %lu KB",
			 (unsigned long)(now / 1024), (unsigned long)(total / 1024));
	else
		snprintf(line, sizeof(line), "%lu KB", (unsigned long)(now / 1024));
	draw_text(line, 16.0f, 118.0f, 0.55f, C_DIM);
	C2D_DrawRectSolid(16.0f, 150.0f, 0.5f, 368.0f, 10.0f, C_BAR);
	if (frac > 1.0f)
		frac = 1.0f;
	C2D_DrawRectSolid(16.0f, 150.0f, 0.6f, 368.0f * frac, 10.0f, C_SEL);

	C2D_TargetClear(gBot, C_BG2);
	C2D_SceneBegin(gBot);
	draw_text("Press B to stop", 8.0f, 16.0f, URL_SCALE, C_DIM);
	C3D_FrameEnd(0);
}

static int yt_quality_height(void)
{
	return gYtQuality == 0 ? 480 : (gYtQuality == 2 ? 240 : 360);
}

/* The API servers: the lines in ytapi.txt, else the built in ones. */
static void yt_apis_load(void)
{
	FILE *f;
	char line[300];
	int n = 0;

	gYtApiN = 0;
	gYtCustomApis = 0;
	f = fopen(YT_API_PATH, "r");
	if (f) {
		while (n < 8 && fgets(line, sizeof(line), f)) {
			char *nl = strchr(line, '\n');
			char *base;
			char *end;
			int inv;

			if (nl)
				*nl = 0;
			if (line[0] == '#' || line[0] == 0 || line[0] == '\r')
				continue;
			if (strncmp(line, "piped ", 6) == 0) {
				base = line + 6;
				inv = 0;
			} else if (strncmp(line, "invidious ", 10) == 0) {
				base = line + 10;
				inv = 1;
			} else {
				continue;
			}
			while (*base == ' ' || *base == '\t')
				base++;
			if (strncmp(base, "https://", 8) != 0 &&
			    strncmp(base, "http://", 7) != 0)
				continue;
			snprintf(gYtApiBase[n], sizeof(gYtApiBase[n]), "%.*s",
				 (int)(sizeof(gYtApiBase[n]) - 1), base);
			end = gYtApiBase[n] + strlen(gYtApiBase[n]);
			while (end > gYtApiBase[n] &&
			       (end[-1] == '/' || end[-1] == '\r' || end[-1] == ' '))
				*--end = 0;
			gYtApis[n].base = gYtApiBase[n];
			gYtApis[n].invidious = inv;
			n++;
		}
		fclose(f);
	}
	if (n > 0) {
		gYtApiN = n;
		gYtCustomApis = 1;
		return;
	}
	for (n = 0; n < yt_api_count && n < 8; n++)
		gYtApis[n] = yt_apis[n];
	gYtApiN = n;
}

static void yt_list_load(const char *path, YtSaved *list, int *count)
{
	FILE *f = fopen(path, "r");
	char line[YT_TITLE_MAX + YT_NAME_MAX + 64];

	*count = 0;
	if (!f)
		return;
	while (*count < YT_LIST_MAX && fgets(line, sizeof(line), f)) {
		char *nl = strchr(line, '\n');
		char *p1;
		char *p2;

		if (nl)
			*nl = 0;
		if (!line[0])
			continue;
		p1 = strchr(line, '\t');
		if (!p1)
			continue;
		*p1++ = 0;
		p2 = strchr(p1, '\t');
		if (p2)
			*p2++ = 0;
		else
			p2 = p1 + strlen(p1);
		snprintf(list[*count].id, sizeof(list[0].id), "%.*s",
			 (int)(sizeof(list[0].id) - 1), line);
		snprintf(list[*count].title, sizeof(list[0].title), "%s", p1);
		snprintf(list[*count].author, sizeof(list[0].author), "%s", p2);
		(*count)++;
	}
	fclose(f);
}

static void yt_list_save(const char *path, const YtSaved *list, int count)
{
	char tmp[176];
	FILE *f;
	int i;
	int ok = 1;

	/* temp file first: a card that fills up leaves the old list in place */
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	f = fopen(tmp, "w");
	if (!f)
		return;
	for (i = 0; i < count; i++) {
		char title[YT_TITLE_MAX];
		char author[YT_NAME_MAX];
		int j;

		snprintf(title, sizeof(title), "%s", list[i].title);
		snprintf(author, sizeof(author), "%s", list[i].author);
		for (j = 0; title[j]; j++)
			if (title[j] == '\t' || title[j] == '\n')
				title[j] = ' ';
		for (j = 0; author[j]; j++)
			if (author[j] == '\t' || author[j] == '\n')
				author[j] = ' ';
		if (fprintf(f, "%s\t%s\t%s\n", list[i].id, title, author) < 0)
			ok = 0;
	}
	if (fclose(f) != 0)
		ok = 0;
	if (!ok) {
		remove(tmp);
		return;
	}
	remove(path);
	if (rename(tmp, path) != 0)
		remove(tmp);
}

/* Put one entry at the front, at most once. */
static void yt_list_push(YtSaved *list, int *count, const char *id,
			 const char *title, const char *author)
{
	int i;

	if (!id || !id[0])
		return;
	for (i = 0; i < *count; i++) {
		if (strcmp(list[i].id, id) == 0) {
			memmove(&list[i], &list[i + 1],
				sizeof(YtSaved) * (size_t)(*count - i - 1));
			(*count)--;
			break;
		}
	}
	if (*count < YT_LIST_MAX)
		(*count)++;
	memmove(&list[1], &list[0], sizeof(YtSaved) * (size_t)(*count - 1));
	snprintf(list[0].id, sizeof(list[0].id), "%s", id);
	snprintf(list[0].title, sizeof(list[0].title), "%s", title ? title : "");
	snprintf(list[0].author, sizeof(list[0].author), "%s", author ? author : "");
}

/* The value of a query parameter in an about: address, %XX decoded. */
static int about_arg(const char *url, const char *name, char *out, size_t outSize)
{
	const char *q;
	size_t want = strlen(name);
	size_t o = 0;

	if (!url || !name || !out || outSize < 2)
		return 0;
	q = strchr(url, '?');
	if (!q)
		return 0;
	while (*q) {
		const char *end;

		q++;
		end = q;
		while (*end && *end != '&' && *end != '#')
			end++;
		if ((size_t)(end - q) > want && q[want] == '=' &&
		    strncmp(q, name, want) == 0) {
			const char *v = q + want + 1;

			while (v < end && o + 1 < outSize) {
				if (*v == '%' && end - v > 2 &&
				    isxdigit((unsigned char)v[1]) &&
				    isxdigit((unsigned char)v[2])) {
					char hex[3];

					hex[0] = v[1];
					hex[1] = v[2];
					hex[2] = 0;
					out[o++] = (char)strtol(hex, NULL, 16);
					v += 3;
				} else {
					out[o++] = *v++;
				}
			}
			out[o] = 0;
			return 1;
		}
		if (!*end)
			break;
		q = end;
	}
	return 0;
}

static void show_yt_subs(void)
{
	static char page[16384];
	size_t o = 0;
	int i;

	addf(page, sizeof(page), &o, "<title>Subscriptions</title>"
	     "<h3>Subscriptions</h3>");
	if (gYtSubsN == 0) {
		addf(page, sizeof(page), &o, "<p>No subscriptions yet. Open a "
		     "video, then touch Subscribe.</p>");
	} else {
		addf(page, sizeof(page), &o, "<ul>");
		for (i = 0; i < gYtSubsN; i++) {
			char name[400];
			char enc[400];

			esc_html(gYtSubs[i].author[0] ? gYtSubs[i].author
						     : gYtSubs[i].id, name, sizeof(name));
			url_encode_component(gYtSubs[i].author, enc, sizeof(enc));
			addf(page, sizeof(page), &o,
			     "<li><a href=\"about:yt-channel?id=%s&n=%s\">%s</a></li>",
			     gYtSubs[i].id, enc, name);
		}
		addf(page, sizeof(page), &o, "</ul>");
	}
	addf(page, sizeof(page), &o, "<p><a href=\"about:yt-subs-clear\">"
	     "Clear subscriptions</a> &middot; <a href=\"about:youtube\">"
	     "YouTube home</a> &middot; <a href=\"about:ytsearch\">Search "
	     "YouTube</a></p>");
	snprintf(gUrl, sizeof(gUrl), "%s", "about:yt-subs");
	gYtMode = 1;
	set_page_from_html(page, "about:youtube", "Subscriptions", "Subscriptions.");
}

static void show_yt_history(void)
{
	static char page[16384];
	size_t o = 0;
	int i;

	addf(page, sizeof(page), &o, "<title>YouTube history</title>"
	     "<h3>YouTube history</h3>");
	if (gYtHistN == 0) {
		addf(page, sizeof(page), &o, "<p>No videos yet. Open a video "
		     "and it lands here.</p>");
	} else {
		addf(page, sizeof(page), &o, "<ul>");
		for (i = 0; i < gYtHistN; i++) {
			char title[400];
			char author[200];

			esc_html(gYtHist[i].title, title, sizeof(title));
			esc_html(gYtHist[i].author, author, sizeof(author));
			addf(page, sizeof(page), &o,
			     "<li><a href=\"https://www.youtube.com/watch?v=%s\">%s</a>",
			     gYtHist[i].id, title);
			if (author[0])
				addf(page, sizeof(page), &o, " (%s)", author);
			addf(page, sizeof(page), &o, "</li>");
		}
		addf(page, sizeof(page), &o, "</ul>");
	}
	addf(page, sizeof(page), &o, "<p><a href=\"about:yt-hist-clear\">Clear "
	     "history</a> &middot; <a href=\"about:youtube\">YouTube home</a>"
	     " &middot; <a href=\"about:yt-subs\">Subscriptions</a></p>");
	snprintf(gUrl, sizeof(gUrl), "%s", "about:yt-history");
	gYtMode = 1;
	set_page_from_html(page, "about:youtube", "YouTube history", "History.");
}

static void show_yt_channel(const char *id, const char *name)
{
	char apiUrl[800];
	char enc[400];
	static char page[16384];
	int tried;
	int n = 0;

	if (!id || !id[0]) {
		set_status("No channel.");
		return;
	}
	/* a channel opened again comes from RAM while it is fresh */
	if (gChanValid && strcmp(gChanId, id) == 0 &&
	    osGetTime() - gChanAt <= YT_CACHE_MS) {
		url_encode_component(name ? name : "", enc, sizeof(enc));
		snprintf(gUrl, sizeof(gUrl), "about:yt-channel?id=%s&n=%s",
			 id, enc);
		gYtMode = 1;
		set_page_from_html(gChanPage, "about:youtube", gChanTitle,
				   "Channel videos (from cache).");
		return;
	}
	set_status("Loading channel ...");
	draw_loading_screen();
	for (tried = 0; tried < gYtApiN && n == 0; tried++) {
		yt_api_channel_url(&gYtApis[tried], id, apiUrl, sizeof(apiUrl));
		if (api_get(apiUrl, gApiJson, sizeof(gApiJson), 25) <= 0) {
			gApiJson[0] = 0;
			continue;
		}
		n = yt_channel_items(gApiJson, gItems, 20);
		if (n == 0)
			gApiJson[0] = 0;
	}
	url_encode_component(name ? name : "", enc, sizeof(enc));
	snprintf(gUrl, sizeof(gUrl), "about:yt-channel?id=%s&n=%s", id, enc);
	if (yt_channel_page(id, name, n > 0 ? gApiJson : NULL, page, sizeof(page)) == 0)
		snprintf(page, sizeof(page), "<h3>Channel</h3><p>The page is too big.</p>");
	gYtMode = 1;
	set_page_from_html(page, "about:youtube",
			   name && name[0] ? name : "YouTube channel",
			   n > 0 ? "Channel videos." : "No videos.");
	snprintf(gChanId, sizeof(gChanId), "%.*s", (int)sizeof(gChanId) - 1, id);
	snprintf(gChanTitle, sizeof(gChanTitle), "%s",
		 name && name[0] ? name : "YouTube channel");
	snprintf(gChanPage, sizeof(gChanPage), "%s", page);
	gChanAt = osGetTime();
	gChanValid = 1;
	yt_raw_clear();
}

static void show_youtube_home(void)
{
	char page[2048];

	if (yt_home_page(page, sizeof(page)) == 0)
		snprintf(page, sizeof(page), "<h3>YouTube</h3>");
	snprintf(gUrl, sizeof(gUrl), "%s", "about:youtube");
	gYtMode = 1;
	set_page_from_html(page, "about:youtube", "YouTube", "YouTube.");
}

/* Keep a built video page, so the next visit is instant. The slot used
 * longest ago goes first when both are full. */
static void yt_cache_put(const char *id, const char *title, const char *author,
			 const char *page, int count, const char *audio)
{
	YtCached *slot = &gYtCache[0];
	int i;

	for (i = 0; i < YT_CACHE_N; i++) {
		if (gYtCache[i].valid && strcmp(gYtCache[i].id, id) == 0) {
			slot = &gYtCache[i];
			break;
		}
		if (!gYtCache[i].valid || gYtCache[i].used < slot->used)
			slot = &gYtCache[i];
	}
	memset(slot, 0, sizeof(*slot));
	snprintf(slot->id, sizeof(slot->id), "%s", id);
	snprintf(slot->title, sizeof(slot->title), "%s", title);
	snprintf(slot->author, sizeof(slot->author), "%s", author ? author : "");
	snprintf(slot->audioUrl, sizeof(slot->audioUrl), "%s", audio ? audio : "");
	snprintf(slot->page, sizeof(slot->page), "%s", page);
	if (count > 0) {
		int n = count > 8 ? 8 : count;

		memcpy(slot->streams, gStreams, (size_t)n * sizeof(gStreams[0]));
	}
	slot->count = count;
	slot->valid = 1;
	slot->at = osGetTime();
	slot->used = ++gYtClock;
}

/* Build a plain page for a video: title, thumbnail and the stream list. */
static void show_youtube_video(const char *id)
{
	char oembedUrl[512];
	char apiUrl[512];
	static char page[16384];
	char pageUrl[256];
	char title[YT_TITLE_MAX];
	char author[YT_NAME_MAX];
	int height = yt_quality_height();
	static char goodJson[API_JSON_MAX];
	int haveGood = 0;
	int i;
	int n = 0;
	int wasFirst;

/* a page that was opened in the last 30 minutes needs no network */
	for (i = 0; i < YT_CACHE_N; i++) {
		YtCached *c = &gYtCache[i];

		if (!c->valid || strcmp(c->id, id) != 0)
			continue;
		if (osGetTime() - c->at > YT_CACHE_MS)
			break;
		c->used = ++gYtClock;
		snprintf(gStreamId, sizeof(gStreamId), "%s", id);
		gStreamCount = c->count;
		memcpy(gStreams, c->streams, sizeof(gStreams));
		snprintf(gAudioUrl, sizeof(gAudioUrl), "%s", c->audioUrl);
		snprintf(gStreamTitle, sizeof(gStreamTitle), "%s", c->title);
		yt_page_url(id, pageUrl, sizeof(pageUrl));
		snprintf(gUrl, sizeof(gUrl), "%s", pageUrl);
		gYtMode = 1;
		set_page_from_html(c->page, "about:youtube", gStreamTitle,
				   "YouTube video (from cache).");
		wasFirst = gYtHistN > 0 && strcmp(gYtHist[0].id, id) == 0;
		yt_list_push(gYtHist, &gYtHistN, id, c->title, c->author);
		if (!wasFirst)
			yt_list_save(YT_HIST_PATH, gYtHist, gYtHistN);
		history_push(gUrl);
		hist_add(HIST_PATH, gUrl);
		return;
	}

	snprintf(gStreamId, sizeof(gStreamId), "%s", id);
	gStreamCount = 0;
	gAudioUrl[0] = 0;
	title[0] = 0;
	author[0] = 0;
	yt_apis_load();

	set_status("Loading YouTube ...");
	draw_loading_screen();

	yt_oembed_url(id, oembedUrl, sizeof(oembedUrl));
	if (api_get(oembedUrl, gOembedJson, sizeof(gOembedJson), 15) > 0)
		yt_json_string(gOembedJson, "title", title, sizeof(title));
	else
		gOembedJson[0] = 0;

	for (i = 0; i < gYtApiN && n == 0; i++) {
		yt_api_video_url(&gYtApis[i], id, apiUrl, sizeof(apiUrl));
		if (api_get(apiUrl, gApiJson, sizeof(gApiJson), 25) <= 0) {
			gApiJson[0] = 0;
			continue;
		}
		n = yt_streams(gApiJson, gStreams, 8, height);
		if (n > 0) {
			yt_audio_stream(gApiJson, gAudioUrl, sizeof(gAudioUrl));
			if (!title[0])
				yt_json_string(gApiJson, "title", title, sizeof(title));
			if (!author[0]) {
				yt_json_string(gApiJson, "uploader", author, sizeof(author));
				if (!author[0])
					yt_json_string(gApiJson, "author", author, sizeof(author));
			}
		} else if (!haveGood) {
			/* keep the first answer that came back, for the details */
			memcpy(goodJson, gApiJson, sizeof(goodJson));
			haveGood = 1;
		}
	}
	gStreamCount = n;
	snprintf(gStreamTitle, sizeof(gStreamTitle), "%s",
		 title[0] ? title : "YouTube video");
	yt_page_url(id, pageUrl, sizeof(pageUrl));
	snprintf(gUrl, sizeof(gUrl), "%s", pageUrl);

	if (yt_video_page(id, gOembedJson[0] ? gOembedJson : NULL,
			  n > 0 ? gApiJson : (haveGood ? goodJson : NULL),
			  height, page, sizeof(page)) == 0)
		snprintf(page, sizeof(page), "<h3>YouTube</h3><p>The page is too big.</p>");
	/* the base is an about: address, so the play links on this page are
	 * kept: a page on the web may not link to them */
	gYtMode = 1;
	set_page_from_html(page, "about:youtube", gStreamTitle,
			   n > 0 ? "YouTube video. Pick a stream." :
				   "YouTube video. No stream found.");
	yt_cache_put(id, gStreamTitle, author, page, n, gAudioUrl);
	wasFirst = gYtHistN > 0 && strcmp(gYtHist[0].id, id) == 0;
	yt_list_push(gYtHist, &gYtHistN, id, title[0] ? title : gStreamTitle, author);
	if (!wasFirst)
		yt_list_save(YT_HIST_PATH, gYtHist, gYtHistN);
	history_push(gUrl);
	hist_add(HIST_PATH, gUrl);
	/* the JSON answer was only needed to build this page */
	yt_raw_clear();
}

static void show_youtube_search(const char *words)
{
	char apiUrl[512];
	char page[8192];
	char pageUrl[512];
	char enc[256];
	int i;
	int n = 0;

	if (gSearchValid && strcmp(gSearchWords, words) == 0 &&
	    osGetTime() - gSearchAt <= YT_CACHE_MS) {
		url_encode_component(words, enc, sizeof(enc));
		snprintf(pageUrl, sizeof(pageUrl),
			 "https://www.youtube.com/results?search_query=%s", enc);
		snprintf(gUrl, sizeof(gUrl), "%s", pageUrl);
		gYtMode = 1;
		set_page_from_html(gSearchPage, "about:youtube",
				   "YouTube search",
				   "Search results (from cache).");
		history_push(gUrl);
		hist_add(HIST_PATH, gUrl);
		return;
	}

	set_status("Searching YouTube ...");
	draw_loading_screen();
	yt_apis_load();

	for (i = 0; i < gYtApiN && n == 0; i++) {
		yt_api_search_url(&gYtApis[i], words, apiUrl, sizeof(apiUrl));
		if (api_get(apiUrl, gSearchJson, sizeof(gSearchJson), 25) <= 0) {
			gSearchJson[0] = 0;
			continue;
		}
		/* the page builder reads the answer again; this only asks
		 * whether the answer holds anything */
		n = yt_search_items(gSearchJson, gItems, 20);
		if (n == 0)
			gSearchJson[0] = 0;
	}

	url_encode_component(words, enc, sizeof(enc));
	snprintf(pageUrl, sizeof(pageUrl),
		 "https://www.youtube.com/results?search_query=%s", enc);
	snprintf(gUrl, sizeof(gUrl), "%s", pageUrl);
	if (yt_search_page(words, gSearchJson[0] ? gSearchJson : NULL, page, sizeof(page)) == 0)
		snprintf(page, sizeof(page), "<h3>YouTube</h3><p>The page is too big.</p>");
	snprintf(gSearchWords, sizeof(gSearchWords), "%s", words);
	snprintf(gSearchPage, sizeof(gSearchPage), "%s", page);
	gSearchAt = osGetTime();
	gSearchValid = 1;
	gYtMode = 1;
	set_page_from_html(page, "about:youtube", "YouTube search",
			   n > 0 ? "Search results." : "No results.");
	history_push(gUrl);
	hist_add(HIST_PATH, gUrl);
	yt_raw_clear();
}

static void ask_yt_search(void)
{
	char buf[128];
	int r = ask_words("Search YouTube", NULL, "Search", buf, sizeof(buf));

	if (r == 2) {
		set_status("Type words to search on YouTube.");
		return;
	}
	if (!r)
		return;
	show_youtube_search(buf);
}

static void yt_tab(int which)
{
	switch (which) {
	case 0:
		go_history(-1);
		break;
	case 1:
		show_youtube_home();
		break;
	case 2:
		ask_yt_search();
		break;
	case 3:
		show_yt_subs();
		break;
	case 4:
		show_yt_history();
		break;
	default:
		break;
	}
}

static void yt_save_stream(int index)
{
	char path[128];
	NetResult res;

	if (index < 0 || index >= gStreamCount) {
		set_status("That stream is gone. Open the video again.");
		return;
	}
	snprintf(path, sizeof(path), "%s/video-%s.mp4", MEDIA_DIR,
		 gStreamId[0] ? gStreamId : "stream");
	set_status("Saving the video ...");
	draw_loading_screen();
	if (net_download_ex(gStreams[index].url, path, MEDIA_MAX_BYTES, &res,
			    draw_progress, NULL) != 0) {
		show_message("Can not save the video",
			     res.error[0] ? res.error : "The download failed.");
		net_result_free(&res);
		return;
	}
	net_result_free(&res);
	{
		char msg[160];

		snprintf(msg, sizeof(msg), "Saved as media/video-%s.mp4", gStreamId);
		set_status(msg);
	}
}

static void do_audio(void);

/* Try one stream: download it, then play it. -5 when the host is on hold. */
static int play_stream(int index, char *why, size_t whySize)
{
	NetResult res;
	int r;

	if (net_host_blocked(gStreams[index].url)) {
		snprintf(why, whySize, "that server failed a moment ago");
		return -5;
	}
	set_status("Getting the video ...");
	draw_loading_screen();
	if (net_download_ex(gStreams[index].url, VIDEO_PATH, MEDIA_MAX_BYTES, &res,
			    draw_progress, NULL) != 0) {
		snprintf(why, whySize, "%.120s",
			 res.error[0] ? res.error : "the download failed");
		net_result_free(&res);
		/* B stops the whole fallback, not just this stream */
		if (net_was_cancelled())
			return -6;
		net_host_failed(gStreams[index].url);
		net_debug("stream %d failed: %s", index, why);
		return -1;
	}
	net_result_free(&res);
	set_status("Playing ...");
	r = player_play(VIDEO_PATH, gStreamTitle, gTop, gBot);
	if (r == -4) {
		snprintf(why, whySize, "the decoder showed no picture");
		net_host_failed(gStreams[index].url);
	}
	net_debug("stream %d play -> %d", index, r);
	return r;
}

/* Download one stream and play it. A stream that fails or stalls gives way
 * to the next one; when no picture plays, the sound track is saved. */
static void do_play(int index)
{
	int order[8];
	int n = 0;
	int i;
	int r = 0;
	int played = 0;
	char why[128];
	char msg[192];

	why[0] = 0;
	if (gStreamCount <= 0 || index < 0 || index >= gStreamCount) {
		set_status("That stream is gone. Open the video again.");
		return;
	}
	/* the picked stream first, then the others from small to large */
	order[n++] = index;
	for (i = 0; i < gStreamCount && n < 8; i++)
		if (i != index)
			order[n++] = i;

	for (i = 0; i < n && !played; i++) {
		if (i > 0) {
			snprintf(msg, sizeof(msg),
				 "The %s stream did not work. Trying the next one ...",
				 gStreams[order[i]].quality[0] ?
				 gStreams[order[i]].quality : "next");
			set_status(msg);
			draw_loading_screen();
		}
		r = play_stream(order[i], why, sizeof(why));
		if (r == 0 || r == 1) {
			played = 1;
			break;
		}
		if (r == -6) {
			set_status("Stopped.");
			return;
		}
		if (r == -2)
			break; /* no decoder at all: another stream can not help */
	}

	if (played) {
		set_status(r == 1 ? "Stopped." : "The video ended.");
		return;
	}
	if (r == -2) {
		if (gAudioUrl[0]) {
			set_status("No video decoder. Saving the sound track ...");
			do_audio();
			return;
		}
		show_message("No video decoder",
			     "This console can not start the video decoder.\n"
			     "The New 3DS has it. The older models do not.\n"
			     "No sound track was found for this video.");
		return;
	}
	if (gAudioUrl[0]) {
		set_status("The video did not play. Saving the sound track ...");
		do_audio();
		return;
	}
	show_message("Can not get the video",
		     why[0] ? why : "The download failed.");
}

/* Save the sound track, so another player can play it. */
static void do_audio(void)
{
	NetResult res;

	if (!gAudioUrl[0]) {
		set_status("No sound track for this video.");
		return;
	}
	char path[128];

	set_status("Getting the sound track ...");
	draw_loading_screen();
	snprintf(path, sizeof(path), "%s/sound-%s.m4a", MEDIA_DIR,
		 gStreamId[0] ? gStreamId : "track");
	if (net_download_ex(gAudioUrl, path, MEDIA_MAX_BYTES, &res,
			    draw_progress, NULL) != 0) {
		show_message("Can not get the sound track",
			     res.error[0] ? res.error : "The download failed.");
		net_result_free(&res);
		return;
	}
	set_status("Sound track saved in the media folder.");
	net_result_free(&res);
}

/* Show a picture on the top screen until the user presses B or A. A page
 * picture that is already loaded is shown at once. */
static void show_image(const char *url)
{
	char err[300];
	char name[96];
	char line[160];
	/* the viewer has one texture of the pool, made on the first picture
	 * and kept, so closing a picture leaves no hole in linear RAM */
	ImgSlot *local = &gViewer;
	ImgSlot *view;
	int si;
	int why = 0;

	if (!url || !url[0]) {
		set_status("No picture address.");
		return;
	}
	url_media_filename(url, name, sizeof(name));

	si = slot_find(url);
	if (si >= 0) {
		/* the page already holds the picture: show it, and let the slot
		 * own the texture */
		view = &gSlots[si];
	} else {
		local->hasPic = 0;
		local->w = 0;
		local->h = 0;
		set_status("Getting the picture ...");
		draw_loading_screen();
		if (!local->texUp)
			pool_make_room();
		if (pic_make(url, local, err, sizeof(err), &why) != 0) {
			show_message(why == PIC_ERR_FORMAT ? "Can not show the picture"
							   : "Can not get the picture",
				     err[0] ? err : "The download failed.");
			return;
		}
		view = local;
	}

	snprintf(line, sizeof(line), "%s  %dx%d", name, view->w, view->h);
	while (aptMainLoop()) {
		C2D_Image ci;
		u32 down;

		hidScanInput();
		down = hidKeysDown();
		if (down & (KEY_B | KEY_A))
			break;

		ci.tex = &view->tex;
		ci.subtex = &view->sub;

		C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
		C2D_TextBufClear(gFrameBuf);
		C2D_TargetClear(gTop, C_BG);
		C2D_SceneBegin(gTop);
		C2D_DrawImageAt(ci, (float)((TOP_W - view->w) / 2),
				(float)((TOP_H - view->h) / 2), 0.5f, NULL, 1.0f, 1.0f);
		C2D_TargetClear(gBot, C_BG2);
		C2D_SceneBegin(gBot);
		draw_text(line, 8.0f, 12.0f, SMALL_SCALE, C_TEXT);
		draw_text("B or A closes the picture", 8.0f, 34.0f, SMALL_SCALE, C_DIM);
		draw_text("The file is kept in sdmc:/3ds/browser3ds/media/", 8.0f, 56.0f,
			  SMALL_SCALE, C_DIM);
		C3D_FrameEnd(0);
	}
	/* the texture of the viewer stays with it */
	set_status("Picture closed.");
	/* a picture from a YouTube page returns to a YouTube page */
	if (strncmp(gUrl, "about:yt", 8) == 0 ||
	    strncmp(gUrl, "about:youtube", 13) == 0 ||
	    strstr(gUrl, "youtube.com/watch") || strstr(gUrl, "youtube.com/results") ||
	    strstr(gUrl, "youtube.com/channel"))
		gYtMode = 1;
}

static void show_blocked(const char *url)
{
	char html[1400];
	char enc[1024];

	url_encode_component(url, enc, sizeof(enc));
	snprintf(html, sizeof(html),
		 "<h3>Blocked</h3><p>Adblock stopped this address:</p><p>%.400s</p>"
		 "<p><a href=\"about:adblock-allow?url=%.800s\">Open it anyway</a></p>"
		 "<p><a href=\"about:adblock\">Adblock settings</a></p>",
		 url, enc);
	snprintf(gUrl, sizeof(gUrl), "%s", url);
	set_page_from_html(html, "about:adblock", "Blocked", "Blocked by adblock.");
}

/* What this build holds in memory, and how fast it draws. */
static void show_memory(void)
{
	char html[1600];
	char work[128];
	u32 size = osGetMemRegionSize(MEMREGION_APPLICATION);
	struct mallinfo mi = mallinfo();
	bool isNew = false;
	int pics = 0;
	int texSlots = 0;
	int i;
	u64 picBytes = 0;
	int fps10 = gFrameAvg10 > 0 ? 10000 / gFrameAvg10 : 0;
	u32 linFree = gpu_linear_free();
	int memNow = mem_level();

	for (i = 0; i < IMG_SLOTS; i++) {
		if (gSlots[i].hasPic)
			pics++;
		if (gSlots[i].texUp)
			texSlots++;
		picBytes += gSlots[i].texBytes;
	}
	/* the viewer keeps its own texture: count it apart from the slots */
	if (R_FAILED(APT_CheckNew3DS(&isNew)))
		isNew = false;
	if (!work_ready())
		snprintf(work, sizeof(work), "Background worker: not running.");
	else if (work_cpu_percent() > 0)
		snprintf(work, sizeof(work),
			 "Worker on core 1 at %d percent (80 in a burst, 30 when "
			 "quiet); the page stays on core 0. Core pin: %s.",
			 work_cpu_percent(),
			 work_pinned() ? "taken" : "not taken");
	else
		snprintf(work, sizeof(work),
			 "Worker beside the frame loop on one core, %d percent.",
			 work_cpu_percent());
	snprintf(html, sizeof(html),
		 "<h3>Memory and speed</h3>"
		 "<p>Console: %s. Memory mode: %u MiB.</p>"
		 "<p>%s</p>"
		 "<p>Heap: %u KiB used, %u KiB free, %u KiB in all. "
		 "Peak seen: %u KiB (frames and page layout).</p>"
		 "<p>Linear RAM: %d.%d MiB free; picture textures %u KiB, "
		 "staging %u KiB.</p>"
		 "<p>Memory pressure: %s.</p>"
		 "<p>Last web page: %d lines, %d links, %d pictures found.</p>"
		 "<p>Download: %ld ms. Read and laid out: %d ms.</p>"
		 "%s<p>%s</p>"
		 "<p>The page drew in %d.%d ms a frame on average, %d.%d ms "
		 "the slowest, over %u frames.</p>"
		 "<p>Texture slots in use: %d of %d, %u KiB; pictures in the "
		 "slots: %d.%s</p>"
		 "<p>Frame: %d.%d ms last, %d.%d ms on average (%d frames a "
		 "second). Draw: %d.%d ms last, %d.%d ms average.</p>"
		 "<p>Limits: %d lines, %d links, %d pictures on a page, "
		 "%d MiB a page.</p>"
		 "<p><a href=\"about:start\">Home</a></p>",
		 isNew ? "New 3DS or New 2DS XL" : "older model",
		 (unsigned)(size / (1024u * 1024u)), work,
		 (unsigned)(mi.uordblks / 1024u),
		 (unsigned)(mi.fordblks / 1024u),
		 (unsigned)(mi.arena / 1024u),
		 (unsigned)gHeapPeakKiB,
		 (int)(linFree / (1024u * 1024u)),
		 (int)(((unsigned long long)linFree * 10u /
			(1024u * 1024u)) % 10u),
		 (unsigned)(picBytes / 1024u),
		 (unsigned)(gpu_canvas_bytes() / 1024u),
		 memNow == 2 ? "critical, textures go back" :
		 memNow == 1 ? "tight, pictures wait" : "normal",
		 gLastWeb.lines,
		 gLastWeb.links, gLastWeb.pics, gLastWeb.fetchMs,
		 gLastWeb.layoutMs,
		 gLastWeb.reused ?
			 "<p>The last load was the same page: the layout was kept.</p>" : "",
		 gLastWeb.url[0] ? gLastWeb.url : "No web page yet.",
		 gLastDrawAvg10 / 10, gLastDrawAvg10 % 10,
		 gLastDrawMax10 / 10, gLastDrawMax10 % 10,
		 gLastDrawFrames, texSlots, IMG_SLOTS, (unsigned)(picBytes / 1024u),
		 pics, gViewer.texUp ? " The viewer holds one more." : "",
		 gFrameMs10 / 10, gFrameMs10 % 10,
		 gFrameAvg10 / 10, gFrameAvg10 % 10, fps10,
		 gDrawMs10 / 10, gDrawMs10 % 10, gDrawAvg10 / 10, gDrawAvg10 % 10,
		 HTML_MAX_LINES, HTML_MAX_LINKS, HTML_MAX_IMGS,
		 (int)(NET_PAGE_MAX / (1024 * 1024)));
	set_page_from_html(html, "about:memory", "Memory",
			   "Memory and speed.");
	/* the numbers change every frame: no idle skip on this page */
	gLivePage = 1;
}

/* Settings pages and their buttons. Returns 1 when it showed one. */
static void navigate(const char *url, int addHistory);

/* A size in the shortest form that still reads well. */
static void fmt_size(u64 b, char *out, size_t outSize)
{
	if (b >= (u64)1024 * 1024)
		snprintf(out, outSize, "%llu.%llu MiB",
			 (unsigned long long)(b >> 20),
			 (unsigned long long)(((b >> 10) % 1024) * 10 / 1024));
	else if (b >= 1024)
		snprintf(out, outSize, "%llu KiB", (unsigned long long)(b / 1024));
	else
		snprintf(out, outSize, "%llu B", (unsigned long long)b);
}

/* The files that the browser wrote to the media folder: pictures that
 * were shown, the video, and the sound track. */
static void show_downloads(void)
{
	static char html[8192];
	size_t o = 0;
	DIR *d;
	struct dirent *e;
	u64 total = 0;
	int count = 0;
	int cut = 0;

	addf(html, sizeof(html), &o,
	     "<title>Downloads</title><h3>Downloads and media</h3>");
	d = opendir(MEDIA_DIR);
	if (!d) {
		addf(html, sizeof(html), &o,
		     "<p>No media folder yet. Open a page with a picture, and "
		     "the browser makes one.</p>");
	} else {
		addf(html, sizeof(html), &o, "<ul>");
		while ((e = readdir(d)) != NULL) {
			char path[192];
			char name[300];
			char size[32];
			char enc[1000];
			struct stat st;

			if (e->d_name[0] == '.' || !e->d_name[0])
				continue;
			if (o + 700 >= sizeof(html)) {
				cut = 1;
				break;
			}
			snprintf(path, sizeof(path), "%s/%.140s", MEDIA_DIR,
				 e->d_name);
			if (stat(path, &st) != 0)
				continue;
			count++;
			total += (u64)st.st_size;
			fmt_size((u64)st.st_size, size, sizeof(size));
			esc_html(e->d_name, name, sizeof(name));
			url_encode_component(e->d_name, enc, sizeof(enc));
			addf(html, sizeof(html), &o, "<li><b>%.72s</b> (%s)",
			     name, size);
			if (img_url_is_image(e->d_name))
				addf(html, sizeof(html), &o,
				     " <a href=\"about:dl-open?f=%s\">open</a>",
				     enc);
			else if (name_ends_with(e->d_name, ".mp4"))
				addf(html, sizeof(html), &o,
				     " <a href=\"about:dl-play?f=%s\">play</a>",
				     enc);
			else if (name_ends_with(e->d_name, ".wav"))
				addf(html, sizeof(html), &o,
				     " <a href=\"about:dl-sound?f=%s\">play</a>",
				     enc);
			addf(html, sizeof(html), &o,
			     " <a href=\"about:dl-del?f=%s\">delete</a></li>",
			     enc);
		}
		closedir(d);
		addf(html, sizeof(html), &o, "</ul>");
		if (count == 0)
			addf(html, sizeof(html), &o,
			     "<p>No files yet. Open a page with a picture, or a "
			     "video, and it is kept here.</p>");
	}
	{
		char totalText[32];

		fmt_size(total, totalText, sizeof(totalText));
		addf(html, sizeof(html), &o,
		     "<p>%d file%s, %s in all. The folder is "
		     "<b>sdmc:/3ds/browser3ds/media</b>.</p>",
		     count, count == 1 ? "" : "s", totalText);
		if (cut)
			addf(html, sizeof(html), &o,
			     "<p>The list stops here: more files are on the "
			     "card.</p>");
		addf(html, sizeof(html), &o,
		     "<p>A WAV file plays with sound. An MP4 file plays the "
		     "picture only: YouTube sound is AAC, and this console has "
		     "no AAC decoder for homebrew.</p>");
		addf(html, sizeof(html), &o,
		     "<p><a href=\"about:dl-clear\">Delete all downloads</a>"
		     " | <a href=\"about:saved\">Saved pages</a></p>");
	}
	set_page_from_html(html, "about:downloads", "Downloads",
			   "Downloads and media.");
}

static int handle_about(const char *url)
{
	if (strcmp(url, "about:start") == 0) {
		/* the reader's own start page, when there is one */
		if (gHomeUrl[0] && home_is_web())
			navigate(gHomeUrl, 1);
		else
			show_home();
		return 1;
	}
	if (strcmp(url, "about:home") == 0 || strcmp(url, "about:blank") == 0) {
		show_home();
		return 1;
	}
	if (strcmp(url, "about:downloads") == 0) {
		show_downloads();
		return 1;
	}
	if (strncmp(url, "about:dl-open?f=", 16) == 0) {
		char name[128];
		char path[192];
		char local[200];

		if (url_decode_component(url + 16, name, sizeof(name)) &&
		    !strchr(name, '/') && !strstr(name, "..")) {
			snprintf(path, sizeof(path), "%s/%s", MEDIA_DIR, name);
			/* the file is on the card: no download for it */
			snprintf(local, sizeof(local), "file:%s", path);
			show_image(local);
		}
		return 1;
	}
	if (strncmp(url, "about:dl-play?f=", 16) == 0) {
		char name[128];
		char path[192];
		int r;

		if (url_decode_component(url + 16, name, sizeof(name)) &&
		    !strchr(name, '/') && !strstr(name, "..")) {
			snprintf(path, sizeof(path), "%s/%s", MEDIA_DIR, name);
			set_status("Playing ...");
			r = player_play(path, name, gTop, gBot);
			if (r == -1)
				show_message("No video track",
					     "The file holds no H.264 video track.\n"
					     "It stays in media/ for another "
					     "player.");
			else if (r == -2)
				show_message("No video decoder",
					     "This console can not start the video "
					     "decoder.\nThe New 3DS has it. The older "
					     "models do not.\nThe file stays in "
					     "media/.");
			else if (r == -3)
				show_message("Can not read the file",
					     "The saved video file is broken.");
			else
				set_status(r == 1 ? "Stopped." : "The video ended.");
		}
		return 1;
	}
	if (strncmp(url, "about:dl-sound?f=", 17) == 0) {
		char name[128];
		char path[192];
		int r;

		if (url_decode_component(url + 17, name, sizeof(name)) &&
		    !strchr(name, '/') && !strstr(name, "..")) {
			snprintf(path, sizeof(path), "%s/%s", MEDIA_DIR, name);
			set_status("Playing ...");
			r = audio_play(path, name, gTop, gBot);
			if (r == -1)
				show_message("Not a WAV file",
					     "The sound player reads PCM WAV files only "
					     "(8 or 16 bit, mono or stereo, 4000 to "
					     "48000 Hz).");
			else if (r == -2)
				show_message("No sound system",
					     "The DSP did not start. It needs "
					     "sdmc:/3ds/dspfirm.cdc.\nDump it with "
					     "Rosalina or DSP1, then try again.");
			else if (r == -3)
				show_message("Can not read the file",
					     "The sound file is broken.");
			else
				set_status(r == 1 ? "Stopped." :
					   "The sound ended.");
		}
		return 1;
	}
	if (strncmp(url, "about:dl-del?f=", 15) == 0) {
		char name[128];
		char path[192];

		if (url_decode_component(url + 15, name, sizeof(name)) &&
		    !strchr(name, '/') && !strstr(name, "..")) {
			snprintf(path, sizeof(path), "%s/%s", MEDIA_DIR, name);
			if (remove(path) == 0) {
				show_downloads();
				set_status("File deleted.");
				return 1;
			}
		}
		show_downloads();
		set_status("Could not delete the file.");
		return 1;
	}
	if (strcmp(url, "about:dl-clear") == 0) {
		DIR *d = opendir(MEDIA_DIR);
		int n = 0;

		if (d) {
			struct dirent *e;

			while ((e = readdir(d)) != NULL) {
				char path[192];

				if (e->d_name[0] == '.' || !e->d_name[0])
					continue;
				snprintf(path, sizeof(path), "%s/%.140s", MEDIA_DIR,
					 e->d_name);
				if (remove(path) == 0)
					n++;
			}
			closedir(d);
		}
		show_downloads();
		set_status(n == 1 ? "1 file deleted." : "Downloads cleared.");
		return 1;
	}
	if (strcmp(url, "about:settings") == 0) {
		show_settings();
		return 1;
	}
	if (strcmp(url, "about:settings-theme") == 0) {
		gTheme = (gTheme + 1) % 3;
		theme_apply(gTheme);
		settings_save();
		gRestoreScroll = gScroll;
		show_settings();
		set_status("Theme changed.");
		return 1;
	}
	if (strncmp(url, "about:settings-search?n=", 24) == 0) {
		int n = atoi(url + 24);

		if (n >= 0 && n <= 3) {
			gSearchEngine = n;
			settings_save();
		}
		show_settings();
		set_status("Search engine changed.");
		return 1;
	}
	if (strcmp(url, "about:settings-home") == 0) {
		if (gSettingsBack[0] &&
		    (strncmp(gSettingsBack, "http://", 7) == 0 ||
		     strncmp(gSettingsBack, "https://", 8) == 0)) {
			snprintf(gHomeUrl, sizeof(gHomeUrl), "%s", gSettingsBack);
			settings_save();
			set_status("Start page set.");
		} else {
			set_status("Open a web page first, then set it here.");
		}
		show_settings();
		return 1;
	}
	if (strcmp(url, "about:settings-lite") == 0) {
		gLite = !gLite;
		settings_save();
		gRestoreScroll = gScroll;
		show_settings();
		set_status(gLite ? "Lite sites on." : "Lite sites off.");
		return 1;
	}
	if (strcmp(url, "about:settings-autoimg") == 0) {
		gAutoImg = !gAutoImg;
		settings_save();
		gRestoreScroll = gScroll;
		show_settings();
		set_status(gAutoImg ? "Automatic pictures on." :
			   "Automatic pictures off. Touch IMAGES to load them.");
		return 1;
	}
	if (strcmp(url, "about:settings-debug") == 0) {
		gDebugLog = !gDebugLog;
		net_set_debug(gDebugLog);
		settings_save();
		gRestoreScroll = gScroll;
		show_settings();
		set_status(gDebugLog ? "Request log on." : "Request log off.");
		return 1;
	}
	if (strcmp(url, "about:settings-home-68k") == 0) {
		snprintf(gHomeUrl, sizeof(gHomeUrl), "%s", "http://68k.news/");
		settings_save();
		show_settings();
		set_status("Start page set to 68k.news.");
		return 1;
	}
	if (strcmp(url, "about:settings-cloud-clear") == 0) {
		gCloudBase[0] = 0;
		settings_save();
		show_settings();
		set_status("The built in cloud reader is back.");
		return 1;
	}
	if (strcmp(url, "about:settings-mdimg") == 0) {
		gMdImg = gMdImg ? 0 : 1;
		md_set_images(gMdImg);
		settings_save();
		show_settings();
		set_status(gMdImg ? "Reader text keeps its pictures."
				 : "Reader text drops its pictures.");
		return 1;
	}
	if (strcmp(url, "about:settings-home-clear") == 0) {
		gHomeUrl[0] = 0;
		settings_save();
		show_settings();
		set_status("The built in start page is back.");
		return 1;
	}
	if (strcmp(url, "about:cookies-clear") == 0) {
		remove(COOKIE_PATH);
		show_settings();
		set_status("Cookies cleared.");
		return 1;
	}
		if (strcmp(url, "about:cache-clear") == 0) {
		unsigned long kb = (unsigned long)(cache_bytes() / 1024u);

		yt_cache_clear();
		remove(CACHE_PAGE);
		remove(CACHE_PLAIN);
		remove(CLOUD_CACHE);
		remove(CLOUD_MD_FILE);
		remove(JS_CACHE);
		cache_clear();
		show_settings();
		if (kb > 0) {
			char msg[64];

			snprintf(msg, sizeof(msg), "Cache cleared: %lu KiB.",
				 kb);
			set_status(msg);
		} else {
			set_status("Cache cleared.");
		}
		return 1;
	}
	if (strcmp(url, "about:adblock") == 0) {
		show_adblock_settings();
		return 1;
	}
	if (strcmp(url, "about:memory") == 0) {
		show_memory();
		return 1;
	}
	if (strcmp(url, "about:youtube") == 0) {
		show_youtube_home();
		return 1;
	}
	if (strcmp(url, "about:ytsearch") == 0) {
		ask_yt_search();
		return 1;
	}
	if (strncmp(url, "about:play?i=", 13) == 0) {
		do_play(atoi(url + 13));
		return 1;
	}
	if (strcmp(url, "about:audio") == 0) {
		do_audio();
		return 1;
	}
	if (strncmp(url, "about:settings-ytq?n=", 21) == 0) {
		int n = atoi(url + 21);

		if (n >= 0 && n <= 2) {
			gYtQuality = n;
			yt_cache_clear();
			settings_save();
		}
		yt_apis_load();
		show_settings();
		set_status("YouTube quality changed.");
		return 1;
	}
	if (strcmp(url, "about:settings-ytapi-clear") == 0) {
		remove(YT_API_PATH);
		yt_apis_load();
		yt_cache_clear();
		show_settings();
		set_status("The built in YouTube servers are back.");
		return 1;
	}
	if (strcmp(url, "about:yt-subs") == 0) {
		show_yt_subs();
		return 1;
	}
	if (strcmp(url, "about:yt-history") == 0) {
		show_yt_history();
		return 1;
	}
	if (strcmp(url, "about:yt-subs-clear") == 0) {
		gYtSubsN = 0;
		yt_list_save(YT_SUBS_PATH, gYtSubs, 0);
		show_yt_subs();
		set_status("Subscriptions cleared.");
		return 1;
	}
	if (strcmp(url, "about:yt-hist-clear") == 0) {
		gYtHistN = 0;
		yt_list_save(YT_HIST_PATH, gYtHist, 0);
		show_yt_history();
		set_status("History cleared.");
		return 1;
	}
	if (strncmp(url, "about:yt-sub?", 13) == 0) {
		char id[64];
		char name[YT_NAME_MAX];

		if (about_arg(url, "c", id, sizeof(id)) && id[0]) {
			if (!about_arg(url, "n", name, sizeof(name)))
				name[0] = 0;
			yt_list_push(gYtSubs, &gYtSubsN, id, name, name);
			yt_list_save(YT_SUBS_PATH, gYtSubs, gYtSubsN);
			set_status("Subscribed. The SUBS tab holds the channel.");
		}
		return 1;
	}
	if (strncmp(url, "about:yt-channel?", 17) == 0) {
		char id[64];
		char name[YT_NAME_MAX];

		if (about_arg(url, "id", id, sizeof(id)) && id[0]) {
			if (!about_arg(url, "n", name, sizeof(name)))
				name[0] = 0;
			show_yt_channel(id, name);
		}
		return 1;
	}
	if (strncmp(url, "about:yt-save?i=", 16) == 0) {
		yt_save_stream(atoi(url + 16));
		return 1;
	}
	if (strcmp(url, "about:bookmarks") == 0) {
		show_bookmarks();
		return 1;
	}
	if (strcmp(url, "about:bookmarks-clear") == 0) {
		remove(MARKS_PATH);
		show_bookmarks();
		return 1;
	}
	if (strncmp(url, MARKS_DEL_PREFIX, sizeof(MARKS_DEL_PREFIX) - 1) == 0) {
		char target[512];
		if (url_decode_component(url + sizeof(MARKS_DEL_PREFIX) - 1,
				       target, sizeof(target)))
			marks_remove(MARKS_PATH, target);
		show_bookmarks();
		return 1;
	}
	if (strcmp(url, "about:saved") == 0) {
		show_saved();
		return 1;
	}
	if (strcmp(url, "about:saved-clear") == 0) {
		saved_clear(SAVED_PATH, SAVED_DIR);
		show_saved();
		return 1;
	}
	if (strncmp(url, SAVED_OPEN_PREFIX, sizeof(SAVED_OPEN_PREFIX) - 1) == 0) {
		char target[512] = "";
		char path[256];
		FILE *t = NULL;

		if (url_decode_component(url + sizeof(SAVED_OPEN_PREFIX) - 1,
				       target, sizeof(target)) &&
		    saved_file(SAVED_PATH, SAVED_DIR, target, path, sizeof(path))) {
			/* the copy may be gone from the card: check first */
			t = fopen(path, "rb");
			if (t)
				fclose(t);
			else
				saved_remove(SAVED_PATH, SAVED_DIR, target);
		}
		if (t) {
			snprintf(gUrl, sizeof(gUrl), "%s", target);
			if (set_page_from_file(path, target, "text/html",
					       "Saved page",
					       "Saved copy. Links need network.") != 0)
				show_message("Saved copy could not be read",
					     "The file is too big or the console is out of memory.");
		} else {
			show_message("Saved copy is gone",
				     "The kept file is missing. The entry was dropped.");
		}
		return 1;
	}
	if (strncmp(url, SAVED_DEL_PREFIX, sizeof(SAVED_DEL_PREFIX) - 1) == 0) {
		char target[512] = "";

		if (url_decode_component(url + sizeof(SAVED_DEL_PREFIX) - 1,
				       target, sizeof(target)))
			saved_remove(SAVED_PATH, SAVED_DIR, target);
		show_saved();
		return 1;
	}
	if (strcmp(url, "about:history") == 0) {
		show_history();
		return 1;
	}
	if (strcmp(url, "about:history-clear") == 0) {
		hist_clear();
		remove(HIST_PATH);
		show_history();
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

/* Save the open page. Only real web pages can be bookmarked. */
static void do_bookmark(void)
{
	const char *t;
	int r;

	if (!marks_is_web(gUrl)) {
		set_status("Nothing to bookmark.");
		return;
	}
	t = gTitle[0] ? gTitle : gUrl;
	if (marks_has(MARKS_PATH, gUrl)) {
		set_status("Already bookmarked.");
		return;
	}
	r = marks_save(MARKS_PATH, t, gUrl);
	if (r > 0)
		set_status("Bookmarked.");
	else if (r < 0)
		set_status("The bookmark was not saved. Check the SD card.");
	else
		set_status("Bookmarks are full.");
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
	/* the pick goes into the history entry, then the status line is
	 * free to show the result of the open */
	gOpenSel = gSel;
	gSel = -1;
	if (jump_in_page(url)) {
		gOpenSel = -1;
		return;
	}
	if (media || url_is_media(url))
		download_link(url);
	else
		navigate(url, 1);
	gOpenSel = -1;
}

static void go_history(int delta)
{
	int pos = gHistPos + delta;

	if (pos < 0 || pos >= gHistLen)
		return;
	/* an error page or an about: page is not the entry on the tape, so
	 * its own line must not replace the line saved for that page */
	if (gHistPos >= 0 && gHistPos < gHistLen &&
	    strcmp(gUrl, gHist[gHistPos]) == 0) {
		gHistScroll[gHistPos] = gScroll;
		gHistSel[gHistPos] = gSel;
	}
	gRestoreScroll = strncmp(gHist[pos], "about:", 6) == 0 ? -1 :
			 gHistScroll[pos];
	gRestoreSel = gHistSel[pos];
	gHistPos = pos;
	gCachePage = 1;
	navigate(gHist[pos], 0);
	gCachePage = 0;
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
	if (strlen(raw) > 500) {
		show_message("Address too long",
			     "The address can not be longer than 500 characters.");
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
	snprintf(url, sizeof(url), "%s%s", SEARCH_PREFIX[gSearchEngine], enc);
	navigate(url, 1);
}

/* The software keyboard is a system applet: it needs the memory and must
 * not find a transfer or a sound in the middle. A job is stopped and the
 * sound paused for it, and both are let go again after it. */
static void applet_enter(void)
{
	/* a job or a sound in the middle takes memory the applet needs */
	work_applet_pause();
	audio_suspend(1);
}

static void applet_leave(void)
{
	audio_suspend(0);
}

/* 1: words came back, 0: the reader cancelled, 2: OK with no words. */
static int ask_words(const char *hint, const char *initial,
		     const char *okLabel, char *out, size_t outSize)
{
	SwkbdState kbd;
	SwkbdButton button;

	if (!out || outSize == 0)
		return 0;
	out[0] = 0;
	swkbdInit(&kbd, SWKBD_TYPE_NORMAL, 2, -1);
	swkbdSetHintText(&kbd, hint);
	if (initial && initial[0])
		swkbdSetInitialText(&kbd, initial);
	swkbdSetButton(&kbd, SWKBD_BUTTON_LEFT, "Cancel", false);
	swkbdSetButton(&kbd, SWKBD_BUTTON_RIGHT, okLabel, true);

	applet_enter();
	button = swkbdInputText(&kbd, out, outSize);
	applet_leave();
	if (button != SWKBD_BUTTON_RIGHT)
		return 0;
	return out[0] ? 1 : 2;
}

static void ask_address(void)
{
	char buf[512];
	int r = ask_words("Address or search words", gUrl, "Open", buf,
			  sizeof(buf));

	if (r == 2) {
		set_status("Type an address or search words.");
		return;
	}
	if (!r)
		return;
	load_input(buf);
}

/* Find words on the open page. The first touch asks for words and jumps
 * to the first match. Touching FIND again with the same words jumps to
 * the next match and wraps around. */
static void do_find(void)
{
	char buf[128];
	char msg[64];
	int same;

	if (gDoc.lineCount == 0) {
		set_status("Nothing to search.");
		return;
	}
	{
		int r = ask_words("Find words", gFindQuery, "Search", buf,
				  sizeof(buf));

		if (r == 2) {
			set_status("Type words to find.");
			return;
		}
		if (!r)
			return;
	}
	same = gFindCount > 0 && strcmp(buf, gFindQuery) == 0;
	if (!same) {
		snprintf(gFindQuery, sizeof(gFindQuery), "%s", buf);
		gFindCount = html_find_lines(&gDoc, gFindQuery,
						gFindLines, FIND_MAX);
		if (gFindCount == 0) {
			gFindPos = -1;
			set_status("No match.");
			return;
		}
		gFindPos = 0;
	} else {
		gFindPos = (gFindPos + 1) % gFindCount;
	}
	gScroll = gFindLines[gFindPos] - 1; /* one context line above */
	clamp_scroll();
	snprintf(msg, sizeof(msg), "Match %d of %d.", gFindPos + 1, gFindCount);
	set_status(msg);
}

static void ask_form(void)
{
	char buf[256];
	char url[512];

	if (!gDoc.hasForm)
		return;
	{
		int r = ask_words("Search words", NULL, "Search", buf,
				  sizeof(buf));

		if (r == 2) {
			set_status("Type search words.");
			return;
		}
		if (!r)
			return;
	}

	if (!html_form_submit(&gDoc.form, buf, url, sizeof(url))) {
		show_message("Search address too long",
			     "The page search box gives an address that is too long to send.");
		return;
	}
	navigate(url, 1);
}

/* The feed of the open page, or a hint when there is none. */
static void do_feed(void)
{
	if (gFeedUrl[0]) {
		navigate(gFeedUrl, 1);
		return;
	}
	if (gFeedShown || (gPagePath[0] && feed_file_is_feed(gPagePath))) {
		set_status("This page is a feed.");
		return;
	}
	set_status("No feed on this page.");
}

/* The other version of the open page: lite or full. */
static void do_lite(void)
{
	char out[512];

	if (lite_full(gUrl, out, sizeof(out))) {
		/* the full site must load once, even with lite sites on */
		gLiteSkip = 1;
		navigate(out, 1);
		gLiteSkip = 0;
		return;
	}
	if (lite_rewrite(gUrl, out, sizeof(out))) {
		navigate(out, 1);
		return;
	}
	set_status("No lite version for this site.");
}

static void navigate(const char *url, int addHistory)
{
	NetResult res;
	char html[1400];
	char wantFrag[128];
	int hasFrag;
	int reused = 0;    /* the page on screen is the same as the answer */
	int wantCloud = 0; /* the page holds almost no text: offer the cloud text */
	int liteChanged = 0;
	char liteUrl[512];
	char finalUrl[512];
	char prevUrl[512];
	char prevTitle[256];

	if (!url || !url[0])
		return;
	gYtMode = 0;
	/* a request for the page that is leaving must not hold this one */
	work_cancel(work_job());
	if (gRestoreScroll < 0) {
		/* Back and Forward set the place before they call here, so a
		 * history load must keep the value that go_history chose. */
		if (gHistPos >= 0 && gHistPos < gHistLen &&
		    strcmp(url, gHist[gHistPos]) == 0)
			gRestoreScroll = gScroll;  /* RELOAD: stay where the reader is */
		else if (gHistPos >= 0 && gHistPos < gHistLen &&
			 strcmp(gUrl, gHist[gHistPos]) == 0) {
			gHistScroll[gHistPos] = gScroll; /* a new page: keep this place */
			/* the link that was opened, not the cleared pick */
			gHistSel[gHistPos] = gOpenSel >= 0 ? gOpenSel : gSel;
		}
	}

	/* Order: settings pages, YouTube pages, pictures, blocked hosts, media
	 * downloads, tracking tags, then the page fetch. */
	if (handle_about(url))
		return;
	{
		char id[YT_ID_MAX];
		char words[256];

		if (yt_video_id(url, id, sizeof(id))) {
			show_youtube_video(id);
			return;
		}
		if (yt_search_query(url, words, sizeof(words))) {
			show_youtube_search(words);
			return;
		}
		if (yt_is_home(url)) {
			show_youtube_home();
			return;
		}
	}
	/* here the page is not a YouTube page: its working state goes */
	yt_mode_clear();
	if (img_url_is_image(url)) {
		show_image(url);
		return;
	}
	if (block_url_blocked(url, gAdMode)) {
		if (gAdAllowOnce) {
			gAdAllowOnce = 0;
		} else {
			show_blocked(url);
			return;
		}
	}

	/* Lite sites: a heavy site opens on its light version. 68k.news is
	 * only the news front of FrogFind, so no lite note for it. */
	if (gLite && !gLiteSkip &&
	    lite_rewrite(url, liteUrl, sizeof(liteUrl))) {
		const char *h = strstr(url, "://");

		h = h ? h + 3 : url;
		if (strncmp(h, "www.", 4) == 0)
			h += 4;
		liteChanged = !(strncmp(h, "68k.news", 8) == 0 &&
				(h[8] == 0 || h[8] == '/' || h[8] == ':' ||
				 h[8] == '?' || h[8] == '#'));
		url = liteUrl;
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

	snprintf(prevUrl, sizeof(prevUrl), "%s", gUrl);
	snprintf(prevTitle, sizeof(prevTitle), "%s", gTitle);
	gFromCache = 0;
	gCloudShown = 0; /* a real page load leaves the cloud text behind */
	gFeedUrl[0] = 0; /* a new page has its own feed, or none */
	gFeedShown = 0;
	hasFrag = url_fragment(url, wantFrag, sizeof(wantFrag));

	/* url may already be gUrl (reload), so do not copy onto itself */
	if (url != gUrl)
		snprintf(gUrl, sizeof(gUrl), "%s", url);
	snprintf(gTitle, sizeof(gTitle), "%s", "");

	set_status("Loading ...");
	draw_loading_screen();

	{
		/* A page that was on the card for a short time does not need
		 * the network again. Back and Forward accept an older copy. */
		const char *cached = NULL;

		if (gCachePage) {
			if (cache_fresh(gUrl, CACHE_PAGE_BACK_FRESH))
				cached = cache_get(gUrl);
		} else if (cache_fresh(gUrl, CACHE_PAGE_FRESH)) {
			cached = cache_get(gUrl);
		}
		if (cached) {
			long got = copy_path(cached, PAGE_STORE);

			if (got > 0) {
				memset(&res, 0, sizeof(res));
				snprintf(res.path, sizeof(res.path), "%s", PAGE_STORE);
				snprintf(res.url, sizeof(res.url), "%.510s", gUrl);
				res.len = (size_t)got;
				res.status = 200;
				gFetchMs = 0;
				gFromCache = 1;
				goto have_body;
			}
		}
	}
	if (!page_job(gUrl, &res) && net_was_cancelled()) {
		/* B stopped the transfer: the page on screen stays, and so
		 * does its address */
		snprintf(gUrl, sizeof(gUrl), "%s", prevUrl);
		snprintf(gTitle, sizeof(gTitle), "%s", prevTitle);
		set_status("Stopped.");
		net_result_free(&res);
		return;
	}
	/* A transfer that failed with an answer (a redirect loop, a broken
	 * location) wrote no page: the reason goes on the screen. */
	if (res.error[0] && res.status >= 300) {
		snprintf(html, sizeof(html),
			 "<h3>Can not load the page</h3><p>%s</p><p>%s</p>",
			 res.error, gUrl);
		set_page_from_html(html, gUrl, NULL, "The page did not load.");
		net_result_free(&res);
		return;
	}
	gFetchMs = res.fetchMs;

have_body:
	if (res.status > 0 && res.status < 400) {
		const char *ct = res.contentType;
		int printable = 1;

		/* RSS and Atom feeds become a page of their own. */
		if (feed_file_is_feed(res.path)) {
			char *feedPage = feed_page_html(res.path,
							res.url[0] ? res.url : gUrl);

			if (feedPage) {
				if (res.url[0])
					snprintf(gUrl, sizeof(gUrl), "%s", res.url);
				set_page_from_html(feedPage, gUrl, "Feed", "Feed loaded.");
				gFeedShown = 1;
				free(feedPage);
				if (addHistory)
					history_push(gUrl);
				hist_add(HIST_PATH, gUrl);
				net_result_free(&res);
				return;
			}
		}

		if (ct[0] && strncmp(ct, "text/", 5) != 0 &&
		    strncmp(ct, "application/xhtml", 17) != 0)
			printable = 0;

		if (!printable) {
			snprintf(html, sizeof(html),
				 "<h3>Can not show this file</h3><p>Type: %s</p>"
				 "<p>This browser shows text only.</p>", ct);
			set_page_from_html(html, res.url[0] ? res.url : gUrl,
					   "Unsupported file", "File type not supported.");
		} else if (res.truncated || res.len > PAGE_RAM_MAX) {
			char msg[220];

			if (res.truncated)
				snprintf(msg, sizeof(msg),
					 "The page is bigger than %lu KB. This browser can "
					 "hold a page of up to %lu KB. Try a smaller page, or "
					 "the mobile address of the site.",
					 (unsigned long)(res.len / 1024),
					 (unsigned long)(PAGE_RAM_MAX / 1024));
			else
				snprintf(msg, sizeof(msg),
					 "The page is %lu KB. This browser can hold a page of "
					 "up to %lu KB. Try a smaller page, or the mobile "
					 "address of the site.",
					 (unsigned long)(res.len / 1024),
					 (unsigned long)(PAGE_RAM_MAX / 1024));
			show_message("Page too big", msg);
			net_result_free(&res);
			return;
		} else {
			char redir[512];
			char pageBuf[128];
			JsPage js;

			/* A small script can write text, hide a part or move on. */
			pageBuf[0] = 0;
			js_run_file(res.path, JS_PATH, &js);
			if (js.redirect[0] && sRedirDepth < 3) {
				char abs[512];

				if (url_resolve(res.url[0] ? res.url : gUrl, js.redirect,
						abs, sizeof(abs)) &&
				    strcmp(abs, gUrl) != 0) {
					net_result_free(&res);
					if (addHistory)
						history_push(gUrl);
					sRedirDepth++;
					navigate(abs, 1);
					sRedirDepth--;
					return;
				}
			}
			if (js.changed)
				snprintf(pageBuf, sizeof(pageBuf), "%s", js.outPath);
			else
				snprintf(pageBuf, sizeof(pageBuf), "%s", res.path);

			if (res.url[0])
				snprintf(gUrl, sizeof(gUrl), "%s", res.url);
			/* The same address with the same bytes: the layout on
			 * screen is still right, so keep it. A page with a meta
			 * refresh or a script that moved the page is parsed
			 * again. */
			if (!js.changed && gPageHash && res.hash == gPageHash &&
			    gPageHashMode == (int)gAdMode && gDoc.lineCount > 0 &&
			    strcmp(gUrl, gPageHashUrl) == 0 && !gReader &&
			    !html_file_meta_redirect(res.path, gUrl, redir,
						     sizeof(redir))) {
				gReusedLayout = 1;
				/* the type of the body can change on the server */
				snprintf(gPageType, sizeof(gPageType), "%.63s",
					 res.contentType);
				page_ready(NULL, "Page unchanged.");
				reused = 1;
			} else if (set_page_from_file(pageBuf, gUrl, res.contentType,
						      NULL, "Page loaded.") != 0) {
				struct stat sb;
				long size = -1;

				if (stat(pageBuf, &sb) == 0)
					size = (long)sb.st_size;
				if (size == 0)
					show_message("Page could not be read",
						     "The server sent an empty page.");
				else if (size < 0)
					show_message("Page could not be read",
						     "The page file could not be opened. "
						     "Check the SD card.");
				else
					show_message("Page could not be read",
						     "The console ran out of memory while "
						     "it read the page. Try a smaller page.");
			} else {
				gPageHash = res.hash;
				gPageHashMode = (int)gAdMode;
				snprintf(gPageHashUrl, sizeof(gPageHashUrl), "%s", gUrl);
			}
			/* a small page goes into the disk cache, so Back and a
			 * second visit do not use the network */
			if (!cache_get(gUrl))
				cache_put_file(gUrl, res.path);
			/* the title of the page stays; a script title shows when
			 * the page has none */
			if (js.title[0] && (!gDoc.title || !gDoc.title[0]))
				snprintf(gTitle, sizeof(gTitle), "%s", js.title);
			/* do not hide a warning of a cut page or of a search box */
			if (!reused && !gReader && !gPageCut &&
			    gDoc.lineCount <= 12 && gDoc.linkCount <= 4) {
				int scr = 0, chars = 0;

				page_scan(res.path, &scr, &chars);
				/* many scripts and almost no text: a script page */
				if (scr > 0 && chars < 120)
					wantCloud = 1;
			}
			else if (!reused && !gReader && js.scripts > 0 &&
				 !gPageCut && !gDoc.hasForm)
				set_status("Scripts ran on this page.");
			/* meta refresh is official: follow it even with links.
			 * plain script moves only when the page holds nothing. */
			if (sRedirDepth < 3) {
				char *rep = NULL;

				if (html_file_meta_redirect(res.path, gUrl, redir,
						      sizeof(redir)) ||
				    ((gDoc.linkCount == 0 && gDoc.lineCount <= 10) &&
				     html_file_redirect(res.path, gUrl, redir,
						      sizeof(redir)))) {
					if (strcmp(redir, gUrl) != 0 &&
					    !block_url_blocked(redir, gAdMode) &&
					    !url_is_media(redir)) {
						if (addHistory && gHistLen > 0) {
							/* the stub never shows: back skips it */
							rep = (char *)malloc(strlen(redir) + 1);

							if (rep) {
								strcpy(rep, redir);
								free(gHist[gHistPos]);
								gHist[gHistPos] = rep;
							}
						}
						sRedirDepth++;
						net_result_free(&res);
						navigate(redir, 0);
						sRedirDepth--;
						return;
					}
				}
			}
			if (addHistory)
				history_push(gUrl);
			hist_add(HIST_PATH, gUrl);
			if (res.truncated)
				gPageCut = 1;
			if (gDoc.hasForm && !reused)
				set_status("Search box ready. Press SEARCH.");
			if (wantCloud)
				set_status("Page needs scripts. Touch CLOUD for its text.");
			if (feed_find_link(res.path, gUrl, gFeedUrl, sizeof(gFeedUrl)) &&
			    !gDoc.hasForm && !wantCloud && !gPageCut)
				set_status("Feed found. Touch FEED.");
			else if (liteChanged && !gDoc.hasForm && !wantCloud &&
				 !gPageCut && !gFeedUrl[0])
				set_status("Lite page. Touch LITE for the full page.");
			if (gFromCache)
				set_status("From cache.");
			if (hasFrag && wantFrag[0] && !scroll_to_anchor(wantFrag))
				report_missing_section();
		}
	} else if (res.status >= 400) {
		snprintf(html, sizeof(html), "<h3>Server error %ld</h3><p>%s</p>",
			 res.status, gUrl);
		set_page_from_html(html, gUrl, NULL, "The server sent an error.");
	} else {
	{
		const char *hint = "";

		/* a page that never answered is often a console without a
		 * network: say so at once, in the page itself */
		if (res.error[0] &&
		    (strstr(res.error, "resolve host") ||
		     strstr(res.error, "resolve the host") ||
		     strstr(res.error, "Failed to connect") ||
		     strstr(res.error, "connect to server") ||
		     strstr(res.error, "Network is not ready")))
			hint = "<p>The console may be offline. Check Wi-Fi, "
			       "then touch RELOAD.</p>";
		snprintf(html, sizeof(html),
			 "<h3>Can not load the page</h3><p>%s</p>%s<p>%s</p>",
			 res.error[0] ? res.error : "Unknown network error.",
			 hint, gUrl);
		set_page_from_html(html, gUrl, NULL, "The page did not load.");
	}
	}

	net_result_free(&res);
}

/* ------------------------------------------------------------------ */
/* input                                                               */
/* ------------------------------------------------------------------ */

/* A picture that the page gave no size for took a fixed box. Once the real
 * size is known, the page is read again, and the view stays on the same
 * picture, so the reader does not jump. */
static void relayout_after_size(void)
{
	int anchor = -1;
	int i;

	int off = 0;

	if (!gPagePath[0] || gImgRelayouts >= 3 || !gImgSizeNew)
		return;
	for (i = 0; i < gDoc.imgCount; i++) {
		if (gDoc.imgs[i].line >= gScroll) {
			anchor = i;
			off = gDoc.imgs[i].line - gScroll;
			break;
		}
	}
	gImgSizeNew = 0;
	{
		int relayouts = gImgRelayouts + 1;

		gKeepSlots = 1;
		set_page_from_file(gPagePath, gUrl, gPageType, gTitle,
				   "Picture size known.");
		gImgRelayouts = relayouts;
	}
	if (anchor >= 0 && anchor < gDoc.imgCount && gDoc.imgs[anchor].line >= 0)
		gScroll = gDoc.imgs[anchor].line - off;
	clamp_scroll();
}

/* Load the pictures in view while the reader does nothing. Two pictures
 * at a time, so a screen fills in a few frames and the scrolling stays
 * smooth. */
static void auto_load_visible(void)
{
	static int idle;
	int i;
	int loaded = 0;

	if (!gAutoImg) {
		idle = 0;
		/* say once that a picture in view waits for IMAGES */
		if (!gAutoSaid && gDoc.imgCount) {
			int k;

			for (k = 0; k < gDoc.imgCount && k < HTML_MAX_IMGS; k++) {
				const char *u = image_url(k);
				int ln = gDoc.imgs[k].line;

				if (!u || ln < 0 || slot_find(u) >= 0)
					continue;
				if (ln < gScroll - 1 ||
				    ln > gScroll + VISIBLE_LINES + 1)
					continue;
				gAutoSaid = 1;
				set_status("Pictures off. Touch IMAGES.");
				break;
			}
		}
		return;
	}
	if (!gDoc.imgCount) {
		idle = 0;
		return;
	}
	if (hidKeysHeld() != 0) {
		idle = 0;
		return;
	}
	/* A flick is still moving the page: the next picture can wait for the
	 * calm. A slow frame asks for the same, but only for a while: after
	 * half a second one picture goes ahead, so a page that always draws
	 * slowly still fills in. */
	if (gFlickLeft > 0) {
		idle = 0;
		return;
	}
	if (gFrameMs10 > 200) {
		idle = 0;
		if (++gSlowSkip < 30)
			return;
		gSlowSkip = 0;
	} else {
		gSlowSkip = 0;
	}
	/* a tight RAM ladder stops the pictures that start by themselves;
	 * IMAGES still loads them one by one. Say it once, so a grey box
	 * does not look like a failure. */
	{
		static int tightFrames;
		int lvl = mem_level();

		if (lvl > 0) {
			idle = 0;
			/* A single tight reading can come from a short malloc
			 * peak; warn only after about half a second of it, so a
			 * normal page does not flash the message. */
			if (tightFrames < 31)
				tightFrames++;
			if (tightFrames >= 30 && !gMemSaid) {
				int k;

				for (k = 0; k < gDoc.imgCount && k < HTML_MAX_IMGS; k++) {
					const char *u = image_url(k);
					int ln = gDoc.imgs[k].line;

					if (!u || ln < 0 || slot_find(u) >= 0)
						continue;
					if (ln < gScroll - 1 ||
					    ln > gScroll + VISIBLE_LINES + 1)
						continue;
					gMemSaid = 1;
					set_status("Memory is tight. Pictures wait; touch IMAGES.");
					break;
				}
			}
			return;
		}
		tightFrames = 0;
	}
	if (++idle < 6)
		return;
	idle = 0;
	for (i = 0; i < gDoc.imgCount && i < HTML_MAX_IMGS; i++) {
		const char *u = image_url(i);
		int ln = gDoc.imgs[i].line;

		if (gImgTried[i] || !u || ln < 0)
			continue;
		if (ln < gScroll - 1 || ln > gScroll + VISIBLE_LINES + 1)
			continue;
		gImgTried[i] = 1;
		if (slot_load(u) < 0) {
			if (net_was_cancelled()) {
				/* a picture the reader cut off is not a
				 * broken one: try it again later */
				gImgTried[i] = 0;
				continue;
			}
			if (gImgFailCount < 24) {
				snprintf(gImgFail[gImgFailCount],
					 sizeof(gImgFail[0]), "%s", u);
				gImgFailCount++;
			}
			continue;
		}
		set_status("Picture loaded.");
		relayout_after_size();
		if (++loaded >= 2)
			break;
	}
}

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
	case ACT_FIND:
		do_find();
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
	case ACT_BOOK:
		do_bookmark();
		break;
	case ACT_SAVE:
		do_save();
		break;
	case ACT_HIST:
		navigate("about:history", 0);
		break;
	case ACT_IMAGES:
		load_page_images();
		break;
	case ACT_READER:
		reader_toggle();
		break;
	case ACT_CLOUD:
		if (gCloudShown) {
			/* a second press goes back to the real page */
			gCloudShown = 0;
			if (gUrl[0])
				navigate(gUrl, 0);
			else
				show_home();
		} else {
			cloud_load(gUrl);
		}
		break;
	case ACT_FEED:
		do_feed();
		break;
	case ACT_LITE:
		do_lite();
		break;
	case ACT_OUTLINE:
		outline_open();
		break;
	case ACT_SETTINGS:
		navigate("about:settings", 1);
		break;
	case ACT_FILES:
		navigate("about:downloads", 1);
		break;
	case ACT_EXIT:
		gQuit = 1;
		break;
	default:
		break;
	}
}

/* Which control is under the finger? The action runs when the finger
 * lifts, so a press shows on the button first. */
static void touch_target(int x, int y)
{
	int i;

	gTouchBtn = -1;
	gTouchAddr = 0;
	gTouchTab = -1;
	gTouchRow = -1;
	if (gOutline) {
		for (i = 0; i < OUTLINE_ROWS; i++) {
			int idx = gOutlineTop + i;

			if (y >= 62 + i * 28 && y <= 62 + i * 28 + 25) {
				if (idx < gDoc.headCount)
					gTouchRow = idx;
				return;
			}
		}
		return;
	}
	if (x >= 6 && x <= 314 && y >= 8 && y <= 42) {
		gTouchAddr = 1;
		return;
	}
	if (gYtMode && y >= 64 && y <= 90) {
		if (x >= 6 && x < 66)
			gTouchTab = 0;
		else if (x < 126)
			gTouchTab = 1;
		else if (x < 186)
			gTouchTab = 2;
		else if (x < 246)
			gTouchTab = 3;
		else if (x <= 314)
			gTouchTab = 4;
		return;
	}
	for (i = 0; i < BUTTON_COUNT; i++) {
		const Button *b = &gButtons[i];

		if (x >= b->x && x <= b->x + b->w &&
		    y >= b->y && y <= b->y + b->h) {
			gTouchBtn = i;
			return;
		}
	}
}

/* The finger lifted without a drag: run the control it started on. */
static void touch_apply(void)
{
	if (gTouchQuiet)
		return;
	if (gOutline) {
		if (gTouchRow >= 0 && gDoc.heads[gTouchRow].line >= 0) {
			gOutline = 0;
			gScroll = gDoc.heads[gTouchRow].line;
			clamp_scroll();
			set_status(gDoc.heads[gTouchRow].text);
		} else {
			gOutline = 0;
		}
		return;
	}
	if (gTouchAddr) {
		ask_address();
		return;
	}
	if (gTouchTab >= 0) {
		yt_tab(gTouchTab);
		return;
	}
	if (gTouchBtn >= 0)
		do_action(gButtons[gTouchBtn].action);
}

static void touch_reset(void)
{
	gTouchActive = 0;
	gTouchBtn = -1;
	gTouchAddr = 0;
	gTouchTab = -1;
	gTouchRow = -1;
	gTouchDrag = 0;
}

/* The bottom screen as a touch pad: a drag scrolls the page at most three
 * lines a frame, and a quick drag adds a flick of at most three lines a
 * frame for six frames. */
#define TOUCH_LINE_PX 14
static void touch_scroll(u32 down, u32 held, u32 up)
{
	/* a finger that went down and up during a page load is not seen by
	 * this loop: no stale press and no jump of the new page */
	if (!(held & KEY_TOUCH) && !(up & KEY_TOUCH))
		touch_reset();
	if (down & KEY_TOUCH) {
		touchPosition tp;

		hidTouchRead(&tp);
		gTouchY = gTouchStartY = tp.py;
		gTouchPix = 0;
		gTouchDrag = 0;
		gTouchActive = 1;
		gFlickLeft = 0;
		gFlickStep = 0;
		touch_target(tp.px, tp.py);
	}
	if (gTouchActive && (held & KEY_TOUCH) && !(down & KEY_TOUCH)) {
		touchPosition tp;
		int dy;

		hidTouchRead(&tp);
		dy = gTouchY - tp.py;
		if (!gTouchDrag &&
		    (tp.py - gTouchStartY > 7 || gTouchStartY - tp.py > 7))
			gTouchDrag = 1;
		if (gTouchDrag && !gOutline) {
			int lines;

			gTouchPix += dy;
			lines = gTouchPix / TOUCH_LINE_PX;
			gTouchPix -= lines * TOUCH_LINE_PX;
			if (lines > 3)
				lines = 3;
			if (lines < -3)
				lines = -3;
			if (lines) {
				gScroll += lines;
				clamp_scroll();
			}
			gFlickStep = dy / TOUCH_LINE_PX;
			if (gFlickStep > 3)
				gFlickStep = 3;
			if (gFlickStep < -3)
				gFlickStep = -3;
		}
		gTouchY = tp.py;
	}
	if (up & KEY_TOUCH) {
		if (gTouchActive) {
			if (gTouchDrag) {
				if (gFlickStep)
					gFlickLeft = 6;
			} else {
				touch_apply();
			}
		}
		touch_reset();
		/* a tap that waited through a picture load ends here */
		gTouchQuiet = 0;
	}
	if (gFlickLeft > 0 && !(held & KEY_TOUCH)) {
		gScroll += gFlickStep;
		clamp_scroll();
		gFlickLeft--;
		if (!(gFlickLeft & 1)) {
			if (gFlickStep > 0)
				gFlickStep--;
			else if (gFlickStep < 0)
				gFlickStep++;
		}
	}
}

/* Keys of the outline overlay. The page behind it takes no key, so a
 * press never opens, reloads or scrolls the page by accident. */
static void outline_input(u32 down)
{
	int n = gDoc.headCount;
	int last = n > 0 ? n - 1 : 0;

	if (n <= 0) {
		gOutline = 0;
		return;
	}
	if (down & KEY_B) {
		gOutline = 0;
		set_status("Outline closed.");
		return;
	}
	if (down & (KEY_DOWN | KEY_UP)) {
		gOutlinePick += (down & KEY_DOWN) ? 1 : -1;
		if (gOutlinePick < 0)
			gOutlinePick = 0;
		if (gOutlinePick > last)
			gOutlinePick = last;
	}
	if (down & (KEY_L | KEY_ZL)) {
		gOutlineTop -= OUTLINE_ROWS;
		if (gOutlineTop < 0)
			gOutlineTop = 0;
		gOutlinePick = gOutlineTop;
	}
	if (down & (KEY_R | KEY_ZR)) {
		gOutlineTop += OUTLINE_ROWS;
		gOutlinePick = gOutlineTop;
	}
	/* keep the pick inside the six rows on the screen */
	if (gOutlinePick < gOutlineTop)
		gOutlineTop = gOutlinePick;
	if (gOutlinePick >= gOutlineTop + OUTLINE_ROWS)
		gOutlineTop = gOutlinePick - OUTLINE_ROWS + 1;
	if (gOutlineTop > last - OUTLINE_ROWS + 1)
		gOutlineTop = last - OUTLINE_ROWS + 1;
	if (gOutlineTop < 0)
		gOutlineTop = 0;
	if (down & KEY_A) {
		int line = gDoc.heads[gOutlinePick].line;

		gOutline = 0;
		if (line >= 0) {
			gScroll = line;
			clamp_scroll();
			set_status(gDoc.heads[gOutlinePick].text);
		}
	}
}

static void handle_input(void)
{
	u32 down = hidKeysDown();
	u32 held = hidKeysHeld();
	u32 up = hidKeysUp();
	u32 repeat = hidKeysDownRepeat();

	/* a key that came while a picture loaded runs now */
	if (gDeferredKeys) {
		down |= gDeferredKeys;
		gDeferredKeys = 0;
	}

	if (down & KEY_SELECT) {
		gQuit = 1;
		return;
	}
	/* The outline is a modal overlay: its own keys act, nothing behind
	 * it. A touch still reaches its rows through touch_scroll(). */
	if (gOutline) {
		outline_input(down);
		touch_scroll(down, held, up);
		return;
	}
	/* a tap that waited for a picture load runs now */
	if (gPendingTap >= 0) {
		int p = gPendingTap;

		gPendingTap = -1;
		if (p < 10)
			yt_tab(p);
		else if (p < 20 && p - 10 < BUTTON_COUNT)
			do_action(gButtons[p - 10].action);
		else
			ask_address();
		if (gQuit)
			return;
	}
	/* a fresh touch in the frame loop is a new tap, even after a picture
	 * load kept the last one out */
	if (down & KEY_TOUCH)
		gTouchQuiet = 0;
	touch_scroll(down, held, up);
	if (gQuit)
		return;

	if (down & KEY_START)
		ask_address();
	if (gQuit)
		return;

	if (down & KEY_B) {
		if (gOutline)
			gOutline = 0;
		else
			go_history(-1);
	}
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
	if (down & KEY_L) {
		if (gOutline) {
			gOutlineTop -= OUTLINE_ROWS;
			if (gOutlineTop < 0)
				gOutlineTop = 0;
		} else {
			select_link(-1);
		}
	}
	if (down & KEY_R) {
		if (gOutline) {
			gOutlineTop += OUTLINE_ROWS;
			if (gOutlineTop > gDoc.headCount - OUTLINE_ROWS)
				gOutlineTop = gDoc.headCount - OUTLINE_ROWS;
			if (gOutlineTop < 0)
				gOutlineTop = 0;
		} else {
			select_link(1);
		}
	}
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
/* sleep, wake and exit                                                */
/* ------------------------------------------------------------------ */

/* APT calls this on the main thread, so the same state as the frame loop
 * is in reach. A download cannot survive a sleep: the socket dies with
 * the radio, so it is ended before the console sleeps and the page can be
 * loaded again after the wake up. The sound is paused, and the first
 * request after a sleep opens a new connection. */
static void apt_hook_cb(APT_HookType hook, void *param)
{
	(void)param;
	switch (hook) {
	case APTHOOK_ONSUSPEND:
		gAsleep = 1;
		/* the visits that wait go to the card before the screen off */
		hist_flush(HIST_PATH);
		gHistWriteAt = 0;
		settings_flush();
		work_cancel(work_job());
		net_drop_connections();
		audio_suspend(1);
		break;
	case APTHOOK_ONRESTORE:
		if (gAsleep) {
			gAsleep = 0;
			audio_suspend(0);
			if (gDoc.lineCount > 0)
				set_status("Awake again. Touch RELOAD if a load stopped.");
		}
		break;
	case APTHOOK_ONEXIT:
		/* the home menu ends the app: no request may hold the exit */
		gQuit = 1;
		work_cancel(work_job());
		audio_suspend(1);
		break;
	default:
		break;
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

/* A run that was cut between remove and rename leaves the new file as
 * <path>.tmp. When the live file is gone, put the complete copy back. */
static void recover_tmp(const char *path)
{
	char tmp[192];
	struct stat st;

	if (!path || !path[0])
		return;
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	if (stat(path, &st) == 0)
		return;
	if (stat(tmp, &st) != 0 || st.st_size <= 0)
		return;
	rename(tmp, path);
}

/* The folders the app writes to. They are made once at startup, so a
 * later write never has to create one. */
static void app_dirs_init(void)
{
	mkdir("sdmc:/3ds", 0777);
	mkdir("sdmc:/3ds/browser3ds", 0777);
	mkdir(CACHE_DIR, 0777);
	mkdir(MEDIA_DIR, 0777);
	mkdir(SAVED_DIR, 0777);
}

int main(int argc, char **argv)
{
	int netError;
	int i;

	(void)argc;
	(void)argv;

	gfxInitDefault();
	/* The browser draws one picture for both eyes: the 3D slider is off, so
	 * the GPU does not make a second view that nothing shows. */
	gfxSet3D(false);
	/* needs to run before aptMainLoop and APT_CheckNew3DS */
	if (R_SUCCEEDED(aptInit()))
		gAptOwn = 1;
	C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
	C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
	C2D_Prepare();

	gTop = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
	gBot = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);

	gFrameBuf = C2D_TextBufNew(4096);
	gMeasureBuf = C2D_TextBufNew(1024);
	gLineBuf = C2D_TextBufNew(4096);
	gUiBuf = C2D_TextBufNew(2048);
	line_text_reset();
	memset(gUiKey, 0, sizeof(gUiKey));
	gUiCount = 0;
	if (!gFrameBuf || !gMeasureBuf || !gLineBuf || !gUiBuf) {
		C2D_Fini();
		C3D_Fini();
		gfxExit();
		return 1;
	}

	/* New 3DS and New 2DS XL: run the faster CPU mode for this app. On the
	 * older models the call does nothing. */
	osSetSpeedupEnable(true);

	/* sleep, wake up and exit run through one small hook */
	aptHook(&gAptCookie, apt_hook_cb, NULL);
	aptSetSleepAllowed(true);

	memset(&gDoc, 0, sizeof(gDoc));
	init_metrics();

	/* The plain text of a page goes to the SD card while it is cut into
	 * lines. That keeps the RAM free for a big page. */
	html_set_tmp_path("sdmc:/3ds/browser3ds/plain.tmp");
	/* A run that was cut left temp files behind: drop them now. */
	remove("sdmc:/3ds/browser3ds/plain.tmp");
	remove("sdmc:/3ds/browser3ds/page.html");

	/* cookies live in one small file, so a session lasts from page to page
	 * and from run to run */
	net_set_cookie_path(COOKIE_PATH);
	app_dirs_init();
	recover_tmp(SETTINGS_PATH);
	recover_tmp(MARKS_PATH);
	recover_tmp(HIST_PATH);
	recover_tmp(YT_HIST_PATH);
	recover_tmp(YT_SUBS_PATH);
	recover_tmp(SAVED_PATH);
	settings_load();
	/* YouTube mode: the API servers and the lists on the card */
	yt_apis_load();
	yt_list_load(YT_HIST_PATH, gYtHist, &gYtHistN);
	yt_list_load(YT_SUBS_PATH, gYtSubs, &gYtSubsN);

	cache_init();
	netError = net_init();
	if (netError == 0 && work_init() != 0)
		show_message("No extra core",
			     "The background thread did not start. "
			     "Pages still load, but the app does the work "
			     "on one core.");
	gAdMode = BLOCK_BASIC;
	block_load(SETTINGS_PATH, &gAdMode);
	html_set_block(gAdMode);
	if (netError != 0) {
		show_message("No network",
			     "The console could not start the network.\n"
			     "Connect to Wi-Fi and start the app again.");
	} else if (gHomeUrl[0] && home_is_web()) {
		/* the reader set a start page: open it */
		navigate(gHomeUrl, 0);
	} else {
		show_home();
	}

	{
		u64 frameStart = osGetTime();
		unsigned long long lastSig = 0;
		int first = 1;
		int skipped = 0;

	while (aptMainLoop() && !gQuit) {
		u64 frameEnd;
		unsigned long long sig;
		int touched;

		hidScanInput();
		handle_input();
		/* The pictures in view must keep loading while the page is
		 * calm: this runs on idle frames too, not only on drawn ones. */
		auto_load_visible();
		hist_tick();
		settings_tick();
		sig = screen_sig();
		touched = hidKeysDown() || hidKeysHeld() || hidKeysUp();
		/* The memory page shows live numbers: it draws every frame. */
		if (!first && !touched && sig == lastSig && !gLivePage) {
			skipped = 1;
			svcSleepThread(16000000LL);
			work_idle_tick();
			continue;
		}
		first = 0;
		lastSig = sig;
		draw_frame();
		work_idle_tick();
		frameEnd = osGetTime();
		{
			u32 dt = (u32)(frameEnd - frameStart);

			frameStart = frameEnd;
			/* a frame after an idle gap is not a frame time: the
			 * gap would make the rate look slow */
			if (!skipped && dt < 500) {
				gFrameMs10 = (int)(dt * 10u);
				gFrameAvg10 = gFrameAvg10 > 0 ?
					(gFrameAvg10 * 9 + gFrameMs10) / 10 :
					gFrameMs10;
			}
			skipped = 0;
		}
	}
	}

	aptUnhook(&gAptCookie);
	settings_flush();
	hist_flush(HIST_PATH);
	md_free();
	html_free(&gDoc);
	slots_destroy();
	audio_exit();
	cache_exit();
	{
		/* the network handle belongs to the worker: it goes only when
		 * the thread is really gone */
		int workerStopped = work_exit() == 0;

		img_arena_free();
		for (i = 0; i < gHistLen; i++)
			free(gHist[i]);
		if (workerStopped)
			net_exit();
	}

	C2D_TextBufDelete(gFrameBuf);
	C2D_TextBufDelete(gMeasureBuf);
	C2D_TextBufDelete(gLineBuf);
	C2D_TextBufDelete(gUiBuf);
	C2D_Fini();
	C3D_Fini();
	gfxExit();
	if (gAptOwn)
		aptExit();
	return 0;
}
