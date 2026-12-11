/*
 * work.c - the background worker.
 *
 * The New 3DS has a third core that an app may use. APT_SetAppCpuTimeLimit
 * asks the system for its share, and the worker thread runs on core 1. A
 * page download, a picture decode and an API answer then happen beside the
 * frame loop, and the top screen keeps drawing.
 *
 * The share follows the load: 80 percent while a job waits or runs, and 30
 * percent after ten quiet seconds, so the system has the time back when
 * the reader only shows a page. The next job lifts it again at once.
 *
 * The frame loop and its sound stay on core 0; the worker is pinned to
 * core 1, below both in priority. A long decode therefore cannot push a
 * frame aside on a New 3DS. An older model keeps one core, and the
 * priorities alone decide the order there.
 *
 * One job runs at a time. A LightLock guards the job state: the main thread
 * fills the job in, posts it and reads the answer; the worker only takes a
 * job that is ready and marks it done. The lock is held for a few stores,
 * never across a download or a decode.
 */
#include <3ds.h>
#include <stdio.h>
#include <string.h>

#include "img.h"
#include "net.h"
#include "work.h"

static WorkJob sJob;
static Thread sThread;
static LightEvent sWake;
static LightLock sLock;
static volatile int sQuit;
static int sCpuPercent;
static int sCpuSet = -1;   /* the share the app asked for last */
static int sCpuOk;         /* the system took the call: a New 3DS */
static int sCpuDropOk = 1; /* the quiet share is available */
static int sPinned;        /* the mask calls were taken */
static int sIdleFrames;    /* frames without a job, for the quiet drop */

/* Ask the system for a share of the third core. 80 percent while a job
 * waits or runs, 30 percent when the app has been quiet for a while, so
 * the system can use the time for everything else. Every call is checked:
 * an older model refuses it, and the app then keeps one core. */
static void cpu_apply(int pct)
{
	u32 got = 0;
	Result rc;

	if (!sCpuOk || pct == sCpuSet)
		return;
	rc = APT_SetAppCpuTimeLimit(pct);
	if (R_FAILED(rc)) {
		/* A quiet share the system refuses is not asked for again.
		 * A refused burst leaves the last share in place, so the next
		 * job tries the burst once more. */
		if (pct <= 30)
			sCpuDropOk = 0;
		return;
	}
	if (R_SUCCEEDED(APT_GetAppCpuTimeLimit(&got)))
		sCpuPercent = (int)got;
	sCpuSet = pct;
}

static void cpu_limit(void)
{
	bool isNew = false;
	u32 got = 0;

	sCpuPercent = 0;
	/* One core on an older model: there is no third core to ask for. */
	if (R_FAILED(APT_CheckNew3DS(&isNew)) || !isNew)
		return;
	if (R_FAILED(APT_SetAppCpuTimeLimit(80)))
		return;
	if (R_SUCCEEDED(APT_GetAppCpuTimeLimit(&got)))
		sCpuPercent = (int)got;
	else
		sCpuPercent = 80;
	sCpuSet = 80;
	sCpuOk = 1;
}

/* One byte per processor: 1 means the thread may run there. */
static Result pin_thread(Thread th, int core)
{
	u8 mask[3] = {0, 0, 0};

	if (!th || core < 0 || core > 2)
		return -1;
	mask[core] = 1;
	return svcSetThreadAffinityMask(threadGetHandle(th), mask, 3);
}

/* A picture: download it, decode it, fit it to the screen. The fitted
 * pixels wait in the job for the main thread, which puts them on the GPU.
 * The GPU work stays on the main thread. */
static int work_image(WorkJob *j)
{
	if (!j->isLocal) {
		if (net_download(j->url, j->path, j->maxBytes, &j->res) != 0)
			return -1;
	}
	if (img_load_fit_box(j->path, j->maxW > 0 ? j->maxW : IMG_TEX_W,
			     j->maxH > 0 ? j->maxH : IMG_TEX_H, &j->pic) != 0)
		return -2;
	return 0;
}

static void work_main(void *arg)
{
	(void)arg;

	for (;;) {
		LightEvent_Wait(&sWake);

		LightLock_Lock(&sLock);
		if (sQuit) {
			LightLock_Unlock(&sLock);
			break;
		}
		if (sJob.state != WORK_READY) {
			LightLock_Unlock(&sLock);
			continue;
		}
		if (sJob.cancel) {
			/* B came before the job started: no request at all */
			sJob.rc = -1;
			sJob.state = WORK_DONE;
			LightLock_Unlock(&sLock);
			continue;
		}
		sJob.state = WORK_RUNNING;
		LightLock_Unlock(&sLock);

		/* the worker must not read the keys: the main thread does */
		net_watch_input(0);
		switch (sJob.kind) {
		case WORK_PAGE:
			sJob.rc = net_fetch(sJob.url, &sJob.res);
			break;
		case WORK_IMAGE:
			sJob.rc = work_image(&sJob);
			break;
		case WORK_GET:
			sJob.rc = net_get(sJob.url, sJob.buf, sJob.cap,
					  sJob.timeoutSec);
			break;
		default:
			sJob.rc = -1;
			break;
		}
		net_watch_input(1);

		LightLock_Lock(&sLock);
		sJob.state = WORK_DONE;
		LightLock_Unlock(&sLock);
	}
	threadExit(0);
}

int work_init(void)
{
	cpu_limit();
	memset(&sJob, 0, sizeof(sJob));
	LightLock_Init(&sLock);
	LightEvent_Init(&sWake, RESET_ONESHOT);

	/* The worker sits below the frame loop and below the sound, so a long
	 * decode never holds a frame. Core 1 is the system core: the CPU time
	 * limit opens it. If that fails, the thread runs beside the frame loop
	 * on core 0. */
	sThread = threadCreate(work_main, NULL, 64 * 1024, 0x3C, 1, false);
	if (!sThread)
		sThread = threadCreate(work_main, NULL, 64 * 1024, 0x3C, 0, false);
	if (sThread && sCpuOk) {
		/* Ask the mask for the core outright, not just with the create
		 * hint. The system may refuse the call; the memory page says
		 * which answer came back. */
		sPinned = R_SUCCEEDED(pin_thread(sThread, 1)) &&
			  R_SUCCEEDED(pin_thread(threadGetCurrent(), 0));
		if (!sPinned)
			pin_thread(sThread, 0);
	}
	return sThread ? 0 : -1;
}

int work_exit(void)
{
	Thread th = sThread;
	Result rc;

	if (!th)
		return 0;
	LightLock_Lock(&sLock);
	sQuit = 1;
	sJob.cancel = 1;
	LightLock_Unlock(&sLock);
	work_cancel(&sJob);
	LightEvent_Signal(&sWake);
	/* a stuck transfer must not hold the exit for ever */
	rc = threadJoin(th, 10 * 1000 * 1000 * 1000ULL);
	sThread = NULL;
	img_arena_free();
	if (R_FAILED(rc)) {
		/* the thread is still in a system call: do not free it or its
		 * network handle under it */
		return -1;
	}
	threadFree(th);
	return 0;
}

WorkJob *work_job(void)
{
	return &sJob;
}

int work_state(WorkJob *job)
{
	int st;

	if (!job)
		return 0;
	LightLock_Lock(&sLock);
	st = job->state;
	LightLock_Unlock(&sLock);
	return st;
}

void work_post(WorkJob *job)
{
	if (!job || job != &sJob)
		return;
	LightLock_Lock(&sLock);
	job->state = WORK_READY;
	job->cancel = 0;
	LightLock_Unlock(&sLock);
	/* a job is a burst: lift the share before the worker wakes */
	sIdleFrames = 0;
	cpu_apply(80);
	LightEvent_Signal(&sWake);
}

void work_idle_tick(void)
{
	/* The state is read without the lock: it is a hint for the share,
	 * not a result, and a late reading only costs one frame of wait. */
	if (!sCpuOk || !sCpuDropOk || sCpuSet <= 30)
		return;
	if (sJob.state == WORK_READY || sJob.state == WORK_RUNNING ||
	    sJob.cancel) {
		sIdleFrames = 0;
		return;
	}
	if (++sIdleFrames < 600)
		return;
	sIdleFrames = 0;
	cpu_apply(30);
}

void work_cancel(WorkJob *job)
{
	if (!job || job != &sJob)
		return;
	job->cancel = 1;
	if (work_state(job) == WORK_RUNNING)
		net_cancel();
}

void work_applet_pause(void)
{
	WorkJob *job = &sJob;
	int st;
	int i;

	if (!sThread)
		return;
	LightLock_Lock(&sLock);
	st = job->state;
	if (st == WORK_READY || st == WORK_RUNNING)
		job->cancel = 1;
	LightLock_Unlock(&sLock);
	if (st != WORK_READY && st != WORK_RUNNING)
		return;
	if (st == WORK_RUNNING)
		net_cancel();
	/* a page read on a slow card can take a moment; 1 s is enough for
	 * an applet hand-over and a stuck transfer must not hold it */
	for (i = 0; i < 500 && job->state != WORK_DONE; i++)
		svcSleepThread(2000000LL);
	if (job->state == WORK_DONE)
		job->cancel = 0;
}

int work_cpu_percent(void)
{
	return sCpuPercent;
}

int work_pinned(void)
{
	return sPinned;
}

int work_ready(void)
{
	return sThread != NULL;
}
