/*
 * yt.c - YouTube pages without JavaScript. See yt.h.
 */
#include "yt.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "url.h"

const YtApi yt_apis[] = {
	{ "https://api.piped.private.coffee", 0 },
	{ "https://yt.chocolatemoo53.com", 1 },
	{ "https://pipedapi.reallyaweso.me", 0 }
};
const int yt_api_count = (int)(sizeof(yt_apis) / sizeof(yt_apis[0]));

/* ------------------------------------------------------------------ */
/* small text helpers                                                  */
/* ------------------------------------------------------------------ */

static int is_id_char(char c)
{
	return isalnum((unsigned char)c) || c == '-' || c == '_';
}

static int starts_ci(const char *s, const char *pre)
{
	while (*pre) {
		if (tolower((unsigned char)*s) != tolower((unsigned char)*pre))
			return 0;
		s++;
		pre++;
	}
	return 1;
}

/* The host of an address, without "www.". Returns 0 when there is none. */
static int url_host(const char *url, const char **host, size_t *len)
{
	const char *p;

	if (!url)
		return 0;
	p = strstr(url, "://");
	if (!p)
		return 0;
	p += 3;
	if (!*p)
		return 0;
	*host = p;
	while (*p && *p != '/' && *p != '?' && *p != '#' && *p != ':')
		p++;
	*len = (size_t)(p - *host);
	if (*len > 4 && starts_ci(*host, "www.")) {
		*host += 4;
		*len -= 4;
	}
	return *len > 0;
}

static int host_is(const char *host, size_t len, const char *want)
{
	size_t n = strlen(want);

	return len == n && starts_ci(host, want);
}

int yt_is_home(const char *url)
{
	const char *h;
	size_t n;
	const char *path;

	if (!yt_is_site(url) || !url_host(url, &h, &n))
		return 0;
	path = url + n + (size_t)(h - url);
	if (*path == 0)
		return 1;
	if (*path != '/')
		return 0;
	path++;
	return *path == 0 || *path == '?' || *path == '#';
}

int yt_is_site(const char *url)
{
	const char *h;
	size_t n;

	if (!url_host(url, &h, &n))
		return 0;
	if (host_is(h, n, "youtu.be"))
		return 1;
	if (host_is(h, n, "youtube.com"))
		return 1;
	if (n > 11 && h[n - 12] == '.' && starts_ci(h + n - 11, "youtube.com"))
		return 1;
	if (host_is(h, n, "youtube-nocookie.com"))
		return 1;
	if (n > 20 && h[n - 21] == '.' && starts_ci(h + n - 20, "youtube-nocookie.com"))
		return 1;
	return 0;
}

/* Copy a video id out of s, stopping at anything that is not an id byte. */
static int take_id(const char *s, char *out, size_t outSize)
{
	size_t n = 0;

	if (!s || !out || outSize < 2)
		return 0;
	while (s[n] && is_id_char(s[n]) && n + 1 < outSize)
		n++;
	if (n < 5)
		return 0;
	memcpy(out, s, n);
	out[n] = 0;
	return 1;
}

/* The value of a query parameter, with %XX and '+' decoded. */
static int query_value(const char *url, const char *name, char *out, size_t outSize)
{
	const char *q = strchr(url, '?');
	size_t want = strlen(name);
	size_t o = 0;

	if (!q || !out || outSize < 2)
		return 0;
	q++;
	while (*q) {
		const char *end = q;

		while (*end && *end != '&' && *end != '#')
			end++;
		if ((size_t)(end - q) > want && q[want] == '=' && !strncmp(q, name, want)) {
			const char *v = q + want + 1;

			while (v < end && o + 1 < outSize) {
				if (*v == '%' && end - v > 2 && isxdigit((unsigned char)v[1]) &&
				    isxdigit((unsigned char)v[2])) {
					char hex[3];

					hex[0] = v[1];
					hex[1] = v[2];
					hex[2] = 0;
					out[o++] = (char)strtol(hex, NULL, 16);
					v += 3;
				} else if (*v == '+') {
					out[o++] = ' ';
					v++;
				} else {
					out[o++] = *v++;
				}
			}
			out[o] = 0;
			return 1;
		}
		if (*end == '&')
			end++;
		if (!*end || *end == '#')
			break;
		q = end;
	}
	return 0;
}

int yt_video_id(const char *url, char *out, size_t outSize)
{
	const char *h;
	size_t hn;
	const char *path;
	char id[YT_ID_MAX];

	if (!url || !out || outSize < 2)
		return 0;
	out[0] = 0;
	if (!yt_is_site(url) || !url_host(url, &h, &hn))
		return 0;
	path = url + hn + (size_t)(h - url);
	if (host_is(h, hn, "youtu.be")) {
		while (*path == '/')
			path++;
		if (take_id(path, id, sizeof(id))) {
			snprintf(out, outSize, "%s", id);
			return 1;
		}
		return 0;
	}
	/* a watch page keeps the id in the query */
	if (query_value(url, "v", id, sizeof(id))) {
		char clean[YT_ID_MAX];

		if (take_id(id, clean, sizeof(clean))) {
			snprintf(out, outSize, "%s", clean);
			return 1;
		}
	}
	/* /shorts/ID, /embed/ID, /live/ID, /v/ID, /e/ID */
	{
		static const char *pre[] = { "/shorts/", "/embed/", "/live/", "/v/", "/e/", NULL };
		int i;

		for (i = 0; pre[i]; i++) {
			if (starts_ci(path, pre[i]) && take_id(path + strlen(pre[i]), id, sizeof(id))) {
				snprintf(out, outSize, "%s", id);
				return 1;
			}
		}
	}
	return 0;
}

int yt_search_query(const char *url, char *out, size_t outSize)
{
	const char *h;
	size_t hn;
	const char *path;
	char words[256];

	if (!url || !out || outSize < 2)
		return 0;
	out[0] = 0;
	if (!url_host(url, &h, &hn) || !(strstr(url, "youtube")))
		return 0;
	path = url + hn + (size_t)(h - url);
	if (!strstr(path, "/results") && !strstr(path, "/search"))
		return 0;
	if (!query_value(url, "search_query", words, sizeof(words)) &&
	    !query_value(url, "q", words, sizeof(words)))
		return 0;
	if (!words[0])
		return 0;
	snprintf(out, outSize, "%s", words);
	return 1;
}

void yt_thumb_url(const char *id, char *out, size_t outSize)
{
	snprintf(out, outSize, "https://i.ytimg.com/vi/%s/mqdefault.jpg", id);
}

void yt_oembed_url(const char *id, char *out, size_t outSize)
{
	/* the watch address rides inside the query, so it is encoded here */
	char enc[2 * YT_ID_MAX + 64];
	size_t o = 0;
	const char *fmt = "https://www.youtube.com/watch?v=";
	const char *p;

	for (p = fmt; *p && o + 4 < sizeof(enc); p++)
		enc[o++] = *p;
	for (p = id; *p && o + 4 < sizeof(enc); p++) {
		unsigned char c = (unsigned char)*p;

		if (is_id_char((char)c))
			enc[o++] = (char)c;
		else
			o += (size_t)snprintf(enc + o, sizeof(enc) - o, "%%%02X", c);
	}
	enc[o] = 0;
	snprintf(out, outSize, "https://www.youtube.com/oembed?format=json&url=%s", enc);
}

void yt_page_url(const char *id, char *out, size_t outSize)
{
	char clean[YT_ID_MAX];
	size_t n = 0;

	if (!id || !out || outSize == 0)
		return;
	while (id[n] && n + 1 < sizeof(clean)) {
		clean[n] = id[n];
		n++;
	}
	clean[n] = 0;
	snprintf(out, outSize, "https://www.youtube.com/watch?v=%s", clean);
}

void yt_api_video_url(const YtApi *api, const char *id, char *out, size_t outSize)
{
	if (!api || !api->base)
		return;
	if (api->invidious)
		snprintf(out, outSize, "%s/api/v1/videos/%s", api->base, id);
	else
		snprintf(out, outSize, "%s/streams/%s", api->base, id);
}

void yt_api_search_url(const YtApi *api, const char *words, char *out, size_t outSize)
{
	char enc[512];
	size_t o = 0;
	const char *p;

	if (!api || !api->base || !words)
		return;
	for (p = words; *p && o + 4 < sizeof(enc); p++) {
		unsigned char c = (unsigned char)*p;

		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			enc[o++] = (char)c;
		} else if (c == ' ') {
			enc[o++] = '+';
		} else {
			o += (size_t)snprintf(enc + o, sizeof(enc) - o, "%%%02X", c);
		}
	}
	enc[o] = 0;
	if (api->invidious)
		snprintf(out, outSize, "%s/api/v1/search?type=video&q=%s", api->base, enc);
	else
		snprintf(out, outSize, "%s/search?filter=videos&q=%s", api->base, enc);
}

/* ------------------------------------------------------------------ */
/* JSON scan                                                           */
/* ------------------------------------------------------------------ */

static const char *skip_ws(const char *p)
{
	while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
		p++;
	return p;
}

/* p sits on a quote: return the byte after the closing quote. */
static const char *skip_string(const char *p)
{
	if (*p != '"')
		return p;
	p++;
	while (*p) {
		const char *q = p;

		/* copy nothing here: find the end of the plain run first */
		while (*q && *q != '"' && *q != '\\')
			q++;
		p = q;
		if (!*p)
			break;
		if (*p == '\\' && p[1])
			p += 2;
		else if (*p == '"')
			return p + 1;
		else
			p++;
	}
	return p;
}

static const char *skip_value(const char *p)
{
	p = skip_ws(p);
	if (*p == '"')
		return skip_string(p);
	if (*p == '{' || *p == '[') {
		char open = *p;
		char close = (open == '{') ? '}' : ']';
		int depth = 0;

		while (*p) {
			if (*p == '"') {
				p = skip_string(p);
				continue;
			}
			if (*p == open)
				depth++;
			else if (*p == close) {
				depth--;
				if (depth == 0)
					return p + 1;
			}
			p++;
		}
		return p;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ')
		p++;
	return p;
}

/* Find "key": inside [start,end). Returns the value start, or NULL. */
static const char *find_key(const char *start, const char *end, const char *key)
{
	size_t klen = strlen(key);
	const char *p = start;

	while (p && p < end) {
		p = memchr(p, '"', (size_t)(end - p));
		if (!p)
			return NULL;
		if ((size_t)(end - p) > klen + 2 &&
		    !strncmp(p + 1, key, klen) && p[1 + klen] == '"') {
			const char *v = skip_ws(p + klen + 2);

			if (*v == ':')
				return skip_ws(v + 1);
		}
		p = skip_string(p);
	}
	return NULL;
}

/* Decode a JSON string into out. Returns 1 when it fit. */
static int json_unescape(const char *p, const char *end, char *out, size_t outSize)
{
	size_t o = 0;

	if (outSize == 0)
		return 0;
	if (*p != '"')
		return 0;
	p++;
	while (p < end && *p && *p != '"') {
		unsigned char c;
		const char *run;

		/* A run with no escape goes over in one copy. A long
		 * description or an address is mostly such runs. */
		run = p;
		while (p < end && *p && *p != '"' && *p != '\\')
			p++;
		if (p > run) {
			size_t n = (size_t)(p - run);
			size_t room = outSize - o - 1;

			if (n > room)
				n = room;
			memcpy(out + o, run, n);
			o += n;
			continue;
		}
		if (p >= end || !*p || *p == '"')
			break;
		c = (unsigned char)*p;
		if (c == '\\' && p + 1 < end) {
			char e = p[1];

			p += 2;
			if (e == 'u' && p + 3 < end) {
				char hex[5];
				long v;

				memcpy(hex, p, 4);
				hex[4] = 0;
				v = strtol(hex, NULL, 16);
				p += 4;
				/* an emoji rides as two halves: join them into one
				 * four byte character */
				if (v >= 0xD800 && v <= 0xDBFF && p + 5 < end &&
				    p[0] == '\\' && p[1] == 'u') {
					char hex2[5];
					long lo;

					memcpy(hex2, p + 2, 4);
					hex2[4] = 0;
					lo = strtol(hex2, NULL, 16);
					if (lo >= 0xDC00 && lo <= 0xDFFF) {
						v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
						p += 6;
					} else {
						v = '?';
					}
				} else if (v >= 0xD800 && v <= 0xDFFF) {
					v = '?';
				}
				if (v < 0x80) {
					if (o + 1 < outSize)
						out[o++] = (char)v;
				} else if (v < 0x800) {
					if (o + 2 < outSize) {
						out[o++] = (char)(0xC0 | (v >> 6));
						out[o++] = (char)(0x80 | (v & 0x3F));
					}
				} else if (v < 0x10000) {
					if (o + 3 < outSize) {
						out[o++] = (char)(0xE0 | (v >> 12));
						out[o++] = (char)(0x80 | ((v >> 6) & 0x3F));
						out[o++] = (char)(0x80 | (v & 0x3F));
					}
				} else {
					if (o + 4 < outSize) {
						out[o++] = (char)(0xF0 | (v >> 18));
						out[o++] = (char)(0x80 | ((v >> 12) & 0x3F));
						out[o++] = (char)(0x80 | ((v >> 6) & 0x3F));
						out[o++] = (char)(0x80 | (v & 0x3F));
					}
				}
				continue;
			}
			switch (e) {
			case 'n': c = '\n'; break;
			case 't': c = '\t'; break;
			case 'r': c = '\r'; break;
			case 'b': c = ' '; break;
			case 'f': c = ' '; break;
			default: c = (unsigned char)e; break;
			}
		} else {
			p++;
		}
		if (o + 1 < outSize)
			out[o++] = (char)c;
	}
	out[o] = 0;
	return 1;
}

static int range_string(const char *start, const char *end, const char *key,
			char *out, size_t outSize)
{
	const char *v = find_key(start, end, key);

	if (!v || *v != '"')
		return 0;
	return json_unescape(v, end, out, outSize);
}

static int range_number(const char *start, const char *end, const char *key, long *out)
{
	const char *v = find_key(start, end, key);
	char *stop = NULL;
	long n;

	if (!v)
		return 0;
	if (*v == '"')
		v++;
	n = strtol(v, &stop, 10);
	if (stop == v)
		return 0;
	*out = n;
	return 1;
}

static int range_true(const char *start, const char *end, const char *key, int *out)
{
	const char *v = find_key(start, end, key);

	if (!v)
		return 0;
	*out = (*v == 't') ? 1 : 0;
	return 1;
}

int yt_json_string(const char *json, const char *key, char *out, size_t outSize)
{
	const char *end;
	const char *v;

	if (!json || !key || !out || outSize == 0)
		return 0;
	out[0] = 0;
	end = json + strlen(json);
	v = find_key(json, end, key);
	if (!v || *v != '"')
		return 0;
	return json_unescape(v, end, out, outSize);
}

int yt_json_number(const char *json, const char *key, long *out)
{
	if (!json || !key || !out)
		return 0;
	return range_number(json, json + strlen(json), key, out);
}

/* The array that follows "key". Returns the '[' or NULL. */
static const char *array_of(const char *start, const char *end, const char *key)
{
	const char *v = find_key(start, end, key);

	if (!v || *v != '[')
		return NULL;
	return v;
}

/* ------------------------------------------------------------------ */
/* streams and search results                                          */
/* ------------------------------------------------------------------ */

/* The picture size of the H.264 MP4 formats YouTube offers. -1 when the
 * format is not one the player takes. */
static int itag_height(long itag)
{
	switch (itag) {
	case 160: return 144;
	case 133: return 240;
	case 18:  return 360;
	case 134: return 360;
	case 135: return 480;
	case 22:  return 720;
	case 136: return 720;
	case 298: return 720;
	case 137: return 1080;
	case 299: return 1080;
	case 264: return 1440;
	default:  return -1;
	}
}

static int itag_has_audio(long itag)
{
	return itag == 18 || itag == 22;
}

/* Walk the objects of a JSON array, one at a time. The object is read in
 * place: the fields are all bounded by its end, so no 8 KiB copy per item
 * is needed, and a big answer costs one pass, not two. */
static void read_objects(const char *arr,
			 void (*fn)(const char *s, const char *e, void *ud), void *ud)
{
	const char *p;

	if (!arr)
		return;
	p = arr;
	while (*p) {
		if (*p == '{') {
			const char *e = skip_value(p);

			if (e <= p)
				break;
			fn(p, e, ud);
			p = e;
			continue;
		}
		if (*p == ']')
			break;
		p++;
	}
}

typedef struct {
	YtStream *list;
	int count;
	int max;
	int maxHeight;
} StreamCtx;

static void stream_item(const char *s, const char *e, void *ud)
{
	StreamCtx *c = (StreamCtx *)ud;
	YtStream st;
	long itag = 0;
	char type[64];
	int videoOnly = 0;
	int i;

	if (c->count >= c->max)
		return;
	memset(&st, 0, sizeof(st));
	if (!range_number(s, e, "itag", &itag) || itag <= 0)
		return;
	st.height = itag_height(itag);
	/* The player reads a complete progressive MP4 file only: the video
	 * only DASH pieces of YouTube do not play. */
	if (st.height < 0 || !itag_has_audio(itag))
		return;
	if (c->maxHeight > 0 && st.height > c->maxHeight)
		return;
	st.itag = (int)itag;
	st.hasAudio = itag_has_audio(itag);
	type[0] = 0;
	range_string(s, e, "mimeType", type, sizeof(type));
	if (type[0] && strncmp(type, "video/", 6) != 0)
		return;
	if (!range_string(s, e, "url", st.url, sizeof(st.url)) || st.url[0] == 0)
		return;
	if (!starts_ci(st.url, "http://") && !starts_ci(st.url, "https://"))
		return;
	if (!range_string(s, e, "qualityLabel", st.quality, sizeof(st.quality)) &&
	    !range_string(s, e, "quality", st.quality, sizeof(st.quality)))
		snprintf(st.quality, sizeof(st.quality), "%dp", st.height);
	if (range_true(s, e, "videoOnly", &videoOnly))
		st.videoOnly = videoOnly;

	/* one entry per picture size, and a stream with sound wins */
	for (i = 0; i < c->count; i++) {
		if (c->list[i].height == st.height) {
			if (st.hasAudio && !c->list[i].hasAudio)
				c->list[i] = st;
			return;
		}
	}
	c->list[c->count++] = st;
}

int yt_streams(const char *json, YtStream *out, int max, int maxHeight)
{
	StreamCtx c;
	const char *end;
	const char *arr;
	int i, j;

	if (!json || !out || max <= 0)
		return 0;
	memset(out, 0, sizeof(YtStream) * (size_t)max);
	c.list = out;
	c.count = 0;
	c.max = max;
	c.maxHeight = maxHeight;
	end = json + strlen(json);

	/* Piped keeps every stream in one list, Invidious splits the muxed
	 * ones from the video only ones */
	arr = array_of(json, end, "videoStreams");
	if (arr)
		read_objects(arr, stream_item, &c);
	if (c.count == 0) {
		arr = array_of(json, end, "formatStreams");
		if (arr)
			read_objects(arr, stream_item, &c);
	}
	if (c.count == 0) {
		arr = array_of(json, end, "adaptiveFormats");
		if (arr)
			read_objects(arr, stream_item, &c);
	}

	/* smallest picture first: less to download, quicker to start */
	for (i = 1; i < c.count; i++) {
		YtStream key = out[i];

		j = i - 1;
		while (j >= 0 && out[j].height > key.height) {
			out[j + 1] = out[j];
			j--;
		}
		out[j + 1] = key;
	}
	return c.count;
}

/* The sound track: 140 is 128 kbit AAC, the best of the small ones. */
typedef struct {
	char url[YT_URL_MAX];
	int best;
} AudioCtx;

static void audio_item(const char *s, const char *e, void *ud)
{
	AudioCtx *c = (AudioCtx *)ud;
	long itag = 0;
	char type[64];
	int rank = 0;

	if (!range_number(s, e, "itag", &itag) || itag <= 0)
		return;
	switch (itag) {
	case 140: rank = 4; break;
	case 139: rank = 3; break;
	case 141: rank = 2; break;
	case 251: rank = 1; break;
	default: return;
	}
	if (rank <= c->best)
		return;
	type[0] = 0;
	range_string(s, e, "mimeType", type, sizeof(type));
	if (type[0] && strncmp(type, "audio/", 6) != 0)
		return;
	if (!range_string(s, e, "url", c->url, sizeof(c->url)) || !c->url[0])
		return;
	c->best = rank;
}

int yt_audio_stream(const char *json, char *out, size_t outSize)
{
	AudioCtx c;
	const char *end;
	const char *arr;

	if (!json || !out || outSize < 2)
		return 0;
	out[0] = 0;
	memset(&c, 0, sizeof(c));
	end = json + strlen(json);
	arr = array_of(json, end, "audioStreams");
	if (arr)
		read_objects(arr, audio_item, &c);
	if (c.best == 0) {
		arr = array_of(json, end, "adaptiveFormats");
		if (arr)
			read_objects(arr, audio_item, &c);
	}
	if (c.best == 0)
		return 0;
	snprintf(out, outSize, "%s", c.url);
	return 1;
}

typedef struct {
	YtItem *list;
	int count;
	int max;
} ItemCtx;

static void search_item(const char *s, const char *e, void *ud)
{
	ItemCtx *c = (ItemCtx *)ud;
	YtItem it;
	char type[32];
	char url[256];
	long secs = 0;
	int i;

	if (c->count >= c->max)
		return;
	memset(&it, 0, sizeof(it));
	type[0] = 0;
	range_string(s, e, "type", type, sizeof(type));
	if (type[0] && strcmp(type, "video") != 0 && strcmp(type, "stream") != 0)
		return;

	if (!range_string(s, e, "videoId", it.id, sizeof(it.id))) {
		url[0] = 0;
		if (!range_string(s, e, "url", url, sizeof(url)))
			return;
		{
			const char *v = strstr(url, "v=");

			if (!v || !take_id(v + 2, it.id, sizeof(it.id)))
				return;
		}
	}
	if (!it.id[0])
		return;
	if (!range_string(s, e, "title", it.title, sizeof(it.title)) || !it.title[0])
		return;
	if (!range_string(s, e, "author", it.author, sizeof(it.author)) &&
	    !range_string(s, e, "uploaderName", it.author, sizeof(it.author)) &&
	    !range_string(s, e, "uploader", it.author, sizeof(it.author)))
		it.author[0] = 0;
	if (!range_number(s, e, "lengthSeconds", &secs) &&
	    !range_number(s, e, "duration", &secs))
		secs = 0;
	/* the answer is not trusted: a wild number must not wrap the int */
	if (secs < 0)
		secs = 0;
	if (secs > 86400)
		secs = 86400;
	it.seconds = (int)secs;

	for (i = 0; i < c->count; i++) {
		if (strcmp(c->list[i].id, it.id) == 0)
			return;
	}
	c->list[c->count++] = it;
}

int yt_search_items(const char *json, YtItem *out, int max)
{
	ItemCtx c;
	const char *end;
	const char *p;
	const char *arr = NULL;

	if (!json || !out || max <= 0)
		return 0;
	memset(out, 0, sizeof(YtItem) * (size_t)max);
	c.list = out;
	c.count = 0;
	c.max = max;
	end = json + strlen(json);
	p = skip_ws(json);
	if (*p == '[')
		arr = p; /* Invidious answers with a bare list */
	else
		arr = array_of(json, end, "items");
	read_objects(arr, search_item, &c);
	return c.count;
}

int yt_related_items(const char *json, YtItem *out, int max)
{
	ItemCtx c;
	const char *end;
	const char *arr;

	if (!json || !out || max <= 0)
		return 0;
	memset(out, 0, sizeof(YtItem) * (size_t)max);
	c.list = out;
	c.count = 0;
	c.max = max;
	end = json + strlen(json);
	arr = array_of(json, end, "relatedStreams");
	if (!arr)
		arr = array_of(json, end, "recommendedVideos");
	read_objects(arr, search_item, &c);
	return c.count;
}

int yt_channel_items(const char *json, YtItem *out, int max)
{
	ItemCtx c;
	const char *end;
	const char *arr;

	if (!json || !out || max <= 0)
		return 0;
	memset(out, 0, sizeof(YtItem) * (size_t)max);
	c.list = out;
	c.count = 0;
	c.max = max;
	end = json + strlen(json);
	arr = array_of(json, end, "videos");
	if (!arr)
		arr = array_of(json, end, "relatedStreams");
	read_objects(arr, search_item, &c);
	return c.count;
}

int yt_channel_id(const char *json, char *out, size_t outSize)
{
	const char *end;
	char url[256];

	if (!json || !out || outSize < 2)
		return 0;
	out[0] = 0;
	end = json + strlen(json);
	if (range_string(json, end, "authorId", out, outSize) && out[0])
		return 1;
	url[0] = 0;
	if (range_string(json, end, "uploaderUrl", url, sizeof(url))) {
		const char *p = strstr(url, "/channel/");

		if (p && take_id(p + 9, out, outSize))
			return 1;
	}
	out[0] = 0;
	return 0;
}

int yt_description(const char *json, char *out, size_t outSize)
{
	const char *end;

	if (!json || !out || outSize < 2)
		return 0;
	out[0] = 0;
	end = json + strlen(json);
	if (!range_string(json, end, "description", out, outSize) || !out[0])
		return 0;
	return 1;
}

void yt_api_channel_url(const YtApi *api, const char *channelId, char *out,
			size_t outSize)
{
	if (!api || !api->base || !channelId)
		return;
	if (api->invidious)
		snprintf(out, outSize, "%s/api/v1/channels/%s/videos", api->base,
			 channelId);
	else
		snprintf(out, outSize, "%s/channel/%s", api->base, channelId);
}

void yt_duration_text(int seconds, char *out, size_t outSize)
{
	if (!out || outSize == 0)
		return;
	if (seconds <= 0) {
		out[0] = 0;
		return;
	}
	if (seconds >= 3600)
		snprintf(out, outSize, "%d:%02d:%02d", seconds / 3600,
			 (seconds / 60) % 60, seconds % 60);
	else
		snprintf(out, outSize, "%d:%02d", seconds / 60, seconds % 60);
}

/* ------------------------------------------------------------------ */
/* pages                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
	char *p;
	size_t cap;
	size_t len;
	int over;
} Wr;

static void wr_raw(Wr *w, const char *s)
{
	size_t n;

	if (w->over || !s)
		return;
	n = strlen(s);
	if (w->len + n + 1 > w->cap) {
		w->over = 1;
		return;
	}
	memcpy(w->p + w->len, s, n + 1);
	w->len += n;
}

static void wr_fmt(Wr *w, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (w->over)
		return;
	va_start(ap, fmt);
	n = vsnprintf(w->p + w->len, w->cap - w->len, fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= w->cap - w->len) {
		w->over = 1;
		return;
	}
	w->len += (size_t)n;
}

/* Text with the HTML marks escaped, so a title can not break the page. */
static void wr_html(Wr *w, const char *s)
{
	if (!s)
		return;
	for (; *s; s++) {
		switch (*s) {
		case '&': wr_raw(w, "&amp;"); break;
		case '<': wr_raw(w, "&lt;"); break;
		case '>': wr_raw(w, "&gt;"); break;
		case '"': wr_raw(w, "&quot;"); break;
		default: {
			char one[2];

			one[0] = *s;
			one[1] = 0;
			wr_raw(w, one);
			break;
		}
		}
	}
}

/* 1234567 -> "1,234,567" */
static void group_digits(long n, char *out, size_t outSize)
{
	char raw[32];
	char rev[40];
	int len;
	int o = 0;
	int i;

	snprintf(raw, sizeof(raw), "%ld", n < 0 ? -n : n);
	len = (int)strlen(raw);
	for (i = len - 1; i >= 0; i--) {
		rev[o++] = raw[i];
		if ((len - i) % 3 == 0 && i > 0)
			rev[o++] = ',';
	}
	rev[o] = 0;
	for (i = 0; i < o && (size_t)i + 1 < outSize; i++)
		out[i] = rev[o - 1 - i];
	out[i] = 0;
}

/* A description is HTML: keep the words, drop the tags. */
static void yt_plain(const char *in, char *out, size_t outSize)
{
	size_t o = 0;

	if (!out || outSize == 0)
		return;
	out[0] = 0;
	for (; in && *in && o + 1 < outSize; ) {
		if (*in == '<') {
			while (*in && *in != '>')
				in++;
			if (*in == '>')
				in++;
			if (o > 0 && out[o - 1] != ' ')
				out[o++] = ' ';
			continue;
		}
		if (strncmp(in, "&lt;", 4) == 0) { out[o++] = '<'; in += 4; continue; }
		if (strncmp(in, "&gt;", 4) == 0) { out[o++] = '>'; in += 4; continue; }
		if (strncmp(in, "&amp;", 5) == 0) { out[o++] = '&'; in += 5; continue; }
		if (strncmp(in, "&quot;", 6) == 0) { out[o++] = '"'; in += 6; continue; }
		if (strncmp(in, "&#39;", 5) == 0) { out[o++] = 39; in += 5; continue; }
		out[o++] = *in++;
	}
	out[o] = 0;
}

/* Only the video detail view calls this. A feed (search, home, subs,
 * history) is built from its item list alone, so no feed parses a full
 * description or a related-video list. */
int yt_video_page(const char *id, const char *oembedJson, const char *streamJson,
		  int maxHeight, char *out, size_t cap)
{
	Wr w;
	static YtStream list[8];
	static YtItem rel[12];
	int count;
	int relCount = 0;
	char title[YT_TITLE_MAX];
	char author[YT_NAME_MAX];
	char desc[900];
	char plain[900];
	char chan[64];
	char thumb[256];
	char page[256];
	char dur[16];
	char enc[2 * YT_NAME_MAX];
	char audio[YT_URL_MAX];
	long secs = 0;
	long views = 0;
	int i;

	if (!id || !out || cap < 256)
		return 0;
	memset(&w, 0, sizeof(w));
	w.p = out;
	w.cap = cap;

	title[0] = 0;
	author[0] = 0;
	desc[0] = 0;
	chan[0] = 0;
	if (oembedJson) {
		yt_json_string(oembedJson, "title", title, sizeof(title));
		yt_json_string(oembedJson, "author_name", author, sizeof(author));
	}
	if (!title[0] && streamJson)
		yt_json_string(streamJson, "title", title, sizeof(title));
	if (!author[0] && streamJson)
		yt_json_string(streamJson, "uploader", author, sizeof(author));
	if (!title[0])
		snprintf(title, sizeof(title), "YouTube video");
	if (streamJson) {
		if (!yt_json_number(streamJson, "duration", &secs))
			yt_json_number(streamJson, "lengthSeconds", &secs);
		if (!yt_json_number(streamJson, "views", &views))
			yt_json_number(streamJson, "viewCount", &views);
		yt_channel_id(streamJson, chan, sizeof(chan));
		yt_description(streamJson, desc, sizeof(desc));
		relCount = yt_related_items(streamJson, rel, 10);
	}
	yt_duration_text((int)secs, dur, sizeof(dur));
	yt_thumb_url(id, thumb, sizeof(thumb));
	yt_page_url(id, page, sizeof(page));

	wr_raw(&w, "<title>");
	wr_html(&w, title);
	wr_raw(&w, "</title><h3>");
	wr_html(&w, title);
	wr_raw(&w, "</h3><p>");
	if (author[0]) {
		wr_html(&w, author);
		wr_raw(&w, " &middot; ");
	}
	if (dur[0]) {
		wr_raw(&w, dur);
		wr_raw(&w, " &middot; ");
	}
	if (views > 0) {
		char num[40];

		group_digits(views, num, sizeof(num));
		wr_raw(&w, num);
		wr_raw(&w, " views");
	} else {
		wr_raw(&w, "YouTube");
	}
	wr_raw(&w, "</p><p><img src=\"");
	wr_html(&w, thumb);
	wr_raw(&w, "\" alt=\"Thumbnail\"><br><a href=\"");
	wr_html(&w, thumb);
	wr_raw(&w, "\">Show the thumbnail</a> (picture viewer)</p>");

	/* the channel: one touch stores it on the card */
	if (chan[0]) {
		url_encode_component(author[0] ? author : "A channel", enc, sizeof(enc));
		wr_raw(&w, "<p><a href=\"about:yt-sub?c=");
		wr_html(&w, chan);
		wr_raw(&w, "&amp;n=");
		wr_html(&w, enc);
		wr_raw(&w, "\">Subscribe to ");
		wr_html(&w, author[0] ? author : "this channel");
		wr_raw(&w, "</a> &middot; <a href=\"about:yt-channel?id=");
		wr_html(&w, chan);
		wr_raw(&w, "&amp;n=");
		wr_html(&w, enc);
		wr_raw(&w, "\">The channel&#39;s videos</a></p>");
	}

	count = streamJson ? yt_streams(streamJson, list, 8, maxHeight) : 0;
	if (count > 0) {
		wr_raw(&w, "<h3>Play</h3><ul>");
		for (i = 0; i < count; i++) {
			wr_raw(&w, "<li><a href=\"about:play?i=");
			wr_fmt(&w, "%d", i);
			wr_raw(&w, "\">");
			wr_html(&w, list[i].quality);
			wr_raw(&w, "</a> MP4");
			if (list[i].hasAudio)
				wr_raw(&w, " (picture and sound track)");
			wr_raw(&w, " &middot; <a href=\"about:yt-save?i=");
			wr_fmt(&w, "%d", i);
			wr_raw(&w, "\">save</a></li>");
		}
		wr_raw(&w, "</ul>");
		wr_raw(&w, "<p>The picture plays on the top screen. "
			   "A pauses, B stops, LEFT / RIGHT jumps 10 seconds. "
			   "The sound is not played: this browser has no AAC decoder.</p>");
	} else {
		wr_raw(&w, "<h3>Play</h3><p>No playable stream was found. The quality "
			   "setting may be too low: this browser plays a "
			   "complete H.264 MP4 file, 360p at most. The public "
			   "API may also be down or busy.</p>");
	}
	if (streamJson && yt_audio_stream(streamJson, audio, sizeof(audio)))
		wr_raw(&w, "<p><a href=\"about:audio\">Save the sound track</a> "
			   "(M4A file, for another player)</p>");

	if (desc[0]) {
		yt_plain(desc, plain, sizeof(plain));
		if (plain[0]) {
			wr_raw(&w, "<h3>About</h3><p>");
			wr_html(&w, plain);
			wr_raw(&w, "</p>");
		}
	}
	if (relCount > 0) {
		int shown = 0;

		wr_raw(&w, "<h3>Related</h3><ul>");
		for (i = 0; i < relCount && shown < 10; i++) {
			char relPage[256];
			char relDur[16];

			if (!rel[i].id[0] || strcmp(rel[i].id, id) == 0)
				continue;
			yt_page_url(rel[i].id, relPage, sizeof(relPage));
			yt_duration_text(rel[i].seconds, relDur, sizeof(relDur));
			wr_raw(&w, "<li><a href=\"");
			wr_html(&w, relPage);
			wr_raw(&w, "\">");
			wr_html(&w, rel[i].title);
			wr_raw(&w, "</a>");
			if (rel[i].author[0] || relDur[0]) {
				wr_raw(&w, " (");
				if (rel[i].author[0]) {
					wr_html(&w, rel[i].author);
					if (relDur[0])
						wr_raw(&w, ", ");
				}
				if (relDur[0])
					wr_raw(&w, relDur);
				wr_raw(&w, ")");
			}
			wr_raw(&w, "</li>");
			shown++;
		}
		wr_raw(&w, "</ul>");
	}
	wr_raw(&w, "<p><a href=\"about:yt-subs\">Subscriptions</a> &middot; "
		   "<a href=\"about:yt-history\">History</a> &middot; "
		   "<a href=\"about:ytsearch\">Search YouTube</a> &middot; "
		   "<a href=\"");
	wr_html(&w, page);
	wr_raw(&w, "\">Open the YouTube page</a></p>");
	if (w.over)
		return 0;
	return (int)w.len;
}
int yt_channel_page(const char *channelId, const char *channelName,
		    const char *json, char *out, size_t cap)
{
	Wr w;
	static YtItem list[30];
	int count;
	int i;
	char page[256];

	if (!out || cap < 256)
		return 0;
	memset(&w, 0, sizeof(w));
	w.p = out;
	w.cap = cap;
	count = json ? yt_channel_items(json, list, 30) : 0;
	snprintf(page, sizeof(page), "https://www.youtube.com/channel/%s",
		 channelId ? channelId : "");
	wr_raw(&w, "<title>");
	wr_html(&w, channelName && channelName[0] ? channelName : "YouTube channel");
	wr_raw(&w, "</title><h3>");
	wr_html(&w, channelName && channelName[0] ? channelName : "YouTube channel");
	wr_raw(&w, "</h3>");
	if (count == 0) {
		wr_raw(&w, "<p>No videos. The public API may be down or busy.</p>");
	} else {
		wr_raw(&w, "<ul>");
		for (i = 0; i < count; i++) {
			char item[256];
			char dur[16];

			if (!list[i].id[0])
				continue;
			yt_page_url(list[i].id, item, sizeof(item));
			yt_duration_text(list[i].seconds, dur, sizeof(dur));
			wr_raw(&w, "<li><a href=\"");
			wr_html(&w, item);
			wr_raw(&w, "\">");
			wr_html(&w, list[i].title);
			wr_raw(&w, "</a>");
			if (dur[0]) {
				wr_raw(&w, " (");
				wr_raw(&w, dur);
				wr_raw(&w, ")");
			}
			wr_raw(&w, "</li>");
		}
		wr_raw(&w, "</ul>");
	}
	wr_raw(&w, "<p><a href=\"about:youtube\">YouTube home</a> &middot; "
		   "<a href=\"about:ytsearch\">Search YouTube</a> &middot; "
		   "<a href=\"about:yt-subs\">Subscriptions</a> &middot; "
		   "<a href=\"");
	wr_html(&w, page);
	wr_raw(&w, "\">Open the channel on YouTube</a></p>");
	if (w.over)
		return 0;
	return (int)w.len;
}

int yt_search_page(const char *words, const char *streamJson, char *out, size_t cap)
{
	Wr w;
	static YtItem list[20];
	int count;
	int i;

	if (!out || cap < 256)
		return 0;
	memset(&w, 0, sizeof(w));
	w.p = out;
	w.cap = cap;

	wr_raw(&w, "<title>YouTube search</title><h3>YouTube: ");
	wr_html(&w, words ? words : "");
	wr_raw(&w, "</h3>");
	count = streamJson ? yt_search_items(streamJson, list, 20) : 0;
	if (count == 0) {
		wr_raw(&w, "<p>No results. The public API may be down or busy.</p>");
	} else {
		wr_raw(&w, "<ul>");
		for (i = 0; i < count; i++) {
			char dur[16];
			char page[256];

			yt_duration_text(list[i].seconds, dur, sizeof(dur));
			yt_page_url(list[i].id, page, sizeof(page));
			wr_raw(&w, "<li><a href=\"");
			wr_html(&w, page);
			wr_raw(&w, "\">");
			wr_html(&w, list[i].title);
			wr_raw(&w, "</a>");
			if (list[i].author[0] || dur[0]) {
				wr_raw(&w, " (");
				if (list[i].author[0]) {
					wr_html(&w, list[i].author);
					if (dur[0])
						wr_raw(&w, ", ");
				}
				if (dur[0])
					wr_raw(&w, dur);
				wr_raw(&w, ")");
			}
			wr_raw(&w, "</li>");
		}
		wr_raw(&w, "</ul>");
	}
	wr_raw(&w, "<p><a href=\"about:ytsearch\">Search again</a> &middot; "
		   "<a href=\"about:yt-subs\">Subscriptions</a> &middot; "
		   "<a href=\"about:yt-history\">History</a> &middot; "
		   "<a href=\"about:youtube\">YouTube home</a></p>");
	if (w.over)
		return 0;
	return (int)w.len;
}

int yt_home_page(char *out, size_t cap)
{
	Wr w;

	if (!out || cap < 256)
		return 0;
	memset(&w, 0, sizeof(w));
	w.p = out;
	w.cap = cap;
	wr_raw(&w, "<title>YouTube</title><h3>YouTube</h3>"
		   "<p>YouTube without scripts. The tabs on the bottom screen "
		   "switch between this page, a search, your subscriptions and "
		   "your history. The browser builds each one from a small "
		   "public API, so no YouTube page loads.</p>"
		   "<ul>"
		   "<li><a href=\"about:ytsearch\">Search YouTube</a></li>"
		   "<li><a href=\"about:yt-subs\">Subscriptions</a> "
		   "(saved on the SD card)</li>"
		   "<li><a href=\"about:yt-history\">History</a> "
		   "(saved on the SD card)</li>"
		   "<li><a href=\"https://www.youtube.com/watch?v=dQw4w9WgXcQ\">"
		   "A test video</a></li>"
		   "</ul>"
		   "<p>The picture plays with the built in player. A pauses, "
		   "B stops, LEFT / RIGHT jumps 10 seconds. The sound is not "
		   "played. The quality and the API servers are set on the "
		   "settings page.</p>");
	if (w.over)
		return 0;
	return (int)w.len;
}

int yt_error_page(const char *title, const char *line, const char *detail,
		  char *out, size_t cap)
{
	Wr w;

	if (!out || cap < 128)
		return 0;
	memset(&w, 0, sizeof(w));
	w.p = out;
	w.cap = cap;
	wr_raw(&w, "<title>");
	wr_html(&w, title);
	wr_raw(&w, "</title><h3>");
	wr_html(&w, title);
	wr_raw(&w, "</h3><p>");
	wr_html(&w, line);
	wr_raw(&w, "</p>");
	if (detail && detail[0]) {
		wr_raw(&w, "<p>");
		wr_html(&w, detail);
		wr_raw(&w, "</p>");
	}
	wr_raw(&w, "<p><a href=\"about:youtube\">YouTube home</a></p>");
	if (w.over)
		return 0;
	return (int)w.len;
}
