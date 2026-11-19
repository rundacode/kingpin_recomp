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

/*

d*_t structures are on-disk representations
m*_t structures are in-memory

*/

/*
==============================================================================

BRUSH MODELS

==============================================================================
*/


//
// in memory representation
//
// !!! if this is changed, it must be changed in asm_draw.h too !!!
typedef struct
{
	vec3_t		position;
} mvertex_t;

typedef struct
{
	vec3_t		mins, maxs;
	vec3_t		origin;		// for sounds or lights
	float		radius;
	int			headnode;
	int			visleafs;		// not including the solid leaf 0
	int			firstface, numfaces;
} mmodel_t;


#define	SIDE_FRONT	0
#define	SIDE_BACK	1
#define	SIDE_ON		2

// ==========================================================================
// Kingpin MDX ("IDPX" v4) — layout decoded from retail ref_gl.dll
// (loader @ 0x1000C490, draw @ 0x10007AD0)
//
// Frame records are daliasframe_t-compatible (scale@0, translate@12,
// name@24, verts@40 as 4-byte xyz+lightnormalindex).
// glcmds records are Q2-style (float s, float t, int vertindex) strips,
// with one extra dword after the strip count: the sub-object index.
// ==========================================================================

#define MDX_IDENT	(('X'<<24)+('P'<<16)+('D'<<8)+'I')	// "IDPX"
#define MDX_VERSION	4

typedef struct
{
	int		ident;
	int		version;

	int		skinwidth;
	int		skinheight;
	int		framesize;			// byte size of each frame

	int		num_skins;			// [5]  numSkins
	int		num_xyz;			// [6]  numVertices
	int		num_tris;			// [7]  numTriangles (6-short records)
	int		num_glcmds;			// [8]  numGlCommands
	int		num_frames;			// [9]  numFrames
	int		num_sfx_defines;	// [10] numSfxDefines (mdxsfxdefine_t)
	int		num_sfx_entries;	// [11] numSfxEntries (mdxsfxentry_t)
	int		num_subobjects;		// [12] numSubObjects (model parts / hit boxes)

	int		ofs_skins;			// [13] offsetSkins: 64-byte paths
	int		ofs_tris;			// [14] offsetTriangles: (xyz[3], st[3]) shorts
	int		ofs_frames;			// [15] offsetFrames: daliasframe_t-compatible
	int		ofs_glcmds;			// [16] offsetGlCommands: (count, sub-object, verts...)
	int		ofs_vertex_info;	// [17] offsetVertexInfo: one int per vertex, its sub-object bit
	int		ofs_sfx_defines;	// [18] offsetSfxDefines
	int		ofs_sfx_entries;	// [19] offsetSfxEntries
	int		ofs_bbox_frames;	// [20] offsetBBoxFrames: mdxbbox_t [num_subobjects][num_frames]
	int		ofs_dummy_end;		// [21] offsetDummyEnd (end of the data above)
	int		ofs_end;			// [22] offsetEnd (file size)
} mdxheader_t;

// The field names follow the community format description
// (https://wiki.kingpin.info/index.php/MDX); the notes on how the data is
// used come from the retail ref_gl.dll (see R_MDXModelSfx in gl_mesh.c).

// SFX definition (68 bytes, 17 dwords)
typedef struct
{
	int		type;					// [0]  sprite type (99..109: muzzle flash)
	int		flags;					// [1]  sprite flags (bit 0: no offset along the direction)
	int		velocity_type;			// [2]  0 = up, 1 = along the triangle normal
	int		velocity_speed_up;		// [3]  speed
	float	gravity;				// [4]  (retail also uses it as the spawn offset along the direction)
	int		spawn_interval;			// [5]  mask against the 0.05/0.1/0.2/0.5/1 s tick bits, 0 = every frame
	float	random_spawn_interval;	// [6]  spawn probability per frame (vertex entries)
	float	start_alpha;			// [7]  (muzzle flash alpha)
	float	end_alpha;				// [8]
	float	fadein_time;			// [9]
	float	lifetime;				// [10]
	float	random_time_scale;		// [11] (also the muzzle flash size jitter)
	float	start_width;			// [12] (muzzle flash half-height)
	float	end_width;				// [13]
	float	start_height;			// [14] (muzzle flash half-width)
	float	end_height;				// [15]
	float	random_size_scale;		// [16]
} mdxsfxdefine_t;

// SFX entry (140 bytes)
typedef struct
{
	int		index;					// vertex index, or triangle index (kind 1)
	int		define_no;				// index into the sfx definitions
	int		vertexindex;			// (the wiki's name) retail treats it as the kind: 0 = vertex, 1 = triangle
	byte	sfx_frames[128];		// one bit per frame (1024 frames), 128 >> (frame & 7) of byte frame >> 3
} mdxsfxentry_t;

// Hit box for one sub-object in one frame (24 bytes)
typedef struct
{
	vec3_t	mins;
	vec3_t	maxs;
} mdxbbox_t;

#define SURF_PLANEBACK		2
#define	SURF_DRAWSKY		4
#define SURF_DRAWTURB		0x10
#define SURF_DRAWBACKGROUND	0x40
#define SURF_UNDERWATER		0x80
#define SURF_LIGHTMAP_DIRTY	0x100		// KP-PORT: samples burnt, re-upload lightmap (retail 0x100)
#define SURF_KP_FLATALPHA	0x200		// PATCH (P:sub_11005502, retail surf flag 1): free-standing
										// translucent surface, drawn flat (unlit) like before

// PATCH (P:sub_1100811A, retail poly flags 0x100/0x200/0x300): one-time
// classification of a SURF_ALPHA polygon's t range
#define KP_POLY_TREPEAT		0x10000		// spans more than one tile: GL_REPEAT
#define KP_POLY_TCLAMP		0x20000		// one tile touching its edge: GL_CLAMP_TO_EDGE
#define KP_POLY_TANY		0x30000		// inside one tile: either

// !!! if this is changed, it must be changed in asm_draw.h too !!!
typedef struct
{
	unsigned short	v[2];
	unsigned int	cachededgeoffset;
} medge_t;

typedef struct mtexinfo_s
{
	float		vecs[2][4];
	int			flags;
	int			numframes;
	struct mtexinfo_s	*next;		// animation chain
	image_t		*image;
} mtexinfo_t;

#define	VERTEXSIZE	7

typedef struct glpoly_s
{
	struct	glpoly_s	*next;
	struct	glpoly_s	*chain;
	int		numverts;
	int		flags;			// for SURF_UNDERWATER (not needed anymore?)
	float	verts[4][VERTEXSIZE];	// variable sized (xyz s1t1 s2t2)
} glpoly_t;

typedef struct msurface_s
{
	int			visframe;		// should be drawn when node is crossed

	cplane_t	*plane;
	int			flags;

	int			firstedge;	// look up in model->surfedges[], negative numbers
	int			numedges;	// are backwards edges
	
	short		texturemins[2];
	short		extents[2];

	int			light_s, light_t;	// gl lightmap coordinates
	int			dlight_s, dlight_t; // gl lightmap coordinates for dynamic lightmaps

	glpoly_t	*polys;				// multiple if warped
	struct	msurface_s	*texturechain;
	struct  msurface_s	*lightmapchain;

	mtexinfo_t	*texinfo;
	
// lighting info
	int			dlightframe;
	int			dlightbits;

	int			lightmaptexturenum;
	byte		styles[MAXLIGHTMAPS];
	float		cached_light[MAXLIGHTMAPS];	// values currently used in lightmap
	byte		*samples;		// [numstyles*surfsize]

	// PATCH (community patch v1.21p12): see-through surfaces
	float		kp_stbounds[4];		// un-rounded texture s/t mins, maxs (P:sub_110053F2)
	vec3_t		kp_centroid;		// polygon centroid (P:0x1100543F)
	struct entity_s	*kp_alphaowner;	// entity of the alpha chain (retail reuses lightmapchain)
} msurface_t;

typedef struct mnode_s
{
// common with leaf
	int			contents;		// -1, to differentiate from leafs
	int			visframe;		// node needs to be traversed if current
	
	float		minmaxs[6];		// for bounding box culling

	struct mnode_s	*parent;

// node specific
	cplane_t	*plane;
	struct mnode_s	*children[2];	

	unsigned short		firstsurface;
	unsigned short		numsurfaces;
} mnode_t;



typedef struct mleaf_s
{
// common with node
	int			contents;		// wil be a negative contents number
	int			visframe;		// node needs to be traversed if current

	float		minmaxs[6];		// for bounding box culling

	struct mnode_s	*parent;

// leaf specific
	int			cluster;
	int			area;

	msurface_t	**firstmarksurface;
	int			nummarksurfaces;
} mleaf_t;


//===================================================================

//
// Whole model
//

typedef enum {mod_bad, mod_brush, mod_sprite, mod_alias } modtype_t;

typedef struct model_s
{
	char		name[MAX_QPATH];

	int			registration_sequence;

	modtype_t	type;
	int			numframes;
	
	int			flags;

//
// volume occupied by the model graphics
//		
	vec3_t		mins, maxs;
	float		radius;

//
// solid volume for clipping 
//
	qboolean	clipbox;
	vec3_t		clipmins, clipmaxs;

//
// brush model
//
	int			firstmodelsurface, nummodelsurfaces;
	int			lightmap;		// only for submodels

	int			numsubmodels;
	mmodel_t	*submodels;

	int			numplanes;
	cplane_t	*planes;

	int			numleafs;		// number of visible leafs, not counting 0
	mleaf_t		*leafs;

	int			numvertexes;
	mvertex_t	*vertexes;

	int			numedges;
	medge_t		*edges;

	int			numnodes;
	int			firstnode;
	mnode_t		*nodes;

	int			numtexinfo;
	mtexinfo_t	*texinfo;

	int			numsurfaces;
	msurface_t	*surfaces;

	int			numsurfedges;
	int			*surfedges;

	int			nummarksurfaces;
	msurface_t	**marksurfaces;

	dvis_t		*vis;

	byte		*lightdata;
	int			lightdatasize;	// PATCH: the pristine (uncharred) copy follows at lightdata + lightdatasize

	// for alias models and skins
	// KP-PORT: retail model_t has 64 skin slots (+240); the
	// port had Q2's 32 and the loaders didn't check num_skins, so a model with
	// more than 32 skins overwrote actor_skins. Both now 64, loaders refuse more.
#define	KP_MAX_MODEL_SKINS	64
	image_t		*skins[KP_MAX_MODEL_SKINS];

	// Kingpin: actor skins table (RegisterPainSkins), indexed by
	// entity_t.object_skins[object] — 3 entries per skin code (base, p1, p2)
	image_t		*actor_skins[64];
	int			num_actor_skins;

	int			extradatasize;
	void		*extradata;
} model_t;

//============================================================================

void	Mod_Init (void);
void	Mod_ClearAll (void);
model_t *Mod_ForName (char *name, qboolean crash);
mleaf_t *Mod_PointInLeaf (float *p, model_t *model);
byte	*Mod_ClusterPVS (int cluster, model_t *model);

void	Mod_Modellist_f (void);

void	*Hunk_Begin (int maxsize);
void	*Hunk_Alloc (int size);
int		Hunk_End (void);
void	Hunk_Free (void *base);

void	Mod_FreeAll (void);
void	Mod_Free (model_t *mod);
