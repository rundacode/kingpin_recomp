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
// snd_dma.c -- main control for any streaming sound output device

#include "client.h"
#include "snd_loc.h"

// KP-PORT: needed for
// MEMORYSTATUS/GlobalMemoryStatus() in S_Init's cl_physical_memory probe
// below (retail S_Init branches s_khz/s_loadas8bit defaults on detected
// physical RAM - see S_Init). Guarded so a non-Win32 build is unaffected.
#ifdef _WIN32
#include <windows.h>
#endif

void S_Play(void);
void S_SoundList(void);
void S_SoundListOut_f (void);
void S_Update_();
void S_StopAllSounds(void);


// =======================================================================
// Internal sound data & structures
// =======================================================================

// only begin attenuating sound volumes when outside the FULLVOLUME range
#define		SOUND_FULLVOLUME	80

#define		SOUND_LOOPATTENUATE	0.003

int			s_registration_sequence;

channel_t   channels[MAX_CHANNELS];

qboolean	snd_initialized = false;
int			sound_started=0;

dma_t		dma;

vec3_t		listener_origin;
vec3_t		listener_forward;
vec3_t		listener_right;
vec3_t		listener_up;

qboolean	s_registering;

int			soundtime;		// sample PAIRS
int   		paintedtime; 	// sample PAIRS

// during registration it is possible to have more sounds
// than could actually be referenced during gameplay,
// because we don't want to free anything until we are
// sure we won't need it.
#define		MAX_SFX		(MAX_SOUNDS*2)
sfx_t		known_sfx[MAX_SFX];
int			num_sfx;

#define		MAX_PLAYSOUNDS	128
playsound_t	s_playsounds[MAX_PLAYSOUNDS];
playsound_t	s_freeplays;
playsound_t	s_pendingplays;

int			s_beginofs;

cvar_t		*s_volume;
cvar_t		*s_testsound;
cvar_t		*s_loadas8bit;
cvar_t		*s_khz;
cvar_t		*s_show;
cvar_t		*s_mixahead;
cvar_t		*s_primary;

// KP-PORT: retail S_Init
// (kingpin.exe @ 0x43b270, decomp/engine/client__snd_dma.c/0043B270_
// S_Init.c) registers these 4 reverb/echo cvars and a physical-memory
// probe cvar that gates the s_khz/s_loadas8bit quality defaults - none
// of the 5 existed in this port before. See S_Init below for how they are used.
cvar_t		*s_reverb_delay;
cvar_t		*s_reverb_count;
cvar_t		*s_reverb_volscale;
cvar_t		*s_reverb_test;
cvar_t		*cl_physical_memory;


int		s_rawend;
portable_samplepair_t	s_rawsamples[MAX_RAW_SAMPLES];


// ====================================================================
// User-setable variables
// ====================================================================


void S_SoundInfo_f(void)
{
	if (!sound_started)
	{
		Com_Printf ("sound system not started\n");
		return;
	}
	
    Com_Printf("%5d stereo\n", dma.channels - 1);
    Com_Printf("%5d samples\n", dma.samples);
    Com_Printf("%5d samplepos\n", dma.samplepos);
    Com_Printf("%5d samplebits\n", dma.samplebits);
    Com_Printf("%5d submission_chunk\n", dma.submission_chunk);
    Com_Printf("%5d speed\n", dma.speed);
    Com_Printf("0x%x dma buffer\n", dma.buffer);
}



/*
================
S_Init
================
*/
void S_Init (void)
{
	cvar_t	*cv;

	Com_Printf("\n------- sound initialization -------\n");

	cv = Cvar_Get ("s_initsound", "1", 0);
	if (!cv->value)
		Com_Printf ("not initializing.\n");
	else
	{
		s_volume = Cvar_Get ("s_volume", "0.7", CVAR_ARCHIVE);
		// KP-PORT: retail's real
		// S_Init picks these defaults from detected physical RAM (>=128MB ->
		// 22kHz/16-bit, else 11kHz/8-bit force-set) - this port previously
		// hardcoded the low-quality branch unconditionally, a real default-
		// audio-quality regression on any real/modern machine (always well
		// over 128MB). cl_physical_memory is populated here from a
		// real Win32 GlobalMemoryStatus() query (this port is Windows-only
		// per its build; guarded for safety in case of a non-Win32 build).
#ifdef _WIN32
		{
			MEMORYSTATUS kp_memstat;
			GlobalMemoryStatus (&kp_memstat);
			cl_physical_memory = Cvar_Get ("cl_physical_memory",
				va("%d", (int)(kp_memstat.dwTotalPhys / (1024*1024))), 0);
		}
#else
		cl_physical_memory = Cvar_Get ("cl_physical_memory", "128", 0);
#endif

		if (cl_physical_memory->value >= 128.0)
		{
			// PATCH (community patch v1.21p12, 0x0043B2DF/0x0043B344): not
			// archived ("sound quality is always high", hidden cvars not saved)
			s_loadas8bit = Cvar_Get ("s_loadas8bit", "0", 0);
			s_khz = Cvar_Get ("s_khz", "22", 0);
		}
		else
		{
			s_loadas8bit = Cvar_Get ("s_loadas8bit", "1", CVAR_ARCHIVE);
			s_khz = Cvar_Get ("s_khz", "11", CVAR_ARCHIVE);
			Cvar_ForceSet ("s_loadas8bit", "1");
			Cvar_ForceSet ("s_khz", "11");
		}
		s_mixahead = Cvar_Get ("s_mixahead", "0.2", CVAR_ARCHIVE);
		s_show = Cvar_Get ("s_show", "0", 0);
		s_testsound = Cvar_Get ("s_testsound", "0", 0);
		s_primary = Cvar_Get ("s_primary", "0", 0);	// win32 specific; PATCH (0x0043B39F): not archived

		// KP-PORT: retail's real
		// S_Init (kingpin.exe @ 0x43b270) also registers these 4 reverb/echo
		// cvars. s_reverb_test defaults to "0" (off) in retail too; it is
		// switched by CL_ReverbTest (cl_view.c) and gates the echo mixing in
		// S_PaintChannels (decomp/engine/client__snd_mix.c/
		// 0043D230_S_PaintChannels.c, see snd_mix.c).
		s_reverb_delay = Cvar_Get ("s_reverb_delay", "1500", 0);
		s_reverb_count = Cvar_Get ("s_reverb_count", "4", 0);
		s_reverb_volscale = Cvar_Get ("s_reverb_volscale", "0.4", 0);
		s_reverb_test = Cvar_Get ("s_reverb_test", "0", 0);

		Cmd_AddCommand("play", S_Play);
		Cmd_AddCommand("stopsound", S_StopAllSounds);
		Cmd_AddCommand("soundlist", S_SoundList);
		// PATCH (community patch v1.21p12, 0x0043B45A): the retail debug command
		// "soundlistout" is no longer added
		(void)S_SoundListOut_f;
		Cmd_AddCommand("soundinfo", S_SoundInfo_f);

		if (!SNDDMA_Init())
			return;

		S_InitScaletable ();

		sound_started = 1;
		num_sfx = 0;

		soundtime = 0;
		paintedtime = 0;

		Com_Printf ("sound sampling rate: %i\n", dma.speed);

		S_StopAllSounds ();
	}

	Com_Printf("------------------------------------\n");
}


// =======================================================================
// Shutdown sound engine
// =======================================================================

void S_Shutdown(void)
{
	int		i;
	sfx_t	*sfx;

	if (!sound_started)
		return;

	SNDDMA_Shutdown();

	sound_started = 0;

	Cmd_RemoveCommand("play");
	Cmd_RemoveCommand("stopsound");
	Cmd_RemoveCommand("soundlist");
	Cmd_RemoveCommand("soundlistout");
	Cmd_RemoveCommand("soundinfo");

	// free all sounds
	for (i=0, sfx=known_sfx ; i < num_sfx ; i++,sfx++)
	{
		if (!sfx->name[0])
			continue;
		if (sfx->cache)
			Z_Free (sfx->cache);
		memset (sfx, 0, sizeof(*sfx));
	}

	num_sfx = 0;
}


// =======================================================================
// Load a sound
// =======================================================================

/*
==================
S_FindName

==================
*/
void S_ClearModelSoundCache (void);	// PATCH, below

sfx_t *S_FindName (char *name, qboolean create)
{
	int		i;
	sfx_t	*sfx;

	if (!name)
		Com_Error (ERR_FATAL, "S_FindName: NULL\n");
	if (!name[0])
		Com_Error (ERR_FATAL, "S_FindName: empty name\n");

	// KP-PORT (as Yamagi): sound names come from the server; a bad one
	// is skipped with a warning instead of ending the game
	if (strlen(name) >= MAX_QPATH)
	{
		Com_Printf ("S_FindName: sound name too long: %s\n", name);
		return NULL;
	}

	// see if already loaded
	for (i=0 ; i < num_sfx ; i++)
		if (!strcmp(known_sfx[i].name, name))
		{
			return &known_sfx[i];
		}

	if (!create)
		return NULL;

	// find a free sfx
	for (i=0 ; i < num_sfx ; i++)
		if (!known_sfx[i].name[0])
//			registration_sequence < s_registration_sequence)
			break;

	if (i == num_sfx)
	{
		if (num_sfx == MAX_SFX)
		{
			Com_Printf ("S_FindName: out of sfx_t, %s not loaded\n", name);	// KP-PORT: was fatal
			return NULL;
		}
		num_sfx++;
	}
	
	sfx = &known_sfx[i];
	memset (sfx, 0, sizeof(*sfx));
	Q_strlcpy (sfx->name, name, sizeof(sfx->name));
	sfx->registration_sequence = s_registration_sequence;
	
	return sfx;
}


/*
==================
S_AliasName

==================
*/
sfx_t *S_AliasName (char *aliasname, char *truename)
{
	sfx_t	*sfx;
	char	*s;
	int		i;

	s = Z_Malloc (MAX_QPATH);
	Q_strlcpy (s, truename, MAX_QPATH);

	// find a free sfx
	for (i=0 ; i < num_sfx ; i++)
		if (!known_sfx[i].name[0])
			break;

	if (i == num_sfx)
	{
		if (num_sfx == MAX_SFX)
		{
			Com_Printf ("S_AliasName: out of sfx_t, %s not loaded\n", aliasname);	// KP-PORT: was fatal
			Z_Free (s);
			return NULL;
		}
		num_sfx++;
	}
	
	sfx = &known_sfx[i];
	memset (sfx, 0, sizeof(*sfx));
	Q_strlcpy (sfx->name, aliasname, sizeof(sfx->name));
	sfx->registration_sequence = s_registration_sequence;
	sfx->truename = s;

	return sfx;
}


/*
=====================
S_BeginRegistration

=====================
*/
void S_BeginRegistration (void)
{
	s_registration_sequence++;
	s_registering = true;
	S_ClearModelSoundCache ();	// PATCH (community patch v1.21p12, P:sub_110115D6)
}

/*
==================
S_RegisterSound

==================
*/
sfx_t *S_RegisterSound (char *name)
{
	sfx_t	*sfx;

	if (!sound_started)
		return NULL;

	sfx = S_FindName (name, true);
	if (!sfx)
		return NULL;
	sfx->registration_sequence = s_registration_sequence;

	if (!s_registering)
		S_LoadSound (sfx);

	return sfx;
}


/*
=====================
S_EndRegistration

=====================
*/
void S_EndRegistration (void)
{
	int		i;
	sfx_t	*sfx;
	int		size;

	// free any sounds not from this registration sequence
	for (i=0, sfx=known_sfx ; i < num_sfx ; i++,sfx++)
	{
		if (!sfx->name[0])
			continue;
		if (sfx->registration_sequence != s_registration_sequence)
		{	// don't need this sound
			if (sfx->cache)	// it is possible to have a leftover
				Z_Free (sfx->cache);	// from a server that didn't finish loading
			memset (sfx, 0, sizeof(*sfx));
		}
		else
		{	// make sure it is paged in
			if (sfx->cache)
			{
				size = sfx->cache->length*sfx->cache->width;
				Com_PageInMemory ((byte *)sfx->cache, size);
			}
		}

	}

	// load everything in
	for (i=0, sfx=known_sfx ; i < num_sfx ; i++,sfx++)
	{
		if (!sfx->name[0])
			continue;
		S_LoadSound (sfx);
	}

	s_registering = false;
}


//=============================================================================

/*
=================
S_PickChannel
=================
*/
channel_t *S_PickChannel(int entnum, int entchannel)
{
    int			ch_idx;
    int			first_to_die;
    int			life_left;
	channel_t	*ch;

	if (entchannel<0)
		Com_Error (ERR_DROP, "S_PickChannel: entchannel<0");

// Check for replacement sound, or find the best one to replace
    first_to_die = -1;
    life_left = 0x7fffffff;
    for (ch_idx=0 ; ch_idx < MAX_CHANNELS ; ch_idx++)
    {
		if (entchannel != 0		// channel 0 never overrides
		&& channels[ch_idx].entnum == entnum
		&& channels[ch_idx].entchannel == entchannel)
		{	// always override sound from same entity
			first_to_die = ch_idx;
			break;
		}

		// don't let monster sounds override player sounds
		if (channels[ch_idx].entnum == cl.playernum+1 && entnum != cl.playernum+1 && channels[ch_idx].sfx)
			continue;

		if (channels[ch_idx].end - paintedtime < life_left)
		{
			life_left = channels[ch_idx].end - paintedtime;
			first_to_die = ch_idx;
		}
   }

	if (first_to_die == -1)
		return NULL;

	ch = &channels[first_to_die];
	S_FreePitchedSfx (ch->sfx);		// KP-PORT: retail S_PickChannel 0x43B7B0
	memset (ch, 0, sizeof(*ch));

    return ch;
}       

/*
=================
S_SpatializeOrigin

Used for spatializing channels and autosounds
=================
*/
void S_SpatializeOrigin (vec3_t origin, float master_vol, float dist_mult, int *left_vol, int *right_vol)
{
    vec_t		dot;
    vec_t		dist;
    vec_t		lscale, rscale, scale;
    vec3_t		source_vec;

	if (cls.state != ca_active)
	{
		*left_vol = *right_vol = 255;
		return;
	}

// calculate stereo seperation and distance attenuation
	VectorSubtract(origin, listener_origin, source_vec);

	dist = VectorNormalize(source_vec);
	dist -= SOUND_FULLVOLUME;
	if (dist < 0)
		dist = 0;			// close enough to be at full volume
	dist *= dist_mult;		// different attenuation levels
	
	dot = DotProduct(listener_right, source_vec);

	if (dma.channels == 1 || !dist_mult)
	{ // no attenuation = no spatialization
		rscale = 1.0;
		lscale = 1.0;
	}
	else
	{
		rscale = 0.5 * (1.0 + dot);
		lscale = 0.5*(1.0 - dot);
	}

	// add in distance effect
	scale = (1.0 - dist) * rscale;
	*right_vol = (int) (master_vol * scale);
	if (*right_vol < 0)
		*right_vol = 0;

	scale = (1.0 - dist) * lscale;
	*left_vol = (int) (master_vol * scale);
	if (*left_vol < 0)
		*left_vol = 0;

	// KP-PORT: retail's real
	// S_SpatializeOrigin (kingpin.exe @ 0x43b8a0, decomp/engine/
	// client__snd_dma.c/0043B8A0_S_SpatializeOrigin.c) boosts the quieter
	// stereo channel into the louder one whenever a sound is nearly
	// centered (|dot| < 0.3, dot != 0.0 exactly) so a source panned just
	// slightly off-axis doesn't get thinned out between channels. Stock
	// Quake II has no such correction.
	// dot == 0.0 exactly (dead center) is intentionally left uncorrected,
	// matching retail's branch structure exactly (an if/else on the same
	// condition, not two independent checks).
	// PATCH (community patch v1.21p12, 0x0043B9CF): the boost above is
	// skipped -- it could double the volume (clipping) and pan oddly:
	// "distortion and panning of non-attenuated sounds". Kept for reference.
	if (0)
	{
		if (dot <= -0.3 || dot >= 0.0)
		{
			if (dot > 0.0 && dot < 0.3)
				*right_vol += *left_vol;
		}
		else
		{
			*left_vol += *right_vol;
		}
	}
}

/*
=================
S_Spatialize
=================
*/
void S_Spatialize(channel_t *ch)
{
	vec3_t		origin;

	// anything coming from the view entity will always be full volume
	if (ch->entnum == cl.playernum+1)
	{
		ch->leftvol = ch->master_vol;
		ch->rightvol = ch->master_vol;
		return;
	}

	if (ch->fixed_origin)
	{
		VectorCopy (ch->origin, origin);
	}
	else
		CL_GetEntitySoundOrigin (ch->entnum, origin);

	S_SpatializeOrigin (origin, ch->master_vol, ch->dist_mult, &ch->leftvol, &ch->rightvol);
}           


/*
=================
S_AllocPlaysound
=================
*/
playsound_t *S_AllocPlaysound (void)
{
	playsound_t	*ps;

	ps = s_freeplays.next;
	if (ps == &s_freeplays)
		return NULL;		// no free playsounds

	// unlink from freelist
	ps->prev->next = ps->next;
	ps->next->prev = ps->prev;
	
	return ps;
}


/*
=================
S_FreePlaysound
=================
*/
void S_FreePlaysound (playsound_t *ps)
{
	// unlink from channel
	ps->prev->next = ps->next;
	ps->next->prev = ps->prev;

	// add to free list
	ps->next = s_freeplays.next;
	s_freeplays.next->prev = ps;
	ps->prev = &s_freeplays;
	s_freeplays.next = ps;
}



/*
===============
S_IssuePlaysound

Take the next playsound and begin it on the channel
This is never called directly by S_Play*, but only
by the update loop.
===============
*/
void S_IssuePlaysound (playsound_t *ps)
{
	channel_t	*ch;
	sfxcache_t	*sc;

	if (s_show->value)
		Com_Printf ("Issue %i\n", ps->begin);
	// pick a channel to play on
	// PATCH (community patch v1.21p12, P:sub_11011899): no channel for a sound
	// whose sfx has no name (freed / failed load)
	if (!ps->sfx || !ps->sfx->name[0])
		ch = NULL;
	else
		ch = S_PickChannel(ps->entnum, ps->entchannel);
	if (!ch)
	{
		S_FreePitchedSfx (ps->sfx);	// KP-PORT: the pitched copy would leak otherwise
		S_FreePlaysound (ps);
		return;
	}

	// spatialize
	if (ps->attenuation == ATTN_STATIC)
		ch->dist_mult = ps->attenuation * 0.001;
	else
		ch->dist_mult = ps->attenuation * 0.0005;
	ch->master_vol = ps->volume;
	ch->entnum = ps->entnum;
	ch->entchannel = ps->entchannel;
	ch->sfx = ps->sfx;
	VectorCopy (ps->origin, ch->origin);
	ch->fixed_origin = ps->fixed_origin;

	S_Spatialize(ch);

	ch->pos = 0;
	sc = S_LoadSound (ch->sfx);
    ch->end = paintedtime + sc->length;

	// free the playsound
	S_FreePlaysound (ps);
}

/*
PATCH (community patch v1.21p12, P:sub_11011412): "custom model sounds"
(s_models, default 1). A player's '*' sound is looked up as
players/<model>/<sound> (for a numbered sound ending in 2..9 the '1'
variant is tried too), falling back to the retail
sound/actors/player/(fe)male/<sound>. Results are cached per registration.
*/
#define	KP_MODELSND_CACHE	512
static struct
{
	char	key[64];		// <model>/<sound>
	char	name[64];		// what S_FindName gets
} kp_modelsnd[KP_MODELSND_CACHE];
static int	kp_num_modelsnd;

void S_ClearModelSoundCache (void)
{
	kp_num_modelsnd = 0;
}

struct sfx_s *S_RegisterSexedSound (entity_state_t *ent, char *base)
{
	int				n, i;
	char			*p;
	FILE			*f;
	char			model[MAX_QPATH];
	char			key[64];
	char			name[64];
	char			*family;
	static cvar_t	*s_models;

	// determine what model the client is using
	model[0] = 0;
	n = CS_PLAYERSKINS + ent->number - 1;
	if (cl.configstrings[n][0])
	{
		p = strchr(cl.configstrings[n], '\\');
		if (p)
		{
			p += 1;
			Q_strncpyz(model, p, sizeof(model));
			p = strchr(model, '/');
			if (p)
				*p = 0;
		}
	}
	// if we can't figure it out, they're male
	if (!model[0])
		Q_strlcpy(model, "male", sizeof(model));

	// KP-PORT: retail (S_RegisterSexedSound 0x0043BC4D) plays
	// sound/actors/player/female/... for any model name containing
	// "female", sound/actors/player/male/... otherwise. (The port used to
	// build "#actors/player/<family>/..." here, which never exists under
	// that name, so every player -- female ones included -- was aliased to
	// the male sounds.)
	family = strstr (model, "female") ? "female" : "male";

	if (!s_models)
		s_models = Cvar_Get ("s_models", "1", CVAR_ARCHIVE);
	if (!s_models->value)
	{
		Com_sprintf (name, sizeof(name), "actors/player/%s/%s", family, base+1);
		return S_FindName (name, true);
	}

	Com_sprintf (key, sizeof(key), "%s/%s", model, base+1);
	for (i = 0; i < kp_num_modelsnd; i++)
		if (!strcmp (kp_modelsnd[i].key, key))
			return S_FindName (kp_modelsnd[i].name, true);

	Com_sprintf (name, sizeof(name), "#players/%s", key);
	FS_FOpenFile (name + 1, &f);
	if (!f)
	{
		p = strrchr (name, '.');
		if (p && p > name && p[-1] > '1' && p[-1] <= '9')
		{
			p[-1] = '1';
			FS_FOpenFile (name + 1, &f);
		}
	}
	if (f)
		FS_FCloseFile (f);
	else
		Com_sprintf (name, sizeof(name), "actors/player/%s/%s", family, base+1);

	if (kp_num_modelsnd < KP_MODELSND_CACHE)
	{
		Q_strlcpy (kp_modelsnd[kp_num_modelsnd].key, key, sizeof(kp_modelsnd[kp_num_modelsnd].key));		// both < 64 (Com_sprintf)
		Q_strlcpy (kp_modelsnd[kp_num_modelsnd].name, name, sizeof(kp_modelsnd[kp_num_modelsnd].name));
		kp_num_modelsnd++;
	}
	return S_FindName (name, true);
}


// =======================================================================
// Start a sound effect
// =======================================================================

/*
====================
S_StartSound

Validates the parms and ques the sound up
if pos is NULL, the sound will be dynamically sourced from the entity
Entchannel 0 will never override a playing sound
====================
*/
/*
====================
S_CreatePitchedSfx / S_FreePitchedSfx

KP-PORT: retail sub_43CC30. A voice sound with a pitch other than 1 gets a
private sfx_t + sfxcache_t resampled from the cached 16-bit data (reading it
as if recorded at speed*pitch), so it plays higher/lower and shorter/longer.
The copy is owned by the playsound, then by the channel, and freed when the
channel stops (S_PaintChannels) or is taken over (S_PickChannel).
====================
*/
static sfx_t *S_CreatePitchedSfx (sfx_t *sfx, sfxcache_t *sc, float pitch)
{
	sfx_t		*p;
	sfxcache_t	*nc;
	int			outlen;

	outlen = (int)(sc->length / pitch) + 4;	// slack for ResampleSfx's float rounding
	p = Z_Malloc (sizeof(sfx_t));
	nc = Z_Malloc (sizeof(sfxcache_t) + outlen * sc->width);
	p->cache = nc;
	nc->length = sc->length;
	nc->loopstart = sc->loopstart;
	ResampleSfx (p, (int)(sc->speed * pitch), sc->width, sc->data);
	// PATCH (community patch v1.21p12, P:sub_1101192B): ResampleSfx treats 8-bit
	// input as unsigned WAV data, but the cache is already signed -- flip the
	// sign bit back so pitched 8-bit sounds are not garbled
	if (sc->width == 1)
	{
		int	k;

		for (k = 0; k < nc->length; k++)
			((byte *)nc->data)[k] ^= 0x80;
	}
	nc->stereo = sc->stereo;
	Q_strlcpy (p->name, sfx->name, sizeof(p->name));
	p->registration_sequence = sfx->registration_sequence;
	p->pitch = pitch;
	return p;
}

void S_FreePitchedSfx (sfx_t *sfx)
{
	if (!sfx || sfx->pitch == 0 || sfx->pitch == 1)
		return;
	Z_Free (sfx->cache);
	Z_Free (sfx);
}

void S_StartSound(vec3_t origin, int entnum, int entchannel, sfx_t *sfx, float fvol, float attenuation, float timeofs)
{
	sfxcache_t	*sc;
	int			vol;
	playsound_t	*ps, *sort;
	int			start;

	if (!sound_started)
		return;

	// PATCH (community patch v1.21p12, 0x0043BCB0 -> P:0x11014F74): no sounds
	// while a demo rewind replays
	{
		extern qboolean	cl_demorewinding;

		if (cl_demorewinding)
			return;
	}

	if (!sfx)
		return;

	if (sfx->name[0] == '*')
		sfx = S_RegisterSexedSound(&cl_entities[entnum].current, sfx->name);
	if (!sfx)
		return;		// KP-PORT: S_FindName can fail now

	// make sure the sound is loaded
	sc = S_LoadSound (sfx);
	if (!sc)
		return;		// couldn't load the sound's data

	vol = fvol*255;

	// make the playsound_t
	ps = S_AllocPlaysound ();
	if (!ps)
		return;

	// KP-PORT: retail S_StartSound 0x43BCB0 -- a negative timeofs is a voice
	// pitch (svc_sound flag 0x20). Only 16-bit sounds are pitched; the copy
	// is made here and handed to the channel. Pitched sounds start at once.
	if (timeofs < 0)	// PATCH (0x0043BD2D): 8-bit sounds are pitched too (retail: 16-bit only)
	{
		float	pitch = -timeofs;

		if (pitch != 0 && pitch != 1)
			sfx = S_CreatePitchedSfx (sfx, sc, pitch);
	}
	if (timeofs < 0)
		timeofs = 0;

	if (origin)
	{
		VectorCopy (origin, ps->origin);
		ps->fixed_origin = true;
		// PATCH (community patch v1.21p12, P:sub_11011964): a sound started by
		// a bmodel (solid 31) that is in the current frame follows the entity
		// (CL_GetEntitySoundOrigin) instead of staying where it started --
		// "the sound of moving bmodels is heard in the wrong position"
		if (entnum > 0 && entnum < MAX_EDICTS - 1
			&& cl_entities[entnum].serverframe == cl.frame.serverframe
			&& cl_entities[entnum].current.solid == 31)
			ps->fixed_origin = false;
	}
	else
		ps->fixed_origin = false;

	ps->entnum = entnum;
	ps->entchannel = entchannel;
	ps->attenuation = attenuation;
	ps->volume = vol;
	ps->sfx = sfx;

	// drift s_beginofs
	start = cl.frame.servertime * 0.001 * dma.speed + s_beginofs;
	if (start < paintedtime)
	{
		start = paintedtime;
		s_beginofs = start - (cl.frame.servertime * 0.001 * dma.speed);
	}
	else if (start > paintedtime + 0.3 * dma.speed)
	{
		start = paintedtime + 0.1 * dma.speed;
		s_beginofs = start - (cl.frame.servertime * 0.001 * dma.speed);
	}
	else
	{
		s_beginofs-=10;
	}

	if (!timeofs)
		ps->begin = paintedtime;
	else
		ps->begin = start + timeofs * dma.speed;

	// sort into the pending sound list
	for (sort = s_pendingplays.next ; 
		sort != &s_pendingplays && sort->begin < ps->begin ;
		sort = sort->next)
			;

	ps->next = sort;
	ps->prev = sort->prev;

	ps->next->prev = ps;
	ps->prev->next = ps;
}


/*
==================
S_StartLocalSound
==================
*/
void S_StartLocalSound (char *sound)
{
	sfx_t	*sfx;

	if (!sound_started)
		return;
		
	sfx = S_RegisterSound (sound);
	if (!sfx)
	{
		Com_Printf ("S_StartLocalSound: can't cache %s\n", sound);
		return;
	}
	S_StartSound (NULL, cl.playernum+1, 0, sfx, 1, 1, 0);
}


/*
==================
S_ClearBuffer
==================
*/
void S_ClearBuffer (void)
{
	int		clear;
		
	if (!sound_started)
		return;

	s_rawend = 0;

	if (dma.samplebits == 8)
		clear = 0x80;
	else
		clear = 0;

	SNDDMA_BeginPainting ();
	if (dma.buffer)
		memset(dma.buffer, clear, dma.samples * dma.samplebits/8);
	SNDDMA_Submit ();
}

/*
==================
S_StopAllSounds
==================
*/
/*
==================
S_FlushSounds

PATCH (community patch v1.21p12, P:sub_1100D247): after a game directory
change -- stop everything and drop the loaded sound data so the next play
loads it from the new search path (replaces snd_restart)
==================
*/
void S_FlushSounds (void)
{
	int		i;
	sfx_t	*sfx;

	if (!sound_started)
		return;
	S_StopAllSounds ();
	for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++)
	{
		if (sfx->name[0] && sfx->cache)
		{
			Z_Free (sfx->cache);
			sfx->cache = NULL;
		}
	}
	S_ClearModelSoundCache ();
}

void S_StopAllSounds(void)
{
	int		i;

	if (!sound_started)
		return;

	// KP-PORT: release pitched voice copies still owned by pending
	// playsounds and channels before the tables are wiped
	{
		playsound_t	*ps;

		for (ps = s_pendingplays.next ; ps && ps != &s_pendingplays ; ps = ps->next)
			S_FreePitchedSfx (ps->sfx);
		for (i=0 ; i<MAX_CHANNELS ; i++)
			S_FreePitchedSfx (channels[i].sfx);
	}

	// clear all the playsounds
	memset(s_playsounds, 0, sizeof(s_playsounds));
	s_freeplays.next = s_freeplays.prev = &s_freeplays;
	s_pendingplays.next = s_pendingplays.prev = &s_pendingplays;

	for (i=0 ; i<MAX_PLAYSOUNDS ; i++)
	{
		s_playsounds[i].prev = &s_freeplays;
		s_playsounds[i].next = s_freeplays.next;
		s_playsounds[i].prev->next = &s_playsounds[i];
		s_playsounds[i].next->prev = &s_playsounds[i];
	}

	// clear all the channels
	memset(channels, 0, sizeof(channels));

	S_ClearBuffer ();
}

/*
==================
S_AddLoopSounds

Entities with a ->sound field will generated looped sounds
that are automatically started, stopped, and merged together
as the entities are sent to the client
==================
*/
// PATCH (community patch v1.21p12, P:sub_11011A5D in S_AddLoopSounds): loop
// sounds are placed with CL_GetEntitySoundOrigin, so a bmodel's loop sound
// (entity origin 0,0,0) comes from the model instead of the map origin.
static float *KP_LoopSoundOrigin (entity_state_t *ent)
{
	static vec3_t	org;

	CL_GetEntitySoundOrigin (ent->number, org);
	return org;
}

void S_AddLoopSounds (void)
{
	int			i, j;
	int			sounds[MAX_EDICTS];
	int			left, right, left_total, right_total;
	channel_t	*ch;
	sfx_t		*sfx;
	sfxcache_t	*sc;
	int			num;
	entity_state_t	*ent;

	if (cl_paused->value)
		return;

	if (cls.state != ca_active)
		return;

	if (!cl.sound_prepped)
		return;

	for (i=0 ; i<cl.frame.num_entities ; i++)
	{
		num = (cl.frame.parse_entities + i)&(MAX_PARSE_ENTITIES-1);
		ent = &cl_parse_entities[num];
		sounds[i] = ent->sound;
	}

	for (i=0 ; i<cl.frame.num_entities ; i++)
	{
		if (!sounds[i])
			continue;

		sfx = cl.sound_precache[sounds[i]];
		if (!sfx)
			continue;		// bad sound effect
		sc = sfx->cache;
		if (!sc)
		{
			// retail (0x43C040) loads a loop sound that is not in memory
			// (e.g. after a flush) instead of leaving it silent
			S_LoadSound (sfx);
			sc = sfx->cache;
		}
		if (!sc)
			continue;

		num = (cl.frame.parse_entities + i)&(MAX_PARSE_ENTITIES-1);
		ent = &cl_parse_entities[num];

		// find the total contribution of all sounds of this type
		S_SpatializeOrigin (KP_LoopSoundOrigin (ent), 255.0, SOUND_LOOPATTENUATE,
			&left_total, &right_total);
		for (j=i+1 ; j<cl.frame.num_entities ; j++)
		{
			if (sounds[j] != sounds[i])
				continue;
			sounds[j] = 0;	// don't check this again later

			num = (cl.frame.parse_entities + j)&(MAX_PARSE_ENTITIES-1);
			ent = &cl_parse_entities[num];

			S_SpatializeOrigin (KP_LoopSoundOrigin (ent), 255.0, SOUND_LOOPATTENUATE, 
				&left, &right);
			left_total += left;
			right_total += right;
		}

		if (left_total == 0 && right_total == 0)
			continue;		// not audible

		// allocate a channel
		ch = S_PickChannel(0, 0);
		if (!ch)
			return;

		if (left_total > 255)
			left_total = 255;
		if (right_total > 255)
			right_total = 255;
		ch->leftvol = left_total;
		ch->rightvol = right_total;
		ch->autosound = true;	// remove next frame
		ch->sfx = sfx;
		ch->pos = paintedtime % sc->length;
		ch->end = paintedtime + sc->length - ch->pos;
	}
}

//=============================================================================

/*
============
S_RawSamples

Cinematic streaming and voice over network
============
*/
void S_RawSamples (int samples, int rate, int width, int channels, byte *data)
{
	int		i;
	int		src, dst;
	float	scale;

	if (!sound_started)
		return;

	if (s_rawend < paintedtime)
		s_rawend = paintedtime;
	scale = (float)rate / dma.speed;

//Com_Printf ("%i < %i < %i\n", soundtime, paintedtime, s_rawend);
	if (channels == 2 && width == 2)
	{
		if (scale == 1.0)
		{	// optimized case
			for (i=0 ; i<samples ; i++)
			{
				dst = s_rawend&(MAX_RAW_SAMPLES-1);
				s_rawend++;
				s_rawsamples[dst].left =
				    LittleShort(((short *)data)[i*2]) << 8;
				s_rawsamples[dst].right =
				    LittleShort(((short *)data)[i*2+1]) << 8;
			}
		}
		else
		{
			for (i=0 ; ; i++)
			{
				src = i*scale;
				if (src >= samples)
					break;
				dst = s_rawend&(MAX_RAW_SAMPLES-1);
				s_rawend++;
				s_rawsamples[dst].left =
				    LittleShort(((short *)data)[src*2]) << 8;
				s_rawsamples[dst].right =
				    LittleShort(((short *)data)[src*2+1]) << 8;
			}
		}
	}
	else if (channels == 1 && width == 2)
	{
		for (i=0 ; ; i++)
		{
			src = i*scale;
			if (src >= samples)
				break;
			dst = s_rawend&(MAX_RAW_SAMPLES-1);
			s_rawend++;
			s_rawsamples[dst].left =
			    LittleShort(((short *)data)[src]) << 8;
			s_rawsamples[dst].right =
			    LittleShort(((short *)data)[src]) << 8;
		}
	}
	else if (channels == 2 && width == 1)
	{
		for (i=0 ; ; i++)
		{
			src = i*scale;
			if (src >= samples)
				break;
			dst = s_rawend&(MAX_RAW_SAMPLES-1);
			s_rawend++;
			s_rawsamples[dst].left =
			    ((char *)data)[src*2] << 16;
			s_rawsamples[dst].right =
			    ((char *)data)[src*2+1] << 16;
		}
	}
	else if (channels == 1 && width == 1)
	{
		for (i=0 ; ; i++)
		{
			src = i*scale;
			if (src >= samples)
				break;
			dst = s_rawend&(MAX_RAW_SAMPLES-1);
			s_rawend++;
			s_rawsamples[dst].left =
			    (((byte *)data)[src]-128) << 16;
			s_rawsamples[dst].right = (((byte *)data)[src]-128) << 16;
		}
	}
}

//=============================================================================

/*
============
S_Update

Called once each time through the main loop
============
*/
void S_Update(vec3_t origin, vec3_t forward, vec3_t right, vec3_t up)
{
	int			i;
	int			total;
	channel_t	*ch;
	channel_t	*combine;

	if (!sound_started)
		return;

	// if the laoding plaque is up, clear everything
	// out to make sure we aren't looping a dirty
	// dma buffer while loading
	if (cls.disable_screen)
	{
		S_ClearBuffer ();
		return;
	}

	// rebuild scale tables if volume is modified
	if (s_volume->modified)
		S_InitScaletable ();

	VectorCopy(origin, listener_origin);
	VectorCopy(forward, listener_forward);
	VectorCopy(right, listener_right);
	VectorCopy(up, listener_up);

	combine = NULL;

	// update spatialization for dynamic sounds	
	ch = channels;
	for (i=0 ; i<MAX_CHANNELS; i++, ch++)
	{
		if (!ch->sfx)
			continue;
		if (ch->autosound)
		{	// autosounds are regenerated fresh each frame
			memset (ch, 0, sizeof(*ch));
			continue;
		}
		S_Spatialize(ch);         // respatialize channel
		if (!ch->leftvol && !ch->rightvol)
		{
			memset (ch, 0, sizeof(*ch));
			continue;
		}
	}

	// add loopsounds
	S_AddLoopSounds ();

	//
	// debugging output
	//
	if (s_show->value)
	{
		total = 0;
		ch = channels;
		for (i=0 ; i<MAX_CHANNELS; i++, ch++)
			if (ch->sfx && (ch->leftvol || ch->rightvol) )
			{
				Com_Printf ("%3i %3i %s\n", ch->leftvol, ch->rightvol, ch->sfx->name);
				total++;
			}
		
		Com_Printf ("----(%i)---- painted: %i\n", total, paintedtime);
	}

// mix some sound
	S_Update_();
}

void GetSoundtime(void)
{
	int		samplepos;
	static	int		buffers;
	static	int		oldsamplepos;
	int		fullsamples;
	
	fullsamples = dma.samples / dma.channels;

// it is possible to miscount buffers if it has wrapped twice between
// calls to S_Update.  Oh well.
	samplepos = SNDDMA_GetDMAPos();

	if (samplepos < oldsamplepos)
	{
		buffers++;					// buffer wrapped
		
		if (paintedtime > 0x40000000)
		{	// time to chop things off to avoid 32 bit limits
			buffers = 0;
			paintedtime = fullsamples;
			S_StopAllSounds ();
		}
	}
	oldsamplepos = samplepos;

	soundtime = buffers*fullsamples + samplepos/dma.channels;
}


void S_Update_(void)
{
	unsigned        endtime;
	int				samps;

	if (!sound_started)
		return;

	SNDDMA_BeginPainting ();

	if (!dma.buffer)
		return;

// Updates DMA time
	GetSoundtime();

// check to make sure that we haven't overshot
	if (paintedtime < soundtime)
	{
		Com_DPrintf ("S_Update_ : overflow\n");
		paintedtime = soundtime;
	}

// mix ahead of current position
	endtime = soundtime + s_mixahead->value * dma.speed;
//endtime = (soundtime + 4096) & ~4095;

	// mix to an even submission block size
	endtime = (endtime + dma.submission_chunk-1)
		& ~(dma.submission_chunk-1);
	samps = dma.samples >> (dma.channels-1);
	if (endtime - soundtime > samps)
		endtime = soundtime + samps;

	S_PaintChannels (endtime);

	SNDDMA_Submit ();
}

/*
===============================================================================

console functions

===============================================================================
*/

void S_Play(void)
{
	int 	i;
	char name[256];
	sfx_t	*sfx;
	
	i = 1;
	while (i<Cmd_Argc())
	{
		if (!strrchr(Cmd_Argv(i), '.'))
		{
			Q_strlcpy(name, Cmd_Argv(i), sizeof(name));
			Q_strlcat(name, ".wav", sizeof(name));
		}
		else
			Q_strlcpy(name, Cmd_Argv(i), sizeof(name));
		sfx = S_RegisterSound(name);
		S_StartSound(NULL, cl.playernum+1, 0, sfx, 1.0, 1.0, 0);
		i++;
	}
}

/*
==================
S_SoundListOut_f

KP-PORT: retail 0x43C900 -- level-design helper: writes every sound
registered for the current level to sound.log as gi.soundindex ("...");
lines (a leading '*' of sexed sounds dropped)
==================
*/
void S_SoundListOut_f (void)
{
	FILE	*f;
	int		i;
	sfx_t	*sfx;

	f = Q_fopen ("sound.log", "w");
	if (!f)
		return;
	for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++)
	{
		if (!sfx->registration_sequence)
			continue;
		fprintf (f, "gi.soundindex (\"%s\");\n", sfx->name[0] == '*' ? sfx->name + 1 : sfx->name);
	}
	fclose (f);
}

void S_SoundList(void)
{
	int		i;
	sfx_t	*sfx;
	sfxcache_t	*sc;
	int		size, total;

	total = 0;
	for (sfx=known_sfx, i=0 ; i<num_sfx ; i++, sfx++)
	{
		if (!sfx->registration_sequence)
			continue;
		sc = sfx->cache;
		if (sc)
		{
			size = sc->length*sc->width*(sc->stereo+1);
			total += size;
			if (sc->loopstart >= 0)
				Com_Printf ("L");
			else
				Com_Printf (" ");
			Com_Printf("(%2db) %6i : %s\n",sc->width*8,  size, sfx->name);
		}
		else
		{
			if (sfx->name[0] == '*')
				Com_Printf("  placeholder : %s\n", sfx->name);
			else
				Com_Printf("  not loaded  : %s\n", sfx->name);
		}
	}
	Com_Printf ("Total resident: %i\n", total);
}

