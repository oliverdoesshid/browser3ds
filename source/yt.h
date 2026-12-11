/*
 * yt.h - YouTube pages without JavaScript.
 *
 * A YouTube watch page builds itself with scripts, so the browser would show
 * nothing. Instead the address is turned into a video id, the title and the
 * stream list are fetched from a small public API, and a plain text page is
 * built here. Opening one of the stream links starts the built in player.
 *
 * The JSON read is a small scanner that only looks for the keys we need. It
 * has no 3DS dependency, so a PC can test it with a saved answer.
 */
#ifndef BROWSER3DS_YT_H
#define BROWSER3DS_YT_H

#include <stddef.h>

#define YT_ID_MAX      24
#define YT_TITLE_MAX   160
#define YT_NAME_MAX    96
#define YT_URL_MAX     1400

/* Public API servers, in the order to try them. A server that is down or
 * behind a captcha is skipped. Piped and Invidious answer in a different
 * shape, so each entry says which one it is. */
typedef struct {
	const char *base;
	int invidious;
} YtApi;

extern const YtApi yt_apis[];
extern const int yt_api_count;

/* 1 when the address is a YouTube video page. Writes the video id. */
int yt_video_id(const char *url, char *out, size_t outSize);

/* 1 when the address is a YouTube search page. Writes the words, decoded. */
int yt_search_query(const char *url, char *out, size_t outSize);

/* 1 when the address belongs to a YouTube site, so the address bar can
 * send it to the built in pages. */
int yt_is_site(const char *url);

/* 1 when the address is the front page of a YouTube site. */
int yt_is_home(const char *url);

void yt_thumb_url(const char *id, char *out, size_t outSize);
void yt_oembed_url(const char *id, char *out, size_t outSize);
void yt_page_url(const char *id, char *out, size_t outSize);
void yt_api_video_url(const YtApi *api, const char *id, char *out, size_t outSize);
void yt_api_search_url(const YtApi *api, const char *words, char *out, size_t outSize);

/* First string value of a key in a JSON text. Returns 1 on success. */
int yt_json_string(const char *json, const char *key, char *out, size_t outSize);
/* First number value of a key. Returns 1 on success. */
int yt_json_number(const char *json, const char *key, long *out);

typedef struct {
	char url[YT_URL_MAX];
	char quality[24];
	int itag;
	int videoOnly;
	int height;
	int hasAudio;
} YtStream;

/* Collect the playable MP4 streams of a video answer, smallest first, with
 * one entry per quality. maxHeight 0 takes every size; a smaller number
 * keeps the picture sizes the decoder can take. Returns the count. */
int yt_streams(const char *json, YtStream *out, int max, int maxHeight);

/* The best sound track of a video answer (an M4A file). Returns 1 when one
 * was found. The player can not decode it, but it can be saved. */
int yt_audio_stream(const char *json, char *out, size_t outSize);

typedef struct {
	char id[YT_ID_MAX];
	char title[YT_TITLE_MAX];
	char author[YT_NAME_MAX];
	int seconds;
} YtItem;

/* Collect the videos of a search answer (both API shapes). */
int yt_search_items(const char *json, YtItem *out, int max);

/* The related videos of a video answer. */
int yt_related_items(const char *json, YtItem *out, int max);

/* The videos of a channel answer. */
int yt_channel_items(const char *json, YtItem *out, int max);

/* The channel id of a video answer (/channel/UC... or authorId). */
int yt_channel_id(const char *json, char *out, size_t outSize);

/* The description of a video answer. 1 when one was found. */
int yt_description(const char *json, char *out, size_t outSize);

/* The channel address for an API server. */
void yt_api_channel_url(const YtApi *api, const char *channelId, char *out,
			size_t outSize);

/* Second line of a search page, in words. */
void yt_duration_text(int seconds, char *out, size_t outSize);

/* Pages. Each returns the number of bytes written, or 0 when out is too
 * small. */
int yt_video_page(const char *id, const char *oembedJson, const char *streamJson,
		  int maxHeight, char *out, size_t cap);
int yt_channel_page(const char *channelId, const char *channelName,
		    const char *json, char *out, size_t cap);
int yt_search_page(const char *words, const char *streamJson, char *out, size_t cap);
int yt_home_page(char *out, size_t cap);
int yt_error_page(const char *title, const char *line, const char *detail,
		  char *out, size_t cap);

#endif
