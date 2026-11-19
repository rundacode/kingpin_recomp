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

#include "qcommon.h"
#include <share.h>	// _fsopen (PATCH)

// define this to dissalow any data but the demo pak file
//#define	NO_ADDONS

// if a packfile directory differs from this, it is assumed to be hacked
// Full version
#define	PAK0_CHECKSUM	0x40e614e0
// Demo
//#define	PAK0_CHECKSUM	0xb2c6d7ea
// OEM
//#define	PAK0_CHECKSUM	0x78e135c

/*
=============================================================================

QUAKE FILESYSTEM

=============================================================================
*/


//
// in memory
//

typedef struct
{
	char	name[MAX_QPATH];
	int		filepos, filelen;
} packfile_t;

typedef struct pack_s
{
	char	filename[MAX_OSPATH];
	FILE	*handle;
	int		numfiles;
	packfile_t	*files;
} pack_t;

char	fs_gamedir[MAX_OSPATH];
cvar_t	*fs_basedir;
cvar_t	*fs_cddir;
cvar_t	*fs_gamedirvar;

typedef struct filelink_s
{
	struct filelink_s	*next;
	char	*from;
	int		fromlength;
	char	*to;
} filelink_t;

filelink_t	*fs_links;

typedef struct searchpath_s
{
	char	filename[MAX_OSPATH];
	pack_t	*pack;		// only one of filename / pack will be used
	struct searchpath_s *next;
} searchpath_t;

searchpath_t	*fs_searchpaths;
searchpath_t	*fs_base_searchpaths;	// without gamedirs


/*

All of Quake's data access is through a hierchal file system, but the contents of the file system can be transparently merged from several sources.

The "base directory" is the path to the directory holding the quake.exe and all game directories.  The sys_* files pass this to host_init in quakeparms_t->basedir.  This can be overridden with the "-basedir" command line parm to allow code debugging in a different directory.  The base directory is
only used during filesystem initialization.

The "game directory" is the first tree on the search path and directory that all generated files (savegames, screenshots, demos, config files) will be saved to.  This can be overridden with the "-game" command line parameter.  The game directory can never be changed while quake is executing.  This is a precacution against having a malicious server instruct clients to write files over areas they shouldn't.

*/


/*
================
FS_filelength
================
*/
int FS_filelength (FILE *f)
{
	int		pos;
	int		end;

	pos = ftell (f);
	fseek (f, 0, SEEK_END);
	end = ftell (f);
	fseek (f, pos, SEEK_SET);

	return end;
}


/*
============
FS_CreatePath

Creates any directories needed to store the given filename
============
*/
void	FS_CreatePath (char *path)
{
	char	*ofs;
	
	for (ofs = path+1 ; *ofs ; ofs++)
	{
		if (*ofs == '/')
		{	// create the directory
			*ofs = 0;
			Sys_Mkdir (path);
			*ofs = '/';
		}
	}
}


/*
==============
FS_FCloseFile

For some reason, other dll's can't just cal fclose()
on files returned by FS_FOpenFile...
==============
*/
void FS_FCloseFile (FILE *f)
{
	fclose (f);
}


// RAFAEL
/*
	Developer_searchpath
*/
int	Developer_searchpath (int who)
{
	
	int		ch;
	// PMM - warning removal
//	char	*start;
	searchpath_t	*search;
	
	if (who == 1) // xatrix
		ch = 'x';
	else if (who == 2)
		ch = 'r';

	for (search = fs_searchpaths ; search ; search = search->next)
	{
		if (strstr (search->filename, "xatrix"))
			return 1;

		if (strstr (search->filename, "rogue"))
			return 2;
/*
		start = strchr (search->filename, ch);

		if (start == NULL)
			continue;

		if (strcmp (start ,"xatrix") == 0)
			return (1);
*/
	}
	return (0);

}


/*
===========
FS_FOpenFile

Finds the file in the search path.
returns filesize and an open FILE *
Used for streaming data out of either a pak file or
a seperate file.
===========
*/
int file_from_pak = 0;

// retail FS_FOpenFile (0x425477) records the name of every file it is asked
// for; FS_Read names it in its "0 bytes read" error
static qboolean	fs_lastopen_valid;
static char		fs_lastopen[64];

static void FS_RecordOpen (char *filename)
{
	fs_lastopen_valid = true;
	strncpy (fs_lastopen, filename, sizeof(fs_lastopen));
	fs_lastopen[sizeof(fs_lastopen) - 1] = 0;
}

#ifndef NO_ADDONS
int FS_FOpenFile (char *filename, FILE **file)
{
	searchpath_t	*search;
	char			netpath[MAX_OSPATH];
	pack_t			*pak;
	int				i;
	filelink_t		*link;

	FS_RecordOpen (filename);
	file_from_pak = 0;

	// check for links first
	// PATCH (community patch v1.21p12, 0x004254BC): the link lookup is gone
	for (link = NULL ; link ; link=link->next)
	{
		if (!strncmp (filename, link->from, link->fromlength))
		{
			Com_sprintf (netpath, sizeof(netpath), "%s%s",link->to, filename+link->fromlength);
			*file = Q_fopen (netpath, "rb");
			if (*file)
			{		
				Com_DPrintf ("link file: %s\n",netpath);
				return FS_filelength (*file);
			}
			return -1;
		}
	}

//
// search through the path, one element at a time
//
	for (search = fs_searchpaths ; search ; search = search->next)
	{
	// is the element a pak file?
		if (search->pack)
		{
		// look through all the pak file elements
			pak = search->pack;
			for (i=0 ; i<pak->numfiles ; i++)
				if (!Q_strcasecmp (pak->files[i].name, filename))
				{	// found it!
					file_from_pak = 1;
					Com_DPrintf ("PackFile: %s : %s\n",pak->filename, filename);
				// open a new file on the pakfile
					*file = Q_fopen (pak->filename, "rb");
					if (!*file)
						Com_Error (ERR_FATAL, "Couldn't reopen %s", pak->filename);	
					fseek (*file, pak->files[i].filepos, SEEK_SET);
					return pak->files[i].filelen;
				}
		}
		else
		{		
	// check a file in the directory tree
			
			Com_sprintf (netpath, sizeof(netpath), "%s/%s",search->filename, filename);
			
			*file = Q_fopen (netpath, "rb");
			if (!*file)
				continue;
			
			Com_DPrintf ("FindFile: %s\n",netpath);

			return FS_filelength (*file);
		}
		
	}
	
	Com_DPrintf ("FindFile: can't find %s\n", filename);
	
	*file = NULL;
	return -1;
}

#else

// this is just for demos to prevent add on hacking

int FS_FOpenFile (char *filename, FILE **file)
{
	searchpath_t	*search;
	char			netpath[MAX_OSPATH];
	pack_t			*pak;
	int				i;

	FS_RecordOpen (filename);
	file_from_pak = 0;

	// get config from directory, everything else from pak
	if (!strcmp(filename, "config.cfg") || !strncmp(filename, "players/", 8))
	{
		Com_sprintf (netpath, sizeof(netpath), "%s/%s",FS_Gamedir(), filename);
		
		*file = Q_fopen (netpath, "rb");
		if (!*file)
			return -1;
		
		Com_DPrintf ("FindFile: %s\n",netpath);

		return FS_filelength (*file);
	}

	for (search = fs_searchpaths ; search ; search = search->next)
		if (search->pack)
			break;
	if (!search)
	{
		*file = NULL;
		return -1;
	}

	pak = search->pack;
	for (i=0 ; i<pak->numfiles ; i++)
		if (!Q_strcasecmp (pak->files[i].name, filename))
		{	// found it!
			file_from_pak = 1;
			Com_DPrintf ("PackFile: %s : %s\n",pak->filename, filename);
		// open a new file on the pakfile
			*file = Q_fopen (pak->filename, "rb");
			if (!*file)
				Com_Error (ERR_FATAL, "Couldn't reopen %s", pak->filename);	
			fseek (*file, pak->files[i].filepos, SEEK_SET);
			return pak->files[i].filelen;
		}
	
	Com_DPrintf ("FindFile: can't find %s\n", filename);
	
	*file = NULL;
	return -1;
}

#endif


/*
=================
FS_ReadFile

Properly handles partial reads
=================
*/
void CDAudio_Stop(void);
#define	MAX_READ	0x10000		// read in blocks of 64k
void FS_Read (void *buffer, int len, FILE *f)
{
	int		block, remaining;
	int		read;
	byte	*buf;
	int		tries;

	buf = (byte *)buffer;

	// read in chunks for progress bar
	remaining = len;
	tries = 0;
	while (remaining)
	{
		block = remaining;
		if (block > MAX_READ)
			block = MAX_READ;
		read = fread (buf, 1, block, f);
		if (read == 0)
		{
			// we might have been trying to read from a CD
			if (!tries)
			{
				tries = 1;
				CDAudio_Stop();
			}
			else
			{
				if (fs_lastopen_valid)
					Com_Error (ERR_FATAL, "FS_Read: 0 bytes read ('%s', remaining: %i)", fs_lastopen, remaining);
				Com_Error (ERR_FATAL, "FS_Read: 0 bytes read");
			}
		}

		if (read == -1)
			Com_Error (ERR_FATAL, "FS_Read: -1 bytes read");

		// do some progress bar thing here...

		remaining -= read;
		buf += read;
	}
}

/*
============
FS_LoadFile

Filename are reletive to the quake search path
a null buffer will just return the file length without loading
============
*/
int FS_LoadFile (char *path, void **buffer)
{
	FILE	*h;
	byte	*buf;
	int		len;

	buf = NULL;	// quiet compiler warning

// look for it in the filesystem or pack files
	len = FS_FOpenFile (path, &h);
	if (!h)
	{
		if (buffer)
			*buffer = NULL;
		return -1;
	}
	
	if (!buffer)
	{
		fclose (h);
		return len;
	}

	buf = Z_Malloc(len);
	*buffer = buf;

	FS_Read (buf, len, h);

	fclose (h);

	return len;
}


/*
=============
FS_FreeFile
=============
*/
void FS_FreeFile (void *buffer)
{
	Z_Free (buffer);
}

/*
=================
FS_LoadPackFile

Takes an explicit (not game tree related) path to a pak file.

Loads the header and directory, adding the files at the beginning
of the list so they override previous pack files.
=================
*/
pack_t *FS_LoadPackFile (char *packfile)
{
	dpackheader_t	header;
	int				i;
	packfile_t		*newfiles;
	int				numpackfiles;
	pack_t			*pack;
	FILE			*packhandle;
	dpackfile_t		info[MAX_FILES_IN_PACK];
	unsigned		checksum;

	// PATCH (community patch v1.21p12, 0x004258F7): paks are opened
	// deny-write, so a download cannot overwrite a pak in use
	packhandle = _fsopen(packfile, "rb", _SH_DENYWR);
	if (!packhandle)
		return NULL;

	fread (&header, 1, sizeof(header), packhandle);
	if (LittleLong(header.ident) != IDPAKHEADER)
		Com_Error (ERR_FATAL, "%s is not a packfile", packfile);
	header.dirofs = LittleLong (header.dirofs);
	header.dirlen = LittleLong (header.dirlen);

	numpackfiles = header.dirlen / sizeof(dpackfile_t);

	if (numpackfiles > MAX_FILES_IN_PACK)
		Com_Error (ERR_FATAL, "%s has %i files", packfile, numpackfiles);

	newfiles = Z_Malloc (numpackfiles * sizeof(packfile_t));

	fseek (packhandle, header.dirofs, SEEK_SET);
	fread (info, 1, header.dirlen, packhandle);

// crc the directory to check for modifications
	checksum = Com_BlockChecksum ((void *)info, header.dirlen);

#ifdef NO_ADDONS
	if (checksum != PAK0_CHECKSUM)
		return NULL;
#endif
// parse the directory
	for (i=0 ; i<numpackfiles ; i++)
	{
		Q_strlcpy (newfiles[i].name, info[i].name, sizeof(newfiles[i].name));
		newfiles[i].filepos = LittleLong(info[i].filepos);
		newfiles[i].filelen = LittleLong(info[i].filelen);
	}

	pack = Z_Malloc (sizeof (pack_t));
	Q_strlcpy (pack->filename, packfile, sizeof(pack->filename));
	pack->handle = packhandle;
	pack->numfiles = numpackfiles;
	pack->files = newfiles;
	
	Com_Printf ("Added packfile %s (%i files)\n", packfile, numpackfiles);
	return pack;
}


/*
================
FS_AddGameDirectory

Sets fs_gamedir, adds the directory to the head of the path,
then loads and adds pak1.pak pak2.pak ... 
================
*/
void FS_AddGameDirectory (char *dir)
{
	int				i;
	searchpath_t	*search;
	pack_t			*pak;
	char			pakfile[MAX_OSPATH];

	Q_strlcpy (fs_gamedir, dir, sizeof(fs_gamedir));

	//
	// add the directory to the search path
	//
	search = Z_Malloc (sizeof(searchpath_t));
	Q_strlcpy (search->filename, dir, sizeof(search->filename));
	search->next = fs_searchpaths;
	fs_searchpaths = search;

	//
	// add any pak files in the format pak0.pak pak1.pak, ...
	//
	for (i=0; i<10; i++)
	{
		Com_sprintf (pakfile, sizeof(pakfile), "%s/pak%i.pak", dir, i);
		pak = FS_LoadPackFile (pakfile);
		if (!pak)
			continue;
		search = Z_Malloc (sizeof(searchpath_t));
		search->pack = pak;
		search->next = fs_searchpaths;
		fs_searchpaths = search;		
	}


}

/*
============
FS_Gamedir

Called to find where to write a file (demos, savegames, etc)
============
*/
char *FS_Gamedir (void)
{
	if (*fs_gamedir)
		return fs_gamedir;
	else
		return BASEDIRNAME;
}

/*
=============
FS_ExecAutoexec
=============
*/
void FS_ExecAutoexec (void)
{
	char *dir;
	char name [MAX_QPATH];

	dir = Cvar_VariableString("gamedir");
	if (*dir)
		Com_sprintf(name, sizeof(name), "%s/%s/autoexec.cfg", fs_basedir->string, dir); 
	else
		Com_sprintf(name, sizeof(name), "%s/%s/autoexec.cfg", fs_basedir->string, BASEDIRNAME); 
	if (Sys_FindFirst(name, 0, SFF_SUBDIR | SFF_HIDDEN | SFF_SYSTEM))
		Cbuf_AddText ("exec autoexec.cfg\n");
	Sys_FindClose();
}


/*
================
FS_SetGamedir

Sets the gamedir and path to a different directory.
================
*/
void CL_BeforeGamedirChange (void);
void CL_GamedirChanged (void);

void FS_SetGamedir (char *dir)
{
	searchpath_t	*next;

	if (strstr(dir, "..") || strstr(dir, "/")
		|| strstr(dir, "\\") || strstr(dir, ":") )
	{
		Com_Printf ("Gamedir should be a single filename, not a path\n");
		return;
	}

	//
	// free up any current game dir info
	//
	while (fs_searchpaths != fs_base_searchpaths)
	{
		if (fs_searchpaths->pack)
		{
			fclose (fs_searchpaths->pack->handle);
			Z_Free (fs_searchpaths->pack->files);
			Z_Free (fs_searchpaths->pack);
		}
		next = fs_searchpaths->next;
		Z_Free (fs_searchpaths);
		fs_searchpaths = next;
	}

	//
	// flush all data, so it will be forced to reload
	//
	// PATCH (community patch v1.21p12, 0x00425DE2): no vid_restart /
	// snd_restart any more (fix for "window unnecessarily recreated when
	// changing mod"); CL_GamedirChanged below flushes the caches instead.
	// PATCH (0x00425E0F -> P:sub_1100D353): an empty dir means main (fix for
	// "files written in Kingpin's root instead of main"), and the current
	// configuration is written before the switch; after that config.cfg is
	// not written again this session (the menus say so).
	if (*dir == 0)
		dir = BASEDIRNAME;
	if (!dedicated || !dedicated->value)
		CL_BeforeGamedirChange ();

	Com_sprintf (fs_gamedir, sizeof(fs_gamedir), "%s/%s", fs_basedir->string, dir);

	if (!strcmp(dir,BASEDIRNAME) || (*dir == 0))
	{
		Cvar_FullSet ("gamedir", "", CVAR_SERVERINFO|CVAR_NOSET);
		Cvar_FullSet ("game", "", CVAR_LATCH|CVAR_SERVERINFO);
	}
	else
	{
		Cvar_FullSet ("gamedir", dir, CVAR_SERVERINFO|CVAR_NOSET);
		if (fs_cddir->string[0])
			FS_AddGameDirectory (va("%s/%s", fs_cddir->string, dir) );
		FS_AddGameDirectory (va("%s/%s", fs_basedir->string, dir) );
	}

	if (!dedicated || !dedicated->value)
		CL_GamedirChanged ();	// PATCH (community patch v1.21p12, P:sub_1100D247)
}


/*
================
FS_Link_f

Creates a filelink_t
================
*/
void FS_Link_f (void)
{
	filelink_t	*l, **prev;

	if (Cmd_Argc() != 3)
	{
		Com_Printf ("USAGE: link <from> <to>\n");
		return;
	}

	// see if the link already exists
	prev = &fs_links;
	for (l=fs_links ; l ; l=l->next)
	{
		if (!strcmp (l->from, Cmd_Argv(1)))
		{
			Z_Free (l->to);
			if (!strlen(Cmd_Argv(2)))
			{	// delete it
				*prev = l->next;
				Z_Free (l->from);
				Z_Free (l);
				return;
			}
			l->to = CopyString (Cmd_Argv(2));
			return;
		}
		prev = &l->next;
	}

	// create a new link
	l = Z_Malloc(sizeof(*l));
	l->next = fs_links;
	fs_links = l;
	l->from = CopyString(Cmd_Argv(1));
	l->fromlength = strlen(l->from);
	l->to = CopyString(Cmd_Argv(2));
}

/*
** FS_ListFiles
*/
char **FS_ListFiles( char *findname, int *numfiles, unsigned musthave, unsigned canthave )
{
	char *s;
	int nfiles = 0;
	char **list = 0;

	s = Sys_FindFirst( findname, musthave, canthave );
	while ( s )
	{
		if ( s[strlen(s)-1] != '.' )
			nfiles++;
		s = Sys_FindNext( musthave, canthave );
	}
	Sys_FindClose ();

	if ( !nfiles )
		return NULL;

	nfiles++; // add space for a guard
	*numfiles = nfiles;

	list = malloc( sizeof( char * ) * nfiles );
	memset( list, 0, sizeof( char * ) * nfiles );

	s = Sys_FindFirst( findname, musthave, canthave );
	nfiles = 0;
	while ( s )
	{
		if ( s[strlen(s)-1] != '.' )
		{
			list[nfiles] = Q_strdup( s );
#ifdef _WIN32
			kp_strlwr( list[nfiles] );
#endif
			nfiles++;
		}
		s = Sys_FindNext( musthave, canthave );
	}
	Sys_FindClose ();

	return list;
}

/*
** FS_Dir_f
*/
void FS_Dir_f( void )
{
	char	*path = NULL;
	char	findname[1024];
	char	wildcard[1024] = "*.*";
	char	**dirnames;
	int		ndirs;

	if ( Cmd_Argc() != 1 )
	{
		Q_strlcpy( wildcard, Cmd_Argv( 1 ), sizeof(wildcard) );
	}

	while ( ( path = FS_NextPath( path ) ) != NULL )
	{
		char *tmp = findname;

		Com_sprintf( findname, sizeof(findname), "%s/%s", path, wildcard );

		while ( *tmp != 0 )
		{
			if ( *tmp == '\\' ) 
				*tmp = '/';
			tmp++;
		}
		Com_Printf( "Directory of %s\n", findname );
		Com_Printf( "----\n" );

		if ( ( dirnames = FS_ListFiles( findname, &ndirs, 0, 0 ) ) != 0 )
		{
			int i;

			for ( i = 0; i < ndirs-1; i++ )
			{
				if ( strrchr( dirnames[i], '/' ) )
					Com_Printf( "%s\n", strrchr( dirnames[i], '/' ) + 1 );
				else
					Com_Printf( "%s\n", dirnames[i] );

				free( dirnames[i] );
			}
			free( dirnames );
		}
		Com_Printf( "\n" );
	};
}

/*
============
FS_ListMaps_f

KP-PORT (idea from Yamagi Quake II): "listmaps [text]" -- the maps in every
search path, pak files included, each name once, sorted; with an argument,
only the names that contain it
============
*/
static int FS_CompareNames (const void *a, const void *b)
{
	return Q_stricmp (*(char **)a, *(char **)b);
}

static void FS_AddMapName (char ***list, int *num, int *max, const char *path)
{
	char	name[MAX_QPATH];
	char	*s;
	int		i;

	s = strrchr (path, '/');
	Q_strlcpy (name, s ? s + 1 : path, sizeof(name));
	s = strrchr (name, '.');
	if (s)
		*s = 0;
	if (!name[0])
		return;
	for (i = 0; i < *num; i++)
		if (!Q_stricmp ((*list)[i], name))
			return;
	if (*num == *max)
	{
		char	**grown;

		*max = *max ? *max * 2 : 64;
		grown = Z_Malloc (*max * sizeof(char *));
		if (*num)
			memcpy (grown, *list, *num * sizeof(char *));
		if (*list)
			Z_Free (*list);
		*list = grown;
	}
	(*list)[(*num)++] = CopyString (name);
}

void FS_ListMaps_f (void)
{
	searchpath_t	*s;
	char			**list = NULL, **found;
	int				num = 0, max = 0, shown = 0, nfound, i, len;
	char			filter[MAX_QPATH] = "", lower[MAX_QPATH];

	if (Cmd_Argc () > 1)
	{
		Q_strlcpy (filter, Cmd_Argv (1), sizeof(filter));
		kp_strlwr (filter);
	}

	for (s = fs_searchpaths; s; s = s->next)
	{
		if (s->pack)
		{
			for (i = 0; i < s->pack->numfiles; i++)
			{
				char	*n = s->pack->files[i].name;

				len = strlen (n);
				if (len > 9 && !Q_strncasecmp (n, "maps/", 5) && !strchr (n + 5, '/')
					&& !Q_stricmp (n + len - 4, ".bsp"))
					FS_AddMapName (&list, &num, &max, n);
			}
		}
		else if ((found = FS_ListFiles (va ("%s/maps/*.bsp", s->filename), &nfound, 0, 0)) != NULL)
		{
			for (i = 0; i < nfound - 1; i++)
			{
				FS_AddMapName (&list, &num, &max, found[i]);
				free (found[i]);
			}
			free (found);
		}
	}

	if (num)
		qsort (list, num, sizeof(char *), FS_CompareNames);
	for (i = 0; i < num; i++)
	{
		Q_strlcpy (lower, list[i], sizeof(lower));
		kp_strlwr (lower);
		if (!filter[0] || strstr (lower, filter))
		{
			Com_Printf ("%s\n", list[i]);
			shown++;
		}
		Z_Free (list[i]);
	}
	if (list)
		Z_Free (list);
	Com_Printf ("%i map%s\n", shown, shown == 1 ? "" : "s");
}

/*
============
FS_Path_f

============
*/
void FS_Path_f (void)
{
	searchpath_t	*s;
	filelink_t		*l;

	Com_Printf ("Current search path:\n");
	for (s=fs_searchpaths ; s ; s=s->next)
	{
		if (s == fs_base_searchpaths)
			Com_Printf ("----------\n");
		if (s->pack)
			Com_Printf ("%s (%i files)\n", s->pack->filename, s->pack->numfiles);
		else
			Com_Printf ("%s\n", s->filename);
	}

	// PATCH (community patch v1.21p12, 0x004263B7): no links section
	(void)l;
}

/*
================
FS_NextPath

Allows enumerating all of the directories in the search path
================
*/
char *FS_NextPath (char *prevpath)
{
	searchpath_t	*s;
	char			*prev;

	// PATCH (community patch v1.21p12, FS_NextPath 0x00426404/0x00426414): fix
	// for "the dir command lists the files in a mod's directory twice" --
	// fs_gamedir is also the first real search path, so don't return it
	// separately first
	prev = NULL;
	for (s=fs_searchpaths ; s ; s=s->next)
	{
		if (s->pack)
			continue;
		if (prevpath == prev)
			return s->filename;
		prev = s->filename;
	}

	return NULL;
}


/*
================
patch_snapshot / patch_create

Retail's developer tools for building a patch (registered in
FS_InitFilesystem, 0x42645D). patch_snapshot (0x4268CF) writes
"name" time size checksum for every file under ./main to the file named by
patch_snapshotfile; patch_create (0x426CE1) reads that back, lists the new
and changed files in ..\patch.txt and writes a "del" line for every removed
file to ..\deleted.bat. As in retail, a name whose fourth-last character is
not '.' is taken to be a directory, and the paths are relative to the
current directory.
================
*/
#ifdef _WIN32
#include <io.h>
#endif

extern void SCR_UpdateScreen (void);

static cvar_t	*patch_snapshotfile;

#define	PATCH_MAXFILES	(0x13880 / 4)	// retail's table: 20000 entries

typedef struct
{
	char	name[1024];
	long	time;
	int		size;
	int		checksum;
} patchentry_t;		// retail: 0x40C bytes per entry

static qboolean FS_PatchIsFile (char *name)
{
	int	len = strlen (name);

	return len >= 4 && name[len-4] == '.';
}

// retail loads the file through FS_LoadFile ("../" + name), which finds the
// same loose file; read it directly here
static int FS_PatchChecksum (char *path, int *checksum)
{
	FILE	*f;
	byte	*buf;
	int		len;

	f = fopen (path, "rb");
	if (!f)
		return -1;
	fseek (f, 0, SEEK_END);
	len = ftell (f);
	fseek (f, 0, SEEK_SET);
	buf = malloc (len > 0 ? len : 1);
	len = (int)fread (buf, 1, len, f);
	fclose (f);
	*checksum = Com_BlockChecksum (buf, len);
	free (buf);
	return len;
}

// _findfirst: false when the file does not exist
static qboolean FS_PatchFindData (char *path, long *time, int *size)
{
#ifdef _WIN32
	struct _finddata_t	fd;
	intptr_t			h;

	memset (&fd, 0, sizeof(fd));
	h = _findfirst (path, &fd);
	if (h != -1)
		_findclose (h);
	*time = (long)fd.time_write;
	*size = (int)fd.size;
	return h != -1;
#else
	*time = 0;
	*size = 0;
	return false;
#endif
}

static void FS_PatchSubdir (char *out, int outsize, char *dir, char *entry)
{
	char	*slash = strrchr (entry, '/');

	Com_sprintf (out, outsize, "%s/%s", dir, slash ? slash + 1 : entry);
}

static void FS_PatchSnapshotDir (FILE *f, char *dir)
{
	static int	checksum;	// retail keeps the last one when a file cannot be read
	char		path[MAX_OSPATH], *rel;
	char		**list;
	int			num, i, size;
	long		time;

	Com_sprintf (path, sizeof(path), "%s/*.*", dir);
	list = FS_ListFiles (path, &num, 0, 0);
	if (!list)
		return;

	for (i = 0; i < num - 1; i++)
	{
		if (FS_PatchIsFile (list[i]))
			continue;
		FS_PatchSubdir (path, sizeof(path), dir, list[i]);
		FS_PatchSnapshotDir (f, path);
	}
	for (i = 0; i < num - 1; i++)
	{
		rel = strstr (list[i], "./");
		if (FS_PatchIsFile (list[i]) && rel)
		{
			FS_PatchChecksum (list[i], &checksum);
			FS_PatchFindData (list[i], &time, &size);
			fprintf (f, "\"%s\" %ld %i %i\n", rel + 2, time, size, checksum);
		}
		free (list[i]);
	}
	free (list);
	Com_Printf (".");
	SCR_UpdateScreen ();
}

static void FS_PatchSnapshot_f (void)
{
	FILE	*f;

	f = fopen (patch_snapshotfile->string, "w");
	if (!f)
	{
		Com_Printf ("Unable to open %s for writing\n", patch_snapshotfile->string);
		return;
	}
	Com_Printf ("Taking snapshot of current files to: %s\n\nThis may take a few minutes.\n\n", patch_snapshotfile->string);
	FS_PatchSnapshotDir (f, "./main");
	Com_Printf ("\ndone.\n");
	fclose (f);
}

static void FS_PatchCreateDir (FILE *f, char *dir, patchentry_t **list, int count)
{
	char	path[MAX_OSPATH], *rel;
	char	**files;
	int		num, i, j;

	Com_sprintf (path, sizeof(path), "%s/*.*", dir);
	files = FS_ListFiles (path, &num, 0, 0);
	if (!files)
		return;

	for (i = 0; i < num - 1; i++)
	{
		if (FS_PatchIsFile (files[i]))
			continue;
		FS_PatchSubdir (path, sizeof(path), dir, files[i]);
		FS_PatchCreateDir (f, path, list, count);
	}
	for (i = 0; i < num - 1; i++)
	{
		rel = strstr (files[i], "./");
		if (FS_PatchIsFile (files[i]) && rel)
		{
			rel += 2;
			for (j = 0; j < count; j++)
			{
				if (list[j] && !strcmp (rel, list[j]->name))
					break;
			}
			if (j < count)
			{	// unchanged since the snapshot
				free (list[j]);
				list[j] = NULL;
			}
			else
			{
				fprintf (f, "%s\n", rel);
				Com_Printf ("\nAdding %s.", rel);
				SCR_UpdateScreen ();
			}
		}
		free (files[i]);
	}
	free (files);
	Com_Printf (".");
	SCR_UpdateScreen ();
}

static void FS_PatchCreate_f (void)
{
	FILE			*f;
	patchentry_t	**list, *e;
	int				count, i, c, size, checksum, len;
	long			time;
	char			*name;

	f = fopen (patch_snapshotfile->string, "r");
	if (!f)
	{
		Com_Printf ("Unable to open %s for reading\n", patch_snapshotfile->string);
		return;
	}
	Com_Printf ("Creating patch file listing..\n");
	Com_Printf ("Reading snapshot..");

	list = malloc (PATCH_MAXFILES * sizeof(*list));
	count = 0;
	while (!feof (f) && count < PATCH_MAXFILES)
	{
		e = list[count] = malloc (sizeof(*e));
		memset (e, 0, sizeof(*e));

		// "name" time size checksum (KP-PORT: stops at the end of the file;
		// retail's quote search would spin there)
		if (fgetc (f) == EOF)
		{
			free (e);
			break;
		}
		for (i = 0; (c = fgetc (f)) != EOF && c != '"'; )
			if (i < (int)sizeof(e->name) - 1)
				e->name[i++] = c;
		e->name[i] = 0;
		if (fscanf (f, "%ld %i %i\n", &e->time, &e->size, &e->checksum) != 3 && c == EOF)
		{
			free (e);
			break;
		}

		if (!(count % 100))
		{
			Com_Printf (".");
			SCR_UpdateScreen ();
		}

		name = e->name;
		if (!FS_PatchFindData (name, &time, &size))
		{	// gone: stays in the list, deleted.bat removes it
			count++;
			continue;
		}
		if (e->size == size)
		{
			len = FS_PatchChecksum (name, &checksum);
			if (len <= -1 || checksum == e->checksum)
			{	// unchanged (or unreadable)
				count++;
				continue;
			}
		}
		// changed: drop it from the list, so the walk below adds it
		Com_Printf ("\n%s", name);
		free (e);
	}
	Com_Printf ("\n\ndone.\n\n");
	fclose (f);

	f = fopen ("..\\patch.txt", "w");
	if (!f)
	{
		Com_Printf ("Unable to open %s for reading\n", "..\\patch.txt");	// sic, retail
		for (i = 0; i < count; i++)
			free (list[i]);
		free (list);
		return;
	}
	fprintf (f, "leave_this_line\n");
	Com_Printf ("Looking for new/changed files..");
	FS_PatchCreateDir (f, "./main", list, count);
	Com_Printf ("\n\ndone.\n\n");
	fclose (f);

	Com_Printf ("Recording deleted files..");
	f = fopen ("..\\deleted.bat", "w");
	if (!f)
	{
		Com_Printf ("Unable to open %s for reading\n", "..\\deleted.bat");
		for (i = 0; i < count; i++)
			free (list[i]);
		free (list);
		return;
	}
	for (i = 0; i < count; i++)
	{
		if (list[i])
		{
			fprintf (f, "del %s\n", list[i]->name);
			free (list[i]);
			list[i] = NULL;
		}
	}
	Com_Printf (" done.\n");
	free (list);
	fclose (f);
	Com_Printf ("\nPatch complete.\n\n");
}

/*
================
FS_InitFilesystem
================
*/
void FS_InitFilesystem (void)
{
	Cmd_AddCommand ("path", FS_Path_f);
	Cmd_AddCommand ("link", FS_Link_f);
	Cmd_AddCommand ("dir", FS_Dir_f );
	Cmd_AddCommand ("listmaps", FS_ListMaps_f);	// KP-PORT

	//
	// basedir <path>
	// allows the game to run from outside the data tree
	//
	fs_basedir = Cvar_Get ("basedir", ".", CVAR_NOSET);

	//
	// cddir <path>
	// Logically concatenates the cddir after the basedir for 
	// allows the game to run from outside the data tree
	//
	fs_cddir = Cvar_Get ("cddir", "", CVAR_NOSET);
	if (fs_cddir->string[0])
		FS_AddGameDirectory (va("%s/"BASEDIRNAME, fs_cddir->string) );

	//
	// start up with baseq2 by default
	//
	FS_AddGameDirectory (va("%s/"BASEDIRNAME, fs_basedir->string) );

	// any set gamedirs will be freed up to here
	fs_base_searchpaths = fs_searchpaths;

	// check for game override
	fs_gamedirvar = Cvar_Get ("game", "", CVAR_LATCH|CVAR_SERVERINFO);
	if (fs_gamedirvar->string[0])
		FS_SetGamedir (fs_gamedirvar->string);

	// retail developer tools (see above)
	Cmd_AddCommand ("patch_snapshot", FS_PatchSnapshot_f);
	patch_snapshotfile = Cvar_Get ("patch_snapshotfile", "..\\snapshot.txt", 0);
	Cmd_AddCommand ("patch_create", FS_PatchCreate_f);
}



