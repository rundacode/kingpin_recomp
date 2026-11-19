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
// GL_RSURF.C: surface-related refresh code
#include <assert.h>

#include "gl_local.h"

static vec3_t	modelorg;		// relative to viewpoint

msurface_t	*r_alpha_surfaces;

#define DYNAMIC_LIGHT_WIDTH  128
#define DYNAMIC_LIGHT_HEIGHT 128

#define LIGHTMAP_BYTES 4

#define	BLOCK_WIDTH		128
#define	BLOCK_HEIGHT	128

#define	MAX_LIGHTMAPS	128

int		c_visible_lightmaps;
int		c_visible_textures;

#define GL_LIGHTMAP_FORMAT GL_RGBA

typedef struct
{
	int internal_format;
	int	current_lightmap_texture;

	msurface_t	*lightmap_surfaces[MAX_LIGHTMAPS];

	int			allocated[BLOCK_WIDTH];

	// the lightmap texture data needs to be kept in
	// main memory so texsubimage can update properly
	byte		lightmap_buffer[4*BLOCK_WIDTH*BLOCK_HEIGHT];
} gllightmapstate_t;

static gllightmapstate_t gl_lms;


static void		LM_InitBlock( void );
static void		LM_UploadBlock( qboolean dynamic );
static qboolean	LM_AllocBlock (int w, int h, int *x, int *y);

extern void R_SetCacheState( msurface_t *surf );
extern void R_BuildLightMap (msurface_t *surf, byte *dest, int stride);

/*
=============================================================

	BRUSH MODELS

=============================================================
*/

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

#if 0
/*
=================
WaterWarpPolyVerts

Mangles the x and y coordinates in a copy of the poly
so that any drawing routine can be water warped
=================
*/
glpoly_t *WaterWarpPolyVerts (glpoly_t *p)
{
	int		i;
	float	*v, *nv;
	static byte	buffer[1024];
	glpoly_t *out;

	out = (glpoly_t *)buffer;

	out->numverts = p->numverts;
	v = p->verts[0];
	nv = out->verts[0];
	for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE, nv+=VERTEXSIZE)
	{
		nv[0] = v[0] + 4*sin(v[1]*0.05+r_newrefdef.time)*sin(v[2]*0.05+r_newrefdef.time);
		nv[1] = v[1] + 4*sin(v[0]*0.05+r_newrefdef.time)*sin(v[2]*0.05+r_newrefdef.time);

		nv[2] = v[2];
		nv[3] = v[3];
		nv[4] = v[4];
		nv[5] = v[5];
		nv[6] = v[6];
	}

	return out;
}

/*
================
DrawGLWaterPoly

Warp the vertex coordinates
================
*/
void DrawGLWaterPoly (glpoly_t *p)
{
	int		i;
	float	*v;

	p = WaterWarpPolyVerts (p);
	qglBegin (GL_TRIANGLE_FAN);
	v = p->verts[0];
	for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE)
	{
		qglTexCoord2f (v[3], v[4]);
		qglVertex3fv (v);
	}
	qglEnd ();
}
void DrawGLWaterPolyLightmap (glpoly_t *p)
{
	int		i;
	float	*v;

	p = WaterWarpPolyVerts (p);
	qglBegin (GL_TRIANGLE_FAN);
	v = p->verts[0];
	for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE)
	{
		qglTexCoord2f (v[5], v[6]);
		qglVertex3fv (v);
	}
	qglEnd ();
}
#endif

/*
================
DrawGLPoly
================
*/
void DrawGLPoly (glpoly_t *p)
{
	int		i;
	float	*v;

	qglBegin (GL_POLYGON);
	v = p->verts[0];
	for (i=0 ; i<p->numverts ; i++, v+= VERTEXSIZE)
	{
		qglTexCoord2f (v[3], v[4]);
		qglVertex3fv (v);
	}
	qglEnd ();
}


/*
** R_DrawTriangleOutlines
*/
void R_DrawTriangleOutlines (void)
{
	int			i, j;
	glpoly_t	*p;

	if (!gl_showtris->value)
		return;

	qglDisable (GL_TEXTURE_2D);
	qglDisable (GL_DEPTH_TEST);
	qglColor4f (1,1,1,1);

	for (i=0 ; i<MAX_LIGHTMAPS ; i++)
	{
		msurface_t *surf;

		for ( surf = gl_lms.lightmap_surfaces[i]; surf != 0; surf = surf->lightmapchain )
		{
			p = surf->polys;
			for ( ; p ; p=p->chain)
			{
				for (j=2 ; j<p->numverts ; j++ )
				{
					qglBegin (GL_LINE_STRIP);
					qglVertex3fv (p->verts[0]);
					qglVertex3fv (p->verts[j-1]);
					qglVertex3fv (p->verts[j]);
					qglVertex3fv (p->verts[0]);
					qglEnd ();
				}
			}
		}
	}

	qglEnable (GL_DEPTH_TEST);
	qglEnable (GL_TEXTURE_2D);
}

/*
** DrawGLPolyChain
*/
void DrawGLPolyChain( glpoly_t *p, float soffset, float toffset )
{
	if ( soffset == 0 && toffset == 0 )
	{
		for ( ; p != 0; p = p->chain )
		{
			float *v;
			int j;

			qglBegin (GL_POLYGON);
			v = p->verts[0];
			for (j=0 ; j<p->numverts ; j++, v+= VERTEXSIZE)
			{
				qglTexCoord2f (v[5], v[6] );
				qglVertex3fv (v);
			}
			qglEnd ();
		}
	}
	else
	{
		for ( ; p != 0; p = p->chain )
		{
			float *v;
			int j;

			qglBegin (GL_POLYGON);
			v = p->verts[0];
			for (j=0 ; j<p->numverts ; j++, v+= VERTEXSIZE)
			{
				qglTexCoord2f (v[5] - soffset, v[6] - toffset );
				qglVertex3fv (v);
			}
			qglEnd ();
		}
	}
}

/*
** R_BlendLightMaps
**
** This routine takes all the given light mapped surfaces in the world and
** blends them into the framebuffer.
*/
void R_BlendLightmaps (void)
{
	int			i;
	msurface_t	*surf, *newdrawsurf = 0;

	// don't bother if we're set to fullbright
	if (r_fullbright->value)
		return;
	if (!r_worldmodel->lightdata)
		return;

	// don't bother writing Z
	qglDepthMask( 0 );

	/*
	** set the appropriate blending mode unless we're only looking at the
	** lightmaps.
	*/
	if (!gl_lightmap->value)
	{
		qglEnable (GL_BLEND);

		if ( gl_saturatelighting->value )
		{
			qglBlendFunc( GL_ONE, GL_ONE );
		}
		else
		{
			if ( gl_monolightmap->string[0] != '0' )
			{
				switch ( toupper( gl_monolightmap->string[0] ) )
				{
				case 'I':
					qglBlendFunc (GL_ZERO, GL_SRC_COLOR );
					break;
				case 'L':
					qglBlendFunc (GL_ZERO, GL_SRC_COLOR );
					break;
				case 'A':
				default:
					qglBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
					break;
				}
			}
			else
			{
				qglBlendFunc (GL_ZERO, GL_SRC_COLOR );
			}
		}
	}

	if ( currentmodel == r_worldmodel )
		c_visible_lightmaps = 0;

	/*
	** render static lightmaps first
	*/
	for ( i = 1; i < MAX_LIGHTMAPS; i++ )
	{
		if ( gl_lms.lightmap_surfaces[i] )
		{
			if (currentmodel == r_worldmodel)
				c_visible_lightmaps++;
			GL_Bind( gl_state.lightmap_textures + i);

			for ( surf = gl_lms.lightmap_surfaces[i]; surf != 0; surf = surf->lightmapchain )
			{
				if ( surf->polys )
					DrawGLPolyChain( surf->polys, 0, 0 );
			}
		}
	}

	/*
	** render dynamic lightmaps
	*/
	if ( gl_dynamic->value )
	{
		LM_InitBlock();

		GL_Bind( gl_state.lightmap_textures+0 );

		if (currentmodel == r_worldmodel)
			c_visible_lightmaps++;

		newdrawsurf = gl_lms.lightmap_surfaces[0];

		for ( surf = gl_lms.lightmap_surfaces[0]; surf != 0; surf = surf->lightmapchain )
		{
			int		smax, tmax;
			byte	*base;

			smax = (surf->extents[0]>>4)+1;
			tmax = (surf->extents[1]>>4)+1;

			if ( LM_AllocBlock( smax, tmax, &surf->dlight_s, &surf->dlight_t ) )
			{
				base = gl_lms.lightmap_buffer;
				base += ( surf->dlight_t * BLOCK_WIDTH + surf->dlight_s ) * LIGHTMAP_BYTES;

				R_BuildLightMap (surf, base, BLOCK_WIDTH*LIGHTMAP_BYTES);
			}
			else
			{
				msurface_t *drawsurf;

				// upload what we have so far
				LM_UploadBlock( true );

				// draw all surfaces that use this lightmap
				for ( drawsurf = newdrawsurf; drawsurf != surf; drawsurf = drawsurf->lightmapchain )
				{
					if ( drawsurf->polys )
						DrawGLPolyChain( drawsurf->polys, 
							              ( drawsurf->light_s - drawsurf->dlight_s ) * ( 1.0 / 128.0 ), 
										( drawsurf->light_t - drawsurf->dlight_t ) * ( 1.0 / 128.0 ) );
				}

				newdrawsurf = drawsurf;

				// clear the block
				LM_InitBlock();

				// try uploading the block now
				if ( !LM_AllocBlock( smax, tmax, &surf->dlight_s, &surf->dlight_t ) )
				{
					ri.Sys_Error( ERR_FATAL, "Consecutive calls to LM_AllocBlock(%d,%d) failed (dynamic)\n", smax, tmax );
				}

				base = gl_lms.lightmap_buffer;
				base += ( surf->dlight_t * BLOCK_WIDTH + surf->dlight_s ) * LIGHTMAP_BYTES;

				R_BuildLightMap (surf, base, BLOCK_WIDTH*LIGHTMAP_BYTES);
			}
		}

		/*
		** draw remainder of dynamic lightmaps that haven't been uploaded yet
		*/
		if ( newdrawsurf )
			LM_UploadBlock( true );

		for ( surf = newdrawsurf; surf != 0; surf = surf->lightmapchain )
		{
			if ( surf->polys )
				DrawGLPolyChain( surf->polys, ( surf->light_s - surf->dlight_s ) * ( 1.0 / 128.0 ), ( surf->light_t - surf->dlight_t ) * ( 1.0 / 128.0 ) );
		}
	}

	/*
	** restore state
	*/
	qglDisable (GL_BLEND);
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	qglDepthMask( 1 );
}

/*
================
R_RenderBrushPoly
================
*/
void R_RenderBrushPoly (msurface_t *fa)
{
	qboolean kp_dirty = false, kp_dlit = false;	// KP-PORT
	int			maps;
	image_t		*image;
	qboolean is_dynamic = false;

	c_brush_polys++;

	image = R_TextureAnimation (fa->texinfo);

	if (fa->flags & SURF_DRAWTURB)
	{	
		GL_Bind( image->texnum );

		// warp texture, no lightmaps
		GL_TexEnv( GL_MODULATE );
		qglColor4f( gl_state.inverse_intensity, 
			        gl_state.inverse_intensity,
					gl_state.inverse_intensity,
					1.0F );
		EmitWaterPolys (fa);
		GL_TexEnv( GL_REPLACE );

		return;
	}
	else
	{
		GL_Bind( image->texnum );

		GL_TexEnv( GL_REPLACE );
	}

//======
//PGM
	// KP-PORT (gl_reflections draw pass): ported from
	// decomp/ref_gl/100135F0_R_RenderBrushPoly.c. Retail draws the
	// surface exactly ONCE per call, either the normal opaque draw
	// (the else branch below) OR, when gl_reflections is enabled and
	// this surface's texinfo has SURF_REFLECT_FAKE set (0x10000000,
	// game/q_shared.h -- a cheap "fast/fake reflection" surface flag,
	// already flowing through Mod_LoadTexinfo's verbatim flags copy
	// with no loader change needed), the SAME already-bound base
	// texture redrawn with additive GL_ONE/GL_SRC_COLOR blending
	// instead. This is NOT an environment-mapped/texgen reflection and
	// does NOT sample tex_reflmap/tex_specular (kp_fog.c) -- those
	// globals were not referenced anywhere in this decompiled function;
	// this pass reuses the surface's own texture/UVs (retail's "fake"
	// reflection trick). gl_specular/gl_test_specular gate a different,
	// unrelated dynamic-lightmap specular-highlight computation inside
	// R_BuildLightMap (decomp/ref_gl/100058A0_sub_100058A0.c), not this
	// function -- porting that is a separate, larger follow-up, not
	// part of this draw pass.
	if (gl_reflections->value && (fa->texinfo->flags & SURF_REFLECT_FAKE))
	{
		qglBlendFunc (GL_ONE, GL_SRC_COLOR);
		qglEnable (GL_BLEND);
		DrawGLPoly (fa->polys);	// KP-PORT: no SURF_FLOWING scroll outside warps (retail)
		qglDisable (GL_BLEND);
	}
	else
	{
		DrawGLPoly (fa->polys);
	}
//PGM
//======

	/*
	** KP-PORT: lightmap burnt this frame (retail R_RenderBrushPoly
	** 0x100 test) -- force a permanent re-upload even with gl_dynamic 0; if the
	** surface is also dlit, hide that for the upload and restore it after.
	*/
	if ( fa->flags & SURF_LIGHTMAP_DIRTY )
	{
		fa->flags &= ~SURF_LIGHTMAP_DIRTY;
		kp_dirty = true;
		if ( fa->dlightframe == r_framecount )
		{
			kp_dlit = true;
			fa->dlightframe = 0;
		}
	}

	/*
	** check for lightmap modification
	*/
	for ( maps = 0; maps < MAXLIGHTMAPS && fa->styles[maps] != 255; maps++ )
	{
		if ( r_newrefdef.lightstyles[fa->styles[maps]].white != fa->cached_light[maps] )
			goto dynamic;
	}

	// dynamic this frame or dynamic previously
	if ( ( fa->dlightframe == r_framecount ) )
	{
dynamic:
		if ( gl_dynamic->value )
		{
			if (!( fa->texinfo->flags & (SURF_SKY|SURF_TRANS33|SURF_TRANS66|SURF_WARP ) ) )
			{
				is_dynamic = true;
			}
		}
	}

	if ( kp_dirty && !( fa->texinfo->flags & (SURF_SKY|SURF_TRANS33|SURF_TRANS66|SURF_WARP) ) )
		is_dynamic = true;

	if ( is_dynamic )
	{
		if ( ( fa->styles[maps] >= 32 || fa->styles[maps] == 0 ) && ( fa->dlightframe != r_framecount ) )
		{
			unsigned	temp[34*34];
			int			smax, tmax;

			smax = (fa->extents[0]>>4)+1;
			tmax = (fa->extents[1]>>4)+1;

			R_BuildLightMap( fa, (void *)temp, smax*4 );
			R_SetCacheState( fa );

			GL_Bind( gl_state.lightmap_textures + fa->lightmaptexturenum );

			qglTexSubImage2D( GL_TEXTURE_2D, 0,
							  fa->light_s, fa->light_t, 
							  smax, tmax, 
							  GL_LIGHTMAP_FORMAT, 
							  GL_UNSIGNED_BYTE, temp );

			if ( kp_dlit )
			{	// still dlit: draw through the dynamic chain as retail does
				fa->dlightframe = r_framecount;
				fa->lightmapchain = gl_lms.lightmap_surfaces[0];
				gl_lms.lightmap_surfaces[0] = fa;
			}
			else
			{
				fa->lightmapchain = gl_lms.lightmap_surfaces[fa->lightmaptexturenum];
				gl_lms.lightmap_surfaces[fa->lightmaptexturenum] = fa;
			}
		}
		else
		{
			fa->lightmapchain = gl_lms.lightmap_surfaces[0];
			gl_lms.lightmap_surfaces[0] = fa;
		}
	}
	else
	{
		// KP-PORT: retail 0x100135F0 puts the surface in exactly one
		// lightmap chain; the port also added dynamic surfaces to their own
		// page chain, so they were lightmapped twice (darker)
		if ( kp_dlit )
			fa->dlightframe = r_framecount;
		fa->lightmapchain = gl_lms.lightmap_surfaces[fa->lightmaptexturenum];
		gl_lms.lightmap_surfaces[fa->lightmaptexturenum] = fa;
	}
}


static void GL_RenderLightmappedPoly( msurface_t *surf );

/*
=============================================================

	PATCH (community patch v1.21p12): SEE-THROUGH SURFACES

	- Lightmaps, dlights and charring on see-through surfaces; free-standing
	  windows (SURF_KP_FLATALPHA) keep the flat look (report B2, R_DrawAlphaSurfaces
	  P:sub_110089CC).
	- Alpha-tested SURF_ALPHA surfaces: 0.6, or 0.03 for standalone images
	  (has_alpha 3); GL_ALPHA_TEST is otherwise off (P:sub_1100811A).
	- Surfaces of brush entities merged into the world's back-to-front list by
	  depth, and translucent entities drawn in between (P:sub_110088D3).
	- Animated see-through textures.

=============================================================
*/

entity_t	kp_worldent;		// PATCH (P:sub_1100805C): R_DrawWorld's entity, outlives it
qboolean	kp_drawing_trans;	// a deferred translucent entity is being drawn

/*
** KP_LightmapTexEnv
**
** Texture environment of the lightmap unit (TMU1, left selected). The port
** uses the combiner when it can so that the lightmap scales the colour only:
** the lightmap's alpha is its brightest channel (R_BuildLightMap), and with
** plain GL_MODULATE it would thin out alpha-tested fences and see-through
** surfaces in dark areas.
*/
static void KP_LightmapTexEnv (qboolean honour_gl_lightmap)
{
	GL_SelectTexture( GL_TEXTURE1 );
	if ( honour_gl_lightmap && gl_lightmap->value )
		GL_TexEnv( GL_REPLACE );
	else if ( gl_state.texenv_combine )
	{
		GL_TexEnv( GL_COMBINE_ARB );
		qglTexEnvi( GL_TEXTURE_ENV, GL_COMBINE_RGB_ARB, GL_MODULATE );
		qglTexEnvi( GL_TEXTURE_ENV, GL_SOURCE0_RGB_ARB, GL_TEXTURE );
		qglTexEnvi( GL_TEXTURE_ENV, GL_OPERAND0_RGB_ARB, GL_SRC_COLOR );
		qglTexEnvi( GL_TEXTURE_ENV, GL_SOURCE1_RGB_ARB, GL_PREVIOUS_ARB );
		qglTexEnvi( GL_TEXTURE_ENV, GL_OPERAND1_RGB_ARB, GL_SRC_COLOR );
		qglTexEnvi( GL_TEXTURE_ENV, GL_COMBINE_ALPHA_ARB, GL_REPLACE );
		qglTexEnvi( GL_TEXTURE_ENV, GL_SOURCE0_ALPHA_ARB, GL_PREVIOUS_ARB );
		qglTexEnvi( GL_TEXTURE_ENV, GL_OPERAND0_ALPHA_ARB, GL_SRC_ALPHA );
		qglTexEnvf( GL_TEXTURE_ENV, GL_RGB_SCALE_ARB, 1 );
	}
	else
		GL_TexEnv( GL_MODULATE );
}

/*
** KP_SetClampT
**
** PATCH (P:sub_1100811A): WRAP_T of the image bound on TMU0, cached per image
*/
static void KP_SetClampT (image_t *image, qboolean clamp)
{
	if ( (image->kp_clampT != 0) == (clamp != 0) )
		return;
	image->kp_clampT = clamp;
	GL_SelectTexture( GL_TEXTURE0 );
	qglTexParameterf( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, clamp ? GL_CLAMP_TO_EDGE : GL_REPEAT );
}

/*
** KP_ClassifyAlphaPoly
**
** PATCH (P:sub_1100811A): one-time t-range classification of a SURF_ALPHA
** polygon. A polygon inside one tile has its t shifted into 0..1; if it
** reaches the tile's top or bottom edge the texture is clamped there, so a
** single-tile sign or fence does not bleed the opposite edge in.
*/
static int KP_ClassifyAlphaPoly (glpoly_t *p, image_t *image)
{
	int		i;
	float	*v, tmin, tmax, h, off;

	if ( p->flags & KP_POLY_TANY )
		return p->flags & KP_POLY_TANY;

	tmin = 999999;
	tmax = -999999;
	for ( i = 0, v = p->verts[0]; i < p->numverts; i++, v += VERTEXSIZE )
	{
		if ( v[4] < tmin )
			tmin = v[4];
		if ( v[4] > tmax )
			tmax = v[4];
	}
	h = 0.5f / ( image->height > 0 ? image->height : 1 );
	off = (float)floor( tmin + h );
	if ( tmax - off - 1 >= h )
		p->flags |= KP_POLY_TREPEAT;
	else
	{
		p->flags |= ( tmax - off - 1 > -h || tmin - off < h ) ? KP_POLY_TCLAMP : KP_POLY_TANY;
		for ( i = 0, v = p->verts[0]; i < p->numverts; i++, v += VERTEXSIZE )
			v[4] -= off;
	}
	return p->flags & KP_POLY_TANY;
}

/*
** KP_DrawLitPolys
**
** PATCH (P:sub_1100811A): the multitexture polygon drawer. Texture on TMU0,
** lightmap on TMU1, both already bound.
*/
static void KP_DrawLitPolys (msurface_t *surf, image_t *image)
{
	glpoly_t	*p;
	float		*v;
	int			i, mode = KP_POLY_TREPEAT;
	qboolean	atest = ( surf->texinfo->flags & SURF_ALPHA ) && image->has_alpha;
	qboolean	wasatest = false;

	if ( atest )
	{
		wasatest = qglIsEnabled( GL_ALPHA_TEST );
		qglEnable( GL_ALPHA_TEST );
		qglAlphaFunc( GL_GREATER, image->has_alpha >= 3 ? 0.03f : 0.6f );
		mode = KP_ClassifyAlphaPoly( surf->polys, image );
	}
	if ( mode != KP_POLY_TANY )
		KP_SetClampT( image, mode == KP_POLY_TCLAMP );

	for ( p = surf->polys; p; p = p->chain )
	{
		v = p->verts[0];
		qglBegin( GL_POLYGON );
		for ( i = 0; i < p->numverts; i++, v += VERTEXSIZE )
		{
			qglMTexCoord2fSGIS( GL_TEXTURE0, v[3], v[4] );
			qglMTexCoord2fSGIS( GL_TEXTURE1, v[5], v[6] );
			qglVertex3fv( v );
		}
		qglEnd();
	}

	if ( atest )
	{
		// a translucent brush entity is drawn alpha-tested at 0.03 as a whole
		// (R_DrawTransEntity); give that back
		if ( wasatest && kp_drawing_trans )
			qglAlphaFunc( GL_GREATER, 0.03f );
		else
		{
			qglDisable( GL_ALPHA_TEST );
			qglAlphaFunc( GL_GREATER, 0.666f );
		}
	}
}

/*
** KP_IsAlphaChainSurf
**
** PATCH (P:0x11008666, R_RecursiveWorldNode and R_DrawInlineBModel): TRANS33/66
** surfaces and standalone alpha images are drawn blended and sorted; fences
** and grills stay in the opaque pass (alpha-tested). Without multitexture the
** port keeps every SURF_ALPHA surface in the alpha chain (no lightmap path).
*/
static qboolean KP_IsAlphaChainSurf (msurface_t *s)
{
	int	f = s->texinfo->flags;

	if ( f & (SURF_TRANS33|SURF_TRANS66) )
		return true;
	if ( f & SURF_ALPHA )
		return !qglMTexCoord2fSGIS || ( s->texinfo->image->has_alpha & 2 );
	return false;
}

/*
** KP_RayHitsSurface
**
** PATCH (P:sub_110088D3): the line from the eye to p crosses surface w (p is
** behind w as seen from the eye). The crossing point is tested against the
** surface's texture-space bounds. Brush-entity surfaces are tested in entity
** space (translation only, as the patch).
*/
static qboolean KP_RayHitsSurface (msurface_t *w, vec3_t p)
{
	vec3_t		eye, q, pt;
	float		de, dp, f, s, t;
	mtexinfo_t	*tex = w->texinfo;
	entity_t	*o = w->kp_alphaowner;

	VectorCopy( r_newrefdef.vieworg, eye );
	VectorCopy( p, q );
	if ( o && o != &kp_worldent )
	{
		VectorSubtract( eye, o->origin, eye );
		VectorSubtract( q, o->origin, q );
	}
	de = DotProduct( eye, w->plane->normal ) - w->plane->dist;
	dp = DotProduct( q, w->plane->normal ) - w->plane->dist;
	if ( de * dp > 0 || de == dp )
		return false;
	f = de / ( de - dp );
	pt[0] = eye[0] + f * ( q[0] - eye[0] );
	pt[1] = eye[1] + f * ( q[1] - eye[1] );
	pt[2] = eye[2] + f * ( q[2] - eye[2] );
	s = DotProduct( pt, tex->vecs[0] ) + tex->vecs[0][3];
	t = DotProduct( pt, tex->vecs[1] ) + tex->vecs[1][3];
	return s >= w->kp_stbounds[0] && s <= w->kp_stbounds[2]
		&& t >= w->kp_stbounds[1] && t <= w->kp_stbounds[3];
}

/*
** KP_AlphaSurfCentre -- PATCH (P:sub_1100545F), in world space
*/
static void KP_AlphaSurfCentre (msurface_t *s, vec3_t out)
{
	if ( ( s->flags & SURF_DRAWTURB ) && s->polys )
		VectorCopy( s->polys->verts[0], out );
	else
		VectorCopy( s->kp_centroid, out );
	if ( s->kp_alphaowner && s->kp_alphaowner != &kp_worldent )
		VectorAdd( out, s->kp_alphaowner->origin, out );
}

/*
** KP_MergeAlphaSurfaces
**
** PATCH (P:sub_110089CC step 1): the world's alpha surfaces are chained back
** to front during the BSP walk; brush entities are drawn afterwards, so their
** surfaces sit at the head of the chain. Each of those is moved in front of
** the first world surface it is behind, or to the end.
*/
static msurface_t *KP_MergeAlphaSurfaces (msurface_t *list)
{
	msurface_t	*bhead, *prev, *b, *next, **link;
	vec3_t		c;

	if ( !list || list->kp_alphaowner == &kp_worldent )
		return list;

	bhead = list;
	prev = NULL;
	while ( list && list->kp_alphaowner != &kp_worldent )
	{
		prev = list;
		list = list->texturechain;
	}
	prev->texturechain = NULL;

	for ( b = bhead; b; b = next )
	{
		next = b->texturechain;
		KP_AlphaSurfCentre( b, c );
		for ( link = &list; *link; link = &(*link)->texturechain )
			if ( KP_RayHitsSurface( *link, c ) )
				break;
		b->texturechain = *link;
		*link = b;
	}
	return list;
}

/*
** KP_LoadOwnerMatrix
**
** The port draws a brush entity's see-through surfaces where the entity is
** (moved, rotated); retail and the patch draw them with the world matrix.
*/
static void KP_LoadOwnerMatrix (entity_t *e)
{
	qglLoadMatrixf( r_world_matrix );
	if ( e && e != &kp_worldent )
	{
		e->angles[0] = -e->angles[0];	// stupid quake bug
		e->angles[2] = -e->angles[2];	// stupid quake bug
		R_RotateForEntity( e );
		e->angles[0] = -e->angles[0];	// stupid quake bug
		e->angles[2] = -e->angles[2];	// stupid quake bug
	}
}

static qboolean	kp_alpha_mt;		// multitexture on inside R_DrawAlphaSurfaces
static entity_t	*kp_alpha_matent;	// entity whose matrix is loaded

static void KP_AlphaStateReset (void)
{
	if ( kp_alpha_mt )
	{
		GL_EnableMultitexture( false );
		kp_alpha_mt = false;
	}
	GL_SelectTexture( GL_TEXTURE0 );
	GL_TexEnv( GL_MODULATE );
	qglLoadMatrixf( r_world_matrix );
	kp_alpha_matent = &kp_worldent;
}

/*
** KP_DrawTransEntsBehind
**
** PATCH (P:sub_110089CC step 2): translucent entities behind surface s are
** drawn before it, farthest first.
*/
/*
** KP_TransEntBehind -- KP-PORT (sy_h truck cut
** scene). Whether deferred translucent entity e is behind surface s. The
** patch tests only the centre of the model's bounds. For a brush entity that
** hugs glass, like sy_h's blood func_wall (RF2_SURF_ALPHA brushes just
** inside the cab windows), the line to the centre misses every pane, so the
** blood was drawn after the glass and failed the depth test from outside
** (retail drew it before all see-through surfaces). A brush entity is now
** behind s if any of its surfaces facing the eye is.
*/
static qboolean KP_TransEntBehind (entity_t *e, msurface_t *s)
{
	model_t		*m = e->model;
	msurface_t	*ps;
	vec3_t		c, org;
	float		dot;
	int			i;

	if ( m && m->type == mod_brush && m->nummodelsurfaces > 0 && m->nummodelsurfaces <= 256 )
	{
		VectorSubtract( r_newrefdef.vieworg, e->origin, org );
		ps = &m->surfaces[m->firstmodelsurface];
		for ( i = 0; i < m->nummodelsurfaces; i++, ps++ )
		{
			dot = DotProduct( org, ps->plane->normal ) - ps->plane->dist;
			if ( !( ( ( ps->flags & SURF_PLANEBACK ) && dot < -BACKFACE_EPSILON )
				|| ( !( ps->flags & SURF_PLANEBACK ) && dot > BACKFACE_EPSILON ) ) )
				continue;
			VectorAdd( ps->kp_centroid, e->origin, c );
			if ( KP_RayHitsSurface( s, c ) )
				return true;
		}
		return false;
	}

	VectorCopy( e->origin, c );
	if ( m )
	{
		c[0] += ( m->mins[0] + m->maxs[0] ) * 0.5f;
		c[1] += ( m->mins[1] + m->maxs[1] ) * 0.5f;
		c[2] += ( m->mins[2] + m->maxs[2] ) * 0.5f;
	}
	return KP_RayHitsSurface( s, c );
}

static void KP_DrawTransEntsBehind (msurface_t *s)
{
	int			i;
	entity_t	*e;

	for ( i = 0; i < kp_num_trans && kp_trans_pending; i++ )
	{
		if ( kp_trans_done[i] )
			continue;
		e = &r_newrefdef.entities[kp_trans_order[i]];
		if ( e->flags & RF_BEAM )
			continue;
		if ( !KP_TransEntBehind( e, s ) )
			continue;
		KP_AlphaStateReset();
		R_DrawTransEntity( i );
		qglEnable( GL_BLEND );
		KP_AlphaStateReset();
	}
}

/*
================
R_DrawAlphaSurfaces

Draw water surfaces and windows.
The BSP tree is waled front to back, so unwinding the chain
of alpha_surfaces will draw back to front, giving proper ordering.
PATCH (community patch v1.21p12, P:sub_110089CC): see the block comment above.
================
*/
void R_DrawAlphaSurfaces (void)
{
	msurface_t	*s;
	entity_t	*owner;
	image_t		*image;
	float		intens, a;
	int			i;

	//
	// go back to the world matrix
	//
	qglLoadMatrixf (r_world_matrix);
	kp_alpha_matent = &kp_worldent;
	kp_alpha_mt = false;

	qglEnable (GL_BLEND);
	GL_SelectTexture( GL_TEXTURE0 );
	GL_TexEnv( GL_MODULATE );

	// the textures are prescaled up for a better lighting range,
	// so scale it back down
	intens = gl_state.inverse_intensity;

	for (s = KP_MergeAlphaSurfaces (r_alpha_surfaces) ; s ; s=s->texturechain)
	{
		if (kp_trans_pending)
			KP_DrawTransEntsBehind (s);

		// PATCH (P:sub_1100872A): the first translucent surface starts the
		// effect-visibility pass
		if ( ( s->texinfo->flags & (SURF_TRANS33|SURF_TRANS66) ) && !kp_fx_stage
			&& gl_state.stencil_bits && !( r_newrefdef.rdflags & RDF_NOWORLDMODELALPHA ) )
		{
			KP_AlphaStateReset ();
			R_BeginEffectStage1 ();
			KP_AlphaStateReset ();
		}
		if (kp_fx_stage)
		{
			kp_fx_alphasum += ( s->texinfo->flags & SURF_TRANS33 ) ? 0.33f : 0.66f;
			kp_fx_count++;
		}

		owner = s->kp_alphaowner ? s->kp_alphaowner : &kp_worldent;
		if (owner != kp_alpha_matent)
		{
			KP_LoadOwnerMatrix (owner);
			kp_alpha_matent = owner;
		}
		currententity = owner;
		image = R_TextureAnimation (s->texinfo);	// animated see-through surfaces

		if (s->texinfo->flags & SURF_ALPHA)
			a = 1;
		else if (s->texinfo->flags & SURF_TRANS33)
			a = 0.33f;
		else if (s->texinfo->flags & SURF_TRANS66)
			a = 0.66f;
		else
			a = 1;

		if ( ( s->flags & (SURF_DRAWTURB|SURF_KP_FLATALPHA) ) || !qglMTexCoord2fSGIS )
		{
			// water, free-standing windows: flat, as before
			if (kp_alpha_mt)
			{
				GL_EnableMultitexture( false );
				GL_TexEnv( GL_MODULATE );
				kp_alpha_mt = false;
			}
			c_brush_polys++;
			GL_Bind (image->texnum);
			qglColor4f (intens,intens,intens,a);
			if (s->flags & SURF_DRAWTURB)
				EmitWaterPolys (s);
			else
			{
				qboolean atest = ( s->texinfo->flags & SURF_ALPHA ) && image->has_alpha;

				KP_SetClampT (image, false);
				if (atest)
				{
					qglEnable (GL_ALPHA_TEST);
					qglAlphaFunc (GL_GREATER, image->has_alpha >= 3 ? 0.03f : 0.6f);
				}
				DrawGLPoly (s->polys);
				if (atest)
				{
					qglDisable (GL_ALPHA_TEST);
					qglAlphaFunc (GL_GREATER, 0.666f);
				}
			}
		}
		else
		{
			// lightmapped: texture * colour (for the alpha) on TMU0, lightmap
			// on TMU1; dlights, lightstyles and charring as on walls
			if (!kp_alpha_mt)
			{
				GL_EnableMultitexture( true );
				KP_LightmapTexEnv( true );
				GL_SelectTexture( GL_TEXTURE0 );
				GL_TexEnv( GL_MODULATE );
				kp_alpha_mt = true;
			}
			qglColor4f (1,1,1,a);
			GL_RenderLightmappedPoly (s);
		}
	}

	KP_AlphaStateReset ();

	// PATCH: translucent entities in front of every see-through surface
	for (i = 0; i < kp_num_trans && kp_trans_pending; i++)
	{
		if (kp_trans_done[i] || (r_newrefdef.entities[kp_trans_order[i]].flags & RF_BEAM))
			continue;
		R_DrawTransEntity (i);
		qglEnable (GL_BLEND);
		KP_AlphaStateReset ();
	}

	GL_TexEnv( GL_REPLACE );
	qglColor4f (1,1,1,1);
	qglDisable (GL_BLEND);

	r_alpha_surfaces = NULL;
}

/*
================
DrawTextureChains
================
*/
void DrawTextureChains (void)
{
	int		i;
	msurface_t	*s;
	image_t		*image;

	c_visible_textures = 0;

//	GL_TexEnv( GL_REPLACE );

	if ( !qglSelectTextureSGIS && !qglActiveTextureARB )
	{
		for ( i = 0, image=gltextures ; i<numgltextures ; i++,image++)
		{
			if (!image->registration_sequence)
				continue;
			s = image->texturechain;
			if (!s)
				continue;
			c_visible_textures++;

			for ( ; s ; s=s->texturechain)
				R_RenderBrushPoly (s);

			image->texturechain = NULL;
		}
	}
	else
	{
		for ( i = 0, image=gltextures ; i<numgltextures ; i++,image++)
		{
			if (!image->registration_sequence)
				continue;
			if (!image->texturechain)
				continue;
			c_visible_textures++;

			for ( s = image->texturechain; s ; s=s->texturechain)
			{
				if ( !( s->flags & SURF_DRAWTURB ) )
					R_RenderBrushPoly (s);
			}
		}

		GL_EnableMultitexture( false );
		for ( i = 0, image=gltextures ; i<numgltextures ; i++,image++)
		{
			if (!image->registration_sequence)
				continue;
			s = image->texturechain;
			if (!s)
				continue;

			for ( ; s ; s=s->texturechain)
			{
				if ( s->flags & SURF_DRAWTURB )
					R_RenderBrushPoly (s);
			}

			image->texturechain = NULL;
		}
//		GL_EnableMultitexture( true );
	}

	GL_TexEnv( GL_REPLACE );
}


static void GL_RenderLightmappedPoly( msurface_t *surf )
{
	int		map;
	image_t *image = R_TextureAnimation( surf->texinfo );
	qboolean is_dynamic = false;
	unsigned lmtex = surf->lightmaptexturenum;
	qboolean kp_dirty = false, kp_dlit = false;	// KP-PORT

	// KP-PORT: burnt lightmap -- retail sub_10013D20 clears the flag,
	// resets cached_light to -9999 and re-uploads (see R_RenderBrushPoly)
	if ( surf->flags & SURF_LIGHTMAP_DIRTY )
	{
		surf->flags &= ~SURF_LIGHTMAP_DIRTY;
		kp_dirty = true;
		if ( surf->dlightframe == r_framecount )
		{
			kp_dlit = true;
			surf->dlightframe = 0;
		}
		// retail: cached_light = -9999 so the next frame rebuilds it too
		for ( map = 0; map < MAXLIGHTMAPS && surf->styles[map] != 255; map++ )
			surf->cached_light[map] = -9999;
	}

	for ( map = 0; map < MAXLIGHTMAPS && surf->styles[map] != 255; map++ )
	{
		if ( r_newrefdef.lightstyles[surf->styles[map]].white != surf->cached_light[map] )
			goto dynamic;
	}

	// dynamic this frame or dynamic previously
	if ( ( surf->dlightframe == r_framecount ) )
	{
dynamic:
		if ( gl_dynamic->value )
		{
			// PATCH (community patch v1.21p12, 0x10013E12 mask 0x3c -> 0x0c):
			// see-through surfaces are lit dynamically too
			if ( !(surf->texinfo->flags & (SURF_SKY|SURF_WARP ) ) )
			{
				is_dynamic = true;
			}
		}
	}

	if ( kp_dirty && !( surf->texinfo->flags & (SURF_SKY|SURF_WARP) ) )	// PATCH: 0x0c
	{
		is_dynamic = true;
	}

	if ( is_dynamic )
	{
		unsigned	temp[128*128];
		int			smax, tmax;
		qboolean	kp_static = false;

		// retail tests the style after the last one for a burnt surface
		// (always the static-page upload), not the one the style check
		// stopped at
		if ( ( kp_dirty || surf->styles[map] >= 32 || surf->styles[map] == 0 ) && ( surf->dlightframe != r_framecount ) )
		{
			smax = (surf->extents[0]>>4)+1;
			tmax = (surf->extents[1]>>4)+1;

			R_BuildLightMap( surf, (void *)temp, smax*4 );
			R_SetCacheState( surf );

			GL_MBind( GL_TEXTURE1, gl_state.lightmap_textures + surf->lightmaptexturenum );

			lmtex = surf->lightmaptexturenum;

			qglTexSubImage2D( GL_TEXTURE_2D, 0,
							  surf->light_s, surf->light_t, 
							  smax, tmax, 
							  GL_LIGHTMAP_FORMAT, 
							  GL_UNSIGNED_BYTE, temp );

			// KP-PORT: retail 0x10013D20 -- a burnt surface that is
			// also dlit this frame gets its static page updated AND is then
			// drawn with the dlight (falls through to the dynamic upload).
			// The port drew the static page only, so the dlights vanished on
			// every frame with a new burn: the flashlight + flamethrower
			// floor flicker.
			if ( kp_dlit )
				surf->dlightframe = r_framecount;
			else
				kp_static = true;
		}
		if ( !kp_static )
		{
			smax = (surf->extents[0]>>4)+1;
			tmax = (surf->extents[1]>>4)+1;

			R_BuildLightMap( surf, (void *)temp, smax*4 );

			GL_MBind( GL_TEXTURE1, gl_state.lightmap_textures + 0 );

			lmtex = 0;

			qglTexSubImage2D( GL_TEXTURE_2D, 0,
							  surf->light_s, surf->light_t, 
							  smax, tmax, 
							  GL_LIGHTMAP_FORMAT, 
							  GL_UNSIGNED_BYTE, temp );

		}

		c_brush_polys++;

		GL_MBind( GL_TEXTURE0, image->texnum );
		GL_MBind( GL_TEXTURE1, gl_state.lightmap_textures + lmtex );

		// KP-PORT: retail has no SURF_FLOWING scroll on lightmapped surfaces
		// PATCH (P:sub_1100839E -> P:sub_1100811A): alpha test and T clamp
		KP_DrawLitPolys( surf, image );
	}
	else
	{
		c_brush_polys++;

		GL_MBind( GL_TEXTURE0, image->texnum );
		GL_MBind( GL_TEXTURE1, gl_state.lightmap_textures + lmtex );

		// KP-PORT: retail has no SURF_FLOWING scroll on lightmapped surfaces
		// PATCH (P:sub_1100839E -> P:sub_1100811A): alpha test and T clamp
		KP_DrawLitPolys( surf, image );
	}
}

/*
=================
R_DrawInlineBModel
=================
*/
void R_DrawInlineBModel (void)
{
	int			i, k;
	cplane_t	*pplane;
	float		dot;
	msurface_t	*psurf;
	dlight_t	*lt;

	// calculate dynamic lighting for bmodel
	if ( !gl_flashblend->value && gl_dynamic->value == 1.0f )	// PATCH: gl_dynamic partial/none = no dlights
	{
		lt = r_newrefdef.dlights;
		for (k=0 ; k<r_newrefdef.num_dlights ; k++, lt++)
		{
			R_MarkLights (lt, 1<<k, currentmodel->nodes + currentmodel->firstnode);
		}
	}

	psurf = &currentmodel->surfaces[currentmodel->firstmodelsurface];

	if ( currententity->renderfx & RF2_SURF_ALPHA )
	{
		// KP-PORT (RF2_ alpha-channel wiring): real per-pixel TGA
		// alpha (SURF2_ALPHA doors/trains, RF2_SURF_ALPHA on the wire) --
		// unlike RF_TRANSLUCENT's flat 25% hack below, this uses a real
		// srcAlpha blend with full white vertex color so the texture's own
		// alpha channel (not a fixed modulation factor) drives per-pixel
		// transparency, matching what the SURF2_ALPHA spawnflag is for.
		qglEnable (GL_BLEND);
		qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		qglColor4f (1,1,1,1);
		GL_TexEnv( GL_MODULATE );
	}
	else if ( currententity->flags & RF_TRANSLUCENT )
	{
		qglEnable (GL_BLEND);
		qglColor4f (1,1,1,0.25);
		GL_TexEnv( GL_MODULATE );
	}

	//
	// draw texture
	//
	for (i=0 ; i<currentmodel->nummodelsurfaces ; i++, psurf++)
	{
	// find which side of the node we are on
		pplane = psurf->plane;

		dot = DotProduct (modelorg, pplane->normal) - pplane->dist;

	// draw the polygon
		if (((psurf->flags & SURF_PLANEBACK) && (dot < -BACKFACE_EPSILON)) ||
			(!(psurf->flags & SURF_PLANEBACK) && (dot > BACKFACE_EPSILON)))
		{
			// KP-PORT (world-surface TGA alpha fix):
			// SURF_ALPHA (0x1000, "wire fence effect flag", game/q_shared.h)
			// added alongside TRANS33/TRANS66 so a wire/fence texture on a
			// brush-model ENTITY (func_wall/func_door/func_train) also routes
			// through the alpha-tested draw path in R_DrawAlphaSurfaces below,
			// instead of the fully-opaque path (which ignores texinfo alpha
			// entirely). Defensive parity with the R_RecursiveWorldNode edit --
			// steel1.bsp's own wire-fence geometry is worldspawn, not an entity,
			// but another map could have the same texture on a func_wall.
			// PATCH (community patch v1.21p12, P:0x1100869B at 0x10013C62):
			// the world's rule (KP_IsAlphaChainSurf), the surface remembers its
			// entity; a translucent entity drawn from R_DrawAlphaSurfaces
			// draws all of its surfaces now.
			if ( !kp_drawing_trans && KP_IsAlphaChainSurf (psurf) )
			{	// add to the translucent chain
				psurf->kp_alphaowner = currententity;
				psurf->texturechain = r_alpha_surfaces;
				r_alpha_surfaces = psurf;
			}
			else if ( qglMTexCoord2fSGIS && !( psurf->flags & SURF_DRAWTURB ) )
			{
				GL_RenderLightmappedPoly( psurf );
			}
			else
			{
				GL_EnableMultitexture( false );
				R_RenderBrushPoly( psurf );
				GL_EnableMultitexture( true );
			}
		}
	}

	if ( !(currententity->flags & RF_TRANSLUCENT) &&
		!(currententity->renderfx & RF2_SURF_ALPHA) )
	{
		if ( !qglMTexCoord2fSGIS )
			R_BlendLightmaps ();
	}
	else
	{
		qglDisable (GL_BLEND);
		qglColor4f (1,1,1,1);
		GL_TexEnv( GL_REPLACE );
	}
}

/*
=================
R_DrawBrushModel
=================
*/
void R_DrawBrushModel (entity_t *e)
{
	vec3_t		mins, maxs;
	int			i;
	qboolean	rotated;

	if (currentmodel->nummodelsurfaces == 0)
		return;

	currententity = e;
	gl_state.currenttextures[0] = gl_state.currenttextures[1] = -1;

	if (e->angles[0] || e->angles[1] || e->angles[2])
	{
		rotated = true;
		for (i=0 ; i<3 ; i++)
		{
			mins[i] = e->origin[i] - currentmodel->radius;
			maxs[i] = e->origin[i] + currentmodel->radius;
		}
	}
	else
	{
		rotated = false;
		VectorAdd (e->origin, currentmodel->mins, mins);
		VectorAdd (e->origin, currentmodel->maxs, maxs);
	}

	if (R_CullBox (mins, maxs))
		return;

	qglColor3f (1,1,1);
	memset (gl_lms.lightmap_surfaces, 0, sizeof(gl_lms.lightmap_surfaces));

	VectorSubtract (r_newrefdef.vieworg, e->origin, modelorg);
	if (rotated)
	{
		vec3_t	temp;
		vec3_t	forward, right, up;

		VectorCopy (modelorg, temp);
		AngleVectors (e->angles, forward, right, up);
		modelorg[0] = DotProduct (temp, forward);
		modelorg[1] = -DotProduct (temp, right);
		modelorg[2] = DotProduct (temp, up);
	}

    qglPushMatrix ();
e->angles[0] = -e->angles[0];	// stupid quake bug
e->angles[2] = -e->angles[2];	// stupid quake bug
	R_RotateForEntity (e);
e->angles[0] = -e->angles[0];	// stupid quake bug
e->angles[2] = -e->angles[2];	// stupid quake bug

	GL_EnableMultitexture( true );
	GL_SelectTexture( GL_TEXTURE0);
	GL_TexEnv( GL_REPLACE );
	KP_LightmapTexEnv( false );		// TMU1, texture alpha kept (fences)

	R_DrawInlineBModel ();
	GL_EnableMultitexture( false );

	qglPopMatrix ();
}

/*
=============================================================

	WORLD MODEL

=============================================================
*/

/*
================
R_RecursiveWorldNode
================
*/
/*
================
R_DrawWindowReflections

KP-PORT: retail R_DrawUnkRenderPass_UNK 0x10012C60, called by
R_RenderView between R_DrawWorld and R_DrawEntitiesOnList.  Fakes reflections
on window surfaces (texinfo 0x4000: alpha 0.1, 0x8000: alpha 0.3, doubled on
non-3dfx cards) by drawing env/<sky>winrefl.tga additively (SRC_ALPHA, ONE)
over them.  Texcoords are a planar sphere map: the eye is pushed along the
surface normal by up to (2048 - nearest vertex distance) * 0.1, and each
vertex gets r = reflect(normalize(v - eye), n); s = 0.5 - r.y/2,
t = 0.5 - r.x/2.
================
*/
msurface_t	*r_reflsurfaces[MAX_REFL_SURFACES];
int			r_numreflsurfaces;
image_t		*r_winrefl_image;

void R_DrawWindowReflections (void)
{
	int			i, j;
	msurface_t	*surf;
	glpoly_t	*p;
	float		alpha, push, dist, d, *v;
	float		*n;
	qboolean	isnear;
	vec3_t		eye, dir, r;

	if (!r_winrefl_image || r_numreflsurfaces <= 0)
		return;

	GL_Bind (r_winrefl_image->texnum);
	qglDisable (GL_BLEND);
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE);
	qglEnable (GL_BLEND);
	GL_TexEnv (GL_MODULATE);
	KP_FogAdditive (true);

	for (i = 0; i < r_numreflsurfaces; i++)
	{
		surf = r_reflsurfaces[i];
		if (surf->texinfo->flags & KP_SURF_WINREFL_LIGHT)
			alpha = 0.1f;
		else if (surf->texinfo->flags & KP_SURF_WINREFL_HEAVY)
			alpha = 0.3f;
		else
			continue;
		if (!(gl_config.renderer & GL_RENDERER_3DFX))
			alpha += alpha;

		n = surf->plane->normal;

		// KP-PORT: retail 0x10012C60 steps through glpoly_t.chain (+4), which
		// nothing sets, so only a surface's first poly gets the reflection
		// (all of it for a normal surface; one fragment of a warped one)
		for (p = surf->polys; p; p = p->chain)
		{
			isnear = false;
			push = 0;
			for (j = 0, v = p->verts[0]; j < p->numverts; j++, v += VERTEXSIZE)
			{
				VectorSubtract (v, r_newrefdef.vieworg, dir);
				dist = VectorLength (dir);
				if (dist < 2048.0f)
				{
					isnear = true;
					if ((2048.0f - dist) * 0.1f > push)
						push = (2048.0f - dist) * 0.1f;
				}
			}
			if (isnear)
				VectorMA (r_newrefdef.vieworg, (surf->flags & SURF_PLANEBACK) ? -push : push, n, eye);
			else
				VectorCopy (r_newrefdef.vieworg, eye);

			qglColor4f (1, 1, 1, alpha);
			qglBegin (GL_POLYGON);
			for (j = 0, v = p->verts[0]; j < p->numverts; j++, v += VERTEXSIZE)
			{
				VectorSubtract (v, eye, dir);
				VectorNormalize (dir);
				d = 2.0f * DotProduct (dir, n);
				r[0] = dir[0] - d * n[0];
				r[1] = dir[1] - d * n[1];
				r[2] = dir[2] - d * n[2];
				VectorNormalize (r);
				qglTexCoord2f (0.5f - r[1] * 0.5f, 0.5f - r[0] * 0.5f);
				qglVertex3fv (v);
			}
			qglEnd ();
		}
	}

	// retail leaves (SRC_ALPHA, ONE) and MODULATE set; the port restores the
	// usual state for the passes that follow
	KP_FogAdditive (false);
	qglDisable (GL_BLEND);
	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	GL_TexEnv (GL_REPLACE);
	qglColor4f (1, 1, 1, 1);
}

void R_RecursiveWorldNode (mnode_t *node)
{
	int			c, side, sidebit;
	cplane_t	*plane;
	msurface_t	*surf, **mark;
	mleaf_t		*pleaf;
	float		dot;
	image_t		*image;

	if (node->contents == CONTENTS_SOLID)
		return;		// solid

	if (node->visframe != r_visframecount)
		return;
	if (R_CullBox (node->minmaxs, node->minmaxs+3))
		return;
	
// if a leaf node, draw stuff
	if (node->contents != -1)
	{
		pleaf = (mleaf_t *)node;

		// check for door connected areas
		if (r_newrefdef.areabits)
		{
			if (! (r_newrefdef.areabits[pleaf->area>>3] & (1<<(pleaf->area&7)) ) )
				return;		// not visible
		}

		mark = pleaf->firstmarksurface;
		c = pleaf->nummarksurfaces;

		if (c)
		{
			do
			{
				(*mark)->visframe = r_framecount;
				mark++;
			} while (--c);
		}

		return;
	}

// node is just a decision point, so go down the apropriate sides

// find which side of the node we are on
	plane = node->plane;

	switch (plane->type)
	{
	case PLANE_X:
		dot = modelorg[0] - plane->dist;
		break;
	case PLANE_Y:
		dot = modelorg[1] - plane->dist;
		break;
	case PLANE_Z:
		dot = modelorg[2] - plane->dist;
		break;
	default:
		dot = DotProduct (modelorg, plane->normal) - plane->dist;
		break;
	}

	if (dot >= 0)
	{
		side = 0;
		sidebit = 0;
	}
	else
	{
		side = 1;
		sidebit = SURF_PLANEBACK;
	}

// recurse down the children, front side first
	R_RecursiveWorldNode (node->children[side]);

	// draw stuff
	for ( c = node->numsurfaces, surf = r_worldmodel->surfaces + node->firstsurface; c ; c--, surf++)
	{
		// KP-PORT: retail R_RecursiveWorldNode 0x100142F0 collects
		// every surface of a visited node whose texinfo has 0x4000/0x8000 (before
		// the visframe test), up to 4096, for R_DrawWindowReflections.
		if (r_numreflsurfaces < MAX_REFL_SURFACES
			&& (surf->texinfo->flags & (KP_SURF_WINREFL_LIGHT | KP_SURF_WINREFL_HEAVY)))
			r_reflsurfaces[r_numreflsurfaces++] = surf;

		if (surf->visframe != r_framecount)
			continue;

		if ( (surf->flags & SURF_PLANEBACK) != sidebit )
			continue;		// wrong side

		if (surf->texinfo->flags & SURF_SKY)
		{	// just adds to visible sky bounds
			R_AddSkySurface (surf);
		}
		else if ( KP_IsAlphaChainSurf (surf) )	// PATCH (P:0x11008666), see below
		{	// add to the translucent chain
			// KP-PORT (world-surface TGA alpha fix):
			// added SURF_ALPHA (0x1000, "wire fence effect flag", game/q_shared.h)
			// to this routing check. Root cause: steel1.bsp's barbed-wire/fence
			// textures (sprites/wir_mf_v1ad, sprites/fenc_md, sprites/rail_v1,
			// sprites/rail_c2b, ...) compile with SURF_ALPHA set on their texinfo
			// but NOT TRANS33/TRANS66, so this WORLDSPAWN geometry (confirmed
			// via direct BSP model/face lookup -- these texinfos appear only in
			// model *0, no func_wall/func_door submodel owns them) never reached
			// the alpha chain and was drawn fully opaque via the normal
			// lightmapped/brush path (R_RenderBrushPoly / GL_RenderLightmappedPoly),
			// which has no alpha-test or blend handling at all -- the TGA's
			// alpha=0 wire-mesh gaps rendered as solid black (whatever was baked
			// into RGB there). image_t.has_alpha (gl_image.c) already detects
			// this at texture-load time but was never consulted by the world-
			// surface draw path either -- SURF_ALPHA is the signal retail's
			// renderer actually keys off (see R_DrawAlphaSurfaces below, ported
			// from ref_gl.dll @ 0x10013850). This is a DIFFERENT bug/fix from
			// the RF2_SURF_ALPHA fix (renderfx2, entity-level, func_door/
			// func_train only) -- that fix does not and cannot touch plain
			// worldspawn geometry like this.
			// PATCH (community patch v1.21p12, P:0x11008666 at 0x10014436):
			// only TRANS33/66 and standalone alpha images (has_alpha 3) are
			// chained, with the world entity as owner; fences and grills stay
			// in the opaque multitexture pass, alpha-tested at 0.6.
			surf->kp_alphaowner = &kp_worldent;
			surf->texturechain = r_alpha_surfaces;
			r_alpha_surfaces = surf;
		}
		else
		{
			if ( qglMTexCoord2fSGIS && !( surf->flags & SURF_DRAWTURB ) )
			{
				GL_RenderLightmappedPoly( surf );
			}
			else
			{
				// the polygon is visible, so add it to the texture
				// sorted chain
				// FIXME: this is a hack for animation
				image = R_TextureAnimation (surf->texinfo);
				surf->texturechain = image->texturechain;
				image->texturechain = surf;
			}
		}
	}

	// recurse down the back side
	R_RecursiveWorldNode (node->children[!side]);
/*
	for ( ; c ; c--, surf++)
	{
		if (surf->visframe != r_framecount)
			continue;

		if ( (surf->flags & SURF_PLANEBACK) != sidebit )
			continue;		// wrong side

		if (surf->texinfo->flags & SURF_SKY)
		{	// just adds to visible sky bounds
			R_AddSkySurface (surf);
		}
		else if (surf->texinfo->flags & (SURF_TRANS33|SURF_TRANS66))
		{	// add to the translucent chain
//			surf->texturechain = alpha_surfaces;
//			alpha_surfaces = surf;
		}
		else
		{
			if ( qglMTexCoord2fSGIS && !( surf->flags & SURF_DRAWTURB ) )
			{
				GL_RenderLightmappedPoly( surf );
			}
			else
			{
				// the polygon is visible, so add it to the texture
				// sorted chain
				// FIXME: this is a hack for animation
				image = R_TextureAnimation (surf->texinfo);
				surf->texturechain = image->texturechain;
				image->texturechain = surf;
			}
		}
	}
*/
}


/*
=============
R_DrawWorld
=============
*/
void R_DrawWorld (void)
{

	// KP-PORT: window-reflection list, see R_DrawWindowReflections. Retail
	// (0x10014569) resets it only after the r_drawworld / no-world tests
	// below, and R_RenderView runs the reflection pass after R_DrawWorld
	// every time, so a no-world view (a model preview) redraws the previous
	// view's reflections; the port deliberately clears it first.
	r_numreflsurfaces = 0;

	if (!r_drawworld->value)
		return;

	if ( r_newrefdef.rdflags & (RDF_NOWORLDMODEL|RDF_NOWORLDMODELALPHA) )
		return;

	currentmodel = r_worldmodel;

	VectorCopy (r_newrefdef.vieworg, modelorg);

	// auto cycle the world frame for texture animation
	// PATCH (community patch v1.21p12, P:sub_1100805C at 0x100145A6): a
	// static entity, since the alpha surfaces keep pointing at it
	memset (&kp_worldent, 0, sizeof(kp_worldent));
	kp_worldent.frame = (int)(r_newrefdef.time*2);
	kp_worldent.model = r_worldmodel;
	currententity = &kp_worldent;

	gl_state.currenttextures[0] = gl_state.currenttextures[1] = -1;

	qglColor3f (1,1,1);
	memset (gl_lms.lightmap_surfaces, 0, sizeof(gl_lms.lightmap_surfaces));
	R_ClearSkyBox ();

	if ( qglMTexCoord2fSGIS )
	{
		GL_EnableMultitexture( true );

		GL_SelectTexture( GL_TEXTURE0);
		GL_TexEnv( GL_REPLACE );
		KP_LightmapTexEnv( true );		// TMU1, texture alpha kept (fences)

		R_RecursiveWorldNode (r_worldmodel->nodes);

		GL_EnableMultitexture( false );
	}
	else
	{
		R_RecursiveWorldNode (r_worldmodel->nodes);
	}

	/*
	** theoretically nothing should happen in the next two functions
	** if multitexture is enabled
	*/
	DrawTextureChains ();
	R_BlendLightmaps ();
	
	// KP-PORT (sy_h/steel1 sky a flat fog colour):
	// retail R_DrawWorld (0x10014683..0x100146B4) draws the sky box with
	// GL_FOG off and turns it back on afterwards; the port fogged the sky,
	// which at sky distance is solid fog colour
	{
		GLboolean	fogged = qglIsEnabled (GL_FOG);

		if (fogged)
			qglDisable (GL_FOG);
		R_DrawSkyBox ();
		if (fogged)
			qglEnable (GL_FOG);
	}

	R_DrawTriangleOutlines ();
}


/*
===============
R_MarkLeaves

Mark the leaves and nodes that are in the PVS for the current
cluster
===============
*/
void R_MarkLeaves (void)
{
	byte	*vis;
	byte	fatvis[MAX_MAP_LEAFS/8];
	mnode_t	*node;
	int		i, c;
	mleaf_t	*leaf;
	int		cluster;

	if (r_oldviewcluster == r_viewcluster && r_oldviewcluster2 == r_viewcluster2 && !r_novis->value && r_viewcluster != -1)
		return;

	// development aid to let you run around and see exactly where
	// the pvs ends
	if (gl_lockpvs->value)
		return;

	r_visframecount++;
	r_oldviewcluster = r_viewcluster;
	r_oldviewcluster2 = r_viewcluster2;

	if (r_novis->value || r_viewcluster == -1 || !r_worldmodel->vis)
	{
		// mark everything
		for (i=0 ; i<r_worldmodel->numleafs ; i++)
			r_worldmodel->leafs[i].visframe = r_visframecount;
		for (i=0 ; i<r_worldmodel->numnodes ; i++)
			r_worldmodel->nodes[i].visframe = r_visframecount;
		return;
	}

	vis = Mod_ClusterPVS (r_viewcluster, r_worldmodel);
	// may have to combine two clusters because of solid water boundaries
	if (r_viewcluster2 != r_viewcluster)
	{
		memcpy (fatvis, vis, (r_worldmodel->numleafs+7)/8);
		vis = Mod_ClusterPVS (r_viewcluster2, r_worldmodel);
		c = (r_worldmodel->numleafs+31)/32;
		for (i=0 ; i<c ; i++)
			((int *)fatvis)[i] |= ((int *)vis)[i];
		vis = fatvis;
	}
	
	for (i=0,leaf=r_worldmodel->leafs ; i<r_worldmodel->numleafs ; i++, leaf++)
	{
		cluster = leaf->cluster;
		if (cluster == -1)
			continue;
		if (vis[cluster>>3] & (1<<(cluster&7)))
		{
			node = (mnode_t *)leaf;
			do
			{
				if (node->visframe == r_visframecount)
					break;
				node->visframe = r_visframecount;
				node = node->parent;
			} while (node);
		}
	}

#if 0
	for (i=0 ; i<r_worldmodel->vis->numclusters ; i++)
	{
		if (vis[i>>3] & (1<<(i&7)))
		{
			node = (mnode_t *)&r_worldmodel->leafs[i];	// FIXME: cluster
			do
			{
				if (node->visframe == r_visframecount)
					break;
				node->visframe = r_visframecount;
				node = node->parent;
			} while (node);
		}
	}
#endif
}



/*
=============================================================================

  LIGHTMAP ALLOCATION

=============================================================================
*/

static void LM_InitBlock( void )
{
	memset( gl_lms.allocated, 0, sizeof( gl_lms.allocated ) );
}

static void LM_UploadBlock( qboolean dynamic )
{
	int texture;
	int height = 0;

	if ( dynamic )
	{
		texture = 0;
	}
	else
	{
		texture = gl_lms.current_lightmap_texture;
	}

	GL_Bind( gl_state.lightmap_textures + texture );
	qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

	if ( dynamic )
	{
		int i;

		for ( i = 0; i < BLOCK_WIDTH; i++ )
		{
			if ( gl_lms.allocated[i] > height )
				height = gl_lms.allocated[i];
		}

		qglTexSubImage2D( GL_TEXTURE_2D, 
						  0,
						  0, 0,
						  BLOCK_WIDTH, height,
						  GL_LIGHTMAP_FORMAT,
						  GL_UNSIGNED_BYTE,
						  gl_lms.lightmap_buffer );
	}
	else
	{
		qglTexImage2D( GL_TEXTURE_2D, 
					   0, 
					   gl_lms.internal_format,
					   BLOCK_WIDTH, BLOCK_HEIGHT, 
					   0, 
					   GL_LIGHTMAP_FORMAT, 
					   GL_UNSIGNED_BYTE, 
					   gl_lms.lightmap_buffer );
		if ( ++gl_lms.current_lightmap_texture == MAX_LIGHTMAPS )
			ri.Sys_Error( ERR_DROP, "LM_UploadBlock() - MAX_LIGHTMAPS exceeded\n" );
	}
}

// returns a texture number and the position inside it
static qboolean LM_AllocBlock (int w, int h, int *x, int *y)
{
	int		i, j;
	int		best, best2;

	best = BLOCK_HEIGHT;

	for (i=0 ; i<BLOCK_WIDTH-w ; i++)
	{
		best2 = 0;

		for (j=0 ; j<w ; j++)
		{
			if (gl_lms.allocated[i+j] >= best)
				break;
			if (gl_lms.allocated[i+j] > best2)
				best2 = gl_lms.allocated[i+j];
		}
		if (j == w)
		{	// this is a valid spot
			*x = i;
			*y = best = best2;
		}
	}

	if (best + h > BLOCK_HEIGHT)
		return false;

	for (i=0 ; i<w ; i++)
		gl_lms.allocated[*x + i] = best + h;

	return true;
}

/*
================
GL_BuildPolygonFromSurface
================
*/
void GL_BuildPolygonFromSurface(msurface_t *fa)
{
	int			i, lindex, lnumverts;
	medge_t		*pedges, *r_pedge;
	int			vertpage;
	float		*vec;
	float		s, t;
	glpoly_t	*poly;
	vec3_t		total;

// reconstruct the polygon
	pedges = currentmodel->edges;
	lnumverts = fa->numedges;
	vertpage = 0;

	VectorClear (total);
	//
	// draw texture
	//
	poly = Hunk_Alloc (sizeof(glpoly_t) + (lnumverts-4) * VERTEXSIZE*sizeof(float));
	poly->next = fa->polys;
	poly->flags = fa->flags;
	fa->polys = poly;
	poly->numverts = lnumverts;

	for (i=0 ; i<lnumverts ; i++)
	{
		lindex = currentmodel->surfedges[fa->firstedge + i];

		if (lindex > 0)
		{
			r_pedge = &pedges[lindex];
			vec = currentmodel->vertexes[r_pedge->v[0]].position;
		}
		else
		{
			r_pedge = &pedges[-lindex];
			vec = currentmodel->vertexes[r_pedge->v[1]].position;
		}
		s = DotProduct (vec, fa->texinfo->vecs[0]) + fa->texinfo->vecs[0][3];
		s /= fa->texinfo->image->width;

		t = DotProduct (vec, fa->texinfo->vecs[1]) + fa->texinfo->vecs[1][3];
		t /= fa->texinfo->image->height;

		VectorAdd (total, vec, total);
		VectorCopy (vec, poly->verts[i]);
		poly->verts[i][3] = s;
		poly->verts[i][4] = t;

		//
		// lightmap texture coordinates
		//
		s = DotProduct (vec, fa->texinfo->vecs[0]) + fa->texinfo->vecs[0][3];
		s -= fa->texturemins[0];
		s += fa->light_s*16;
		s += 8;
		s /= BLOCK_WIDTH*16; //fa->texinfo->texture->width;

		t = DotProduct (vec, fa->texinfo->vecs[1]) + fa->texinfo->vecs[1][3];
		t -= fa->texturemins[1];
		t += fa->light_t*16;
		t += 8;
		t /= BLOCK_HEIGHT*16; //fa->texinfo->texture->height;

		poly->verts[i][5] = s;
		poly->verts[i][6] = t;
	}

	poly->numverts = lnumverts;

	// PATCH (community patch v1.21p12, P:0x1100543F at 0x10014CCD): the
	// polygon centroid, for ordering see-through surfaces and for the
	// free-standing window test (Mod_MarkFlatAlphaSurfaces)
	if (lnumverts > 0)
		VectorScale (total, 1.0f / lnumverts, fa->kp_centroid);

}

/*
========================
GL_CreateSurfaceLightmap
========================
*/
void GL_CreateSurfaceLightmap (msurface_t *surf)
{
	int		smax, tmax;
	byte	*base;

	if (surf->flags & (SURF_DRAWSKY|SURF_DRAWTURB))
		return;

	smax = (surf->extents[0]>>4)+1;
	tmax = (surf->extents[1]>>4)+1;

	if ( !LM_AllocBlock( smax, tmax, &surf->light_s, &surf->light_t ) )
	{
		LM_UploadBlock( false );
		LM_InitBlock();
		if ( !LM_AllocBlock( smax, tmax, &surf->light_s, &surf->light_t ) )
		{
			ri.Sys_Error( ERR_FATAL, "Consecutive calls to LM_AllocBlock(%d,%d) failed\n", smax, tmax );
		}
	}

	surf->lightmaptexturenum = gl_lms.current_lightmap_texture;

	base = gl_lms.lightmap_buffer;
	base += (surf->light_t * BLOCK_WIDTH + surf->light_s) * LIGHTMAP_BYTES;

	R_SetCacheState( surf );
	R_BuildLightMap (surf, base, BLOCK_WIDTH*LIGHTMAP_BYTES);
}


/*
==================
GL_BeginBuildingLightmaps

==================
*/
void GL_BeginBuildingLightmaps (model_t *m)
{
	static lightstyle_t	lightstyles[MAX_LIGHTSTYLES];
	int				i;
	unsigned		dummy[128*128];

	memset( gl_lms.allocated, 0, sizeof(gl_lms.allocated) );

	r_framecount = 1;		// no dlightcache

	GL_EnableMultitexture( true );
	GL_SelectTexture( GL_TEXTURE1);

	/*
	** setup the base lightstyles so the lightmaps won't have to be regenerated
	** the first time they're seen
	*/
	for (i=0 ; i<MAX_LIGHTSTYLES ; i++)
	{
		lightstyles[i].rgb[0] = 1;
		lightstyles[i].rgb[1] = 1;
		lightstyles[i].rgb[2] = 1;
		lightstyles[i].white = 3;
	}
	r_newrefdef.lightstyles = lightstyles;

	if (!gl_state.lightmap_textures)
	{
		gl_state.lightmap_textures	= TEXNUM_LIGHTMAPS;
//		gl_state.lightmap_textures	= gl_state.texture_extension_number;
//		gl_state.texture_extension_number = gl_state.lightmap_textures + MAX_LIGHTMAPS;
	}

	gl_lms.current_lightmap_texture = 1;

	/*
	** if mono lightmaps are enabled and we want to use alpha
	** blending (a,1-a) then we're likely running on a 3DLabs
	** Permedia2.  In a perfect world we'd use a GL_ALPHA lightmap
	** in order to conserve space and maximize bandwidth, however 
	** this isn't a perfect world.
	**
	** So we have to use alpha lightmaps, but stored in GL_RGBA format,
	** which means we only get 1/16th the color resolution we should when
	** using alpha lightmaps.  If we find another board that supports
	** only alpha lightmaps but that can at least support the GL_ALPHA
	** format then we should change this code to use real alpha maps.
	*/
	if ( toupper( gl_monolightmap->string[0] ) == 'A' )
	{
		gl_lms.internal_format = gl_tex_alpha_format;
	}
	/*
	** try to do hacked colored lighting with a blended texture
	*/
	else if ( toupper( gl_monolightmap->string[0] ) == 'C' )
	{
		gl_lms.internal_format = gl_tex_alpha_format;
	}
	else if ( toupper( gl_monolightmap->string[0] ) == 'I' )
	{
		gl_lms.internal_format = GL_INTENSITY8;
	}
	else if ( toupper( gl_monolightmap->string[0] ) == 'L' ) 
	{
		gl_lms.internal_format = GL_LUMINANCE8;
	}
	else
	{
		gl_lms.internal_format = gl_tex_solid_format;
	}

	/*
	** initialize the dynamic lightmap texture
	*/
	GL_Bind( gl_state.lightmap_textures + 0 );
	qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	qglTexImage2D( GL_TEXTURE_2D, 
				   0, 
				   gl_lms.internal_format,
				   BLOCK_WIDTH, BLOCK_HEIGHT, 
				   0, 
				   GL_LIGHTMAP_FORMAT, 
				   GL_UNSIGNED_BYTE, 
				   dummy );
}

/*
=======================
GL_EndBuildingLightmaps
=======================
*/
void GL_EndBuildingLightmaps (void)
{
	LM_UploadBlock( false );
	GL_EnableMultitexture( false );
}

