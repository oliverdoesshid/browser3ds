/*
 * work.h - one background worker for the slow jobs.
 *
 * The app draws and reads the keys on the main thread. Downloads, the
 * decoding of pictures and the API answers go to this worker, so a long
 * transfer or a big JPEG no longer freezes a frame.
 *
 * One job runs at a time. The main thread fills the job in, posts it, and
 * waits with frames still drawn. B stops the job. The worker sleeps on an
 * event, so it uses no time between jobs.
 *
 * On a New 3DS the worker has its own core (1), the frame loop and the
 * sound share core 0, and the CPU share follows the load: 80 percent in a
 * job burst, 30 percent after ten quiet seconds.
 */
#ifndef BROWSER3DS_WORK_H
#define BROWSER3DS_WORK_H

#include <stddef.h>

#include "img.h"
#include "net.h"

typedef enum {
	WORK_NONE = 0,
	WORK_PAGE,  /* a page body into the page file */
	WORK_IMAGE, /* a picture: download, decode, fit for the screen */
	WORK_GET    /* a small answer (API data) into a buffer */
} WorkKind;

/* The life of a job. The worker moves it from READY to RUNNING and then
 * to DONE. The main thread only reads it. */
enum {
	WORK_READY = 1,
	WORK_RUNNING = 2,
	WORK_DONE = 3
};

typedef struct {
	WorkKind kind;
	volatile int state;
	volatile int cancel;

	/* what to do */
	char url[512];
	size_t maxBytes;
	long timeoutSec;

	/* WORK_GET: where the answer goes and its size */
	char *buf;
	size_t cap;

	/* results */
	NetResult res;   /* WORK_PAGE: the page body and its type */
	Img pic;         /* WORK_IMAGE: the fitted pixels for the GPU */
	int rc;          /* 0 when the job worked */

	/* what the worker needs on the way */
	char path[160];  /* the file of a picture on the card */
	int isLocal;     /* WORK_IMAGE: the picture is already on the card */
	int maxW;        /* WORK_IMAGE: the biggest texture, in pixels */
	int maxH;
} WorkJob;

/* Start the worker and give the app its New 3DS CPU share, up to 80
 * percent of the third core. Returns 0 when the thread runs. */
int work_init(void);
/* Stop the thread. Returns 0 when it stopped; -1 when it did not come
 * back in time (the app is leaving, and the network must stay untouched). */
int work_exit(void);

/* The one job slot. Fill it in while it is done, then post it. */
WorkJob *work_job(void);
void work_post(WorkJob *job);

/* The state of a job, read under the worker's lock. */
int work_state(WorkJob *job);

/* Stop a running job. The transfer ends at the next block of bytes. */
void work_cancel(WorkJob *job);

/* Stop a job for a system applet (the software keyboard) and let it go.
 * Only a job that is READY or RUNNING is cancelled; the call waits up to
 * 1 s for the worker to end it, then clears the cancel flag, so the idle
 * CPU share can still drop. */
void work_applet_pause(void);

/* Call every frame: after 600 frames (ten seconds) without a job the worker asks
 * for the smaller CPU share, so an idle page gives the time back. */
void work_idle_tick(void);

/* The CPU share the app has right now, in percent. 0 on an older model. */
int work_cpu_percent(void);

/* 1 when the system took the affinity mask for the worker and the frame
 * loop. Some versions ignore the call, and the app then runs by priority. */
int work_pinned(void);

/* 1 when the worker thread runs. Without it the app does the work on the
 * main thread. */
int work_ready(void);

#endif
