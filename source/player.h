/*
 * player.h - play an MP4 file on the top screen.
 *
 * The 3DS has a hardware H.264 decoder (the MVD service), the same one the
 * Internet Browser uses. This player feeds it the video track of a saved MP4
 * and draws the frames. It does not decode sound: the console has no AAC
 * decoder that homebrew can reach, so the picture plays without it.
 */
#ifndef BROWSER3DS_PLAYER_H
#define BROWSER3DS_PLAYER_H

#include <3ds.h>
#include <citro3d.h>

/* Play the file. Returns 0 when it reached the end, 1 when the user stopped
 * it, -1 when the file has no video track, -2 when the decoder did not
 * start, -3 when the file could not be read, -4 when the decoder showed no
 * picture or stopped showing pictures for eight seconds,
 * picture at all (the stream stalled). */
int player_play(const char *path, const char *title, C3D_RenderTarget *top,
		C3D_RenderTarget *bot);

/* 1 when the console can start the decoder. Cheap after the first call. */
int player_available(void);

#endif
