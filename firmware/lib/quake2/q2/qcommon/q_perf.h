#ifndef Q_PERF_H
#define Q_PERF_H
/* The port this engine is from times each frame's parts here; the Recon does it its own way (quake_port.c): `doom` on the
 * console says the milliseconds a picture that each took by itself, what it called in taken off. */
enum { PERF_REST, PERF_SERVER, PERF_GAME, PERF_CLIENT, PERF_RENDER, PERF_WORLD, PERF_EDGES, PERF_CACHE, PERF_SPANS, PERF_ALIAS,
	PERF_TRIS, PERF_PARTS, PERF_HUD, PERF_OUT, PERF_SOUND, PERF_ASSET, PERF_N };
#define perf_active				0
void Perf_Push (int slot);
void Perf_Pop (void);
#define Perf_Init()				((void)0)
#define Perf_Frame()			((void)0)
#define Perf_Count(ev, n)		((void)0)
#define Perf_EventCount(ev)		0
#define Perf_FrameDrawn()		((void)0)
#endif
