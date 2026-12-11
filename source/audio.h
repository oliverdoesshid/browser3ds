/*
 * audio.h - play a WAV file with the console sound system (ndsp).
 *
 * The DSP plays PCM16. A background thread reads the file and turns it into
 * stereo 16 bit samples in the linear memory area; the main thread hands the
 * filled buffers to ndsp one at a time, so the picture and the buttons never
 * wait for the card.
 */
#ifndef BROWSER3DS_AUDIO_H
#define BROWSER3DS_AUDIO_H

#include <3ds.h>
#include <citro3d.h>

/* Play the file. Returns 0 when it reached the end, 1 when the user stopped
 * it, -1 when the file is not a PCM WAV file (8 or 16 bit, mono or stereo,
 * 4000 to 48000 Hz), -2 when the sound system did not start, -3 when the
 * file could not be read. */
int audio_play(const char *path, const char *title, C3D_RenderTarget *top,
	       C3D_RenderTarget *bot);

/* Stop the DSP for a sleep (on=1) and start it again after the wake up
 * (on=0). Does nothing when no sound plays. */
void audio_suspend(int on);

/* Give the sound ring back to linear RAM. Call it once, at the end of
 * the run, when no sound plays. */
void audio_exit(void);

#endif
