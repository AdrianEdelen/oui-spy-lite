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
// d_polyset.c: routines for drawing sets of polygons sharing the same
// texture (used for Alias models)

#include "r_local.h"

#define DPS_MAXSPANS			(256+1)		// lines at most, and one that marks the end

typedef struct spanpackage_s {
	byte			*pdest;
	short			*pz;
	int				count;
	byte			*ptex;
	int				sfrac, tfrac, light, zi;
} spanpackage_t;

// ESP32: the vertices are indices (0 = p0, 1 = p1, 2 = p2)
typedef struct edgetable_s {
	int		isflattop;
	int		numleftedges;
	int		pleftedgevert0;
	int		pleftedgevert1;
	int		pleftedgevert2;
	int		numrightedges;
	int		prightedgevert0;
	int		prightedgevert1;
	int		prightedgevert2;
} edgetable;

static int *R_EdgeVert (tri_t *T, int i)
{
	return i == 0 ? T->p0 : i == 1 ? T->p1 : T->p2;
}

const byte	*r_aliasmap;	// Recon: vid.colormap, or a player's own colours (quake_dye)
int			d_aflatcolor;
int			r_us_atrans, r_us_aspans;

static const edgetable	edgetables[12] = {
	{0, 1, 0, 2, -1, 2, 0, 1, 2 },
	{0, 2, 1, 0, 2,   1, 1, 2, -1},
	{1, 1, 0, 2, -1, 1, 1, 2, -1},
	{0, 1, 1, 0, -1, 2, 1, 2, 0 },
	{0, 2, 0, 2, 1,   1, 0, 1, -1},
	{0, 1, 2, 1, -1, 1, 2, 0, -1},
	{0, 1, 2, 1, -1, 2, 2, 0, 1 },
	{0, 2, 2, 1, 0,   1, 2, 0, -1},
	{0, 1, 1, 0, -1, 1, 1, 2, -1},
	{1, 1, 2, 1, -1, 1, 0, 1, -1},
	{1, 1, 1, 0, -1, 1, 2, 0, -1},
	{0, 1, 0, 2, -1, 1, 0, 1, -1},
};

typedef struct {
	int		quotient;
	int		remainder;
} adivtab_t;

static adivtab_t	adivtab[32*32] = {
#include "adivtab.h"
};

// which of the routines below; y: the first one's row. Rows outside of
// T->top .. T->bottom are the other core's, or another turn's.
void	(*d_pdrawspans)(tri_t *T, spanpackage_t *pspanpackage, int y);

static void R_PolysetCalcGradients (tri_t *T, int skinwidth);
static void R_PolysetSetEdgeTable (tri_t *T);
static void R_RasterizeAliasPolySmooth (tri_t *T);

// ======================
// PGM
// 64 65 66 67 68 69 70 71   72 73 74 75 76 77 78 79
byte iractive = 0;
byte irtable[256] = { 79, 78, 77, 76, 75, 74, 73, 72,		// black/white
					  71, 70, 69, 68, 67, 66, 65, 64,
					  64, 65, 66, 67, 68, 69, 70, 71,		// dark taupe
					  72, 73, 74, 75, 76, 77, 78, 79,

					  64, 65, 66, 67, 68, 69, 70, 71,		// slate grey
					  72, 73, 74, 75, 76, 77, 78, 79,
					  208, 208, 208, 208, 208, 208, 208, 208,	// unused?'
					  64, 66, 68, 70, 72, 74, 76, 78,		// dark yellow
					  
					  64, 65, 66, 67, 68, 69, 70, 71,		// dark red
					  72, 73, 74, 75, 76, 77, 78, 79,
					  64, 65, 66, 67, 68, 69, 70, 71,		// grey/tan
					  72, 73, 74, 75, 76, 77, 78, 79,

					  64, 66, 68, 70, 72, 74, 76, 78,		// chocolate
					  68, 67, 66, 65, 64, 65, 66, 67,		// mauve / teal
					  68, 69, 70, 71, 72, 73, 74, 75,
					  76, 76, 77, 77, 78, 78, 79, 79,		

					  64, 65, 66, 67, 68, 69, 70, 71,		// more mauve
					  72, 73, 74, 75, 76, 77, 78, 79,
					  64, 65, 66, 67, 68, 69, 70, 71,		// olive
					  72, 73, 74, 75, 76, 77, 78, 79,

					  64, 65, 66, 67, 68, 69, 70, 71,		// maroon
					  72, 73, 74, 75, 76, 77, 78, 79,
					  64, 65, 66, 67, 68, 69, 70, 71,		// sky blue
					  72, 73, 74, 75, 76, 77, 78, 79,
					  
					  64, 65, 66, 67, 68, 69, 70, 71,		// olive again
					  72, 73, 74, 75, 76, 77, 78, 79,
					  64, 65, 66, 67, 68, 69, 70, 71,		// nuclear green
					  64, 65, 66, 67, 68, 69, 70, 71,		// bright yellow

					  64, 65, 66, 67, 68, 69, 70, 71,		// fire colors
					  72, 73, 74, 75, 76, 77, 78, 79,
					  208, 208, 64, 64, 70, 71, 72, 64,		// mishmash1
					  66, 68, 70, 64, 65, 66, 67, 68};		// mishmash2
// PGM
// ======================

/*
================
R_DrawTriangle
================
*/
void R_DrawTriangle (tri_t *T)
{
	static spanpackage_t spanbuf[2][DPS_MAXSPANS] EXT_RAM_BSS;	// ESP32: per core
	const finalvert_t	*const a = T->a, *const b = T->b, *const c = T->c;
	const int	dv0_ab = a->u - b->u, dv1_ab = a->v - b->v;
	const int	dv0_ac = a->u - c->u, dv1_ac = a->v - c->v;

	T->xdenom = ( dv0_ac * dv1_ab ) - ( dv0_ab * dv1_ac );
	if (T->xdenom >= 0)
		return;

	T->spans = spanbuf[T->part];

	T->p0[0] = a->u;		// u
	T->p0[1] = a->v;		// v
	T->p0[2] = a->s;		// s
	T->p0[3] = a->t;		// t
	T->p0[4] = a->l;		// light
	T->p0[5] = a->zi;		// iz

	T->p1[0] = b->u;
	T->p1[1] = b->v;
	T->p1[2] = b->s;
	T->p1[3] = b->t;
	T->p1[4] = b->l;
	T->p1[5] = b->zi;

	T->p2[0] = c->u;
	T->p2[1] = c->v;
	T->p2[2] = c->s;
	T->p2[3] = c->t;
	T->p2[4] = c->l;
	T->p2[5] = c->zi;

	R_PolysetSetEdgeTable (T);
	R_RasterizeAliasPolySmooth (T);
}


/*
===================
R_PolysetScanLeftEdge
====================
*/
static void R_PolysetScanLeftEdge (tri_t *T, int height, int y)
{
	if (height > T->bottom - y)
		height = T->bottom - y;	// Recon: what is below is the other core's
	if (height < 1)
		return;
	do
	{
		T->next->pdest = T->pdest;
		T->next->pz = T->pz;
		T->next->count = T->aspancount;
		T->next->ptex = T->ptex;

		T->next->sfrac = T->sfrac;
		T->next->tfrac = T->tfrac;

	// FIXME: need to clamp l, s, t, at both ends?
		T->next->light = T->light;
		T->next->zi = T->zi;

		T->next++;

		T->errorterm += T->erroradjustup;
		if (T->errorterm >= 0)
		{
			T->pdest += T->pdestextrastep;
			T->pz += T->pzextrastep;
			T->aspancount += T->countextrastep;
			T->ptex += T->ptexextrastep;
			T->sfrac += T->sfracextrastep;
			T->ptex += T->sfrac >> 16;

			T->sfrac &= 0xFFFF;
			T->tfrac += T->tfracextrastep;
			if (T->tfrac & 0x10000)
			{
				T->ptex += r_affinetridesc.skinwidth;
				T->tfrac &= 0xFFFF;
			}
			T->light += T->lightextrastep;
			T->zi += T->ziextrastep;
			T->errorterm -= T->erroradjustdown;
		}
		else
		{
			T->pdest += T->pdestbasestep;
			T->pz += T->pzbasestep;
			T->aspancount += T->ubasestep;
			T->ptex += T->ptexbasestep;
			T->sfrac += T->sfracbasestep;
			T->ptex += T->sfrac >> 16;
			T->sfrac &= 0xFFFF;
			T->tfrac += T->tfracbasestep;
			if (T->tfrac & 0x10000)
			{
				T->ptex += r_affinetridesc.skinwidth;
				T->tfrac &= 0xFFFF;
			}
			T->light += T->lightbasestep;
			T->zi += T->zibasestep;
		}
	} while (--height);
}

/*
===================
FloorDivMod

Returns mathematically correct (floor-based) quotient and remainder for
numer and denom, both of which should contain no fractional part. The
quotient must fit in 32 bits.
FIXME: GET RID OF THIS! (FloorDivMod)
====================
*/
void FloorDivMod (int numer, int denom, int *quotient,
		int *rem)
{
	// ESP32: integer arithmetic (was float division and double floor)
	int		q = numer / denom;
	int		r = numer - q * denom;

	if (r != 0 && ((r < 0) != (denom < 0)))
	{	// C rounds toward 0: down instead
		q--;
		r += denom;
	}
	*quotient = q;
	*rem = r;
}


/*
===================
R_PolysetSetUpForLineScan
====================
*/
static void R_PolysetSetUpForLineScan (tri_t *T, fixed8_t startvertu, fixed8_t startvertv,
		fixed8_t endvertu, fixed8_t endvertv)
{
	int			tm, tn;
	adivtab_t	*ptemp;

	T->errorterm = -1;

	tm = endvertu - startvertu;
	tn = endvertv - startvertv;

	if (((tm <= 16) && (tm >= -15)) &&
		((tn <= 16) && (tn >= -15)))
	{
		ptemp = &adivtab[((tm+15) << 5) + (tn+15)];
		T->ubasestep = ptemp->quotient;
		T->erroradjustup = ptemp->remainder;
		T->erroradjustdown = tn;
	}
	else
	{
		FloorDivMod (tm, tn, &T->ubasestep, &T->erroradjustup);

		T->erroradjustdown = tn;
	}
}


/*
================
R_PolysetCalcGradients
================
*/
static void R_PolysetCalcGradients (tri_t *T, int skinwidth)
{
	float	xstepdenominv, ystepdenominv, t0, t1;
	float	p01_minus_p21, p11_minus_p21, p00_minus_p20, p10_minus_p20;

	p00_minus_p20 = T->p0[0] - T->p2[0];
	p01_minus_p21 = T->p0[1] - T->p2[1];
	p10_minus_p20 = T->p1[0] - T->p2[0];
	p11_minus_p21 = T->p1[1] - T->p2[1];

	xstepdenominv = R_Recip ((float)T->xdenom);

	ystepdenominv = -xstepdenominv;

// ceil () for light so positive steps are exaggerated, negative steps
// diminished,  pushing us away from underflow toward overflow. Underflow is
// very visible, overflow is very unlikely, because of ambient lighting
	t0 = T->p0[4] - T->p2[4];
	t1 = T->p1[4] - T->p2[4];
	T->lstepx = 
			R_Ceil ((t1 * p01_minus_p21 - t0 * p11_minus_p21) * xstepdenominv);
	T->lstepy = 
			R_Ceil ((t1 * p00_minus_p20 - t0 * p10_minus_p20) * ystepdenominv);

	t0 = T->p0[2] - T->p2[2];
	t1 = T->p1[2] - T->p2[2];
	T->sstepx = (int)((t1 * p01_minus_p21 - t0 * p11_minus_p21) *
			xstepdenominv);
	T->sstepy = (int)((t1 * p00_minus_p20 - t0* p10_minus_p20) *
			ystepdenominv);

	t0 = T->p0[3] - T->p2[3];
	t1 = T->p1[3] - T->p2[3];
	T->tstepx = (int)((t1 * p01_minus_p21 - t0 * p11_minus_p21) *
			xstepdenominv);
	T->tstepy = (int)((t1 * p00_minus_p20 - t0 * p10_minus_p20) *
			ystepdenominv);

	t0 = T->p0[5] - T->p2[5];
	t1 = T->p1[5] - T->p2[5];
	T->zistepx = (int)((t1 * p01_minus_p21 - t0 * p11_minus_p21) *
			xstepdenominv);
	T->zistepy = (int)((t1 * p00_minus_p20 - t0 * p10_minus_p20) *
			ystepdenominv);

	{
		T->sstepxfrac = T->sstepx & 0xFFFF;
		T->tstepxfrac = T->tstepx & 0xFFFF;
	}

	T->ststepxwhole = skinwidth * (T->tstepx >> 16) + (T->sstepx >> 16);
}


/*
================
R_PolysetDrawSpans8 ...

Recon: one routine for all six; kind is known where it is compiled in, and what
does not change within a triangle is at hand (T and the picture could be the
same memory, for all the compiler knows).
================
*/
enum { SPANS_OPAQUE, SPANS_IR, SPANS_33, SPANS_66, SPANS_FLAT33, SPANS_FLAT66 };

static inline __attribute__((always_inline)) void R_PolysetSpans (tri_t *T, spanpackage_t *pspanpackage, int y, const int kind)
{
	const int	zistepx = T->zistepx, lstepx = T->lstepx, whole = T->ststepxwhole;
	const int	sstep = T->sstepxfrac, tstep = T->tstepxfrac, width = r_affinetridesc.skinwidth;
	const int	top = T->top, bottom = T->bottom;
	const byte	*const map = r_aliasmap;
	const byte	*const alphamap = vid.alphamap;
	const int	blend = r_aliasblendcolor;
	int			aspancount = T->aspancount, errorterm = T->errorterm;

	do
	{
		int		lcount = aspancount - pspanpackage->count;

		if (y >= bottom)
			return;
		errorterm += T->erroradjustup;
		if (errorterm >= 0)
		{
			aspancount += T->countextrastep;
			errorterm -= T->erroradjustdown;
		}
		else
		{
			aspancount += T->ubasestep;
		}

		if (lcount && y >= top)
		{
			byte		*lpdest = pspanpackage->pdest;
			const byte	*lptex = pspanpackage->ptex;
			short		*lpz = pspanpackage->pz;
			int			lsfrac = pspanpackage->sfrac;
			int			ltfrac = pspanpackage->tfrac;
			int			llight = pspanpackage->light;
			int			lzi = pspanpackage->zi;

			do
			{
				if ((lzi >> 16) >= *lpz)
				{
					if (kind == SPANS_OPAQUE)
						*lpdest = map[*lptex + (llight & 0xFF00)];
					else if (kind == SPANS_IR)
						*lpdest = map[irtable[*lptex]];		// PGM
					else if (kind == SPANS_33)
						*lpdest = alphamap[map[*lptex + (llight & 0xFF00)] + *lpdest*256];
					else if (kind == SPANS_66)
						*lpdest = alphamap[map[*lptex + (llight & 0xFF00)]*256 + *lpdest];
					else if (kind == SPANS_FLAT33)
						*lpdest = alphamap[blend + *lpdest*256];
					else
						*lpdest = alphamap[blend*256 + *lpdest];
					if (kind == SPANS_OPAQUE || kind == SPANS_IR || kind == SPANS_66)
						*lpz = lzi >> 16;
				}
				lpdest++;
				lzi += zistepx;
				lpz++;
				if (kind != SPANS_FLAT33 && kind != SPANS_FLAT66)
				{
					llight += lstepx;
					lptex += whole;
					lsfrac += sstep;
					lptex += lsfrac >> 16;
					lsfrac &= 0xFFFF;
					ltfrac += tstep;
					if (ltfrac & 0x10000)
					{
						lptex += width;
						ltfrac &= 0xFFFF;
					}
				}
			} while (--lcount);
		}

		y++;
		pspanpackage++;
	} while (pspanpackage->count != -999999);
}

void R_PolysetDrawSpans8_33 (tri_t *T, spanpackage_t *p, int y) { R_PolysetSpans (T, p, y, SPANS_33); }
void R_PolysetDrawSpans8_66 (tri_t *T, spanpackage_t *p, int y) { R_PolysetSpans (T, p, y, SPANS_66); }
void R_PolysetDrawSpansConstant8_33 (tri_t *T, spanpackage_t *p, int y) { R_PolysetSpans (T, p, y, SPANS_FLAT33); }
void R_PolysetDrawSpansConstant8_66 (tri_t *T, spanpackage_t *p, int y) { R_PolysetSpans (T, p, y, SPANS_FLAT66); }
static void R_PolysetDrawSpans8_IR (tri_t *T, spanpackage_t *p, int y) { R_PolysetSpans (T, p, y, SPANS_IR); }
void R_PolysetDrawSpans8_Opaque (tri_t *T, spanpackage_t *p, int y)
{
	if (iractive)
		R_PolysetDrawSpans8_IR (T, p, y);
	else
		R_PolysetSpans (T, p, y, SPANS_OPAQUE);
}


/*
================
R_RasterizeAliasPolySmooth
================
*/
static void R_RasterizeAliasPolySmooth (tri_t *T)
{
	int				initialleftheight, initialrightheight;
	int				*plefttop, *prighttop, *pleftbottom, *prightbottom;
	int				working_lstepx, originalcount, ystart;

	plefttop = R_EdgeVert (T, T->edges->pleftedgevert0);
	prighttop = R_EdgeVert (T, T->edges->prightedgevert0);

	pleftbottom = R_EdgeVert (T, T->edges->pleftedgevert1);
	prightbottom = R_EdgeVert (T, T->edges->prightedgevert1);

	initialleftheight = pleftbottom[1] - plefttop[1];
	initialrightheight = prightbottom[1] - prighttop[1];

//
// set the s, t, and light gradients, which are consistent across the triangle
// because being a triangle, things are affine
//
	R_PolysetCalcGradients (T, r_affinetridesc.skinwidth);
//
// rasterize the polygon
//

//
// scan out the top (and possibly only) part of the left edge
//
	T->next = T->spans;

	ystart = plefttop[1];
	T->aspancount = plefttop[0] - prighttop[0];

	T->ptex = (byte *)r_affinetridesc.pskin + (plefttop[2] >> 16) +
			(plefttop[3] >> 16) * r_affinetridesc.skinwidth;
	{
		T->sfrac = plefttop[2] & 0xFFFF;
		T->tfrac = plefttop[3] & 0xFFFF;
	}
	T->light = plefttop[4];
	T->zi = plefttop[5];

	T->pdest = (byte *)d_viewbuffer +
			ystart * r_screenwidth + plefttop[0];
	T->pz = d_pzbuffer + ystart * d_zwidth + plefttop[0];

	if (initialleftheight == 1)
	{
		T->next->pdest = T->pdest;
		T->next->pz = T->pz;
		T->next->count = T->aspancount;
		T->next->ptex = T->ptex;

		T->next->sfrac = T->sfrac;
		T->next->tfrac = T->tfrac;

	// FIXME: need to clamp l, s, t, at both ends?
		T->next->light = T->light;
		T->next->zi = T->zi;

		T->next++;
	}
	else
	{
		R_PolysetSetUpForLineScan (T, plefttop[0], plefttop[1],
							  pleftbottom[0], pleftbottom[1]);

		{
			T->pzbasestep = d_zwidth + T->ubasestep;
			T->pzextrastep = T->pzbasestep + 1;
		}

		T->pdestbasestep = r_screenwidth + T->ubasestep;
		T->pdestextrastep = T->pdestbasestep + 1;

	// TODO: can reuse partial expressions here

	// for negative steps in x along left edge, bias toward overflow rather than
	// underflow (sort of turning the floor () we did in the gradient calcs into
	// ceil (), but plus a little bit)
		if (T->ubasestep < 0)
			working_lstepx = T->lstepx - 1;
		else
			working_lstepx = T->lstepx;

		T->countextrastep = T->ubasestep + 1;
		T->ptexbasestep = ((T->sstepy + T->sstepx * T->ubasestep) >> 16) +
				((T->tstepy + T->tstepx * T->ubasestep) >> 16) *
				r_affinetridesc.skinwidth;
		{
			T->sfracbasestep = (T->sstepy + T->sstepx * T->ubasestep) & 0xFFFF;
			T->tfracbasestep = (T->tstepy + T->tstepx * T->ubasestep) & 0xFFFF;
		}
		T->lightbasestep = T->lstepy + working_lstepx * T->ubasestep;
		T->zibasestep = T->zistepy + T->zistepx * T->ubasestep;

		T->ptexextrastep = ((T->sstepy + T->sstepx * T->countextrastep) >> 16) +
				((T->tstepy + T->tstepx * T->countextrastep) >> 16) *
				r_affinetridesc.skinwidth;
		{
			T->sfracextrastep = (T->sstepy + T->sstepx*T->countextrastep) & 0xFFFF;
			T->tfracextrastep = (T->tstepy + T->tstepx*T->countextrastep) & 0xFFFF;
		}
		T->lightextrastep = T->lightbasestep + working_lstepx;
		T->ziextrastep = T->zibasestep + T->zistepx;

		{
			R_PolysetScanLeftEdge (T, initialleftheight, ystart);
		}
	}

//
// scan out the bottom part of the left edge, if it exists
//
	if (T->edges->numleftedges == 2)
	{
		int		height;

		plefttop = pleftbottom;
		pleftbottom = R_EdgeVert (T, T->edges->pleftedgevert2);

		height = pleftbottom[1] - plefttop[1];

// TODO: make this a function; modularize this function in general

		ystart = plefttop[1];
		T->aspancount = plefttop[0] - prighttop[0];
		T->ptex = (byte *)r_affinetridesc.pskin + (plefttop[2] >> 16) +
				(plefttop[3] >> 16) * r_affinetridesc.skinwidth;
		T->sfrac = 0;
		T->tfrac = 0;
		T->light = plefttop[4];
		T->zi = plefttop[5];

		T->pdest = (byte *)d_viewbuffer + ystart * r_screenwidth + plefttop[0];
		T->pz = d_pzbuffer + ystart * d_zwidth + plefttop[0];

		if (height == 1)
		{
			T->next->pdest = T->pdest;
			T->next->pz = T->pz;
			T->next->count = T->aspancount;
			T->next->ptex = T->ptex;

			T->next->sfrac = T->sfrac;
			T->next->tfrac = T->tfrac;

		// FIXME: need to clamp l, s, t, at both ends?
			T->next->light = T->light;
			T->next->zi = T->zi;

			T->next++;
		}
		else
		{
			R_PolysetSetUpForLineScan (T, plefttop[0], plefttop[1],
								  pleftbottom[0], pleftbottom[1]);

			T->pdestbasestep = r_screenwidth + T->ubasestep;
			T->pdestextrastep = T->pdestbasestep + 1;

			{
				T->pzbasestep = d_zwidth + T->ubasestep;
				T->pzextrastep = T->pzbasestep + 1;
			}

			if (T->ubasestep < 0)
				working_lstepx = T->lstepx - 1;
			else
				working_lstepx = T->lstepx;

			T->countextrastep = T->ubasestep + 1;
			T->ptexbasestep = ((T->sstepy + T->sstepx * T->ubasestep) >> 16) +
					((T->tstepy + T->tstepx * T->ubasestep) >> 16) *
					r_affinetridesc.skinwidth;
			{
				T->sfracbasestep = (T->sstepy + T->sstepx * T->ubasestep) & 0xFFFF;
				T->tfracbasestep = (T->tstepy + T->tstepx * T->ubasestep) & 0xFFFF;
			}
			T->lightbasestep = T->lstepy + working_lstepx * T->ubasestep;
			T->zibasestep = T->zistepy + T->zistepx * T->ubasestep;

			T->ptexextrastep = ((T->sstepy + T->sstepx * T->countextrastep) >> 16) +
					((T->tstepy + T->tstepx * T->countextrastep) >> 16) *
					r_affinetridesc.skinwidth;
			{
				T->sfracextrastep = (T->sstepy+T->sstepx*T->countextrastep) & 0xFFFF;
				T->tfracextrastep = (T->tstepy+T->tstepx*T->countextrastep) & 0xFFFF;
			}
			T->lightextrastep = T->lightbasestep + working_lstepx;
			T->ziextrastep = T->zibasestep + T->zistepx;

			{
				R_PolysetScanLeftEdge (T, height, ystart);
			}
		}
	}

// scan out the top (and possibly only) part of the right edge, updating the
// count field
	T->next = T->spans;

	R_PolysetSetUpForLineScan (T, prighttop[0], prighttop[1],
						  prightbottom[0], prightbottom[1]);
	T->aspancount = 0;
	T->countextrastep = T->ubasestep + 1;
	originalcount = T->spans[initialrightheight].count;
	T->spans[initialrightheight].count = -999999; // mark end of the spanpackages
	if (prighttop[1] < T->bottom && prightbottom[1] > T->top)
		(*d_pdrawspans) (T, T->spans, prighttop[1]);

// scan out the bottom part of the right edge, if it exists
	if (T->edges->numrightedges == 2)
	{
		int				height;
		spanpackage_t	*pstart;

		pstart = T->spans + initialrightheight;
		pstart->count = originalcount;

		T->aspancount = prightbottom[0] - prighttop[0];

		prighttop = prightbottom;
		prightbottom = R_EdgeVert (T, T->edges->prightedgevert2);

		height = prightbottom[1] - prighttop[1];

		R_PolysetSetUpForLineScan (T, prighttop[0], prighttop[1],
							  prightbottom[0], prightbottom[1]);

		T->countextrastep = T->ubasestep + 1;
		T->spans[initialrightheight + height].count = -999999;
											// mark end of the spanpackages
		if (prighttop[1] < T->bottom && prightbottom[1] > T->top)
			(*d_pdrawspans) (T, pstart, prighttop[1]);
	}
}


/*
================
R_PolysetSetEdgeTable
================
*/
static void R_PolysetSetEdgeTable (tri_t *T)
{
	int			edgetableindex;

	edgetableindex = 0;	// assume the vertices are already in
						//  top to bottom order

//
// determine which edges are right & left, and the order in which
// to rasterize them
//
	if (T->p0[1] >= T->p1[1])
	{
		if (T->p0[1] == T->p1[1])
		{
			if (T->p0[1] < T->p2[1])
				T->edges = &edgetables[2];
			else
				T->edges = &edgetables[5];

			return;
		}
		else
		{
			edgetableindex = 1;
		}
	}

	if (T->p0[1] == T->p2[1])
	{
		if (edgetableindex)
			T->edges = &edgetables[8];
		else
			T->edges = &edgetables[9];

		return;
	}
	else if (T->p1[1] == T->p2[1])
	{
		if (edgetableindex)
			T->edges = &edgetables[10];
		else
			T->edges = &edgetables[11];

		return;
	}

	if (T->p0[1] > T->p2[1])
		edgetableindex += 2;

	if (T->p1[1] > T->p2[1])
		edgetableindex += 4;

	T->edges = &edgetables[edgetableindex];
}


