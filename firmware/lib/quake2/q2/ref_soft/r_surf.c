/*
Copyright (C) 1997-2001 Id Software, Inc.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// r_surf.c: surface-related refresh code

#include "r_local.h"
#include "../qcommon/q_perf.h"
#include "../other/q_arena.h"
// Recon: all that building a surface needs; both cores do it (D_FlushBuilds)
typedef struct
{
	int				surfrowbytes, lightwidth, numvblocks, sourcetstep, stepback;
	const unsigned	*lightptr;
	const byte		*sourcemax, *source;
	byte			*dest;
} block_t;

static void R_DrawSurfaceBlock8_mip0 (const block_t *k);
static void R_DrawSurfaceBlock8_mip1 (const block_t *k);
static void R_DrawSurfaceBlock8_mip2 (const block_t *k);
static void R_DrawSurfaceBlock8_mip3 (const block_t *k);

static void	(*const surfmiptable[4])(const block_t *k) = {
	R_DrawSurfaceBlock8_mip0,
	R_DrawSurfaceBlock8_mip1,
	R_DrawSurfaceBlock8_mip2,
	R_DrawSurfaceBlock8_mip3
};

void R_BuildLightMap (const drawsurf_t *ds, unsigned *blocklights);

float           surfscale;
qboolean        r_cache_thrash;         // set if surface cache is thrashing

int         sc_size;
surfcache_t	*sc_rover, *sc_base;

/*
===============
R_TextureAnimation

Returns the proper texture for a given time and base texture
===============
*/
image_t *R_TextureAnimation (mtexinfo_t *tex)
{
	int		c;

	if (!tex->next)
		return tex->image;

	c = currententity->frame % tex->numframes;
	while (c)
	{
		tex = tex->next;
		c--;
	}

	return tex->image;
}


/*
===============
R_DrawSurface
===============
*/
static void R_DrawSurface (const drawsurf_t *ds, const unsigned *blocklights)
{
	const int		smax = ds->image->width >> ds->surfmip, tmax = ds->image->height >> ds->surfmip;
	const int		blocksize = 16 >> ds->surfmip, numhblocks = ds->surfwidth >> (4 - ds->surfmip);
	const byte		*basetptr;
	int				u, soffset;
	block_t			k;

	k.surfrowbytes = ds->rowbytes;
	k.lightwidth = (ds->surf->extents[0]>>4)+1;
	k.numvblocks = ds->surfheight >> (4 - ds->surfmip);
	k.sourcetstep = smax;
	k.stepback = tmax * smax;
	k.sourcemax = ds->source + tmax * smax;

// << 16 components are to guarantee positive values for %
	soffset = ((ds->surf->texturemins[0] >> ds->surfmip) + (smax << 16)) % smax;
	basetptr = &ds->source[(((ds->surf->texturemins[1] >> ds->surfmip) + (tmax << 16)) % tmax) * smax];

	for (u=0 ; u<numhblocks; u++)
	{
		k.lightptr = blocklights + u;
		k.dest = ds->surfdat + u * blocksize;
		k.source = basetptr + soffset;

		surfmiptable[ds->surfmip] (&k);

		soffset = soffset + blocksize;
		if (soffset >= smax)
			soffset = 0;
	}
}


//=============================================================================

#if	!id386

static inline __attribute__((always_inline))
void DrawSurfaceBlock8_generic(const block_t *k, const int SHIFT)
{
    const int N = 1 << SHIFT;                       // 16, 8, 4, 2
    const unsigned char *colormap = (const unsigned char *)vid.colormap;
    const int tstep     = k->sourcetstep;
    const int rowbytes  = k->surfrowbytes;
    const int lightw    = k->lightwidth;
    const int numv      = k->numvblocks;
    const int stepback  = k->stepback;
    const unsigned char *smax = k->sourcemax;
    const int *lightptr = (const int *)k->lightptr;
    const unsigned char * restrict psource = k->source;
    unsigned char * restrict prowdest = k->dest;

    for (int v = 0; v < numv; v++)
    {
        int lightleft  = lightptr[0];
        int lightright = lightptr[1];
        lightptr += lightw;
        const int lleftstep  = (lightptr[0] - lightleft)  >> SHIFT;
        const int lrightstep = (lightptr[1] - lightright) >> SHIFT;

        for (int i = 0; i < N; i++)
        {
            const int lightstep = (lightleft - lightright) >> SHIFT;

            if (N >= 4)
            {
                uint32_t *d32 = (uint32_t *)prowdest;
                #pragma GCC unroll 4
                for (int w = 0; w < N / 4; w++)
                {
                    const int b = w * 4;
                  
                    uint32_t p0 = colormap[((lightright + (N-1-(b+0))*lightstep) & 0xFF00) + psource[b+0]];
                    uint32_t p1 = colormap[((lightright + (N-1-(b+1))*lightstep) & 0xFF00) + psource[b+1]];
                    uint32_t p2 = colormap[((lightright + (N-1-(b+2))*lightstep) & 0xFF00) + psource[b+2]];
                    uint32_t p3 = colormap[((lightright + (N-1-(b+3))*lightstep) & 0xFF00) + psource[b+3]];
                    d32[w] = p0 | (p1 << 8) | (p2 << 16) | (p3 << 24);
                }
            }
            else
            {   
                prowdest[0] = colormap[((lightright + lightstep) & 0xFF00) + psource[0]];
                prowdest[1] = colormap[( lightright              & 0xFF00) + psource[1]];
            }

            psource    += tstep;
            lightright += lrightstep;
            lightleft  += lleftstep;
            prowdest   += rowbytes;
        }

        if (psource >= smax)
            psource -= stepback;
    }
}

static void R_DrawSurfaceBlock8_mip0 (const block_t *k) { DrawSurfaceBlock8_generic(k, 4); }
static void R_DrawSurfaceBlock8_mip1 (const block_t *k) { DrawSurfaceBlock8_generic(k, 3); }
static void R_DrawSurfaceBlock8_mip2 (const block_t *k) { DrawSurfaceBlock8_generic(k, 2); }
static void R_DrawSurfaceBlock8_mip3 (const block_t *k) { DrawSurfaceBlock8_generic(k, 1); }
#endif


//============================================================================


/*
================
R_InitCaches

================
*/
void R_InitCaches (void)
{
	int		size;
	int		pix;

	// calculate size to allocate
	if (sw_surfcacheoverride->value)
	{
		size = sw_surfcacheoverride->value;
	}
	else
	{
		size = SURFCACHE_SIZE_AT_320X240;

		pix = vid.width*vid.height;
		if (pix > 64000)
			size += (pix-64000)*3;
	}		

	// round up to page size
	size = (size + 8191) & ~8191;

	ri.Con_Printf (PRINT_ALL,"%ik surface cache\n", size/1024);

	sc_size = size;
	sc_base = (surfcache_t *)Q_Arena_Alloc(size);
	sc_rover = sc_base;
	
	sc_base->next = NULL;
	sc_base->owner = NULL;
	sc_base->size = sc_size;
}


/*
==================
D_FlushCaches
==================
*/
// ESP32: the surface cache as a scratch buffer while nothing is drawn (map
// loading): emptied, then given back empty
byte *D_BorrowSurfaceCache (int *size)
{
	if (!sc_base)
		return NULL;
	D_FlushCaches ();
	*size = sc_size;
	return (byte *)sc_base;
}

void D_ReturnSurfaceCache (void)
{
	// the block list was overwritten: an empty cache again, as D_FlushCaches
	// leaves it (without walking the list)
	sc_rover = sc_base;
	sc_base->next = NULL;
	sc_base->owner = NULL;
	sc_base->size = sc_size;
}

void D_FlushCaches (void)
{
	surfcache_t     *c;
	
	if (!sc_base)
		return;

	for (c = sc_base ; c ; c = c->next)
	{
		if (c->owner)
			*c->owner = NULL;
	}
	
	sc_rover = sc_base;
	sc_base->next = NULL;
	sc_base->owner = NULL;
	sc_base->size = sc_size;
}

/*
=================
D_SCAlloc
=================
*/
surfcache_t     *D_SCAlloc (int width, int size)
{
	surfcache_t             *new;
	qboolean                wrapped_this_time;

	if ((width < 0) || (width > 256))
		ri.Sys_Error (ERR_FATAL,"D_SCAlloc: bad cache width %d\n", width);

	if ((size <= 0) || (size > 0x10000))
		ri.Sys_Error (ERR_FATAL,"D_SCAlloc: bad cache size %d\n", size);
	
	size = (int)&((surfcache_t *)0)->data[size];
	size = (size + 3) & ~3;
	if (size > sc_size)
		ri.Sys_Error (ERR_FATAL,"D_SCAlloc: %i > cache size of %i",size, sc_size);

// if there is not size bytes after the rover, reset to the start
	wrapped_this_time = false;

	if ( !sc_rover || (byte *)sc_rover - (byte *)sc_base > sc_size - size)
	{
		if (sc_rover)
		{
			wrapped_this_time = true;
		}
		sc_rover = sc_base;
	}
		
// colect and free surfcache_t blocks until the rover block is large enough
	// ESP32: a block used by a pending span record is drawn before it is
	// overwritten (D_FlushRecords)
	new = sc_rover;
	if (sc_rover->drawseq == d_drawseq)
		D_FlushRecords ();
	if (sc_rover->owner)
		*sc_rover->owner = NULL;
	
	while (new->size < size)
	{
	// free another
		sc_rover = sc_rover->next;
		if (!sc_rover)
			ri.Sys_Error (ERR_FATAL,"D_SCAlloc: hit the end of memory");
		if (sc_rover->drawseq == d_drawseq)
			D_FlushRecords ();
		if (sc_rover->owner)
			*sc_rover->owner = NULL;
			
		new->size += sc_rover->size;
		new->next = sc_rover->next;
	}

// create a fragment out of any leftovers
	if (new->size - size > 256)
	{
		sc_rover = (surfcache_t *)( (byte *)new + size);
		sc_rover->size = new->size - size;
		sc_rover->next = new->next;
		sc_rover->width = 0;
		sc_rover->drawseq = 0;
		sc_rover->owner = NULL;
		new->next = sc_rover;
		new->size = size;
	}
	else
		sc_rover = new->next;
	
	new->width = width;
// DEBUG
	if (width > 0)
		new->height = (size - sizeof(*new) + sizeof(new->data)) / width;

	new->owner = NULL;              // should be set properly after return
	new->drawseq = 0;

	if (d_roverwrapped)
	{
		if (wrapped_this_time || (sc_rover >= d_initial_rover))
			r_cache_thrash = true;
	}
	else if (wrapped_this_time)
	{       
		d_roverwrapped = true;
	}

	return new;
}


/*
=================
D_SCDump
=================
*/
void D_SCDump (void)
{
	surfcache_t             *test;

	for (test = sc_base ; test ; test = test->next)
	{
		if (test == sc_rover)
			ri.Con_Printf (PRINT_ALL,"ROVER:\n");
		ri.Con_Printf (PRINT_ALL,"%p : %i bytes     %i width\n",test, test->size, test->width);
	}
}

//=============================================================================

// if the num is not a power of 2, assume it will not repeat

int     MaskForNum (int num)
{
	if (num==128)
		return 127;
	if (num==64)
		return 63;
	if (num==32)
		return 31;
	if (num==16)
		return 15;
	return 255;
}

int D_log2 (int num)
{
	int     c;
	
	c = 0;
	
	while (num>>=1)
		c++;
	return c;
}

//=============================================================================

/*
================
D_FlushBuilds

Recon: the surfaces that D_CacheSurface found missing are built all at once, on
both cores, before the first of them is drawn (D_FlushRecords).
================
*/
#define D_MAXBUILDS 64
static drawsurf_t	d_builds[D_MAXBUILDS] EXT_RAM_BSS;
static int			d_numbuilds;

static void D_BuildSurface (void *arg, int item, int part)
{
	static unsigned	lights[2][1024] EXT_RAM_BSS;	// allow some very large lightmaps

	(void)arg;
	R_BuildLightMap (&d_builds[item], lights[part]);
	R_DrawSurface (&d_builds[item], lights[part]);
}

void D_FlushBuilds (void)
{
	if (!d_numbuilds)
		return;
	Perf_Push (PERF_CACHE);
	QG_Parallel (D_BuildSurface, NULL, d_numbuilds);
	Perf_Pop ();
	d_numbuilds = 0;
}

/*
================
D_CacheSurface
================
*/
surfcache_t *D_CacheSurface (msurface_t *surface, int miplevel)
{
	surfcache_t     *cache;
	drawsurf_t		r_drawsurf;

//
// if the surface is animating or flashing, flush the cache
//
	r_drawsurf.image = R_TextureAnimation (SURF_TEX(surface));
	r_drawsurf.lightadj[0] = r_newrefdef.lightstyles[surface->styles[0]].white*128;
	r_drawsurf.lightadj[1] = r_newrefdef.lightstyles[surface->styles[1]].white*128;
	r_drawsurf.lightadj[2] = r_newrefdef.lightstyles[surface->styles[2]].white*128;
	r_drawsurf.lightadj[3] = r_newrefdef.lightstyles[surface->styles[3]].white*128;
	
//
// see if the cache holds apropriate data
//
	cache = SURF_NOW(surface)->cachespot;
	if (cache && cache->mip != miplevel)
	{	// Recon: one size of each is kept
		cache->owner = NULL;
		SURF_NOW(surface)->cachespot = cache = NULL;
	}

	if (cache && !cache->dlight && SURF_NOW(surface)->dlightframe != (unsigned short)r_framecount
			&& cache->image == r_drawsurf.image
			&& cache->lightadj[0] == r_drawsurf.lightadj[0]
			&& cache->lightadj[1] == r_drawsurf.lightadj[1]
			&& cache->lightadj[2] == r_drawsurf.lightadj[2]
			&& cache->lightadj[3] == r_drawsurf.lightadj[3] )
		return cache;

	// Recon: one that is still to be drawn as it is (another model's, with the
	// same wall)
	if (cache && cache->drawseq == d_drawseq)
		D_FlushRecords ();

//
// determine shape of surface
//
	surfscale = 1.0 / (1<<miplevel);
	r_drawsurf.surfmip = miplevel;
	r_drawsurf.surfwidth = surface->extents[0] >> miplevel;
	r_drawsurf.rowbytes = r_drawsurf.surfwidth;
	r_drawsurf.surfheight = surface->extents[1] >> miplevel;
	
//
// allocate memory if needed
//
	if (!cache)     // if a texture just animated, don't reallocate it
	{
		cache = D_SCAlloc (r_drawsurf.surfwidth,
						   r_drawsurf.surfwidth * r_drawsurf.surfheight);
		SURF_NOW(surface)->cachespot = cache;
		cache->owner = &SURF_NOW(surface)->cachespot;
		cache->mip = miplevel;
		cache->mipscale = surfscale;
	}
	
	if (SURF_NOW(surface)->dlightframe == (unsigned short)r_framecount)
		cache->dlight = 1;
	else
		cache->dlight = 0;

	r_drawsurf.surfdat = (pixel_t *)cache->data;
	
	cache->image = r_drawsurf.image;
	cache->lightadj[0] = r_drawsurf.lightadj[0];
	cache->lightadj[1] = r_drawsurf.lightadj[1];
	cache->lightadj[2] = r_drawsurf.lightadj[2];
	cache->lightadj[3] = r_drawsurf.lightadj[3];

//
// draw and light the surface texture
//
	r_drawsurf.surf = surface;

	c_surf++;

	r_drawsurf.source = R_ImagePixels (r_drawsurf.image, miplevel);
	if (d_numbuilds == D_MAXBUILDS)
		D_FlushBuilds ();
	d_builds[d_numbuilds++] = r_drawsurf;

	return cache;
}


