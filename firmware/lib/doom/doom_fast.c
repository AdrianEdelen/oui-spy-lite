/* doom_fast.c - some of the engine's functions as the Recon has them (doom_port.c lets these take the place
 * of PureDOOM.h's). */
#if defined(RB_DOOM) && RB_DOOM

#include <stdint.h>
#include <string.h>

/* a / b in 16.16. The engine's does it in double, which the S3 has no hardware for; whole numbers give the
 * same (14,000 tics of the title's games and of play, not one different). FixedDiv() sends on only what
 * fits. */
int FixedDiv2(int a, int b)
{
    return (int)(((int64_t)a * 65536) / b);
}

/* The engine's go a byte at a time. */
void *doom_memset(void *to, int v, int n) { return memset(to, v, n > 0 ? (size_t)n : 0); }
void *doom_memcpy(void *to, const void *from, int n) { return memcpy(to, from, n > 0 ? (size_t)n : 0); }

/* A piece of the game file by its name: doom_port.c's. */
int doom_lump(const char *name);
int W_CheckNumForName(char *name) { return doom_lump(name); }

/* The volume tables of the engine's own mixer, which is not used: 128 KB (doom_window.ld leaves their place
 * empty). */
void I_SetChannels(void) {}

/* The network's, which the engine looks at four times while it draws a picture. With nobody on a network it
 * still made the player's own commands there, up to five tics ahead: the tilt and the buttons came through
 * 0.14 s late, and SAVE GAME could go missing. Here a game alone makes each command as its tic runs
 * (doom_port.c's tic()), and only a match between Recons has something to do now. */
void doom_net_update(void);
void NetUpdate(void) { doom_net_update(); }

/* A thing goes out of the game, a player comes back into it: doom_port.c's. */
void doom_p_remove(void *thing);
void P_RemoveMobj(void *thing) { doom_p_remove(thing); }
int doom_g_spot(int seat, void *start);
int G_CheckSpot(int seat, void *start) { return doom_g_spot(seat, start); }

/* The sounds and the songs, which the engine only has an empty frame for: doom_port.c's. */
void doom_s_start(void *from, int id);
void doom_s_stop(int ch);
void doom_s_update(void *me);
void doom_s_song(int num, int looping);
void doom_i_song(int what);
void doom_i_song_volume(int v);
void S_StartSoundAtVolume(void *from, int id, int volume) { (void)volume; doom_s_start(from, id); }
void S_StopChannel(int ch) { doom_s_stop(ch); }
void S_UpdateSounds(void *me) { doom_s_update(me); }
void S_ChangeMusic(int num, int looping) { doom_s_song(num, looping); }
void I_StopSong(int handle) { (void)handle; doom_i_song(0); }
void I_PauseSong(int handle) { (void)handle; doom_i_song(1); }
void I_ResumeSong(int handle) { (void)handle; doom_i_song(-1); }
void I_SetMusicVolume(int v) { doom_i_song_volume(v); }

/* Half the columns, each twice as wide (`doom low 1`). The engine's own were left unfinished: each piece of
 * a wall or a thing went further to the right than the one before, floors were drawn over twice their
 * length, and a spectre stood in the left half of the view. */
typedef unsigned char byte;
extern byte *ylookup[], *dc_source, *dc_colormap, *dc_translation, *ds_source, *ds_colormap, *colormaps;
extern int columnofs[], dc_x, dc_yl, dc_yh, dc_iscale, dc_texturemid, centery, viewheight, detailshift;
extern int ds_y, ds_x1, ds_x2, ds_xfrac, ds_yfrac, ds_xstep, ds_ystep, fuzzoffset[50], fuzzpos;

/* A piece of a wall or a thing, a row of a floor: these two make nearly all of a picture. The engine's look up where
 * they read from anew for every point. */
void R_DrawColumn(void)
{
    if (dc_yl > dc_yh || dc_yl < 0 || dc_yh >= 200 || (unsigned)dc_x >= 320) return;
    const byte *const from = dc_source, *const light = dc_colormap;
    byte *d = ylookup[dc_yl] + columnofs[dc_x];
    const unsigned step = (unsigned)dc_iscale;
    unsigned at = (unsigned)dc_texturemid + (unsigned)(dc_yl - centery) * step;
    for (int n = dc_yh - dc_yl; n >= 0; --n, d += 320, at += step) *d = light[from[at >> 16 & 127]];
}

void R_DrawSpan(void)
{
    if (ds_x1 < 0 || ds_x2 >= 320 || (unsigned)ds_y >= 200) return;
    const byte *const from = ds_source, *const light = ds_colormap;
    byte *d = ylookup[ds_y] + columnofs[ds_x1];
    const unsigned dx = (unsigned)ds_xstep, dy = (unsigned)ds_ystep;
    unsigned x = (unsigned)ds_xfrac, y = (unsigned)ds_yfrac;
    for (int n = ds_x2 - ds_x1; n >= 0; --n, x += dx, y += dy) *d++ = light[from[(y >> 10 & 63 * 64) + (x >> 16 & 63)]];
}

void R_DrawColumnLow(void)
{
    if (dc_yl > dc_yh) return;
    byte *d = ylookup[dc_yl] + columnofs[dc_x * 2];
    int at = dc_texturemid + (dc_yl - centery) * dc_iscale;
    for (int n = dc_yh - dc_yl; n >= 0; --n, d += 320, at += dc_iscale)
        d[0] = d[1] = dc_colormap[dc_source[at >> 16 & 127]];
}

void R_DrawSpanLow(void)
{
    byte *d = ylookup[ds_y] + columnofs[ds_x1 * 2];
    int x = ds_xfrac, y = ds_yfrac;
    for (int n = ds_x2 - ds_x1; n >= 0; --n, d += 2, x += ds_xstep, y += ds_ystep)
        d[0] = d[1] = ds_colormap[ds_source[(y >> 10 & 63 * 64) + (x >> 16 & 63)]];
}

void R_DrawTranslatedColumn(void)             /* a marine in another colour, either detail */
{
    if (dc_yl > dc_yh || dc_yl < 0 || dc_yh >= 200) return;
    byte *d = ylookup[dc_yl] + columnofs[dc_x << detailshift];
    const unsigned step = (unsigned)dc_iscale;
    unsigned at = (unsigned)dc_texturemid + (unsigned)(dc_yl - centery) * step;
    for (int n = dc_yh - dc_yl; n >= 0; --n, d += 320, at += step) {
        d[0] = dc_colormap[dc_translation[dc_source[(int)at >> 16]]];
        if (detailshift) d[1] = d[0];
    }
}

void R_DrawFuzzColumn(void)                   /* a spectre, either detail */
{
    if (!dc_yl) dc_yl = 1;
    if (dc_yh == viewheight - 1) dc_yh = viewheight - 2;
    if (dc_yl > dc_yh) return;
    byte *d = ylookup[dc_yl] + columnofs[dc_x << detailshift];
    for (int n = dc_yh - dc_yl; n >= 0; --n, d += 320) {
        d[0] = colormaps[6 * 256 + d[fuzzoffset[fuzzpos]]];
        if (detailshift) d[1] = d[0];
        if (++fuzzpos == 50) fuzzpos = 0;
    }
}

#endif
