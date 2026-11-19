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

#include "gl_local.h"

// PATCH (community patch v1.21p12): PNG decoding for the hires/ replacements
// (stb_image, public domain, the copy shipped with Yamagi Quake II)
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb_image.h"

image_t		gltextures[MAX_GLTEXTURES];
int			numgltextures;
int			base_textureid;		// gltextures[i] = base_textureid+i

static byte			 intensitytable[256];
static unsigned char gammatable[256];

cvar_t		*intensity;

unsigned	d_8to24table[256];

qboolean GL_Upload8 (byte *data, int width, int height,  qboolean mipmap, qboolean is_sky );
qboolean GL_Upload32 (unsigned *data, int width, int height,  qboolean mipmap);

qboolean	kp_upload_specalpha;	// KP-PORT: retail dword_100AC040, set by Mod_LoadTexinfo


int		gl_solid_format = 3;
int		gl_alpha_format = 4;

int		gl_tex_solid_format = 3;
int		gl_tex_alpha_format = 4;

int		gl_filter_min = GL_LINEAR_MIPMAP_NEAREST;
int		gl_filter_max = GL_LINEAR;

void GL_SetTexturePalette( unsigned palette[256] )
{
	int i;
	unsigned char temptable[768];

	if ( qglColorTableEXT && gl_ext_palettedtexture->value )
	{
		for ( i = 0; i < 256; i++ )
		{
			temptable[i*3+0] = ( palette[i] >> 0 ) & 0xff;
			temptable[i*3+1] = ( palette[i] >> 8 ) & 0xff;
			temptable[i*3+2] = ( palette[i] >> 16 ) & 0xff;
		}

		qglColorTableEXT( GL_SHARED_TEXTURE_PALETTE_EXT,
						   GL_RGB,
						   256,
						   GL_RGB,
						   GL_UNSIGNED_BYTE,
						   temptable );
	}
}

void GL_EnableMultitexture( qboolean enable )
{
	if ( !qglSelectTextureSGIS && !qglActiveTextureARB )
		return;

	if ( enable )
	{
		GL_SelectTexture( GL_TEXTURE1 );
		qglEnable( GL_TEXTURE_2D );
		GL_TexEnv( GL_REPLACE );
	}
	else
	{
		GL_SelectTexture( GL_TEXTURE1 );
		qglDisable( GL_TEXTURE_2D );
		GL_TexEnv( GL_REPLACE );
	}
	GL_SelectTexture( GL_TEXTURE0 );
	GL_TexEnv( GL_REPLACE );
}

void GL_SelectTexture( GLenum texture )
{
	int tmu;

	if ( !qglSelectTextureSGIS && !qglActiveTextureARB )
		return;

	if ( texture == GL_TEXTURE0 )
	{
		tmu = 0;
	}
	else
	{
		tmu = 1;
	}

	if ( tmu == gl_state.currenttmu )
	{
		return;
	}

	gl_state.currenttmu = tmu;

	if ( qglSelectTextureSGIS )
	{
		qglSelectTextureSGIS( texture );
	}
	else if ( qglActiveTextureARB )
	{
		qglActiveTextureARB( texture );
		qglClientActiveTextureARB( texture );
	}
}

void GL_TexEnv( GLenum mode )
{
	static int lastmodes[2] = { -1, -1 };

	if ( mode != lastmodes[gl_state.currenttmu] )
	{
		qglTexEnvf( GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, mode );
		lastmodes[gl_state.currenttmu] = mode;
	}
}

void GL_Bind (int texnum)
{
	extern	image_t	*draw_chars;

	if (gl_nobind->value && draw_chars)		// performance evaluation option
		texnum = draw_chars->texnum;
	if ( gl_state.currenttextures[gl_state.currenttmu] == texnum)
		return;
	gl_state.currenttextures[gl_state.currenttmu] = texnum;
	qglBindTexture (GL_TEXTURE_2D, texnum);
}

void GL_MBind( GLenum target, int texnum )
{
	GL_SelectTexture( target );
	if ( target == GL_TEXTURE0 )
	{
		if ( gl_state.currenttextures[0] == texnum )
			return;
	}
	else
	{
		if ( gl_state.currenttextures[1] == texnum )
			return;
	}
	GL_Bind( texnum );
}

typedef struct
{
	char *name;
	int	minimize, maximize;
} glmode_t;

glmode_t modes[] = {
	{"GL_NEAREST", GL_NEAREST, GL_NEAREST},
	{"GL_LINEAR", GL_LINEAR, GL_LINEAR},
	{"GL_NEAREST_MIPMAP_NEAREST", GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST},
	{"GL_LINEAR_MIPMAP_NEAREST", GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR},
	{"GL_NEAREST_MIPMAP_LINEAR", GL_NEAREST_MIPMAP_LINEAR, GL_NEAREST},
	{"GL_LINEAR_MIPMAP_LINEAR", GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR}
};

#define NUM_GL_MODES (sizeof(modes) / sizeof (glmode_t))

typedef struct
{
	char *name;
	int mode;
} gltmode_t;

gltmode_t gl_alpha_modes[] = {
	{"default", 4},
	{"GL_RGBA", GL_RGBA},
	{"GL_RGBA8", GL_RGBA8},
	{"GL_RGB5_A1", GL_RGB5_A1},
	{"GL_RGBA4", GL_RGBA4},
	{"GL_RGBA2", GL_RGBA2},
};

#define NUM_GL_ALPHA_MODES (sizeof(gl_alpha_modes) / sizeof (gltmode_t))

gltmode_t gl_solid_modes[] = {
	{"default", 3},
	{"GL_RGB", GL_RGB},
	{"GL_RGB8", GL_RGB8},
	{"GL_RGB5", GL_RGB5},
	{"GL_RGB4", GL_RGB4},
	{"GL_R3_G3_B2", GL_R3_G3_B2},
#ifdef GL_RGB2_EXT
	{"GL_RGB2", GL_RGB2_EXT},
#endif
};

#define NUM_GL_SOLID_MODES (sizeof(gl_solid_modes) / sizeof (gltmode_t))

/*
===============
GL_TextureMode
===============
*/
void GL_TextureMode( char *string )
{
	int		i;
	image_t	*glt;

	for (i=0 ; i< NUM_GL_MODES ; i++)
	{
		if ( !Q_stricmp( modes[i].name, string ) )
			break;
	}

	if (i == NUM_GL_MODES)
	{
		ri.Con_Printf (PRINT_ALL, "bad filter name\n");
		return;
	}

	gl_filter_min = modes[i].minimize;
	gl_filter_max = modes[i].maximize;

	// change all the existing mipmap texture objects
	for (i=0, glt=gltextures ; i<numgltextures ; i++, glt++)
	{
		// KP-PORT: fences (it_alphawall) keep their GL_NEAREST min filter
		if (glt->type != it_pic && glt->type != it_sky)	// PATCH: fences filtered like walls
		{
			GL_Bind (glt->texnum);
			qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_min);
			qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);
		}
	}
}

/*
===============
GL_TextureAlphaMode
===============
*/
void GL_TextureAlphaMode( char *string )
{
	int		i;

	for (i=0 ; i< NUM_GL_ALPHA_MODES ; i++)
	{
		if ( !Q_stricmp( gl_alpha_modes[i].name, string ) )
			break;
	}

	if (i == NUM_GL_ALPHA_MODES)
	{
		ri.Con_Printf (PRINT_ALL, "bad alpha texture mode name\n");
		return;
	}

	gl_tex_alpha_format = gl_alpha_modes[i].mode;
}

/*
===============
GL_TextureSolidMode
===============
*/
void GL_TextureSolidMode( char *string )
{
	int		i;

	for (i=0 ; i< NUM_GL_SOLID_MODES ; i++)
	{
		if ( !Q_stricmp( gl_solid_modes[i].name, string ) )
			break;
	}

	if (i == NUM_GL_SOLID_MODES)
	{
		ri.Con_Printf (PRINT_ALL, "bad solid texture mode name\n");
		return;
	}

	gl_tex_solid_format = gl_solid_modes[i].mode;
}

/*
===============
GL_ImageList_f
===============
*/
void	GL_ImageList_f (void)
{
	int		i;
	image_t	*image;
	int		texels;

	ri.Con_Printf (PRINT_ALL, "------------------\n");
	texels = 0;

	for (i=0, image=gltextures ; i<numgltextures ; i++, image++)
	{
		if (image->texnum <= 0)
			continue;
		// retail GL_ImageList_f 0x10002720: a wall counts 4 bytes * w * h * 1.3
		// (mipmaps), everything else w * h. PATCH (P:0x11006C8C): fence
		// textures (it_alphawall) count as walls too. The patch's line hook
		// at 0x100027A1 also overwrote retail's store of the running total,
		// so patched retail's total restarts at every wall; the port keeps
		// the sum it meant to print.
		if (image->type == it_wall || image->type == it_alphawall)
			texels = (int)((double)(4 * image->upload_width * image->upload_height) * 1.3 + (double)texels);
		else
			texels += image->upload_width*image->upload_height;

		// PATCH (P:0x11006C97): one line per uploaded image, 'H' marks
		// hi-res replacements; retail's type letter and RGB/PAL are gone
		if (!image->upload_width)
			continue;
		ri.Con_Printf (PRINT_ALL,  "%c %4i %4i : %s\n", image->kp_hires ? 'H' : ' ',
			image->upload_width, image->upload_height, image->name);
	}
	ri.Con_Printf (PRINT_ALL, "Total texel count (counting mipmaps aprox): %i\n", texels);	// retail text
}


/*
=============================================================================

  scrap allocation

  Allocate all the little status bar obejcts into a single texture
  to crutch up inefficient hardware / drivers

=============================================================================
*/

#define	MAX_SCRAPS		1
#define	BLOCK_WIDTH		256
#define	BLOCK_HEIGHT	256

int			scrap_allocated[MAX_SCRAPS][BLOCK_WIDTH];
byte		scrap_texels[MAX_SCRAPS][BLOCK_WIDTH*BLOCK_HEIGHT];
qboolean	scrap_dirty;

// returns a texture number and the position inside it
int Scrap_AllocBlock (int w, int h, int *x, int *y)
{
	int		i, j;
	int		best, best2;
	int		texnum;

	for (texnum=0 ; texnum<MAX_SCRAPS ; texnum++)
	{
		best = BLOCK_HEIGHT;

		for (i=0 ; i<BLOCK_WIDTH-w ; i++)
		{
			best2 = 0;

			for (j=0 ; j<w ; j++)
			{
				if (scrap_allocated[texnum][i+j] >= best)
					break;
				if (scrap_allocated[texnum][i+j] > best2)
					best2 = scrap_allocated[texnum][i+j];
			}
			if (j == w)
			{	// this is a valid spot
				*x = i;
				*y = best = best2;
			}
		}

		if (best + h > BLOCK_HEIGHT)
			continue;

		for (i=0 ; i<w ; i++)
			scrap_allocated[texnum][*x + i] = best + h;

		return texnum;
	}

	return -1;
//	Sys_Error ("Scrap_AllocBlock: full");
}

int	scrap_uploads;

void Scrap_Upload (void)
{
	scrap_uploads++;
	GL_Bind(TEXNUM_SCRAPS);
	GL_Upload8 (scrap_texels[0], BLOCK_WIDTH, BLOCK_HEIGHT, false, false );
	scrap_dirty = false;
}

/*
=================================================================

PCX LOADING

=================================================================
*/


/*
==============
LoadPCX
==============
*/
void LoadPCX (char *filename, byte **pic, byte **palette, int *width, int *height)
{
	byte	*raw;
	pcx_t	*pcx;
	int		x, y;
	int		len;
	int		dataByte, runLength;
	byte	*out, *pix;

	*pic = NULL;
	*palette = NULL;

	//
	// load the file
	//
	len = ri.FS_LoadFile (filename, (void **)&raw);
	if (!raw)
	{
		ri.Con_Printf (PRINT_DEVELOPER, "Bad pcx file %s\n", filename);
		return;
	}

	//
	// parse the PCX file
	//
	pcx = (pcx_t *)raw;

    pcx->xmin = LittleShort(pcx->xmin);
    pcx->ymin = LittleShort(pcx->ymin);
    pcx->xmax = LittleShort(pcx->xmax);
    pcx->ymax = LittleShort(pcx->ymax);
    pcx->hres = LittleShort(pcx->hres);
    pcx->vres = LittleShort(pcx->vres);
    pcx->bytes_per_line = LittleShort(pcx->bytes_per_line);
    pcx->palette_type = LittleShort(pcx->palette_type);

	raw = &pcx->data;

	if (pcx->manufacturer != 0x0a
		|| pcx->version != 5
		|| pcx->encoding != 1
		|| pcx->bits_per_pixel != 8
		|| pcx->xmax >= 640
		|| pcx->ymax >= 480)
	{
		ri.Con_Printf (PRINT_ALL, "Bad pcx file %s\n", filename);
		return;
	}

	out = malloc ( (pcx->ymax+1) * (pcx->xmax+1) );

	*pic = out;

	pix = out;

	if (palette)
	{
		*palette = malloc(768);
		memcpy (*palette, (byte *)pcx + len - 768, 768);
	}

	if (width)
		*width = pcx->xmax+1;
	if (height)
		*height = pcx->ymax+1;

	for (y=0 ; y<=pcx->ymax ; y++, pix += pcx->xmax+1)
	{
		for (x=0 ; x<=pcx->xmax ; )
		{
			dataByte = *raw++;

			if((dataByte & 0xC0) == 0xC0)
			{
				runLength = dataByte & 0x3F;
				dataByte = *raw++;
			}
			else
				runLength = 1;

			while(runLength-- > 0)
				pix[x++] = dataByte;
		}

	}

	if ( raw - (byte *)pcx > len)
	{
		ri.Con_Printf (PRINT_DEVELOPER, "PCX file %s was malformed", filename);
		free (*pic);
		*pic = NULL;
	}

	ri.FS_FreeFile (pcx);
}

/*
=========================================================

TARGA LOADING

=========================================================
*/

typedef struct _TargaHeader {
	unsigned char 	id_length, colormap_type, image_type;
	unsigned short	colormap_index, colormap_length;
	unsigned char	colormap_size;
	unsigned short	x_origin, y_origin, width, height;
	unsigned char	pixel_size, attributes;
} TargaHeader;


/*
=============
LoadTGA
=============
*/
/*
=============
LoadTGA_Corrupt

KP-PORT: retail LoadTGA 0x10002B90 checks that an
uncompressed TGA really holds width*height pixels. A short character skin
(head_/body_/legs_, i.e. usually a broken multiplayer download) is deleted
from disk so it can be fetched again; any other short TGA is an ERR_DROP.
The port read straight past the end of the file buffer instead.
=============
*/
static void LoadTGA_Corrupt (char *name, byte *buffer, byte **pic)
{
	char	path[MAX_OSPATH];

	ri.FS_FreeFile (buffer);
	if (*pic)
		free (*pic);
	*pic = NULL;

	if (strstr (name, "legs_") || strstr (name, "body_") || strstr (name, "head_"))
	{
		Com_sprintf (path, sizeof(path), "%s/%s", !strncmp (name, "players", 7) ? "main" : ri.FS_Gamedir (), name);
		ri.Con_Printf (PRINT_ALL, "LoadTGA: %s is truncated, deleting it\n", name);
		remove (path);
		return;
	}
	ri.Sys_Error (ERR_DROP, "Corrupt tga file %s\n\nPlease un-install, then re-install Kingpin from the CD.\n", name);
}

void LoadTGA (char *name, byte **pic, int *width, int *height)
{
	byte	*buf_end;
	int		columns, rows, numPixels;
	byte	*pixbuf;
	int		row, column;
	byte	*buf_p;
	byte	*buffer;
	int		length;
	TargaHeader		targa_header;
	byte			*targa_rgba;
	byte tmp[2];

	*pic = NULL;

	//
	// load the file
	//
	length = ri.FS_LoadFile (name, (void **)&buffer);
	if (!buffer)
	{
		ri.Con_Printf (PRINT_DEVELOPER, "Bad tga file %s\n", name);
		return;
	}

	buf_p = buffer;
	buf_end = buffer + length;
	if (length < 18)
	{
		LoadTGA_Corrupt (name, buffer, pic);
		return;
	}

	targa_header.id_length = *buf_p++;
	targa_header.colormap_type = *buf_p++;
	targa_header.image_type = *buf_p++;
	
	tmp[0] = buf_p[0];
	tmp[1] = buf_p[1];
	targa_header.colormap_index = LittleShort ( *((short *)tmp) );
	buf_p+=2;
	tmp[0] = buf_p[0];
	tmp[1] = buf_p[1];
	targa_header.colormap_length = LittleShort ( *((short *)tmp) );
	buf_p+=2;
	targa_header.colormap_size = *buf_p++;
	targa_header.x_origin = LittleShort ( *((short *)buf_p) );
	buf_p+=2;
	targa_header.y_origin = LittleShort ( *((short *)buf_p) );
	buf_p+=2;
	targa_header.width = LittleShort ( *((short *)buf_p) );
	buf_p+=2;
	targa_header.height = LittleShort ( *((short *)buf_p) );
	buf_p+=2;
	targa_header.pixel_size = *buf_p++;
	targa_header.attributes = *buf_p++;

	if (targa_header.image_type!=2 
		&& targa_header.image_type!=10) 
		ri.Sys_Error (ERR_DROP, "LoadTGA: Only type 2 and 10 targa RGB images supported\n");

	if (targa_header.colormap_type !=0 
		|| (targa_header.pixel_size!=32 && targa_header.pixel_size!=24))
		ri.Sys_Error (ERR_DROP, "LoadTGA: Only 32 or 24 bit images supported (no colormaps)\n");

	columns = targa_header.width;
	rows = targa_header.height;
	numPixels = columns * rows;

	if (width)
		*width = columns;
	if (height)
		*height = rows;

	if (targa_header.id_length != 0)
		buf_p += targa_header.id_length;  // skip TARGA image comment

	// KP-PORT: retail's size check, see LoadTGA_Corrupt
	if (columns <= 0 || rows <= 0 || buf_p > buf_end
		|| (targa_header.image_type == 2 && (buf_end - buf_p) < numPixels * (targa_header.pixel_size >> 3)))
	{
		LoadTGA_Corrupt (name, buffer, pic);
		return;
	}

	targa_rgba = malloc (numPixels*4);
	*pic = targa_rgba;
	
	if (targa_header.image_type==2) {  // Uncompressed, RGB images
		for(row=rows-1; row>=0; row--) {
			pixbuf = targa_rgba + row*columns*4;
			for(column=0; column<columns; column++) {
				unsigned char red,green,blue,alphabyte;
				switch (targa_header.pixel_size) {
					case 24:
							
							blue = *buf_p++;
							green = *buf_p++;
							red = *buf_p++;
							*pixbuf++ = red;
							*pixbuf++ = green;
							*pixbuf++ = blue;
							*pixbuf++ = 255;
							break;
					case 32:
							blue = *buf_p++;
							green = *buf_p++;
							red = *buf_p++;
							alphabyte = *buf_p++;
							*pixbuf++ = red;
							*pixbuf++ = green;
							*pixbuf++ = blue;
							*pixbuf++ = alphabyte;
							break;
				}
			}
		}
	}
	else if (targa_header.image_type==10) {   // Runlength encoded RGB images
		unsigned char red,green,blue,alphabyte,packetHeader,packetSize,j;
		for(row=rows-1; row>=0; row--) {
			pixbuf = targa_rgba + row*columns*4;
			for(column=0; column<columns; ) {
				// KP-PORT: retail doesn't bound RLE data either; stop at
				// the end of the buffer instead of reading past it
				if (buf_end - buf_p < 1 + (targa_header.pixel_size >> 3))
				{
					LoadTGA_Corrupt (name, buffer, pic);
					return;
				}
				packetHeader= *buf_p++;
				packetSize = 1 + (packetHeader & 0x7f);
				if (packetHeader & 0x80) {        // run-length packet
					switch (targa_header.pixel_size) {
						case 24:
								blue = *buf_p++;
								green = *buf_p++;
								red = *buf_p++;
								alphabyte = 255;
								break;
						default:	// 32 (pixel_size is checked to be 24 or 32 above)
								blue = *buf_p++;
								green = *buf_p++;
								red = *buf_p++;
								alphabyte = *buf_p++;
								break;
					}
	
					for(j=0;j<packetSize;j++) {
						*pixbuf++=red;
						*pixbuf++=green;
						*pixbuf++=blue;
						*pixbuf++=alphabyte;
						column++;
						if (column==columns) { // run spans across rows
							column=0;
							if (row>0)
								row--;
							else
								goto breakOut;
							pixbuf = targa_rgba + row*columns*4;
						}
					}
				}
				else {                            // non run-length packet
					if (buf_end - buf_p < packetSize * (targa_header.pixel_size >> 3))
					{
						LoadTGA_Corrupt (name, buffer, pic);
						return;
					}
					for(j=0;j<packetSize;j++) {
						switch (targa_header.pixel_size) {
							case 24:
									blue = *buf_p++;
									green = *buf_p++;
									red = *buf_p++;
									*pixbuf++ = red;
									*pixbuf++ = green;
									*pixbuf++ = blue;
									*pixbuf++ = 255;
									break;
							case 32:
									blue = *buf_p++;
									green = *buf_p++;
									red = *buf_p++;
									alphabyte = *buf_p++;
									*pixbuf++ = red;
									*pixbuf++ = green;
									*pixbuf++ = blue;
									*pixbuf++ = alphabyte;
									break;
						}
						column++;
						if (column==columns) { // pixel packet run spans across rows
							column=0;
							if (row>0)
								row--;
							else
								goto breakOut;
							pixbuf = targa_rgba + row*columns*4;
						}						
					}
				}
			}
			breakOut:;
		}
	}

	ri.FS_FreeFile (buffer);
}


/*
====================================================================

IMAGE FLOOD FILLING

====================================================================
*/


/*
=================
Mod_FloodFillSkin

Fill background pixels so mipmapping doesn't have haloes
=================
*/

typedef struct
{
	short		x, y;
} floodfill_t;

// must be a power of 2
#define FLOODFILL_FIFO_SIZE 0x1000
#define FLOODFILL_FIFO_MASK (FLOODFILL_FIFO_SIZE - 1)

#define FLOODFILL_STEP( off, dx, dy ) \
{ \
	if (pos[off] == fillcolor) \
	{ \
		pos[off] = 255; \
		fifo[inpt].x = x + (dx), fifo[inpt].y = y + (dy); \
		inpt = (inpt + 1) & FLOODFILL_FIFO_MASK; \
	} \
	else if (pos[off] != 255) fdc = pos[off]; \
}

void R_FloodFillSkin( byte *skin, int skinwidth, int skinheight )
{
	byte				fillcolor = *skin; // assume this is the pixel to fill
	floodfill_t			fifo[FLOODFILL_FIFO_SIZE];
	int					inpt = 0, outpt = 0;
	int					filledcolor = -1;
	int					i;

	if (filledcolor == -1)
	{
		filledcolor = 0;
		// attempt to find opaque black
		for (i = 0; i < 256; ++i)
			if (d_8to24table[i] == (255 << 0)) // alpha 1.0
			{
				filledcolor = i;
				break;
			}
	}

	// can't fill to filled color or to transparent color (used as visited marker)
	if ((fillcolor == filledcolor) || (fillcolor == 255))
	{
		//printf( "not filling skin from %d to %d\n", fillcolor, filledcolor );
		return;
	}

	fifo[inpt].x = 0, fifo[inpt].y = 0;
	inpt = (inpt + 1) & FLOODFILL_FIFO_MASK;

	while (outpt != inpt)
	{
		int			x = fifo[outpt].x, y = fifo[outpt].y;
		int			fdc = filledcolor;
		byte		*pos = &skin[x + skinwidth * y];

		outpt = (outpt + 1) & FLOODFILL_FIFO_MASK;

		if (x > 0)				FLOODFILL_STEP( -1, -1, 0 );
		if (x < skinwidth - 1)	FLOODFILL_STEP( 1, 1, 0 );
		if (y > 0)				FLOODFILL_STEP( -skinwidth, 0, -1 );
		if (y < skinheight - 1)	FLOODFILL_STEP( skinwidth, 0, 1 );
		skin[x + skinwidth * y] = fdc;
	}
}

//=======================================================


/*
================
GL_ResampleTexture
================
*/
void GL_ResampleTexture (unsigned *in, int inwidth, int inheight, unsigned *out,  int outwidth, int outheight)
{
	int		i, j;
	unsigned	*inrow, *inrow2;
	unsigned	frac, fracstep;
	static unsigned	p1[4096], p2[4096];	// PATCH: 1024 -> 4096 (any image size)
	byte		*pix1, *pix2, *pix3, *pix4;	// (GL_Upload32 keeps outwidth <= 4096)

	fracstep = inwidth*0x10000/outwidth;

	frac = fracstep>>2;
	for (i=0 ; i<outwidth ; i++)
	{
		p1[i] = 4*(frac>>16);
		frac += fracstep;
	}
	frac = 3*(fracstep>>2);
	for (i=0 ; i<outwidth ; i++)
	{
		p2[i] = 4*(frac>>16);
		frac += fracstep;
	}

	for (i=0 ; i<outheight ; i++, out += outwidth)
	{
		inrow = in + inwidth*(int)((i+0.25)*inheight/outheight);
		inrow2 = in + inwidth*(int)((i+0.75)*inheight/outheight);
		frac = fracstep >> 1;
		for (j=0 ; j<outwidth ; j++)
		{
			pix1 = (byte *)inrow + p1[j];
			pix2 = (byte *)inrow + p2[j];
			pix3 = (byte *)inrow2 + p1[j];
			pix4 = (byte *)inrow2 + p2[j];
			((byte *)(out+j))[0] = (pix1[0] + pix2[0] + pix3[0] + pix4[0])>>2;
			((byte *)(out+j))[1] = (pix1[1] + pix2[1] + pix3[1] + pix4[1])>>2;
			((byte *)(out+j))[2] = (pix1[2] + pix2[2] + pix3[2] + pix4[2])>>2;
			((byte *)(out+j))[3] = (pix1[3] + pix2[3] + pix3[3] + pix4[3])>>2;
		}
	}
}

/*
================
GL_LightScaleTexture

Scale up the pixel values in a texture to increase the
lighting range
================
*/
void GL_LightScaleTexture (unsigned *in, int inwidth, int inheight, qboolean only_gamma )
{
	if ( only_gamma )
	{
		int		i, c;
		byte	*p;

		p = (byte *)in;

		c = inwidth*inheight;
		for (i=0 ; i<c ; i++, p+=4)
		{
			p[0] = gammatable[p[0]];
			p[1] = gammatable[p[1]];
			p[2] = gammatable[p[2]];
		}
	}
	else
	{
		int		i, c;
		byte	*p;

		p = (byte *)in;

		c = inwidth*inheight;
		for (i=0 ; i<c ; i++, p+=4)
		{
			p[0] = gammatable[intensitytable[p[0]]];
			p[1] = gammatable[intensitytable[p[1]]];
			p[2] = gammatable[intensitytable[p[2]]];
		}
	}
}

/*
================
GL_MipMap

Operates in place, quartering the size of the texture
================
*/
void GL_MipMap (byte *in, int width, int height)
{
	int		i, j;
	byte	*out;

	width <<=2;
	height >>= 1;
	out = in;
	for (i=0 ; i<height ; i++, in+=width)
	{
		for (j=0 ; j<width ; j+=8, out+=4, in+=8)
		{
			out[0] = (in[0] + in[4] + in[width+0] + in[width+4])>>2;
			out[1] = (in[1] + in[5] + in[width+1] + in[width+5])>>2;
			out[2] = (in[2] + in[6] + in[width+2] + in[width+6])>>2;
			out[3] = (in[3] + in[7] + in[width+3] + in[width+7])>>2;
		}
	}
}

/*
===============
GL_Upload32

Returns has_alpha
===============
*/
void GL_BuildPalettedTexture( unsigned char *paletted_texture, unsigned char *scaled, int scaled_width, int scaled_height )
{
	int i;

	for ( i = 0; i < scaled_width * scaled_height; i++ )
	{
		unsigned int r, g, b, c;

		r = ( scaled[0] >> 3 ) & 31;
		g = ( scaled[1] >> 2 ) & 63;
		b = ( scaled[2] >> 3 ) & 31;

		c = r | ( g << 5 ) | ( b << 11 );

		paletted_texture[i] = gl_state.d_16to8table[c];

		scaled += 4;
	}
}

int		upload_width, upload_height;
qboolean uploaded_paletted;

// KP-PORT: set by GL_LoadPicInternal around one upload.
// Retail GL_FindImage clears dword_1002F0C8 for type 6 so GL_Upload32 applies
// gamma only (no intensity); type 7 goes to sub_100036C0, which ends with
// GL_TEXTURE_MIN_FILTER = GL_NEAREST so mip levels are never sampled.
static qboolean	upload_nointensity;
static qboolean	upload_nearest;
// PATCH (community patch v1.21p12, P:sub_11005E4F): the image type being
// uploaded, and the result of the standalone-image test (has_alpha 3)
static imagetype_t	upload_type;
static qboolean		upload_standalone;
static const char	*upload_name;		// PATCH: image being uploaded (P:0x1104D8E4)

byte	kp_skygammatable[256];		// PATCH (P:sub_11005CB8): skies, gamma exponent vid_gamma+0.4
void	(APIENTRY *qglGenerateMipmap)(GLenum target);	// PATCH: gl_generatemipmap

/*
** KP_ApplyAnisotropy -- PATCH: gl_anisotropy on the bound mipmapped texture
*/
void KP_ApplyAnisotropy (void)
{
	float	a = gl_anisotropy->value;

	if (gl_state.kp_maxaniso <= 1)
		return;
	if (a < 1)
		a = 1;
	if (a > gl_state.kp_maxaniso)
		a = gl_state.kp_maxaniso;
	qglTexParameterf (GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, a);
}

/*
** KP_UpdateAnisotropy -- PATCH (P:sub_1100B919 hook): a gl_anisotropy change
** applies to the loaded textures straight away
*/
void KP_UpdateAnisotropy (void)
{
	int		i;
	image_t	*glt;

	if (!gl_anisotropy->modified)
		return;
	gl_anisotropy->modified = false;
	for (i=0, glt=gltextures ; i<numgltextures ; i++, glt++)
	{
		if (!glt->texnum || glt->scrap || glt->type == it_pic || glt->type == it_sky)
			continue;
		GL_Bind (glt->texnum);
		KP_ApplyAnisotropy ();
	}
}

/*
** KP_IsCrosshairPic -- the current crosshair's picture, pics/ch<crosshair>.*
*/
static qboolean KP_IsCrosshairPic (const char *name)
{
	static cvar_t	*crosshair;

	if (Q_strncasecmp ((char *)name, "pics/ch", 7) || name[7] < '0' || name[7] > '9')
		return false;
	if (!crosshair)
		crosshair = ri.Cvar_Get ("crosshair", "0", CVAR_ARCHIVE);
	return atoi (name + 7) == (int)crosshair->value;
}

/*
** KP_TransBuffer -- growable conversion buffer for the 8-bit uploads (the
** port used 512x256 stack arrays; images may be any size now)
*/
static unsigned *KP_TransBuffer (int texels)
{
	static unsigned	*buf;
	static int		size;

	if (texels > size)
	{
		free (buf);
		buf = malloc (texels * 4);
		if (!buf)
		{
			size = 0;
			ri.Sys_Error (ERR_DROP, "GL_Upload8: out of memory");
		}
		size = texels;
	}
	return buf;
}

/*
** KP_PrepareAlphaTexels
**
** PATCH (community patch v1.21p12, shared upload handler P:sub_11005E4F):
** - small RGBA images (both sides < 256): every fully transparent texel takes
**   the colour (not the alpha) of its first non-transparent neighbour above,
**   below, left or right, so filtering does not pull dark fringes in;
** - alpha walls (type 7): the image is "standalone" (a sign or a cut-out,
**   has_alpha 3) unless more than (w+h)/16 border columns/rows are opaque
**   (alpha >= 0x20) at both ends. Standalone images are blended and sorted
**   with the other see-through surfaces and alpha-tested at 0.03; the rest
**   (fences, grills) stay in the opaque pass, alpha-tested at 0.6.
*/
static void KP_PrepareAlphaTexels (byte *data, int w, int h)
{
	int		x, y, budget;
	byte	*p, *q;

	if (w < 256 && h < 256)
	{
		for (y = 0; y < h; y++)
		{
			for (x = 0; x < w; x++)
			{
				p = data + (y*w + x)*4;
				if (p[3])
					continue;
				q = NULL;
				if (y > 0 && p[3 - w*4])
					q = p - w*4;
				else if (y < h-1 && p[3 + w*4])
					q = p + w*4;
				else if (x > 0 && p[3 - 4])
					q = p - 4;
				else if (x < w-1 && p[3 + 4])
					q = p + 4;
				if (q)
				{
					p[0] = q[0];
					p[1] = q[1];
					p[2] = q[2];
				}
			}
		}
	}

	upload_standalone = false;
	if (upload_type == it_alphawall)
	{
		budget = (w + h) >> 4;
		for (x = 0; x < w; x++)
			if (data[x*4+3] >= 0x20 && data[((h-1)*w + x)*4+3] >= 0x20)
				if (--budget < 0)
					return;
		for (y = 0; y < h; y++)
			if (data[(y*w)*4+3] >= 0x20 && data[(y*w + w-1)*4+3] >= 0x20)
				if (--budget < 0)
					return;
		upload_standalone = true;
	}
}

qboolean GL_Upload32 (unsigned *data, int width, int height,  qboolean mipmap)
{
	// PATCH (community patch v1.21p12, shared upload handler P:sub_11005E4F,
	// report B1): any image size (no 256 clamp; non-power-of-two when
	// GL_ARB_texture_non_power_of_two is there and gl_pow2 is 0 -- alpha walls
	// stay power of two), a plain clamp to min(gl_maxtexsize, GL_MAX_TEXTURE_SIZE),
	// GL-generated mipmaps (gl_generatemipmap), anisotropic filtering, a
	// separate gamma table for skies, console images left alone, crosshair
	// pics desaturated for crosshaircolor, pics clamped to the edge.
	static unsigned	*scaled;
	static int		scaled_size;
	int			samples;
	int			scaled_width, scaled_height;
	int			i, c, max, lim;
	byte		*scan;
	int comp;

	uploaded_paletted = false;

	// scan the texture for any non-255 alpha
	c = width*height;
	scan = ((byte *)data) + 3;
	samples = gl_solid_format;
	for (i=0 ; i<c ; i++, scan += 4)
	{
		if ( *scan != 255 )
		{
			samples = gl_alpha_format;
			break;
		}
	}

	upload_standalone = false;
	if (samples == gl_alpha_format)
		KP_PrepareAlphaTexels ((byte *)data, width, height);	// PATCH

	// KP-PORT: retail GL_Upload32 0x10003B60 (kept by the patch) -- with
	// gl_test_specular on, an opaque world texture loaded by Mod_LoadTexinfo
	// (not sky/warp/fence, kp_upload_specalpha) gets a specular mask in its
	// alpha channel: min(255, max(r,g,b)^2 / 16), truncated
	if ( gl_test_specular->value && kp_upload_specalpha && samples == gl_solid_format )
	{
		scan = (byte *)data;
		for (i=0 ; i<c ; i++, scan += 4)
		{
			int		m = scan[0];
			float	a;

			if ( scan[1] > m )
				m = scan[1];
			if ( scan[2] > m )
				m = scan[2];
			a = m * 0.0625f * m;
			if ( a > 255.0f )
				a = 255.0f;
			scan[3] = (byte)(int)a;
		}
		samples = gl_alpha_format;
	}

	if (gl_state.kp_npot && upload_type != it_alphawall)
	{
		scaled_width = width;
		scaled_height = height;
	}
	else
	{
		for (scaled_width = 1 ; scaled_width < width ; scaled_width<<=1)
			;
		if (gl_round_down->value && scaled_width > width && mipmap)
			scaled_width >>= 1;
		for (scaled_height = 1 ; scaled_height < height ; scaled_height<<=1)
			;
		if (gl_round_down->value && scaled_height > height && mipmap)
			scaled_height >>= 1;
	}

	// let people sample down the world textures for speed
	if (mipmap)
	{
		scaled_width >>= (int)gl_picmip->value;
		scaled_height >>= (int)gl_picmip->value;
	}

	if (scaled_width < 1)
		scaled_width = 1;
	if (scaled_height < 1)
		scaled_height = 1;

	// PATCH: plain clamp, no aspect preservation
	lim = (int)gl_maxtexsize->value;
	if (lim < 256)
	{
		ri.Cvar_Set ("gl_maxtexsize", "256");
		lim = 256;
	}
	max = gl_state.kp_maxtexsize;
	if (max <= 0 || max > lim)
		max = lim;
	if (scaled_width > max)
		scaled_width = max < 4096 ? max : 4096;
	if (scaled_height > max)
		scaled_height = max;

	upload_width = scaled_width;
	upload_height = scaled_height;

	if (samples == gl_solid_format)
	    comp = gl_tex_solid_format;
	else if (samples == gl_alpha_format)
	    comp = gl_tex_alpha_format;
	else {
	    ri.Con_Printf (PRINT_ALL,
			   "Unknown number of texture components %i\n",
			   samples);
	    comp = samples;
	}

	if (scaled_width * scaled_height > scaled_size)
	{
		free (scaled);
		scaled_size = scaled_width * scaled_height;
		scaled = malloc (scaled_size * 4);
		if (!scaled)
		{
			scaled_size = 0;
			ri.Sys_Error (ERR_DROP, "GL_Upload32: out of memory");
		}
	}

	if (scaled_width == width && scaled_height == height)
		memcpy (scaled, data, width*height*4);
	else
		GL_ResampleTexture (data, width, height, scaled, scaled_width, scaled_height);

	if (upload_type == it_pic && upload_name
		&& (!Q_stricmp (upload_name, "pics/conchars_high_11x11.tga") || !Q_stricmp (upload_name, "pics/conchars.tga")
		|| !Q_stricmp (upload_name, "pics/conchars3.tga") || !Q_stricmp (upload_name, "pics/conback.tga")))
		;	// PATCH: console images keep their colours (con_brightness)
	else if (upload_type == it_sky)
	{
		byte	*p = (byte *)scaled;

		for (i=0 ; i<scaled_width*scaled_height ; i++, p+=4)
		{
			p[0] = kp_skygammatable[p[0]];
			p[1] = kp_skygammatable[p[1]];
			p[2] = kp_skygammatable[p[2]];
		}
	}
	else
		GL_LightScaleTexture (scaled, scaled_width, scaled_height, !mipmap || upload_nointensity );

	// PATCH: the crosshair is uploaded grey so crosshaircolor can tint it
	if (upload_type == it_pic && upload_name && KP_IsCrosshairPic (upload_name))
	{
		cvar_t	*cc = ri.Cvar_Get ("crosshaircolor", "", CVAR_ARCHIVE);

		if (cc->string[0])
		{
			byte	*p = (byte *)scaled;

			for (i=0 ; i<scaled_width*scaled_height ; i++, p+=4)
			{
				byte m = p[0] > p[1] ? p[0] : p[1];
				if (p[2] > m)
					m = p[2];
				p[0] = p[1] = p[2] = m;
			}
		}
	}

	qglTexImage2D( GL_TEXTURE_2D, 0, comp, scaled_width, scaled_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, scaled );

	if (mipmap)
	{
		if (qglGenerateMipmap && gl_generatemipmap->value)
		{
			qglEnable (GL_TEXTURE_2D);
			qglGenerateMipmap (GL_TEXTURE_2D);
		}
		else
		{
			int		miplevel;

			miplevel = 0;
			while (scaled_width > 1 || scaled_height > 1)
			{
				GL_MipMap ((byte *)scaled, scaled_width, scaled_height);
				scaled_width >>= 1;
				scaled_height >>= 1;
				if (scaled_width < 1)
					scaled_width = 1;
				if (scaled_height < 1)
					scaled_height = 1;
				miplevel++;
				qglTexImage2D (GL_TEXTURE_2D, miplevel, comp, scaled_width, scaled_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, scaled);
			}
		}
		KP_ApplyAnisotropy ();
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_min);
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);
	}
	else
	{
		// PATCH: crosshairs are sampled GL_NEAREST, other pics GL_LINEAR
		int	f = (upload_type == it_pic && upload_name && !Q_strncasecmp (upload_name, "pics/ch", 7))
			? GL_NEAREST : GL_LINEAR;

		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f);
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f);
	}

	// PATCH: pics are clamped to the edge (no wrap-around bleeding); the
	// port leaves the tiled backtile alone (Draw_TileClear repeats it)
	if (upload_type == it_pic && !(upload_name && strstr (upload_name, "backtile")))
	{
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	}

	return (samples == gl_alpha_format);
}

/*
===============
GL_Upload8

Returns has_alpha
===============
*/
/*
static qboolean IsPowerOf2( int value )
{
	int i = 1;


	while ( 1 )
	{
		if ( value == i )
			return true;
		if ( i > value )
			return false;
		i <<= 1;
	}
}
*/

qboolean GL_Upload8 (byte *data, int width, int height,  qboolean mipmap, qboolean is_sky )
{
	unsigned	*trans;
	int			i, s;
	int			p;

	s = width*height;
	trans = KP_TransBuffer (s);

	if ( qglColorTableEXT && 
		 gl_ext_palettedtexture->value && 
		 is_sky )
	{
		qglTexImage2D( GL_TEXTURE_2D,
					  0,
					  GL_COLOR_INDEX8_EXT,
					  width,
					  height,
					  0,
					  GL_COLOR_INDEX,
					  GL_UNSIGNED_BYTE,
					  data );

		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_max);
		qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);
		return false;	// KP-PORT: returned garbage; the paletted sky has no alpha
	}
	else
	{
		for (i=0 ; i<s ; i++)
		{
			p = data[i];
			trans[i] = d_8to24table[p];

			if (p == 255)
			{	// transparent, so scan around for another color
				// to avoid alpha fringes
				// FIXME: do a full flood fill so mips work...
				if (i > width && data[i-width] != 255)
					p = data[i-width];
				else if (i < s-width && data[i+width] != 255)
					p = data[i+width];
				else if (i > 0 && data[i-1] != 255)
					p = data[i-1];
				else if (i < s-1 && data[i+1] != 255)
					p = data[i+1];
				else
					p = 0;
				// copy rgb components
				((byte *)&trans[i])[0] = ((byte *)&d_8to24table[p])[0];
				((byte *)&trans[i])[1] = ((byte *)&d_8to24table[p])[1];
				((byte *)&trans[i])[2] = ((byte *)&d_8to24table[p])[2];
			}
		}

		return GL_Upload32 (trans, width, height, mipmap);
	}
}


/*
================
GL_Upload8WithPalette — Kingpin: PCX textures are converted through their
OWN embedded palette, not the global d_8to24table
(retail sub_100042F0, called by GL_LoadPicWithPalette @ 0x10004750)
================
*/
qboolean GL_Upload8WithPalette (byte *data, int width, int height, qboolean mipmap, byte *palette)
{
	unsigned	filepal[256];
	unsigned	*trans;
	int			i, s;
	int			p;

	s = width*height;
	trans = KP_TransBuffer (s);

	// build the conversion table from the file's own palette
	for (i = 0; i < 256; i++)
	{
		int r = palette[i*3+0];
		int g = palette[i*3+1];
		int b = palette[i*3+2];

		filepal[i] = LittleLong ((255<<24) + (r<<0) + (g<<8) + (b<<16));
	}
	filepal[255] &= LittleLong (0xffffff);	// 255 is transparent

	for (i = 0; i < s; i++)
	{
		p = data[i];
		trans[i] = filepal[p];

		if (p == 255)
		{	// transparent, so scan around for another color
			// to avoid alpha fringes
			if (i > width && data[i-width] != 255)
				p = data[i-width];
			else if (i < s-width && data[i+width] != 255)
				p = data[i+width];
			else if (i > 0 && data[i-1] != 255)
				p = data[i-1];
			else if (i < s-1 && data[i+1] != 255)
				p = data[i+1];
			else
				p = 0;
			// copy rgb components
			((byte *)&trans[i])[0] = ((byte *)&filepal[p])[0];
			((byte *)&trans[i])[1] = ((byte *)&filepal[p])[1];
			((byte *)&trans[i])[2] = ((byte *)&filepal[p])[2];
		}
	}

	return GL_Upload32 (trans, width, height, mipmap);
}


/*
================
GL_LoadPic

This is also used as an entry point for the generated r_notexture
================
*/
static image_t *GL_LoadPicInternal (char *name, byte *pic, int width, int height, imagetype_t type, int bits, byte *filepalette)
{
	image_t		*image;
	int			i;

	// find a free image_t
	for (i=0, image=gltextures ; i<numgltextures ; i++,image++)
	{
		if (!image->texnum)
			break;
	}
	if (i == numgltextures)
	{
		if (numgltextures == MAX_GLTEXTURES)
			ri.Sys_Error (ERR_DROP, "MAX_GLTEXTURES");
		numgltextures++;
	}
	image = &gltextures[i];

	if (strlen(name) >= sizeof(image->name))
		ri.Sys_Error (ERR_DROP, "Draw_LoadPic: \"%s\" is too long", name);
	Q_strlcpy (image->name, name, sizeof(image->name));
	image->registration_sequence = registration_sequence;

	image->width = width;
	image->height = height;
	image->type = type;

	if (type == it_skin && bits == 8 && !filepalette)
		R_FloodFillSkin(pic, width, height);

	// load little pics into the scrap
	// KP-PORT (dark box around the scaled
	// crosshair): not pics with their own palette (every .pcx) -- retail
	// GL_FindImage 0x100048D0 loads .pcx through GL_LoadPicWithPalette
	// 0x10004750, which always gives the pic its own texture (texcoords
	// 0..1). In the scrap the 8x8 crosshairs were filtered together with
	// the scrap's unused opaque texels (a dark frame once scaled) and
	// missed the crosshair's GL_NEAREST / crosshaircolor upload.
	if (image->type == it_pic && bits == 8 && !filepalette
		&& image->width < 64 && image->height < 64)
	{
		int		x, y;
		int		i, j, k;
		int		texnum;

		texnum = Scrap_AllocBlock (image->width, image->height, &x, &y);
		if (texnum == -1)
			goto nonscrap;
		scrap_dirty = true;

		// copy the texels into the scrap block
		k = 0;
		for (i=0 ; i<image->height ; i++)
			for (j=0 ; j<image->width ; j++, k++)
				scrap_texels[texnum][(y+i)*BLOCK_WIDTH + x + j] = pic[k];
		image->texnum = TEXNUM_SCRAPS + texnum;
		image->scrap = true;
		image->has_alpha = true;
		image->sl = (x+0.01)/(float)BLOCK_WIDTH;
		image->sh = (x+image->width-0.01)/(float)BLOCK_WIDTH;
		image->tl = (y+0.01)/(float)BLOCK_WIDTH;
		image->th = (y+image->height-0.01)/(float)BLOCK_WIDTH;
	}
	else
	{
nonscrap:
		image->scrap = false;
		image->texnum = TEXNUM_IMAGES + (image - gltextures);
		GL_Bind(image->texnum);
		upload_nointensity = (image->type == it_mdxskin);
		// PATCH (community patch v1.21p12, 0x10003873): alpha walls go
		// through the common uploader and get normal mipmap filtering
		// (retail forced a GL_NEAREST minification filter)
		upload_nearest = false;
		upload_type = image->type;
		upload_name = image->name;
		upload_standalone = false;
		if (bits == 8)
		{
			qboolean	mipmap = (image->type != it_pic && image->type != it_sky);

			// Kingpin: PCX files convert through their own embedded palette
			if (filepalette)
				image->has_alpha = GL_Upload8WithPalette (pic, width, height, mipmap, filepalette);
			else
				image->has_alpha = GL_Upload8 (pic, width, height, mipmap, image->type == it_sky );
		}
		else
			image->has_alpha = GL_Upload32 ((unsigned *)pic, width, height, (image->type != it_pic && image->type != it_sky) );
		upload_nointensity = false;
		upload_nearest = false;
		if (image->has_alpha && upload_standalone)
			image->has_alpha = 3;		// PATCH: standalone alpha-wall image
		upload_type = it_skin;
		upload_name = NULL;
		upload_standalone = false;
		image->upload_width = upload_width;		// after power of 2 and scales
		image->upload_height = upload_height;
		image->paletted = uploaded_paletted;
		image->sl = 0;
		image->sh = 1;
		image->tl = 0;
		image->th = 1;
	}

	return image;
}

image_t *GL_LoadPic (char *name, byte *pic, int width, int height, imagetype_t type, int bits)
{
	return GL_LoadPicInternal (name, pic, width, height, type, bits, NULL);
}

// Kingpin: PCX textures convert through their own embedded palette
// (retail GL_LoadPicWithPalette @ 0x10004750)
image_t *GL_LoadPicWithPalette (char *name, byte *pic, int width, int height, imagetype_t type, int bits, byte *filepalette)
{
	return GL_LoadPicInternal (name, pic, width, height, type, bits, filepalette);
}


/*
================
GL_LoadWal

KP-PORT: Q2's .wal loader, not built. Retail Kingpin's GL_FindImage
(0x100048D0) loads only .pcx and .tga and returns NULL for anything else;
the ref has no miptex code at all.
================
*/
#if 0
image_t *GL_LoadWal (char *name)
{
	miptex_t	*mt;
	int			width, height, ofs;
	image_t		*image;

	ri.FS_LoadFile (name, (void **)&mt);
	if (!mt)
	{
		// Kingpin: retail ships .tga textures while the BSPs reference .wal
		char	tganame[MAX_QPATH];

		Q_strlcpy (tganame, name, sizeof(tganame));
		if (strlen(tganame) > 4)
		{
			tganame[strlen(tganame)-4] = 0;
			Q_strlcat (tganame, ".tga", sizeof(tganame));
			// go through GL_FindImage so the tga registers once and
			// deduplicates (direct GL_LoadPic ballooned the image table
			// past MAX_GLTEXTURES on campaign maps)
			image = GL_FindImage (tganame, it_wall);
			if (image)
				return image;
		}

		ri.Con_Printf (PRINT_ALL, "GL_FindImage: can't load %s\n", name);
		return r_notexture;
	}

	width = LittleLong (mt->width);
	height = LittleLong (mt->height);
	ofs = LittleLong (mt->offsets[0]);

	image = GL_LoadPic (name, (byte *)mt + ofs, width, height, it_wall, 8);

	ri.FS_FreeFile ((void *)mt);

	return image;
}
#endif

/*
===============
GL_FindImage

Finds or loads the given image
===============
*/
/*
===============
KP_LoadHiresImage

PATCH (community patch v1.21p12, hi-res file resolver P:sub_11006A5C and the
uploader's logical-size step): with r_hires, "hires/<name>" replaces an image
-- a TGA of the same name (TGA originals only), else "hires/<name>.png". The
image keeps the original's width and height, so texture coordinates and the
HUD layout do not change. The patch also requires the replacement to come
from the same or a higher-priority search path than the original; the port
takes any.
===============
*/
static image_t *KP_LoadHiresImage (char *name, int len, imagetype_t type)
{
	char	hname[MAX_QPATH + 8];
	byte	*pic = NULL, *buf = NULL;
	int		w = 0, h = 0, ow, oh, flen;
	image_t	*image;

	if (!r_hires || !r_hires->value || !Q_stricmp (name, "pics/colormap.pcx"))
		return NULL;
	if (len < 5 || len + 7 > (int)sizeof(hname))
		return NULL;
	Com_sprintf (hname, sizeof(hname), "hires/%s", name);

	if (!strcmp (name+len-4, ".tga") && ri.FS_LoadFile (hname, NULL) != -1)
		LoadTGA (hname, &pic, &w, &h);
	if (!pic)
	{
		Q_strlcpy (hname + strlen(hname) - 3, "png", 4);	// over "tga"
		flen = ri.FS_LoadFile (hname, (void **)&buf);
		if (buf)
		{
			int		comp;

			pic = stbi_load_from_memory (buf, flen, &w, &h, &comp, 4);
			ri.FS_FreeFile (buf);
			if (!pic)
				ri.Con_Printf (PRINT_ALL, "Bad PNG file: %s\n", hname);
		}
	}
	if (!pic)
		return NULL;

	// the logical size is the original's
	ow = w;
	oh = h;
	flen = ri.FS_LoadFile (name, (void **)&buf);
	if (buf && flen >= 18)
	{
		if (!strcmp (name+len-4, ".pcx"))
		{
			ow = (buf[8] | (buf[9] << 8)) - (buf[4] | (buf[5] << 8)) + 1;
			oh = (buf[10] | (buf[11] << 8)) - (buf[6] | (buf[7] << 8)) + 1;
		}
		else
		{
			ow = buf[12] | (buf[13] << 8);
			oh = buf[14] | (buf[15] << 8);
		}
		if (w < ow || h < oh)
			ri.Con_Printf (PRINT_ALL, "hires file smaller than original: %s\n", hname);
	}
	else
		ri.Con_Printf (PRINT_DEVELOPER, "hires file missing original: %s\n", hname);
	if (buf)
		ri.FS_FreeFile (buf);

	image = GL_LoadPic (name, pic, w, h, type, 32);
	free (pic);		// stbi_image_free and LoadTGA both use malloc
	if (image)
	{
		image->width = ow;
		image->height = oh;
		image->kp_hires = 1;
	}
	return image;
}

image_t	*GL_FindImage (char *name, imagetype_t type)
{
	image_t	*image;
	int		i, len;
	byte	*pic, *palette;
	int		width, height;

	if (!name)
		return NULL;	//	ri.Sys_Error (ERR_DROP, "GL_FindImage: NULL name");
	len = strlen(name);
	if (len<5)
		return NULL;	//	ri.Sys_Error (ERR_DROP, "GL_FindImage: bad name: %s", name);

	// look for it
	for (i=0, image=gltextures ; i<numgltextures ; i++,image++)
	{
		if (!strcmp(name, image->name))
		{
			image->registration_sequence = registration_sequence;
			return image;
		}
	}

	// KP-PORT: retail GL_FindImage (0x100048D0) lower-cases the name
	// (sub_10017840) before the extension test and the load, so mixed-case names
	// work -- e.g. rat.mdx's embedded "models/actors/rat/skin_rat.TGA", which the
	// port's case-sensitive ".tga" test rejected, leaving the rats untextured.
	// Retail rewrites the caller's buffer; the port lower-cases a copy (callers
	// may pass literals) and checks the table again under the lower-case name.
	{
		static char	lname[MAX_QPATH];
		int			k;

		if (len >= MAX_QPATH)
			return NULL;
		for (k = 0; k <= len; k++)
			lname[k] = (name[k] >= 'A' && name[k] <= 'Z') ? name[k] + 32 : name[k];
		if (strcmp (lname, name))
		{
			for (i=0, image=gltextures ; i<numgltextures ; i++,image++)
			{
				if (!strcmp(lname, image->name))
				{
					image->registration_sequence = registration_sequence;
					return image;
				}
			}
			name = lname;
		}
	}

	// PATCH (community patch v1.21p12, P:sub_11006A5C): hi-res replacement
	image = KP_LoadHiresImage (name, len, type);
	if (image)
		return image;

	//
	// load the pic from disk
	//
	pic = NULL;
	palette = NULL;
	if (!strcmp(name+len-4, ".pcx"))
	{
		LoadPCX (name, &pic, &palette, &width, &height);
		if (!pic)
			return NULL; // ri.Sys_Error (ERR_DROP, "GL_FindImage: can't load %s", name);
		// Kingpin: PCX textures use their own embedded palette (retail 0x100048D0)
		image = GL_LoadPicWithPalette (name, pic, width, height, type, 8, palette);
	}
	else if (!strcmp(name+len-4, ".tga"))
	{
		LoadTGA (name, &pic, &width, &height);
		if (!pic)
			return NULL; // ri.Sys_Error (ERR_DROP, "GL_FindImage: can't load %s", name);
		image = GL_LoadPic (name, pic, width, height, type, 32);
	}
	else
		return NULL;	//	ri.Sys_Error (ERR_DROP, "GL_FindImage: bad extension on: %s", name);


	if (pic)
		free(pic);
	if (palette)
		free(palette);

	return image;
}



/*
===============
R_RegisterSkin
===============
*/
struct image_s *R_RegisterSkin (char *name)
{
	return GL_FindImage (name, it_mdxskin);	// KP-PORT: retail 0x10004AE0 uses type 6
}


/*
================
GL_FreeUnusedImages

Any image that was not touched on this registration sequence
will be freed.
================
*/
void GL_FreeUnusedImages (void)
{
	int		i;
	image_t	*image;

	// never free r_notexture or particle texture
	r_notexture->registration_sequence = registration_sequence;
	r_particletexture->registration_sequence = registration_sequence;

	for (i=0, image=gltextures ; i<numgltextures ; i++, image++)
	{
		if (image->registration_sequence == registration_sequence)
			continue;		// used this sequence
		if (!image->registration_sequence)
			continue;		// free image_t slot
		if (image->type == it_pic)
			continue;		// don't free pics
		// free it
		qglDeleteTextures (1, &image->texnum);
		memset (image, 0, sizeof(*image));
	}
}


/*
===============
Draw_GetPalette
===============
*/
int Draw_GetPalette (void)
{
	int		i;
	int		r, g, b;
	unsigned	v;
	byte	*pic, *pal;
	int		width, height;

	// get the palette

	LoadPCX ("pics/colormap.pcx", &pic, &pal, &width, &height);
	if (!pal)
		ri.Sys_Error (ERR_FATAL, "Couldn't load pics/colormap.pcx");

	for (i=0 ; i<256 ; i++)
	{
		r = pal[i*3+0];
		g = pal[i*3+1];
		b = pal[i*3+2];
		
		v = (255<<24) + (r<<0) + (g<<8) + (b<<16);
		d_8to24table[i] = LittleLong(v);
	}

	d_8to24table[255] &= LittleLong(0xffffff);	// 255 is transparent

	free (pic);
	free (pal);

	return 0;
}


/*
===============
GL_InitImages
===============
*/
void	GL_InitImages (void)
{
	int		i, j;
	float	g = vid_gamma->value;

	registration_sequence = 1;

	// init intensity conversions
	intensity = ri.Cvar_Get ("intensity", "2", 0);

	if ( intensity->value <= 1 )
		ri.Cvar_Set( "intensity", "1" );
	// PATCH (community patch v1.21p12, P:sub_11005CB8): intensity at most 2,
	// vid_gamma at least 0.5
	if ( intensity->value > 2 )
		ri.Cvar_Set( "intensity", "2" );
	if ( vid_gamma->value < 0.5f )
	{
		ri.Cvar_Set( "vid_gamma", "0.5" );
		g = vid_gamma->value;
	}

	gl_state.inverse_intensity = 1 / intensity->value;

	Draw_GetPalette ();

	if ( qglColorTableEXT )
	{
		ri.FS_LoadFile( "pics/16to8.dat", &gl_state.d_16to8table );
		if ( !gl_state.d_16to8table )
			ri.Sys_Error( ERR_FATAL, "Couldn't load pics/16to8.pcx");
	}

	// KP-PORT: retail 0x10004C10 tests the driver name, not the renderer bits
	if ( !Q_stricmp( gl_driver->string, "3dfxgl" ) )
	{
		g = 1.0F;
	}

	for ( i = 0; i < 256; i++ )
	{
		if ( g == 1 )
		{
			gammatable[i] = i;
		}
		else
		{
			float inf;

			inf = 255 * pow ( (i+0.5)/255.5 , g ) + 0.5;
			if (inf < 0)
				inf = 0;
			if (inf > 255)
				inf = 255;
			gammatable[i] = inf;
		}
	}

	for (i=0 ; i<256 ; i++)
	{
		j = i*intensity->value;
		if (j > 255)
			j = 255;
		intensitytable[i] = j;
	}

	// PATCH (P:sub_11005CB8, byte_1106BB20): skies are uploaded through their
	// own gamma table, exponent vid_gamma + 0.4 -- darker, higher-contrast
	// skies than the retail gamma table
	for ( i = 0; i < 256; i++ )
	{
		float	e = vid_gamma->value + 0.4f;
		float	inf;

		if ( e == 1 )
			inf = i;
		else
			inf = 255 * pow ( (i+0.5)/255.5 , e ) + 0.5;
		if (inf < 0)
			inf = 0;
		if (inf > 255)
			inf = 255;
		kp_skygammatable[i] = inf;
	}
}

/*
===============
GL_ShutdownImages
===============
*/
void	GL_ShutdownImages (void)
{
	int		i;
	image_t	*image;

	for (i=0, image=gltextures ; i<numgltextures ; i++, image++)
	{
		if (!image->registration_sequence)
			continue;		// free image_t slot
		// free it
		qglDeleteTextures (1, &image->texnum);
		memset (image, 0, sizeof(*image));
	}
}

