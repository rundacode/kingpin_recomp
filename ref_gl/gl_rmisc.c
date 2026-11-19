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
// r_misc.c

#include "gl_local.h"

/*
==================
R_InitParticleTexture
==================
*/
byte	dottexture[8][8] =
{
	{0,0,0,0,0,0,0,0},
	{0,0,1,1,0,0,0,0},
	{0,1,1,1,1,0,0,0},
	{0,1,1,1,1,0,0,0},
	{0,0,1,1,0,0,0,0},
	{0,0,0,0,0,0,0,0},
	{0,0,0,0,0,0,0,0},
	{0,0,0,0,0,0,0,0},
};

void R_InitParticleTexture (void)
{
	int		x,y;
	byte	data[8][8][4];

	//
	// particle texture
	//
	for (x=0 ; x<8 ; x++)
	{
		for (y=0 ; y<8 ; y++)
		{
			data[y][x][0] = 255;
			data[y][x][1] = 255;
			data[y][x][2] = 255;
			data[y][x][3] = dottexture[x][y]*255;
		}
	}
	r_particletexture = GL_LoadPic ("***particle***", (byte *)data, 8, 8, it_sprite, 32);

	//
	// also use this for bad textures, but without alpha
	//
	for (x=0 ; x<8 ; x++)
	{
		for (y=0 ; y<8 ; y++)
		{
			data[y][x][0] = dottexture[x&3][y&3]*255;
			data[y][x][1] = 0; // dottexture[x&3][y&3]*255;
			data[y][x][2] = 0; //dottexture[x&3][y&3]*255;
			data[y][x][3] = 255;
		}
	}
	r_notexture = GL_LoadPic ("***r_notexture***", (byte *)data, 8, 8, it_wall, 32);
}


/* 
============================================================================== 
 
						SCREEN SHOTS 
 
============================================================================== 
*/ 

typedef struct _TargaHeader {
	unsigned char 	id_length, colormap_type, image_type;
	unsigned short	colormap_index, colormap_length;
	unsigned char	colormap_size;
	unsigned short	x_origin, y_origin, width, height;
	unsigned char	pixel_size, attributes;
} TargaHeader;


// PATCH (community patch v1.21p12): JPEG screenshots (stb_image_write, public
// domain, the copy shipped with Yamagi Quake II)
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"

/*
** KP_CreatePath -- PATCH (P:sub_1100557C): every missing directory level
** (retail made only the last one, and crashed before the game directory existed)
*/
static void KP_CreatePath (char *path)
{
	char	*s;

	for (s = path + 1; *s; s++)
	{
		if (*s == '/' || *s == '\\')
		{
			char	ch = *s;

			*s = 0;
			Sys_Mkdir (path);
			*s = ch;
		}
	}
	Sys_Mkdir (path);
}

static void KP_WriteFunc (void *context, void *data, int size)
{
	fwrite (data, 1, size, (FILE *)context);
}

/*
** KP_WriteRLETarga -- PATCH (P:sub_1100559B): type 10 (RLE) targa, BGR
** rgb: bottom-up RGB rows as read back
*/
static void KP_WriteRLETarga (FILE *f, byte *rgb, int w, int h)
{
	byte	hdr[18];
	byte	pkt[1 + 128*3];
	int		y, x, n, k;

	memset (hdr, 0, sizeof(hdr));
	hdr[2] = 10;
	hdr[12] = w & 255;
	hdr[13] = w >> 8;
	hdr[14] = h & 255;
	hdr[15] = h >> 8;
	hdr[16] = 24;
	fwrite (hdr, 1, 18, f);

	for (y = 0; y < h; y++)		// packets never cross a scanline
	{
		byte	*row = rgb + y*w*3;

		for (x = 0; x < w; )
		{
			byte	*p = row + x*3;

			// run of identical pixels
			for (n = 1; x + n < w && n < 128 && !memcmp (p, p + n*3, 3); n++)
				;
			if (n > 1)
			{
				pkt[0] = 0x80 | (n - 1);
				pkt[1] = p[2];
				pkt[2] = p[1];
				pkt[3] = p[0];
				fwrite (pkt, 1, 4, f);
				x += n;
				continue;
			}
			// raw packet up to the next run
			for (n = 1; x + n < w && n < 128; n++)
			{
				if (x + n + 1 < w && !memcmp (row + (x+n)*3, row + (x+n+1)*3, 3))
					break;
			}
			pkt[0] = n - 1;
			for (k = 0; k < n; k++)
			{
				pkt[1 + k*3 + 0] = p[k*3 + 2];
				pkt[1 + k*3 + 1] = p[k*3 + 1];
				pkt[1 + k*3 + 2] = p[k*3 + 0];
			}
			fwrite (pkt, 1, 1 + n*3, f);
			x += n;
		}
	}
}

/* 
================== 
GL_ScreenShot_f

PATCH (community patch v1.21p12, SCR_ScreenShot_f hooks, report B2):
- screenshot_quality > 0: JPEG at that quality (default 95), else an RLE targa;
- screenshot_name 1: named after the map, <map>-NNN;
- "screenshot nomsg / nohud / nogun": a clean shot. The client redraws the
  frame without those and calls "screenshot" again (cl_scrn.c; the patch did
  the redraw from inside this command);
- the scrnshot directory is created with every missing level.
================== 
*/  
void GL_ScreenShot_f (void) 
{
	static cvar_t	*quality, *byname, *clean;
	byte		*buffer;
	char		picname[80], base[64];
	char		checkname[MAX_OSPATH];
	int			i, q, flags = 0;
	FILE		*f;

	if (!quality)
	{
		quality = ri.Cvar_Get ("screenshot_quality", "95", CVAR_ARCHIVE);
		byname = ri.Cvar_Get ("screenshot_name", "0", CVAR_ARCHIVE);
		clean = ri.Cvar_Get ("cl_cleanshot", "0", 0);
	}

	for (i = 1; i < ri.Cmd_Argc (); i++)
	{
		if (!Q_stricmp (ri.Cmd_Argv (i), "nomsg"))
			flags |= 1;
		else if (!Q_stricmp (ri.Cmd_Argv (i), "nohud"))
			flags |= 2;
		else if (!Q_stricmp (ri.Cmd_Argv (i), "nogun"))
			flags |= 4;
	}
	if (flags && r_worldmodel)
	{
		ri.Cvar_SetValue ("cl_cleanshot", flags);	// the client takes it next frame
		return;
	}

	// create the scrnshots directory if it doesn't exist
	Com_sprintf (checkname, sizeof(checkname), "%s/scrnshot", ri.FS_Gamedir());
	KP_CreatePath (checkname);

// 
// find a file name to save it to 
// 
	// KP-PORT: retail SCR_ScreenShot_f 0x10012750 -- kingpin000..999.tga
	Q_strlcpy (base, "kingpin", sizeof(base));
	if (byname->value && r_worldmodel && !strncmp (r_worldmodel->name, "maps/", 5))
	{
		char	*s;

		Q_strncpyz (base, r_worldmodel->name + 5, sizeof(base) - 1);	// room for the '-'
		s = strrchr (base, '.');
		if (s)
			*s = 0;
		Q_strlcat (base, "-", sizeof(base));
	}
	q = (int)quality->value;
	if (q > 100)
		q = 100;

	for (i=0 ; i<=999 ; i++) 
	{ 
		Com_sprintf (picname, sizeof(picname), "%s%03i.%s", base, i, q > 0 ? "jpg" : "tga");
		Com_sprintf (checkname, sizeof(checkname), "%s/scrnshot/%s", ri.FS_Gamedir(), picname);
		f = Q_fopen (checkname, "rb");
		if (!f)
			break;	// file doesn't exist
		fclose (f);
	} 
	if (i==1000) 
	{
		ri.Con_Printf (PRINT_ALL, "SCR_ScreenShot_f: Couldn't create a file\n"); 
		return;
 	}

	buffer = malloc(vid.width*vid.height*3);
	if (!buffer)
		return;
	qglPixelStorei (GL_PACK_ALIGNMENT, 1);
	qglReadPixels (0, 0, vid.width, vid.height, GL_RGB, GL_UNSIGNED_BYTE, buffer ); 

	f = Q_fopen (checkname, "wb");
	if (!f)
	{
		ri.Con_Printf (PRINT_ALL, "SCR_ScreenShot_f: Couldn't create %s\n", picname);
		free (buffer);
		return;
	}
	if (q > 0)
	{
		stbi_flip_vertically_on_write (1);
		stbi_write_jpg_to_func (KP_WriteFunc, f, vid.width, vid.height, 3, buffer, q);
	}
	else
		KP_WriteRLETarga (f, buffer, vid.width, vid.height);
	fclose (f);

	free (buffer);
	ri.Con_Printf (PRINT_ALL, "Wrote %s\n", checkname);	// PATCH (P:sub_1100579B): the full path
} 

/*
** GL_Strings_f
*/
void GL_Strings_f( void )
{
	ri.Con_Printf (PRINT_ALL, "GL_VENDOR: %s\n", gl_config.vendor_string );
	ri.Con_Printf (PRINT_ALL, "GL_RENDERER: %s\n", gl_config.renderer_string );
	ri.Con_Printf (PRINT_ALL, "GL_VERSION: %s\n", gl_config.version_string );
	ri.Con_Printf (PRINT_ALL, "GL_EXTENSIONS: %s\n", gl_config.extensions_string );
}

/*
** GL_SetDefaultState
*/
void GL_SetDefaultState( void )
{
	qglClearColor (1,0, 0.5 , 0.5);
	qglCullFace(GL_FRONT);
	qglEnable(GL_TEXTURE_2D);

	// PATCH (community patch v1.21p12, 0x100129F0): GL_ALPHA_TEST is off by
	// default; it is enabled locally where needed (fences, cut-out images)
	qglDisable(GL_ALPHA_TEST);
	qglAlphaFunc(GL_GREATER, 0.666);

	qglDisable (GL_DEPTH_TEST);
	qglDisable (GL_CULL_FACE);
	qglDisable (GL_BLEND);

	qglColor4f (1,1,1,1);

	qglPolygonMode (GL_FRONT_AND_BACK, GL_FILL);
	qglShadeModel (GL_FLAT);

	GL_TextureMode( gl_texturemode->string );

	qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl_filter_min);
	qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl_filter_max);

	qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	qglTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);

	qglBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	GL_TexEnv( GL_REPLACE );

	if ( qglPointParameterfEXT )
	{
		float attenuations[3];

		attenuations[0] = gl_particle_att_a->value;
		attenuations[1] = gl_particle_att_b->value;
		attenuations[2] = gl_particle_att_c->value;

		qglEnable( GL_POINT_SMOOTH );
		qglPointParameterfEXT( GL_POINT_SIZE_MIN_EXT, gl_particle_min_size->value );
		qglPointParameterfEXT( GL_POINT_SIZE_MAX_EXT, gl_particle_max_size->value );
		qglPointParameterfvEXT( GL_DISTANCE_ATTENUATION_EXT, attenuations );
	}

	if ( qglColorTableEXT && gl_ext_palettedtexture->value )
	{
		qglEnable( GL_SHARED_TEXTURE_PALETTE_EXT );

		GL_SetTexturePalette( d_8to24table );
	}

	GL_UpdateSwapInterval();
}

void GL_UpdateSwapInterval( void )
{
	if ( gl_swapinterval->modified )
	{
		gl_swapinterval->modified = false;

		if ( !gl_state.stereo_enabled ) 
		{
#ifdef _WIN32
			// PATCH: -1 is adaptive vsync when WGL_EXT_swap_control_tear is there
			if ( qwglSwapIntervalEXT )
			{
				int	n = (int)gl_swapinterval->value;

				if ( n < 0 && !gl_state.kp_swaptear )
					n = 1;
				qwglSwapIntervalEXT( n );
			}
#endif
		}
	}
}