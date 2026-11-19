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
// models.c -- model loading and caching

#include "gl_local.h"

model_t	*loadmodel;
int		modfilelen;

void Mod_LoadSpriteModel (model_t *mod, void *buffer);
void Mod_LoadBrushModel (model_t *mod, void *buffer);
void Mod_LoadAliasModel (model_t *mod, void *buffer);
// the MDX records are copied with these sizes
typedef char mdx_layout_check[(sizeof(mdxheader_t) == 23*4 && sizeof(mdxsfxdefine_t) == 68
	&& sizeof(mdxsfxentry_t) == 140 && sizeof(mdxbbox_t) == 24) ? 1 : -1];

/*
==================
Mod_MDXFileSkinsToActorSkins -- KP-PORT, see Mod_LoadMDXModel
==================
*/
static void Mod_MDXFileSkinsToActorSkins (model_t *mod, int num_skins)
{
	int	i;

	if (num_skins > 64)
		num_skins = 64;
	for (i = 0; i < num_skins; i++)
		mod->actor_skins[i] = mod->skins[i];
	mod->num_actor_skins = num_skins;
}

static qboolean Mod_MDXUsesFileSkins (char *name)
{
	return ((strstr (name, "actors") == 0 && strstr (name, "players") == 0)
		|| (strstr (name, "head.mdx") == 0
			&& strstr (name, "legs.mdx") == 0
			&& strstr (name, "body.mdx") == 0
			&& strstr (name, "bald_head.mdx") == 0
			&& strstr (name, "ski_head.mdx") == 0
			&& strstr (name, "weld_head.mdx") == 0));
}

void Mod_LoadMDXModel (model_t *mod, void *buffer);	// Kingpin
model_t *Mod_LoadModel (model_t *mod, qboolean crash);

byte	mod_novis[MAX_MAP_LEAFS/8];

#define	MAX_MOD_KNOWN	512
model_t	mod_known[MAX_MOD_KNOWN];
int		mod_numknown;

// the inline * models from the current map are kept seperate
model_t	mod_inline[MAX_MOD_KNOWN];

int		registration_sequence;

/*
===============
Mod_PointInLeaf
===============
*/
mleaf_t *Mod_PointInLeaf (vec3_t p, model_t *model)
{
	mnode_t		*node;
	float		d;
	cplane_t	*plane;
	
	if (!model || !model->nodes)
		ri.Sys_Error (ERR_DROP, "Mod_PointInLeaf: bad model");

	node = model->nodes;
	while (1)
	{
		if (node->contents != -1)
			return (mleaf_t *)node;
		plane = node->plane;
		d = DotProduct (p,plane->normal) - plane->dist;
		if (d > 0)
			node = node->children[0];
		else
			node = node->children[1];
	}
	
	return NULL;	// never reached
}


/*
===================
Mod_DecompressVis
===================
*/
byte *Mod_DecompressVis (byte *in, model_t *model)
{
	static byte	decompressed[MAX_MAP_LEAFS/8];
	int		c;
	byte	*out;
	int		row;

	row = (model->vis->numclusters+7)>>3;	
	out = decompressed;

	if (!in)
	{	// no vis info, so make all visible
		while (row)
		{
			*out++ = 0xff;
			row--;
		}
		return decompressed;		
	}

	do
	{
		if (*in)
		{
			*out++ = *in++;
			continue;
		}
	
		c = in[1];
		in += 2;
		while (c)
		{
			*out++ = 0;
			c--;
		}
	} while (out - decompressed < row);
	
	return decompressed;
}

/*
==============
Mod_ClusterPVS
==============
*/
byte *Mod_ClusterPVS (int cluster, model_t *model)
{
	if (cluster == -1 || !model->vis)
		return mod_novis;
	return Mod_DecompressVis ( (byte *)model->vis + model->vis->bitofs[cluster][DVIS_PVS],
		model);
}


//===============================================================================

/*
================
Mod_Modellist_f
================
*/
void Mod_Modellist_f (void)
{
	int		i;
	model_t	*mod;
	int		total;

	total = 0;
	ri.Con_Printf (PRINT_ALL,"Loaded models:\n");
	for (i=0, mod=mod_known ; i < mod_numknown ; i++, mod++)
	{
		if (!mod->name[0])
			continue;
		ri.Con_Printf (PRINT_ALL, "%8i : %s\n",mod->extradatasize, mod->name);
		total += mod->extradatasize;
	}
	ri.Con_Printf (PRINT_ALL, "Total resident: %i\n", total);
}

/*
===============
Mod_Init
===============
*/
void Mod_Init (void)
{
	memset (mod_novis, 0xff, sizeof(mod_novis));
}



/*
==================
Mod_ForName

Loads in a model for the given name
==================
*/
model_t *Mod_ForName (char *name, qboolean crash)
{
	model_t	*mod;
	unsigned *buf;
	int		i;
	
	if (!name[0])
		ri.Sys_Error (ERR_DROP, "Mod_ForName: NULL name");
		
	//
	// inline models are grabbed only from worldmodel
	//
	if (name[0] == '*')
	{
		i = atoi(name+1);
		if (i < 1 || !r_worldmodel || i >= r_worldmodel->numsubmodels)
			ri.Sys_Error (ERR_DROP, "bad inline model number");
		return &mod_inline[i];
	}

	//
	// search the currently loaded models
	//
	for (i=0 , mod=mod_known ; i<mod_numknown ; i++, mod++)
	{
		if (!mod->name[0])
			continue;
		if (!strcmp (mod->name, name) )
			return mod;
	}
	
	//
	// find a free model slot spot
	//
	for (i=0 , mod=mod_known ; i<mod_numknown ; i++, mod++)
	{
		if (!mod->name[0])
			break;	// free spot
	}
	if (i == mod_numknown)
	{
		// PATCH (community patch v1.21p12, "model limit recovery", P:0x11005308):
		// the patch prints "Model limit reached, refreshing...", frees every
		// model and restarts the frame so everything registers again. The
		// port frees the models not registered for the current map instead
		// (the client keeps pointers to the current ones), and gives the
		// original error only when that frees nothing.
		if (mod_numknown == MAX_MOD_KNOWN)
		{
			model_t	*m;
			int		k, freed = 0;

			ri.Con_Printf (PRINT_ALL, "Model limit reached, refreshing...\n");
			for (k=1, m=mod_known+1 ; k<mod_numknown ; k++, m++)
			{
				if (m->name[0] && m->registration_sequence != registration_sequence)
				{
					Mod_Free (m);
					freed++;
				}
			}
			if (!freed)
				ri.Sys_Error (ERR_DROP, "mod_numknown == MAX_MOD_KNOWN");
			for (i=0 , mod=mod_known ; i<mod_numknown ; i++, mod++)
				if (!mod->name[0])
					break;
		}
		else
			mod_numknown++;
	}
	Q_strlcpy (mod->name, name, sizeof(mod->name));
	
	//
	// load the file
	//
	// PATCH (community patch v1.21p12, Mod_ForName FS_LoadFile -> P:0x11006C50):
	// hi-res models from hires/<name> (r_hires)
	buf = NULL;
	modfilelen = -1;
	if (r_hires && r_hires->value && mod->name[0] != '*'
		&& !strstr (mod->name, ".bsp"))
	{
		char	hname[MAX_QPATH + 8];

		Com_sprintf (hname, sizeof(hname), "hires/%s", mod->name);
		modfilelen = ri.FS_LoadFile (hname, &buf);
	}
	if (!buf)
		modfilelen = ri.FS_LoadFile (mod->name, &buf);
	if (!buf)
	{
		if (crash)
			ri.Sys_Error (ERR_DROP, "Mod_NumForName: %s not found", mod->name);
		memset (mod->name, 0, sizeof(mod->name));
		return NULL;
	}
	
	loadmodel = mod;

	//
	// fill it in
	//


	// call the apropriate loader
	
	switch (LittleLong(*(unsigned *)buf))
	{
	case IDALIASHEADER:
		loadmodel->extradata = Hunk_Begin (0x200000);
		Mod_LoadAliasModel (mod, buf);
		break;

	case MDX_IDENT:		// Kingpin: "IDPX" multi-part models
		// PATCH: room for the 16-bit frames r_dewobble makes (KP_DewobbleMDX)
		{
			mdxheader_t	*h = (mdxheader_t *)buf;
			int			size = LittleLong (h->ofs_dummy_end)
				+ LittleLong (h->num_frames) * (LittleLong (h->num_xyz) * 7 + 40) + 0x10000;

			loadmodel->extradata = Hunk_Begin (size > 0x200000 ? size : 0x200000);
		}
		Mod_LoadMDXModel (mod, buf);
		break;
		
	case IDSPRITEHEADER:
		loadmodel->extradata = Hunk_Begin (0x10000);
		Mod_LoadSpriteModel (mod, buf);
		break;
	
	case IDBSPHEADER:
		loadmodel->extradata = Hunk_Begin (0x1000000);
		Mod_LoadBrushModel (mod, buf);
		break;

	default:
		ri.Sys_Error (ERR_DROP,"Mod_NumForName: unknown fileid for %s", mod->name);
		break;
	}

	loadmodel->extradatasize = Hunk_End ();

	ri.FS_FreeFile (buf);

	return mod;
}

/*
===============================================================================

					BRUSHMODEL LOADING

===============================================================================
*/

byte	*mod_base;


/*
=================
Mod_LoadLighting
=================
*/
void Mod_LoadLighting (lump_t *l)
{
	if (!l->filelen)
	{
		loadmodel->lightdata = NULL;
		return;
	}
	// PATCH (community patch v1.21p12, P:sub_11009A57): two copies -- the
	// working lightmap data (charred at run time) and a pristine copy right
	// after it, used for the 25% charring floor and for lighting models
	loadmodel->lightdata = Hunk_Alloc ( l->filelen * 2);
	memcpy (loadmodel->lightdata, mod_base + l->fileofs, l->filelen);
	memcpy (loadmodel->lightdata + l->filelen, mod_base + l->fileofs, l->filelen);
	loadmodel->lightdatasize = l->filelen;
}


/*
=================
Mod_LoadVisibility
=================
*/
void Mod_LoadVisibility (lump_t *l)
{
	int		i;

	if (!l->filelen)
	{
		loadmodel->vis = NULL;
		return;
	}
	loadmodel->vis = Hunk_Alloc ( l->filelen);	
	memcpy (loadmodel->vis, mod_base + l->fileofs, l->filelen);

	loadmodel->vis->numclusters = LittleLong (loadmodel->vis->numclusters);
	for (i=0 ; i<loadmodel->vis->numclusters ; i++)
	{
		loadmodel->vis->bitofs[i][0] = LittleLong (loadmodel->vis->bitofs[i][0]);
		loadmodel->vis->bitofs[i][1] = LittleLong (loadmodel->vis->bitofs[i][1]);
	}
}


/*
=================
Mod_LoadVertexes
=================
*/
void Mod_LoadVertexes (lump_t *l)
{
	dvertex_t	*in;
	mvertex_t	*out;
	int			i, count;

	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		ri.Sys_Error (ERR_DROP, "MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc ( count*sizeof(*out));	

	loadmodel->vertexes = out;
	loadmodel->numvertexes = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		out->position[0] = LittleFloat (in->point[0]);
		out->position[1] = LittleFloat (in->point[1]);
		out->position[2] = LittleFloat (in->point[2]);
	}
}

/*
=================
RadiusFromBounds
=================
*/
float RadiusFromBounds (vec3_t mins, vec3_t maxs)
{
	int		i;
	vec3_t	corner;

	for (i=0 ; i<3 ; i++)
	{
		corner[i] = fabs(mins[i]) > fabs(maxs[i]) ? fabs(mins[i]) : fabs(maxs[i]);
	}

	return VectorLength (corner);
}


/*
=================
Mod_LoadSubmodels
=================
*/
void Mod_LoadSubmodels (lump_t *l)
{
	dmodel_t	*in;
	mmodel_t	*out;
	int			i, j, count;

	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		ri.Sys_Error (ERR_DROP, "MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc ( count*sizeof(*out));	

	loadmodel->submodels = out;
	loadmodel->numsubmodels = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		for (j=0 ; j<3 ; j++)
		{	// spread the mins / maxs by a pixel
			out->mins[j] = LittleFloat (in->mins[j]) - 1;
			out->maxs[j] = LittleFloat (in->maxs[j]) + 1;
			out->origin[j] = LittleFloat (in->origin[j]);
		}
		out->radius = RadiusFromBounds (out->mins, out->maxs);
		out->headnode = LittleLong (in->headnode);
		out->firstface = LittleLong (in->firstface);
		out->numfaces = LittleLong (in->numfaces);
	}
}

/*
=================
Mod_LoadEdges
=================
*/
void Mod_LoadEdges (lump_t *l)
{
	dedge_t *in;
	medge_t *out;
	int 	i, count;

	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		ri.Sys_Error (ERR_DROP, "MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc ( (count + 1) * sizeof(*out));	

	loadmodel->edges = out;
	loadmodel->numedges = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		out->v[0] = (unsigned short)LittleShort(in->v[0]);
		out->v[1] = (unsigned short)LittleShort(in->v[1]);
	}
}

/*
=================
Mod_LoadTexinfo
=================
*/
void Mod_LoadTexinfo (lump_t *l)
{
	texinfo_t *in;
	mtexinfo_t *out, *step;
	int 	i, j, count;
	char	name[MAX_QPATH];
	int		next;

	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		ri.Sys_Error (ERR_DROP, "MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc ( count*sizeof(*out));	

	loadmodel->texinfo = out;
	loadmodel->numtexinfo = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		for (j=0 ; j<8 ; j++)
			out->vecs[0][j] = LittleFloat (in->vecs[0][j]);

		out->flags = LittleLong (in->flags);
		next = LittleLong (in->nexttexinfo);
		if (next > 0)
			out->next = loadmodel->texinfo + next;
		else
		    out->next = NULL;
		// KP-PORT: retail MOD_LoadBmodel asks for "textures/%s.tga"
		// directly. Asking for .wal first missed on every texinfo (Kingpin
		// ships no .wal files) before GL_LoadWal's .tga fallback kicked in.
		Com_sprintf (name, sizeof(name), "textures/%s.tga", in->texture);

		// KP-PORT: retail Mod_LoadTexinfo 0x1000B1D0 promotes
		// SURF_ALPHA to SURF_ALPHA|SURF_TRANS33 (so fences get no lightmap and
		// go to the alpha chain) and loads their texture as type 7.
		// PATCH (community patch v1.21p12, 0x1000B2D7 test->jmp): no longer
		// promoted -- fences keep their lightmap and the normal surface path
		// (alpha-tested at 0.6), standalone alpha images are sorted with the
		// other see-through surfaces.
		// KP-PORT: retail 0x1000B1D0's gl_test_specular developer path. 1:
		// a fixed texture list; other values: flag 0x800000, value 3 or a
		// metals/ texture, and with 4 or more every lit opaque surface, are
		// tagged SURF_SPECULAR (no dlights while gl_specular is on). Every
		// opaque, non-sky, non-warp texture loaded here may get a specular
		// alpha mask (GL_Upload32).
		if (gl_test_specular->value)
		{
			static char *speclist[] = { "pvglass/pv_g10", "props/w_sr_m6d", "bricks/b_sr_v30",
				"bricks/b_sr_v26", "bricks/b_sr_v31", "bricks/b_sr_v27", "props/w_sr_m6e",
				"wood/wd_st_m3", "floors/dr_sr_v1", NULL };	// retail off_10033DFC
			qboolean	tag = false;

			if ((unsigned)(int)gl_test_specular->value == 1)
			{
				for (j = 0; speclist[j]; j++)
					if (strstr (in->texture, speclist[j]))
					{
						tag = true;
						break;
					}
			}
			else
			{
				if (out->flags & 0x800000)
				{
					if (!(out->flags & 0x103C))
						tag = true;
				}
				else if (!(out->flags & 0x103C)
					&& (gl_test_specular->value == 3.0f || strstr (in->texture, "metals/")))
					tag = true;
				if (!tag && (int)gl_test_specular->value >= 4 && !(out->flags & 0x100C))
					tag = true;
			}
			if (tag)
				out->flags |= SURF_SPECULAR;
		}
		kp_upload_specalpha = !(out->flags & 0x100C);	// SURF_ALPHA | SURF_WARP | SURF_SKY

		if (out->flags & SURF_ALPHA)
		{
			out->image = GL_FindImage (name, it_alphawall);
		}
		else
			out->image = GL_FindImage (name, it_wall);
		kp_upload_specalpha = false;
		if (!out->image)
		{
			ri.Con_Printf (PRINT_ALL, "Couldn't load %s\n", name);
			out->image = r_notexture;
		}
	}

	// count animation frames
	for (i=0 ; i<count ; i++)
	{
		out = &loadmodel->texinfo[i];
		out->numframes = 1;
		for (step = out->next ; step && step != out ; step=step->next)
			out->numframes++;
	}
}

/*
================
CalcSurfaceExtents

Fills in s->texturemins[] and s->extents[]
================
*/
void CalcSurfaceExtents (msurface_t *s)
{
	float	mins[2], maxs[2], val;
	int		i,j, e;
	mvertex_t	*v;
	mtexinfo_t	*tex;
	int		bmins[2], bmaxs[2];

	mins[0] = mins[1] = 999999;
	maxs[0] = maxs[1] = -99999;

	tex = s->texinfo;
	
	for (i=0 ; i<s->numedges ; i++)
	{
		e = loadmodel->surfedges[s->firstedge+i];
		if (e >= 0)
			v = &loadmodel->vertexes[loadmodel->edges[e].v[0]];
		else
			v = &loadmodel->vertexes[loadmodel->edges[-e].v[1]];
		
		for (j=0 ; j<2 ; j++)
		{
			val = v->position[0] * tex->vecs[j][0] + 
				v->position[1] * tex->vecs[j][1] +
				v->position[2] * tex->vecs[j][2] +
				tex->vecs[j][3];
			if (val < mins[j])
				mins[j] = val;
			if (val > maxs[j])
				maxs[j] = val;
		}
	}

	// PATCH (community patch v1.21p12, P:sub_110053F2 at 0x1000B564): keep the
	// un-rounded texture-space bounds, for the see-through surface ordering
	s->kp_stbounds[0] = mins[0];
	s->kp_stbounds[1] = mins[1];
	s->kp_stbounds[2] = maxs[0];
	s->kp_stbounds[3] = maxs[1];

	for (i=0 ; i<2 ; i++)
	{	
		bmins[i] = floor(mins[i]/16);
		bmaxs[i] = ceil(maxs[i]/16);

		s->texturemins[i] = bmins[i] * 16;
		s->extents[i] = (bmaxs[i] - bmins[i]) * 16;

//		if ( !(tex->flags & TEX_SPECIAL) && s->extents[i] > 512 /* 256 */ )
//			ri.Sys_Error (ERR_DROP, "Bad surface extents");
	}
}


void GL_BuildPolygonFromSurface(msurface_t *fa);
void GL_CreateSurfaceLightmap (msurface_t *surf);
void GL_EndBuildingLightmaps (void);
void GL_BeginBuildingLightmaps (model_t *m);

/*
=================
Mod_LoadFaces
=================
*/
void Mod_LoadFaces (lump_t *l)
{
	dface_t		*in;
	msurface_t 	*out;
	int			i, count, surfnum;
	int			planenum, side;
	int			ti;

	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		ri.Sys_Error (ERR_DROP, "MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc ( count*sizeof(*out));	

	loadmodel->surfaces = out;
	loadmodel->numsurfaces = count;

	currentmodel = loadmodel;

	GL_BeginBuildingLightmaps (loadmodel);

	for ( surfnum=0 ; surfnum<count ; surfnum++, in++, out++)
	{
		out->firstedge = LittleLong(in->firstedge);
		out->numedges = LittleShort(in->numedges);		
		out->flags = 0;
		out->polys = NULL;

		planenum = LittleShort(in->planenum);
		side = LittleShort(in->side);
		if (side)
			out->flags |= SURF_PLANEBACK;			

		out->plane = loadmodel->planes + planenum;

		ti = LittleShort (in->texinfo);
		if (ti < 0 || ti >= loadmodel->numtexinfo)
			ri.Sys_Error (ERR_DROP, "MOD_LoadBmodel: bad texinfo number");
		out->texinfo = loadmodel->texinfo + ti;

		CalcSurfaceExtents (out);
				
	// lighting info

		for (i=0 ; i<MAXLIGHTMAPS ; i++)
			out->styles[i] = in->styles[i];
		i = LittleLong(in->lightofs);
		if (i == -1)
			out->samples = NULL;
		else
			out->samples = loadmodel->lightdata + i;
		
	// set the drawing flags
		
		if (out->texinfo->flags & SURF_WARP)
		{
			out->flags |= SURF_DRAWTURB;
			for (i=0 ; i<2 ; i++)
			{
				out->extents[i] = 16384;
				out->texturemins[i] = -8192;
			}
			GL_SubdivideSurface (out);	// cut up polygon for warps
		}

		// create lightmaps and polygons
		// PATCH (community patch v1.21p12, 0x1000B795 mask 0x3c -> 0x0c,
		// P:sub_1100547A): see-through surfaces get lightmaps too. Plain
		// windows (TRANS33/66 without SURF_ALPHA or 0x10000) get a flat
		// lightmap of inverse_intensity*255 in both the working and the
		// pristine copy -- the old unlit brightness -- so dlights and charring
		// can be added on top.
		if ( !(out->texinfo->flags & (SURF_SKY|SURF_WARP) ) )
		{
			if ( out->samples && (out->texinfo->flags & (SURF_TRANS33|SURF_TRANS66))
				&& !(out->texinfo->flags & (SURF_ALPHA|0x10000)) )
			{
				int		n, size;

				for (n = 0; n < MAXLIGHTMAPS && out->styles[n] != 255; n++)
					;
				size = n * ((out->extents[0]>>4)+1) * ((out->extents[1]>>4)+1) * 3;
				if (out->samples + size <= loadmodel->lightdata + loadmodel->lightdatasize)
				{
					int	v = (int)(gl_state.inverse_intensity * 255);

					memset (out->samples, v, size);
					memset (out->samples + loadmodel->lightdatasize, v, size);
				}
			}
			GL_CreateSurfaceLightmap (out);
		}

		if (! (out->texinfo->flags & SURF_WARP) ) 
			GL_BuildPolygonFromSurface(out);

	}

	GL_EndBuildingLightmaps ();
}


/*
=================
Mod_SetParent
=================
*/
void Mod_SetParent (mnode_t *node, mnode_t *parent)
{
	node->parent = parent;
	if (node->contents != -1)
		return;
	Mod_SetParent (node->children[0], node);
	Mod_SetParent (node->children[1], node);
}

/*
=================
Mod_LoadNodes
=================
*/
void Mod_LoadNodes (lump_t *l)
{
	int			i, j, count, p;
	dnode_t		*in;
	mnode_t 	*out;

	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		ri.Sys_Error (ERR_DROP, "MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc ( count*sizeof(*out));	

	loadmodel->nodes = out;
	loadmodel->numnodes = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		for (j=0 ; j<3 ; j++)
		{
			out->minmaxs[j] = LittleShort (in->mins[j]);
			out->minmaxs[3+j] = LittleShort (in->maxs[j]);
		}
	
		p = LittleLong(in->planenum);
		out->plane = loadmodel->planes + p;

		out->firstsurface = LittleShort (in->firstface);
		out->numsurfaces = LittleShort (in->numfaces);
		out->contents = -1;	// differentiate from leafs

		for (j=0 ; j<2 ; j++)
		{
			p = LittleLong (in->children[j]);
			if (p >= 0)
				out->children[j] = loadmodel->nodes + p;
			else
				out->children[j] = (mnode_t *)(loadmodel->leafs + (-1 - p));
		}
	}
	
	Mod_SetParent (loadmodel->nodes, NULL);	// sets nodes and leafs
}

/*
=================
Mod_LoadLeafs
=================
*/
void Mod_LoadLeafs (lump_t *l)
{
	dleaf_t 	*in;
	mleaf_t 	*out;
	int			i, j, count, p;
//	glpoly_t	*poly;

	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		ri.Sys_Error (ERR_DROP, "MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc ( count*sizeof(*out));	

	loadmodel->leafs = out;
	loadmodel->numleafs = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		for (j=0 ; j<3 ; j++)
		{
			out->minmaxs[j] = LittleShort (in->mins[j]);
			out->minmaxs[3+j] = LittleShort (in->maxs[j]);
		}

		p = LittleLong(in->contents);
		out->contents = p;

		out->cluster = LittleShort(in->cluster);
		out->area = LittleShort(in->area);

		out->firstmarksurface = loadmodel->marksurfaces +
			LittleShort(in->firstleafface);
		out->nummarksurfaces = LittleShort(in->numleaffaces);
		
		// gl underwater warp
#if 0
		if (out->contents & (CONTENTS_WATER|CONTENTS_SLIME|CONTENTS_LAVA|CONTENTS_THINWATER) )
		{
			for (j=0 ; j<out->nummarksurfaces ; j++)
			{
				out->firstmarksurface[j]->flags |= SURF_UNDERWATER;
				for (poly = out->firstmarksurface[j]->polys ; poly ; poly=poly->next)
					poly->flags |= SURF_UNDERWATER;
			}
		}
#endif
	}	
}

/*
=================
Mod_LoadMarksurfaces
=================
*/
void Mod_LoadMarksurfaces (lump_t *l)
{	
	int		i, j, count;
	short		*in;
	msurface_t **out;
	
	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		ri.Sys_Error (ERR_DROP, "MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc ( count*sizeof(*out));	

	loadmodel->marksurfaces = out;
	loadmodel->nummarksurfaces = count;

	for ( i=0 ; i<count ; i++)
	{
		j = LittleShort(in[i]);
		if (j < 0 ||  j >= loadmodel->numsurfaces)
			ri.Sys_Error (ERR_DROP, "Mod_ParseMarksurfaces: bad surface number");
		out[i] = loadmodel->surfaces + j;
	}
}

/*
=================
Mod_LoadSurfedges
=================
*/
void Mod_LoadSurfedges (lump_t *l)
{	
	int		i, count;
	int		*in, *out;
	
	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		ri.Sys_Error (ERR_DROP, "MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	if (count < 1 || count >= MAX_MAP_SURFEDGES)
		ri.Sys_Error (ERR_DROP, "MOD_LoadBmodel: bad surfedges count in %s: %i",
		loadmodel->name, count);

	out = Hunk_Alloc ( count*sizeof(*out));	

	loadmodel->surfedges = out;
	loadmodel->numsurfedges = count;

	for ( i=0 ; i<count ; i++)
		out[i] = LittleLong (in[i]);
}


/*
=================
Mod_LoadPlanes
=================
*/
void Mod_LoadPlanes (lump_t *l)
{
	int			i, j;
	cplane_t	*out;
	dplane_t 	*in;
	int			count;
	int			bits;
	
	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		ri.Sys_Error (ERR_DROP, "MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc ( count*2*sizeof(*out));	
	
	loadmodel->planes = out;
	loadmodel->numplanes = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		bits = 0;
		for (j=0 ; j<3 ; j++)
		{
			out->normal[j] = LittleFloat (in->normal[j]);
			if (out->normal[j] < 0)
				bits |= 1<<j;
		}

		out->dist = LittleFloat (in->dist);
		out->type = LittleLong (in->type);
		out->signbits = bits;
	}
}

/*
=================
Mod_LoadBrushModel
=================
*/
/*
=================
Mod_MarkFlatAlphaSurfaces

PATCH (community patch v1.21p12, P:sub_11005502 after GL_BuildPolygonFromSurface
in Mod_LoadFaces): a plain window surface (TRANS33/66, not SURF_ALPHA or
0x10000, not warped) whose polygon centre is not inside a solid or window
brush -- retail traces CM_BoxTrace(c, c, 0, 0, headnode 0, SOLID|WINDOW) and
tests allsolid -- is marked "free-standing" and keeps the old flat, unlit
look in R_DrawAlphaSurfaces. The others are drawn with their lightmap.
The patch runs this per face; the port waits for the nodes and walks them
the way the point trace does (a point on a plane goes to the front side).
=================
*/
static void Mod_MarkFlatAlphaSurfaces (void)
{
	int			i;
	msurface_t	*surf;
	mnode_t		*node;
	float		d;

	if (!loadmodel->nodes)
		return;

	for (i = 0, surf = loadmodel->surfaces; i < loadmodel->numsurfaces; i++, surf++)
	{
		if (!(surf->texinfo->flags & (SURF_TRANS33|SURF_TRANS66))
			|| (surf->texinfo->flags & (SURF_ALPHA|0x10000))
			|| (surf->flags & SURF_DRAWTURB) || !surf->polys)
			continue;

		node = loadmodel->nodes;
		while (node->contents == -1)
		{
			d = DotProduct (surf->kp_centroid, node->plane->normal) - node->plane->dist;
			node = node->children[d >= 0 ? 0 : 1];
		}
		if (!(node->contents & (CONTENTS_SOLID|CONTENTS_WINDOW)))
			surf->flags |= SURF_KP_FLATALPHA;
	}
}

void Mod_LoadBrushModel (model_t *mod, void *buffer)
{
	int			i;
	dheader_t	*header;
	mmodel_t 	*bm;
	
	loadmodel->type = mod_brush;
	if (loadmodel != mod_known)
		ri.Sys_Error (ERR_DROP, "Loaded a brush model after the world");

	header = (dheader_t *)buffer;

	i = LittleLong (header->version);
	if (i != BSPVERSION)
		ri.Sys_Error (ERR_DROP, "Mod_LoadBrushModel: %s has wrong version number (%i should be %i)", mod->name, i, BSPVERSION);

// swap all the lumps
	mod_base = (byte *)header;

	for (i=0 ; i<sizeof(dheader_t)/4 ; i++)
		((int *)header)[i] = LittleLong ( ((int *)header)[i]);

// load into heap
	
	Mod_LoadVertexes (&header->lumps[LUMP_VERTEXES]);
	Mod_LoadEdges (&header->lumps[LUMP_EDGES]);
	Mod_LoadSurfedges (&header->lumps[LUMP_SURFEDGES]);
	Mod_LoadLighting (&header->lumps[LUMP_LIGHTING]);
	Mod_LoadPlanes (&header->lumps[LUMP_PLANES]);
	Mod_LoadTexinfo (&header->lumps[LUMP_TEXINFO]);
	Mod_LoadFaces (&header->lumps[LUMP_FACES]);
	Mod_LoadMarksurfaces (&header->lumps[LUMP_LEAFFACES]);
	Mod_LoadVisibility (&header->lumps[LUMP_VISIBILITY]);
	Mod_LoadLeafs (&header->lumps[LUMP_LEAFS]);
	Mod_LoadNodes (&header->lumps[LUMP_NODES]);
	Mod_LoadSubmodels (&header->lumps[LUMP_MODELS]);
	mod->numframes = 2;		// regular and alternate animation

	Mod_MarkFlatAlphaSurfaces ();	// PATCH (P:sub_11005502)
	
//
// set up the submodels
//
	for (i=0 ; i<mod->numsubmodels ; i++)
	{
		model_t	*starmod;

		bm = &mod->submodels[i];
		starmod = &mod_inline[i];

		*starmod = *loadmodel;
		
		starmod->firstmodelsurface = bm->firstface;
		starmod->nummodelsurfaces = bm->numfaces;
		starmod->firstnode = bm->headnode;
		if (starmod->firstnode >= loadmodel->numnodes)
			ri.Sys_Error (ERR_DROP, "Inline model %i has bad firstnode", i);

		VectorCopy (bm->maxs, starmod->maxs);
		VectorCopy (bm->mins, starmod->mins);
		starmod->radius = bm->radius;
	
		if (i == 0)
			*loadmodel = *starmod;

		starmod->numleafs = bm->visleafs;
	}

	R_LoadPaintFile (mod);	// KP-PORT: retail sub_1000BF10 -> sub_1000BDB0, maps/<name>.pnt
}

/*
==============================================================================

ALIAS MODELS

==============================================================================
*/

/*
=================
Mod_LoadAliasModel
=================
*/
void Mod_LoadAliasModel (model_t *mod, void *buffer)
{
	int					i, j;
	dmdl_t				*pinmodel, *pheader;
	dstvert_t			*pinst, *poutst;
	dtriangle_t			*pintri, *pouttri;
	daliasframe_t		*pinframe, *poutframe;
	int					*pincmd, *poutcmd;
	int					version;

	pinmodel = (dmdl_t *)buffer;

	version = LittleLong (pinmodel->version);
	if (version != ALIAS_VERSION)
		ri.Sys_Error (ERR_DROP, "%s has wrong version number (%i should be %i)",
				 mod->name, version, ALIAS_VERSION);

	pheader = Hunk_Alloc (LittleLong(pinmodel->ofs_end));
	
	// byte swap the header fields and sanity check
	for (i=0 ; i<sizeof(dmdl_t)/4 ; i++)
		((int *)pheader)[i] = LittleLong (((int *)buffer)[i]);

	if (pheader->skinheight > MAX_LBM_HEIGHT)
		ri.Sys_Error (ERR_DROP, "model %s has a skin taller than %d", mod->name,
				   MAX_LBM_HEIGHT);

	if (pheader->num_skins < 0 || pheader->num_skins > KP_MAX_MODEL_SKINS)	// KP-PORT
		ri.Sys_Error (ERR_DROP, "model %s has too many skins (%i, max %i)", mod->name,
				   pheader->num_skins, KP_MAX_MODEL_SKINS);

	if (pheader->num_xyz <= 0)
		ri.Sys_Error (ERR_DROP, "model %s has no vertices", mod->name);

	if (pheader->num_xyz > MAX_VERTS)
		ri.Sys_Error (ERR_DROP, "model %s has too many vertices", mod->name);

	if (pheader->num_st <= 0)
		ri.Sys_Error (ERR_DROP, "model %s has no st vertices", mod->name);

	if (pheader->num_tris <= 0)
		ri.Sys_Error (ERR_DROP, "model %s has no triangles", mod->name);

	if (pheader->num_frames <= 0)
		ri.Sys_Error (ERR_DROP, "model %s has no frames", mod->name);

//
// load base s and t vertices (not used in gl version)
//
	pinst = (dstvert_t *) ((byte *)pinmodel + pheader->ofs_st);
	poutst = (dstvert_t *) ((byte *)pheader + pheader->ofs_st);

	for (i=0 ; i<pheader->num_st ; i++)
	{
		poutst[i].s = LittleShort (pinst[i].s);
		poutst[i].t = LittleShort (pinst[i].t);
	}

//
// load triangle lists
//
	pintri = (dtriangle_t *) ((byte *)pinmodel + pheader->ofs_tris);
	pouttri = (dtriangle_t *) ((byte *)pheader + pheader->ofs_tris);

	for (i=0 ; i<pheader->num_tris ; i++)
	{
		for (j=0 ; j<3 ; j++)
		{
			pouttri[i].index_xyz[j] = LittleShort (pintri[i].index_xyz[j]);
			pouttri[i].index_st[j] = LittleShort (pintri[i].index_st[j]);
		}
	}

//
// load the frames
//
	for (i=0 ; i<pheader->num_frames ; i++)
	{
		pinframe = (daliasframe_t *) ((byte *)pinmodel 
			+ pheader->ofs_frames + i * pheader->framesize);
		poutframe = (daliasframe_t *) ((byte *)pheader 
			+ pheader->ofs_frames + i * pheader->framesize);

		memcpy (poutframe->name, pinframe->name, sizeof(poutframe->name));
		for (j=0 ; j<3 ; j++)
		{
			poutframe->scale[j] = LittleFloat (pinframe->scale[j]);
			poutframe->translate[j] = LittleFloat (pinframe->translate[j]);
		}
		// verts are all 8 bit, so no swapping needed
		// PATCH (community patch v1.21p12, 16-bit vertex frames): copy the
		// whole frame, so the low bytes of a 16-bit frame come along
		memcpy (poutframe->verts, pinframe->verts, 
			pheader->framesize - (int)((byte *)pinframe->verts - (byte *)pinframe));

	}

	mod->type = mod_alias;

	//
	// load the glcmds
	//
	pincmd = (int *) ((byte *)pinmodel + pheader->ofs_glcmds);
	poutcmd = (int *) ((byte *)pheader + pheader->ofs_glcmds);
	for (i=0 ; i<pheader->num_glcmds ; i++)
		poutcmd[i] = LittleLong (pincmd[i]);


	// register all skins
	memcpy ((char *)pheader + pheader->ofs_skins, (char *)pinmodel + pheader->ofs_skins,
		pheader->num_skins*MAX_SKINNAME);
	for (i=0 ; i<pheader->num_skins ; i++)
	{
		mod->skins[i] = GL_FindImage ((char *)pheader + pheader->ofs_skins + i*MAX_SKINNAME
			, it_skin);
	}

	mod->mins[0] = -32;
	mod->mins[1] = -32;
	mod->mins[2] = -32;
	mod->maxs[0] = 32;
	mod->maxs[1] = 32;
	mod->maxs[2] = 32;
}

/*
=================
KP_DewobbleMDX

PATCH (community patch v1.21p12, "model wobble reduction", r_dewobble, report A
P:sub_11004F16 / P:sub_11004E29): an MDX model with 8-bit frames (at least 5)
is converted to the 16-bit vertex format. Frames are grouped into animations
by name (up to the first digit, case-insensitive); in every animation of 3 or
more frames each coordinate is nudged by (greater - less) / (2w + 1) units,
counting its neighbours within w = min(2, (len-1)/2) frames (cyclic inside the
animation). That smooths the 8-bit quantisation jitter without moving a
vertex a whole step.

16-bit frame: the usual dtrivertx_t[num_xyz] (high bytes, normal index), then
num_xyz*3 signed low bytes; coordinate = hi + lo/256 in scale units.
=================
*/
static int KP_FrameSeqLen (daliasframe_t *f)
{
	int	n = 0;

	while (n < 16 && f->name[n] && (f->name[n] < '0' || f->name[n] > '9'))
		n++;
	return n;
}

void KP_DewobbleMDX (model_t *mod, mdxheader_t *h, qboolean sizeok)
{
	static cvar_t	*r_dewobble;
	int		n = h->num_xyz, nf = h->num_frames;
	int		oldsize = h->framesize, newsize = 7 * n + 40;
	byte	*newframes;
	int		f, start, len, k, v, axis, j, w;

	if (!r_dewobble)
		r_dewobble = ri.Cvar_Get ("r_dewobble", "1", CVAR_ARCHIVE);
	if (!r_dewobble->value || nf < 5 || oldsize != 4 * n + 40 || !sizeok)
		return;

	newframes = Hunk_Alloc (nf * newsize);

	for (start = 0; start < nf; start += len)
	{
		daliasframe_t	*first = (daliasframe_t *)((byte *)h + h->ofs_frames + start * oldsize);
		int				nl = KP_FrameSeqLen (first);

		for (len = 1; start + len < nf; len++)
		{
			daliasframe_t	*fr = (daliasframe_t *)((byte *)h + h->ofs_frames + (start + len) * oldsize);

			if (KP_FrameSeqLen (fr) != nl || Q_strncasecmp (fr->name, first->name, nl))
				break;
		}

		w = (len - 1) / 2;
		if (w > 2)
			w = 2;

		for (k = 0; k < len; k++)
		{
			daliasframe_t	*in = (daliasframe_t *)((byte *)h + h->ofs_frames + (start + k) * oldsize);
			daliasframe_t	*out = (daliasframe_t *)(newframes + (start + k) * newsize);
			signed char		*lo = (signed char *)((byte *)out->verts + n * 4);

			memcpy (out, in, oldsize);		// name, scale, translate, high bytes, normals
			for (v = 0; v < n; v++)
			{
				for (axis = 0; axis < 3; axis++)
				{
					int	val = in->verts[v].v[axis];
					int	out16 = val * 256, hi;

					if (len >= 3)
					{
						int	g = 0, l = 0;

						for (j = -w; j <= w; j++)
						{
							int				o = (k + j + len) % len;
							daliasframe_t	*nb = (daliasframe_t *)((byte *)h + h->ofs_frames + (start + o) * oldsize);
							int				nv = nb->verts[v].v[axis];

							if (nv > val)
								g++;
							else if (nv < val)
								l++;
						}
						out16 = (int)(256 * (val + (float)(g - l) / (2 * w + 1)));
					}
					hi = (out16 + 128) >> 8;
					if (hi > 255)
						hi = 255;
					out->verts[v].v[axis] = hi;
					lo[v * 3 + axis] = (signed char)(out16 - hi * 256);
				}
			}
		}
	}

	h->ofs_frames = (int)(newframes - (byte *)h);
	h->framesize = newsize;
	// (the patch also marks the model with flags 0x10000; nothing reads it)
}

/*
=================
Mod_LoadMDXModel

Kingpin MDX ("IDPX" v4) loader, ported from retail ref_gl.dll @ 0x1000C490.
Frame records are daliasframe_t-compatible; glcmds strips carry an extra
sub-object index dword after the strip count.
=================
*/
void Mod_LoadMDXModel (model_t *mod, void *buffer)
{
	int				i, j;
	mdxheader_t		*pinmodel, *pheader;
	int				version;
	int				*pin, *pout;
	short			*pins, *pouts;
	daliasframe_t	*pinframe, *poutframe;

	pinmodel = (mdxheader_t *)buffer;

	version = LittleLong (pinmodel->version);
	if (version != MDX_VERSION)
		ri.Sys_Error (ERR_DROP, "%s has wrong version number (%i should be %i)",
			mod->name, version, MDX_VERSION);

	pheader = Hunk_Alloc (LittleLong (pinmodel->ofs_dummy_end));

	// byte swap the header
	for (i = 0; i < (int)(sizeof(mdxheader_t)/4); i++)
		((int *)pheader)[i] = LittleLong (((int *)buffer)[i]);

	if (pheader->skinheight > 480)
		ri.Sys_Error (ERR_DROP, "model %s has a skin taller than %d", mod->name, 480);
	if (pheader->num_skins < 0 || pheader->num_skins > KP_MAX_MODEL_SKINS)	// KP-PORT
		ri.Sys_Error (ERR_DROP, "model %s has too many skins (%i, max %i)", mod->name,
				   pheader->num_skins, KP_MAX_MODEL_SKINS);
	if (pheader->num_xyz <= 0)
		ri.Sys_Error (ERR_DROP, "model %s has no vertices", mod->name);
	if (pheader->num_xyz > 2048)
		ri.Sys_Error (ERR_DROP, "model %s has too many vertices", mod->name);
	if (pheader->num_frames <= 0)
		ri.Sys_Error (ERR_DROP, "model %s has no frames", mod->name);

	// triangles: 6 shorts each (xyz[3] + st[3]) — used by shadows/reflections
	if (pheader->num_tris > 0)
	{
		pins = (short *)((byte *)pinmodel + pheader->ofs_tris);
		pouts = (short *)((byte *)pheader + pheader->ofs_tris);
		for (i = 0; i < pheader->num_tris; i++)
			for (j = 0; j < 6; j++)
				pouts[i*6+j] = LittleShort (pins[i*6+j]);
	}

	// frames: daliasframe_t layout
	for (i = 0; i < pheader->num_frames; i++)
	{
		pinframe = (daliasframe_t *)((byte *)pinmodel + pheader->ofs_frames + i * pheader->framesize);
		poutframe = (daliasframe_t *)((byte *)pheader + pheader->ofs_frames + i * pheader->framesize);

		memcpy (poutframe->name, pinframe->name, sizeof(poutframe->name));
		for (j = 0; j < 3; j++)
		{
			poutframe->scale[j] = LittleFloat (pinframe->scale[j]);
			poutframe->translate[j] = LittleFloat (pinframe->translate[j]);
		}
		// verts are all 8 bit, so no swapping needed
		// PATCH (16-bit vertex frames): the whole frame
		memcpy (poutframe->verts, pinframe->verts,
			pheader->framesize - (int)((byte *)pinframe->verts - (byte *)pinframe));
	}

	// glcmds: (count, object, [float s, float t, int index]...)
	pin = (int *)((byte *)pinmodel + pheader->ofs_glcmds);
	pout = (int *)((byte *)pheader + pheader->ofs_glcmds);
	for (i = 0; i < pheader->num_glcmds; i++)
		pout[i] = LittleLong (pin[i]);

	// vertex info: each vertex's sub-object bit
	pins = (short *)((byte *)pinmodel + pheader->ofs_vertex_info);
	pouts = (short *)((byte *)pheader + pheader->ofs_vertex_info);
	for (i = 0; i < pheader->num_xyz * 2; i++)
		pouts[i] = LittleShort (pins[i]);		// (ints; copied as short pairs, which is the same on x86)

	// sfx definitions, sfx entries, per-sub-object per-frame hit boxes
	memcpy ((byte *)pheader + pheader->ofs_sfx_defines, (byte *)pinmodel + pheader->ofs_sfx_defines,
		sizeof(mdxsfxdefine_t) * pheader->num_sfx_defines);
	memcpy ((byte *)pheader + pheader->ofs_sfx_entries, (byte *)pinmodel + pheader->ofs_sfx_entries,
		sizeof(mdxsfxentry_t) * pheader->num_sfx_entries);
	memcpy ((byte *)pheader + pheader->ofs_bbox_frames, (byte *)pinmodel + pheader->ofs_bbox_frames,
		sizeof(mdxbbox_t) * pheader->num_frames * pheader->num_subobjects);

	mod->type = mod_alias;

	KP_DewobbleMDX (mod, pheader, LittleLong (pinmodel->ofs_end) <= modfilelen);	// PATCH

	// register all skins; actor/player part models are skinned at runtime
	// (clientinfo + pain skins), so their file skins are skipped
	if ((strstr (mod->name, "actors") == 0 && strstr (mod->name, "players") == 0)
		|| (strstr (mod->name, "head.mdx") == 0
			&& strstr (mod->name, "legs.mdx") == 0
			&& strstr (mod->name, "body.mdx") == 0
			&& strstr (mod->name, "bald_head.mdx") == 0
			&& strstr (mod->name, "ski_head.mdx") == 0
			&& strstr (mod->name, "weld_head.mdx") == 0))
	{
		memcpy ((char *)pheader + pheader->ofs_skins, (byte *)pinmodel + pheader->ofs_skins,
			pheader->num_skins * 64);
		for (i = 0; i < pheader->num_skins; i++)
		{
			mod->skins[i] = GL_FindImage ((char *)pheader + pheader->ofs_skins + i*64, it_mdxskin);	// retail type 6
		}

		// KP-PORT: retail's MDX loader (ref_gl sub_1000C490) writes
		// these file skins into the model's actor skin table (model+240) -- the
		// same table RegisterPainSkins appends to for the head/legs/body parts.
		// The per-object skin bytes of any MDX part then index that table. The
		// port only put them in mod->skins[], so props like the dog (skins
		// dog_001, dog_001p1, dog_001p2, ..., picked by skinnum = (skin-1)*3)
		// never used their table and drew the wrong (pain) skin.
		Mod_MDXFileSkinsToActorSkins (mod, pheader->num_skins);
	}

	// KP-PORT: retail 0x1000C490 ends with mins -32, maxs +32 (0xC2000000 / 0x42000000)
	mod->mins[0] = mod->mins[1] = mod->mins[2] = -32;
	mod->maxs[0] = mod->maxs[1] = mod->maxs[2] = 32;
}

/*
==============================================================================

SPRITE MODELS

==============================================================================
*/

/*
=================
Mod_LoadSpriteModel
=================
*/
void Mod_LoadSpriteModel (model_t *mod, void *buffer)
{
	dsprite_t	*sprin, *sprout;
	int			i;

	sprin = (dsprite_t *)buffer;
	sprout = Hunk_Alloc (modfilelen);

	sprout->ident = LittleLong (sprin->ident);
	sprout->version = LittleLong (sprin->version);
	sprout->numframes = LittleLong (sprin->numframes);

	if (sprout->version != SPRITE_VERSION)
		ri.Sys_Error (ERR_DROP, "%s has wrong version number (%i should be %i)",
				 mod->name, sprout->version, SPRITE_VERSION);

	// KP-PORT: retail Mod_LoadSpriteModel 0x1000C8E0 allows 64 frames (its
	// skins[] table has 64 slots, as does model_t.skins here); Q2 had 32
	if (sprout->numframes > KP_MAX_MODEL_SKINS)
		ri.Sys_Error (ERR_DROP, "%s has too many frames (%i > %i)",
				 mod->name, sprout->numframes, KP_MAX_MODEL_SKINS);

	// byte swap everything
	for (i=0 ; i<sprout->numframes ; i++)
	{
		sprout->frames[i].width = LittleLong (sprin->frames[i].width);
		sprout->frames[i].height = LittleLong (sprin->frames[i].height);
		sprout->frames[i].origin_x = LittleLong (sprin->frames[i].origin_x);
		sprout->frames[i].origin_y = LittleLong (sprin->frames[i].origin_y);
		memcpy (sprout->frames[i].name, sprin->frames[i].name, MAX_SKINNAME);
		mod->skins[i] = GL_FindImage (sprout->frames[i].name,
			it_mdxskin);	// KP-PORT: retail Mod_LoadSpriteModel 0x1000C8E0 uses type 6
	}

	mod->type = mod_sprite;
}

//=============================================================================

/*
@@@@@@@@@@@@@@@@@@@@@
R_BeginRegistration

Specifies the model that will be used as the world
@@@@@@@@@@@@@@@@@@@@@
*/
void R_BeginRegistration (char *model)
{
	char	fullname[MAX_QPATH];
	cvar_t	*flushmap;

	// KP-PORT: retail R_BeginRegistration 0x1000CA30 frees
	// every model first (so the world map and all models reload on each
	// level load, which also resets lightmap burns), and does not bump the
	// registration sequence on "pawn" maps, so a Pawn-o-Matic visit keeps
	// every image of the level it came from.
	Mod_FreeAll ();
	if (!strstr (model, "pawn"))
		registration_sequence++;
	r_oldviewcluster = -1;		// force markleafs

	// KP-PORT: retail R_BeginRegistration (0x1000CA30) starts with
	// Mod_FreeAll(), so every model -- and with it the actor skin table that
	// RegisterPainSkins appends to (retail model+240) -- starts empty on each
	// level. The port keeps models that the new level registers again (Q2
	// behaviour) but never cleared their actor_skins[]: the new level's skin
	// codes were appended after the previous level's, while the server numbers
	// them from 0, so actors pointed at the old level's (now freed) images and
	// drew white -- e.g. the Pawn-o-Matic runt after arriving from sr1. Clear
	// the tables here; the client re-registers every code during CL_PrepRefresh.
	{
		int		m;

		for (m = 0; m < mod_numknown; m++)
		{
			memset (mod_known[m].actor_skins, 0, sizeof(mod_known[m].actor_skins));
			mod_known[m].num_actor_skins = 0;
		}
	}

	Com_sprintf (fullname, sizeof(fullname), "maps/%s.bsp", model);

	// explicitly free the old map if different
	// this guarantees that mod_known[0] is the world map
	flushmap = ri.Cvar_Get ("flushmap", "0", 0);
	if ( strcmp(mod_known[0].name, fullname) || flushmap->value)
		Mod_Free (&mod_known[0]);
	r_worldmodel = Mod_ForName(fullname, true);

	r_viewcluster = -1;
}


/*
@@@@@@@@@@@@@@@@@@@@@
R_RegisterModel

@@@@@@@@@@@@@@@@@@@@@
*/
struct model_s *R_RegisterModel (char *name)
{
	model_t	*mod;
	int		i;
	dsprite_t	*sprout;
	dmdl_t		*pheader;

	mod = Mod_ForName (name, false);
	if (mod)
	{
		mod->registration_sequence = registration_sequence;

		// register any images used by the models
		if (mod->type == mod_sprite)
		{
			sprout = (dsprite_t *)mod->extradata;
			for (i=0 ; i<sprout->numframes ; i++)
				mod->skins[i] = GL_FindImage (sprout->frames[i].name, it_mdxskin);	// retail R_RegisterModel: type 6
		}
		else if (mod->type == mod_alias)
		{
			// Kingpin: MDX models have a different header layout — ofs_skins
			// does not coincide with dmdl_t's (it aliases num_sfx_entries), so
			// the Q2 loop above would register garbage names and NULL the
			// skins that Mod_LoadMDXModel already set.
			if (((mdxheader_t *)mod->extradata)->ident == MDX_IDENT)
			{
				mdxheader_t	*pmdx = (mdxheader_t *)mod->extradata;
				image_t		*sk;

				for (i=0 ; i<pmdx->num_skins ; i++)
				{
					sk = GL_FindImage ((char *)pmdx + pmdx->ofs_skins + i*64, it_mdxskin);
					if (sk)
						mod->skins[i] = sk;	// keep loader-registered skins otherwise
				}
				// KP-PORT: R_BeginRegistration clears every actor skin
				// table (retail frees and reloads all models there); models kept
				// across the level change get their file skins back here.
				if (Mod_MDXUsesFileSkins (mod->name))
					Mod_MDXFileSkinsToActorSkins (mod, pmdx->num_skins);
				mod->numframes = pmdx->num_frames;
			}
			else
			{
				pheader = (dmdl_t *)mod->extradata;
				for (i=0 ; i<pheader->num_skins ; i++)
					mod->skins[i] = GL_FindImage ((char *)pheader + pheader->ofs_skins + i*MAX_SKINNAME, it_skin);
//PGM
				mod->numframes = pheader->num_frames;
//PGM
			}
		}
		else if (mod->type == mod_brush)
		{
			for (i=0 ; i<mod->numtexinfo ; i++)
				mod->texinfo[i].image->registration_sequence = registration_sequence;
		}
	}
	return mod;
}


/*
@@@@@@@@@@@@@@@@@@@@@
R_EndRegistration

@@@@@@@@@@@@@@@@@@@@@
*/
void R_EndRegistration (void)
{
	int		i;
	model_t	*mod;

	for (i=0, mod=mod_known ; i<mod_numknown ; i++, mod++)
	{
		if (!mod->name[0])
			continue;
		if (mod->registration_sequence != registration_sequence)
		{	// don't need this model
			Mod_Free (mod);
		}
	}

	GL_FreeUnusedImages ();
}


//=============================================================================


/*
================
Mod_Free
================
*/
void Mod_Free (model_t *mod)
{
	Hunk_Free (mod->extradata);
	memset (mod, 0, sizeof(*mod));
}

/*
================
Mod_FreeAll
================
*/
void Mod_FreeAll (void)
{
	int		i;

	for (i=0 ; i<mod_numknown ; i++)
	{
		if (mod_known[i].extradatasize)
			Mod_Free (&mod_known[i]);
	}
}
