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
// Quake is a trademark of Id Software, Inc., (c) 1996 Id Software, Inc. All
// rights reserved.

#include <windows.h>

// KP-PORT: Ogg Vorbis decoder for the digital-release CD music
// (stb_vorbis, public domain / MIT, compiled into this file only)
#pragma warning (push, 1)
#include "stb_vorbis.c"
#pragma warning (pop)
#undef L
#undef C
#undef R
#undef CHECK
#undef DECODE
#undef DECODE_RAW

#include "../client/client.h"
#include "../client/snd_loc.h"

extern	HWND	cl_hwnd;

static qboolean cdValid = false;
static qboolean	playing = false;
static qboolean	wasPlaying = false;
static qboolean	initialized = false;
static qboolean	enabled = false;
static qboolean playLooping = false;
static byte 	remap[100];
static byte		cdrom;
static byte		playTrack;
static byte		maxTrack;

cvar_t *cd_nocd;
cvar_t *cd_loopcount;
cvar_t *cd_looptrack;

UINT	wDeviceID;
int		loopcounter;

/*
=============================================================================

KP-PORT: CD music from track files.

The retail kingpin.exe of the digital release carries a hook (section
.m_data, 0x14693EC) that replaces mciSendCommand: MCI_OPEN opens an Audiere
device, MCI_PLAY with MCI_FROM plays "Music\Track_NN.ogg" with NN = CD track
- 1 (so CD track 2 is Track_01.ogg), always repeating, at volume 1.0;
MCI_STOP releases it, MCI_PAUSE saves the position, MCI_RESUME continues;
MCI_STATUS reports ready, 7 tracks and every track as audio. No end-of-track
notify is ever sent, so cd_loopcount/cd_looptrack never come into play.

The port does the same when <basedir>/Music holds Track_NN.ogg files and
falls back to the real CD drive (Q2 MCI code below) otherwise. The decoded
audio is resampled to the mixer rate and fed through the raw-sample stream
(the one cinematics use) about 0.15 s ahead of the mixer; while a cinematic
runs the music is not fed.

=============================================================================
*/

static qboolean	cd_filemode;
static stb_vorbis	*cd_ogg;
static int		cd_ogg_rate;
#define CD_SRCMAX	4096
static short	cd_src[(CD_SRCMAX + 2) * 2];
static int		cd_srcn;
static double	cd_srcpos;

static char *CDFile_Name (int track)
{
	return va ("%s/Music/Track_%02i.ogg", Cvar_VariableString ("basedir"), track - 1);
}

static qboolean CDFile_Detect (void)
{
	int		i;
	FILE	*f;

	for (i = 1; i <= 21; i++)
	{
		f = Q_fopen (CDFile_Name (i), "rb");
		if (f)
		{
			fclose (f);
			return true;
		}
	}
	return false;
}

static void CDFile_Close (void)
{
	if (cd_ogg)
		stb_vorbis_close (cd_ogg);
	cd_ogg = NULL;
	cd_srcn = 0;
	cd_srcpos = 0;
}

static qboolean CDFile_Open (int track)
{
	int				err;
	stb_vorbis_info	info;

	CDFile_Close ();
	cd_ogg = stb_vorbis_open_filename (CDFile_Name (track), &err, NULL);
	if (!cd_ogg)
	{
		Com_DPrintf ("CDAudio: can't open %s (%i)\n", CDFile_Name (track), err);
		return false;
	}
	info = stb_vorbis_get_info (cd_ogg);
	cd_ogg_rate = info.sample_rate;
	return true;
}

// keep the frame under the read position, decode more; loops at the end
static qboolean CDFile_Refill (void)
{
	int		keep, got;

	keep = (int)cd_srcpos;
	if (keep > cd_srcn)
		keep = cd_srcn;
	memmove (cd_src, cd_src + keep*2, (cd_srcn - keep) * 2 * sizeof(short));
	cd_srcn -= keep;
	cd_srcpos -= keep;

	got = stb_vorbis_get_samples_short_interleaved (cd_ogg, 2, cd_src + cd_srcn*2, (CD_SRCMAX - cd_srcn) * 2);
	if (!got)
	{	// Audiere repeat: start over
		stb_vorbis_seek_start (cd_ogg);
		got = stb_vorbis_get_samples_short_interleaved (cd_ogg, 2, cd_src + cd_srcn*2, (CD_SRCMAX - cd_srcn) * 2);
		if (!got)
			return false;
	}
	cd_srcn += got;
	return true;
}

static void CDFile_Feed (void)
{
	static short	out[1024 * 2];
	int				need, lead, n, i, j;
	double			step, f;

	if (!cd_ogg || !playing || !dma.speed)
		return;
	if (cl.cinematictime > 0)
		return;		// the cinematic owns the raw stream

	if (s_rawend < paintedtime)
		s_rawend = paintedtime;
	lead = dma.speed * 3 / 20;
	if (lead > MAX_RAW_SAMPLES - 1024)
		lead = MAX_RAW_SAMPLES - 1024;
	need = paintedtime + lead - s_rawend;
	step = (double)cd_ogg_rate / dma.speed;

	while (need > 0)
	{
		n = need > 1024 ? 1024 : need;
		for (i = 0; i < n; i++)
		{
			while (cd_srcpos + 1 >= cd_srcn)
			{
				if (!CDFile_Refill ())
				{
					CDFile_Close ();
					playing = false;
					return;
				}
			}
			j = (int)cd_srcpos;
			f = cd_srcpos - j;
			out[i*2] = (short)(cd_src[j*2] + (cd_src[j*2+2] - cd_src[j*2]) * f);
			out[i*2+1] = (short)(cd_src[j*2+1] + (cd_src[j*2+3] - cd_src[j*2+1]) * f);
			cd_srcpos += step;
		}
		S_RawSamples (n, dma.speed, 2, 2, (byte *)out);
		need -= n;
	}
}


void CDAudio_Pause(void);

static void CDAudio_Eject(void)
{
	DWORD	dwReturn;

    if (dwReturn = mciSendCommand(wDeviceID, MCI_SET, MCI_SET_DOOR_OPEN, (DWORD)NULL))
		Com_DPrintf("MCI_SET_DOOR_OPEN failed (%i)\n", dwReturn);
}


static void CDAudio_CloseDoor(void)
{
	DWORD	dwReturn;

    if (dwReturn = mciSendCommand(wDeviceID, MCI_SET, MCI_SET_DOOR_CLOSED, (DWORD)NULL))
		Com_DPrintf("MCI_SET_DOOR_CLOSED failed (%i)\n", dwReturn);
}


static int CDAudio_GetAudioDiskInfo(void)
{
	DWORD				dwReturn;
	MCI_STATUS_PARMS	mciStatusParms;


	cdValid = false;

	mciStatusParms.dwItem = MCI_STATUS_READY;
    dwReturn = mciSendCommand(wDeviceID, MCI_STATUS, MCI_STATUS_ITEM | MCI_WAIT, (DWORD) (LPVOID) &mciStatusParms);
	if (dwReturn)
	{
		Com_DPrintf("CDAudio: drive ready test - get status failed\n");
		return -1;
	}
	if (!mciStatusParms.dwReturn)
	{
		Com_DPrintf("CDAudio: drive not ready\n");
		return -1;
	}

	mciStatusParms.dwItem = MCI_STATUS_NUMBER_OF_TRACKS;
    dwReturn = mciSendCommand(wDeviceID, MCI_STATUS, MCI_STATUS_ITEM | MCI_WAIT, (DWORD) (LPVOID) &mciStatusParms);
	if (dwReturn)
	{
		Com_DPrintf("CDAudio: get tracks - status failed\n");
		return -1;
	}
	if (mciStatusParms.dwReturn < 1)
	{
		Com_DPrintf("CDAudio: no music tracks\n");
		return -1;
	}

	cdValid = true;
	maxTrack = mciStatusParms.dwReturn;

	return 0;
}



void CDAudio_Play2(int track, qboolean looping)
{
	DWORD				dwReturn;
    MCI_PLAY_PARMS		mciPlayParms;
	MCI_STATUS_PARMS	mciStatusParms;

	if (!enabled)
		return;

	if (cd_filemode)
	{
		track = remap[track & 0xff];
		if (track < 1 || track > maxTrack)
		{
			CDAudio_Stop();
			return;
		}
		if (playing && playTrack == track)
			return;
		CDAudio_Stop ();
		if (!CDFile_Open (track))
			return;
		playLooping = looping;
		playTrack = track;
		playing = true;
		if ( Cvar_VariableValue( "cd_nocd" ) )
			CDAudio_Pause ();
		return;
	}
	
	if (!cdValid)
	{
		CDAudio_GetAudioDiskInfo();
		if (!cdValid)
			return;
	}

	track = remap[track];

	if (track < 1 || track > maxTrack)
	{
		CDAudio_Stop();
		return;
	}

	// don't try to play a non-audio track
	mciStatusParms.dwItem = MCI_CDA_STATUS_TYPE_TRACK;
	mciStatusParms.dwTrack = track;
    dwReturn = mciSendCommand(wDeviceID, MCI_STATUS, MCI_STATUS_ITEM | MCI_TRACK | MCI_WAIT, (DWORD) (LPVOID) &mciStatusParms);
	if (dwReturn)
	{
		Com_DPrintf("MCI_STATUS failed (%i)\n", dwReturn);
		return;
	}
	if (mciStatusParms.dwReturn != MCI_CDA_TRACK_AUDIO)
	{
		Com_Printf("CDAudio: track %i is not audio\n", track);
		return;
	}

	// get the length of the track to be played
	mciStatusParms.dwItem = MCI_STATUS_LENGTH;
	mciStatusParms.dwTrack = track;
    dwReturn = mciSendCommand(wDeviceID, MCI_STATUS, MCI_STATUS_ITEM | MCI_TRACK | MCI_WAIT, (DWORD) (LPVOID) &mciStatusParms);
	if (dwReturn)
	{
		Com_DPrintf("MCI_STATUS failed (%i)\n", dwReturn);
		return;
	}

	if (playing)
	{
		if (playTrack == track)
			return;
		CDAudio_Stop();
	}

    mciPlayParms.dwFrom = MCI_MAKE_TMSF(track, 0, 0, 0);
	mciPlayParms.dwTo = (mciStatusParms.dwReturn << 8) | track;
    mciPlayParms.dwCallback = (DWORD)cl_hwnd;
    dwReturn = mciSendCommand(wDeviceID, MCI_PLAY, MCI_NOTIFY | MCI_FROM | MCI_TO, (DWORD)(LPVOID) &mciPlayParms);
	if (dwReturn)
	{
		Com_DPrintf("CDAudio: MCI_PLAY failed (%i)\n", dwReturn);
		return;
	}

	playLooping = looping;
	playTrack = track;
	playing = true;

	if ( Cvar_VariableValue( "cd_nocd" ) )
		CDAudio_Pause ();
}


void CDAudio_Play(int track, qboolean looping)
{
	// set a loop counter so that this track will change to the
	// looptrack later
	loopcounter = 0;
	CDAudio_Play2(track, looping);
}

void CDAudio_Stop(void)
{
	DWORD	dwReturn;

	if (!enabled)
		return;
	
	if (cd_filemode)
	{
		CDFile_Close ();
		wasPlaying = false;
		playing = false;
		return;
	}

	if (!playing)
		return;

    if (dwReturn = mciSendCommand(wDeviceID, MCI_STOP, 0, (DWORD)NULL))
		Com_DPrintf("MCI_STOP failed (%i)", dwReturn);

	wasPlaying = false;
	playing = false;
}


void CDAudio_Pause(void)
{
	DWORD				dwReturn;
	MCI_GENERIC_PARMS	mciGenericParms;

	if (!enabled)
		return;

	if (!playing)
		return;

	if (cd_filemode)
	{	// the decoder keeps its position
		wasPlaying = playing;
		playing = false;
		return;
	}

	mciGenericParms.dwCallback = (DWORD)cl_hwnd;
    if (dwReturn = mciSendCommand(wDeviceID, MCI_PAUSE, 0, (DWORD)(LPVOID) &mciGenericParms))
		Com_DPrintf("MCI_PAUSE failed (%i)", dwReturn);

	wasPlaying = playing;
	playing = false;
}


void CDAudio_Resume(void)
{
	DWORD			dwReturn;
    MCI_PLAY_PARMS	mciPlayParms;

	if (!enabled)
		return;
	
	if (!cdValid)
		return;

	if (!wasPlaying)
		return;

	if (cd_filemode)
	{
		if (cd_ogg)
			playing = true;
		return;
	}
	
    mciPlayParms.dwFrom = MCI_MAKE_TMSF(playTrack, 0, 0, 0);
    mciPlayParms.dwTo = MCI_MAKE_TMSF(playTrack + 1, 0, 0, 0);
    mciPlayParms.dwCallback = (DWORD)cl_hwnd;
    dwReturn = mciSendCommand(wDeviceID, MCI_PLAY, MCI_TO | MCI_NOTIFY, (DWORD)(LPVOID) &mciPlayParms);
	if (dwReturn)
	{
		Com_DPrintf("CDAudio: MCI_PLAY failed (%i)\n", dwReturn);
		return;
	}
	playing = true;
}


static void CD_f (void)
{
	char	*command;
	int		ret;
	int		n;

	if (Cmd_Argc() < 2)
		return;

	command = Cmd_Argv (1);

	if (Q_strcasecmp(command, "on") == 0)
	{
		enabled = true;
		return;
	}

	if (Q_strcasecmp(command, "off") == 0)
	{
		if (playing)
			CDAudio_Stop();
		enabled = false;
		return;
	}

	if (Q_strcasecmp(command, "reset") == 0)
	{
		enabled = true;
		if (playing)
			CDAudio_Stop();
		for (n = 0; n < 100; n++)
			remap[n] = n;
		if (!cd_filemode)
			CDAudio_GetAudioDiskInfo();
		return;
	}

	if (Q_strcasecmp(command, "remap") == 0)
	{
		ret = Cmd_Argc() - 2;
		if (ret <= 0)
		{
			for (n = 1; n < 100; n++)
				if (remap[n] != n)
					Com_Printf("  %u -> %u\n", n, remap[n]);
			return;
		}
		for (n = 1; n <= ret; n++)
			remap[n] = atoi(Cmd_Argv (n+1));
		return;
	}

	if (Q_strcasecmp(command, "close") == 0)
	{
		if (!cd_filemode)
			CDAudio_CloseDoor();
		return;
	}

	if (!cdValid)
	{
		CDAudio_GetAudioDiskInfo();
		if (!cdValid)
		{
			Com_Printf("No CD in player.\n");
			return;
		}
	}

	if (Q_strcasecmp(command, "play") == 0)
	{
		CDAudio_Play(atoi(Cmd_Argv (2)), false);
		return;
	}

	if (Q_strcasecmp(command, "loop") == 0)
	{
		CDAudio_Play(atoi(Cmd_Argv (2)), true);
		return;
	}

	if (Q_strcasecmp(command, "stop") == 0)
	{
		CDAudio_Stop();
		return;
	}

	if (Q_strcasecmp(command, "pause") == 0)
	{
		CDAudio_Pause();
		return;
	}

	if (Q_strcasecmp(command, "resume") == 0)
	{
		CDAudio_Resume();
		return;
	}

	if (Q_strcasecmp(command, "eject") == 0)
	{
		if (playing)
			CDAudio_Stop();
		if (!cd_filemode)
		{
			CDAudio_Eject();
			cdValid = false;
		}
		return;
	}

	if (Q_strcasecmp(command, "info") == 0)
	{
		Com_Printf("%u tracks\n", maxTrack);
		if (playing)
			Com_Printf("Currently %s track %u\n", playLooping ? "looping" : "playing", playTrack);
		else if (wasPlaying)
			Com_Printf("Paused %s track %u\n", playLooping ? "looping" : "playing", playTrack);
		return;
	}
}


LONG CDAudio_MessageHandler(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	if (lParam != wDeviceID)
		return 1;

	switch (wParam)
	{
		case MCI_NOTIFY_SUCCESSFUL:
			if (playing)
			{
				playing = false;
				if (playLooping)
				{
					// if the track has played the given number of times,
					// go to the ambient track
					if (++loopcounter >= cd_loopcount->value)
						CDAudio_Play2(cd_looptrack->value, true);
					else
						CDAudio_Play2(playTrack, true);
				}
			}
			break;

		case MCI_NOTIFY_ABORTED:
		case MCI_NOTIFY_SUPERSEDED:
			break;

		case MCI_NOTIFY_FAILURE:
			Com_DPrintf("MCI_NOTIFY_FAILURE\n");
			CDAudio_Stop ();
			cdValid = false;
			break;

		default:
			Com_DPrintf("Unexpected MM_MCINOTIFY type (%i)\n", wParam);
			return 1;
	}

	return 0;
}


void CDAudio_Update(void)
{
	if (cd_filemode)
		CDFile_Feed ();

	if ( cd_nocd->value != !enabled )
	{
		if ( cd_nocd->value )
		{
			CDAudio_Stop();
			enabled = false;
		}
		else
		{
			enabled = true;
			CDAudio_Resume ();
		}
	}
}


int CDAudio_Init(void)
{
	DWORD	dwReturn;
	MCI_OPEN_PARMS	mciOpenParms;
    MCI_SET_PARMS	mciSetParms;
	int				n;

	cd_nocd = Cvar_Get ("cd_nocd", "0", CVAR_ARCHIVE );
	cd_loopcount = Cvar_Get ("cd_loopcount", "4", 0);
	// KP-PORT: retail's real
	// CDAudio_Init (kingpin.exe @ 0x401540, decomp/engine/win32__cd_win.c/
	// 00401540_CDAudio_Init.c) registers cd_looptrack with default "6",
	// not "11" - a real default-value mismatch, fixed to match retail.
	cd_looptrack = Cvar_Get ("cd_looptrack", "6", 0);
	if ( cd_nocd->value)
		return -1;

	// KP-PORT: digital-release track files instead of the drive
	if (CDFile_Detect ())
	{
		cd_filemode = true;
		for (n = 0; n < 100; n++)
			remap[n] = n;
		initialized = true;
		enabled = true;
		cdValid = true;
		maxTrack = 7;	// the retail hook's MCI_STATUS_NUMBER_OF_TRACKS
		Cmd_AddCommand ("cd", CD_f);
		Com_Printf ("CD Audio Initialized (Music track files)\n");
		return 0;
	}

	mciOpenParms.lpstrDeviceType = "cdaudio";
	if (dwReturn = mciSendCommand(0, MCI_OPEN, MCI_OPEN_TYPE | MCI_OPEN_SHAREABLE, (DWORD) (LPVOID) &mciOpenParms))
	{
		Com_Printf("CDAudio_Init: MCI_OPEN failed (%i)\n", dwReturn);
		return -1;
	}
	wDeviceID = mciOpenParms.wDeviceID;

    // Set the time format to track/minute/second/frame (TMSF).
    mciSetParms.dwTimeFormat = MCI_FORMAT_TMSF;
    if (dwReturn = mciSendCommand(wDeviceID, MCI_SET, MCI_SET_TIME_FORMAT, (DWORD)(LPVOID) &mciSetParms))
    {
		Com_Printf("MCI_SET_TIME_FORMAT failed (%i)\n", dwReturn);
        mciSendCommand(wDeviceID, MCI_CLOSE, 0, (DWORD)NULL);
		return -1;
    }

	for (n = 0; n < 100; n++)
		remap[n] = n;
	initialized = true;
	enabled = true;

	if (CDAudio_GetAudioDiskInfo())
	{
//		Com_Printf("CDAudio_Init: No CD in player.\n");
		cdValid = false;
		enabled = false;
	}

	Cmd_AddCommand ("cd", CD_f);

	Com_Printf("CD Audio Initialized\n");

	return 0;
}


void CDAudio_Shutdown(void)
{
	if (!initialized)
		return;
	CDAudio_Stop();
	if (cd_filemode)
		return;
	if (mciSendCommand(wDeviceID, MCI_CLOSE, MCI_WAIT, (DWORD)NULL))
		Com_DPrintf("CDAudio_Shutdown: MCI_CLOSE failed\n");
}


/*
===========
CDAudio_Activate

Called when the main window gains or loses focus.
The window have been destroyed and recreated
between a deactivate and an activate.
===========
*/
void CDAudio_Activate (qboolean active)
{
	if (active)
		CDAudio_Resume ();
	else
		CDAudio_Pause ();
}
