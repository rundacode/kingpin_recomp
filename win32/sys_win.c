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
// sys_win.h

#include "../qcommon/qcommon.h"
#include "winquake.h"
#include "resource.h"
#include <errno.h>
#include <float.h>
#include <fcntl.h>
#include <stdio.h>
#include <direct.h>
#include <io.h>
#include <conio.h>
#include "../win32/conproc.h"
#include <ctype.h>
#include <dbghelp.h>	// KP-PORT: MINIDUMP_* types only; dbghelp.dll is loaded at run time

#define MINIMUM_WIN_MEMORY	0x0a00000
#define MAXIMUM_WIN_MEMORY	0x1000000

//#define DEMO

qboolean s_win95;

int			starttime;
int			ActiveApp;
qboolean	Minimized;

static HANDLE		hinput, houtput;

unsigned	sys_msg_time;
unsigned	sys_frame_time;


static HANDLE		qwclsemaphore;

#define	MAX_NUM_ARGVS	128
int			argc;
char		*argv[MAX_NUM_ARGVS];


/*
===============================================================================

SYSTEM IO

===============================================================================
*/


static char	kp_crash_path[MAX_PATH];	// KP-PORT: crash reporter path
static char	kp_session_path[MAX_PATH];	// KP-PORT: "game is running" marker

extern HWND	cl_hwnd;	// vid_dll.c

/*
================
Sys_ExeDirFile -- KP-PORT

Returns "<folder the exe is in>\name". Rotates through a few static buffers.
================
*/
char *Sys_ExeDirFile (char *name)
{
	static char	buf[4][MAX_PATH];
	static int	idx;
	char		*out, *p;

	out = buf[idx++ & 3];
	if (!GetModuleFileNameA (NULL, out, MAX_PATH))
		out[0] = 0;
	p = strrchr (out, '\\');
	if (p)
		p[1] = 0;
	else
		out[0] = 0;
	if (strlen (out) + strlen (name) >= MAX_PATH)
		out[0] = 0;
	strcat (out, name);
	return out;
}

/*
================
KP_WriteReportHeader -- KP-PORT

Common head of every crash.txt: build, time, Windows version and map.
================
*/
static void KP_WriteReportHeader (FILE *f, char *kind)
{
	SYSTEMTIME	st;
	char		*map;

	GetLocalTime (&st);
	fprintf (f, "%s crash report\n", KP_BUILD_NAME);
	fprintf (f, "build   : %s %s\n", __DATE__, __TIME__);
	fprintf (f, "time    : %04d-%02d-%02d %02d:%02d:%02d\n",
		st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
	{
		typedef LONG (WINAPI *RtlGetVersion_t)(OSVERSIONINFOW *);
		RtlGetVersion_t		pRtlGetVersion;
		OSVERSIONINFOW		vi;

		pRtlGetVersion = (RtlGetVersion_t)GetProcAddress (GetModuleHandleA ("ntdll.dll"), "RtlGetVersion");
		memset (&vi, 0, sizeof(vi));
		vi.dwOSVersionInfoSize = sizeof(vi);
		if (pRtlGetVersion && !pRtlGetVersion (&vi))
			fprintf (f, "windows : %u.%u build %u\n", (unsigned)vi.dwMajorVersion,
				(unsigned)vi.dwMinorVersion, (unsigned)vi.dwBuildNumber);
	}
	map = "?";
	__try
	{
		map = Cvar_VariableString ("mapname");
		fprintf (f, "map     : %s\n", (map && map[0]) ? map : "(none)");
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		fprintf (f, "map     : (unavailable)\n");
	}
	fprintf (f, "kind    : %s\n\n", kind);
}

/*
================
KP_WriteLogTail -- KP-PORT

Copies the last part of kp_engine.log into the report, so a later launch
(which truncates the log) doesn't lose what led up to the crash.
================
*/
static void KP_WriteLogTail (FILE *f, int maxbytes)
{
	FILE	*log;
	long	len;
	char	buf[1024];
	size_t	n;

	log = fopen (Sys_ExeDirFile ("kp_engine.log"), "r");	// text mode: CRLF in, CRLF out
	if (!log)
		return;
	fseek (log, 0, SEEK_END);
	len = ftell (log);
	if (len > maxbytes)
	{
		fseek (log, len - maxbytes, SEEK_SET);
		fgets (buf, sizeof(buf), log);	// drop the partial first line
	}
	else
		fseek (log, 0, SEEK_SET);
	fprintf (f, "\n---- last console output (kp_engine.log) ----\n");
	while ((n = fread (buf, 1, sizeof(buf), log)) > 0)
		fwrite (buf, 1, n, f);
	fprintf (f, "\n---- end ----\n");
	fclose (log);
}

static void KP_ClearSessionMarker (void)
{
	if (kp_session_path[0])
		DeleteFileA (kp_session_path);
}

/*
================
KP_ReleaseScreen -- KP-PORT

Before a crash/error box: give the desktop back (fullscreen mode, hidden and
clipped cursor) and stop the window procedure from re-entering the engine
while the box pumps messages.
================
*/
static void KP_ReleaseScreen (void)
{
	__try
	{
		if (cl_hwnd)
		{
			SetWindowLongPtr (cl_hwnd, GWLP_WNDPROC, (LONG_PTR)DefWindowProc);
			ShowWindow (cl_hwnd, SW_HIDE);
		}
		ChangeDisplaySettings (NULL, 0);
		ClipCursor (NULL);
		ReleaseCapture ();
		while (ShowCursor (TRUE) < 0)
			;
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
	}
}

/*
================
Sys_WriteCrashNote -- KP-PORT

Records an engine error in crash.txt, so a Com_Error/Sys_Error exit leaves the
same trail as a real exception (see KP_CrashHandler).
================
*/
void Sys_WriteCrashNote (char *kind, char *text)
{
	FILE	*f;

	if (!kp_crash_path[0])
		return;
	f = fopen (kp_crash_path, "w");
	if (!f)
		return;
	KP_WriteReportHeader (f, kind);
	fprintf (f, "%s\n", text);
	KP_WriteLogTail (f, 8192);
	fclose (f);
}

void Sys_Error (char *error, ...)
{
	va_list		argptr;
	char		text[1024];

	CL_Shutdown ();
	Qcommon_Shutdown ();

	va_start (argptr, error);
	vsprintf (text, error, argptr);
	va_end (argptr);

	Sys_WriteCrashNote ("Sys_Error", text);
	KP_ClearSessionMarker ();

	// KP-PORT: say where the report went
	{
		char	box[1024 + MAX_PATH + 256] = {0};

		_snprintf (box, sizeof(box) - 1, "%s\n\nThe game stopped with an error. Details were saved to:\n%s\n\n"
			"Please send crash.txt (and kp_engine.log from the same folder) with a short note on what you were doing.",
			text, kp_crash_path);
		KP_ReleaseScreen ();
		MessageBox (NULL, box, KP_BUILD_NAME " - Error", MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
	}

	if (qwclsemaphore)
		CloseHandle (qwclsemaphore);

// shut down QHOST hooks if necessary
	DeinitConProc ();

	exit (1);
}

void Sys_Quit (void)
{
	timeEndPeriod( 1 );
	KP_ClearSessionMarker ();	// KP-PORT: clean exit

	CL_Shutdown();
	Qcommon_Shutdown ();
	CloseHandle (qwclsemaphore);
	if (dedicated && dedicated->value)
		FreeConsole ();

// shut down QHOST hooks if necessary
	DeinitConProc ();

	exit (0);
}


void WinError (void)
{
	LPVOID lpMsgBuf;

	FormatMessage( 
		FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM,
		NULL,
		GetLastError(),
		MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), // Default language
		(LPTSTR) &lpMsgBuf,
		0,
		NULL 
	);

	// Display the string.
	MessageBox( NULL, lpMsgBuf, "GetLastError", MB_OK|MB_ICONINFORMATION );

	// Free the buffer.
	LocalFree( lpMsgBuf );
}

//================================================================


/*
================
Sys_ScanForCD

================
*/
char *Sys_ScanForCD (void)
{
	static char	cddir[MAX_OSPATH];
	static qboolean	done;
#ifndef DEMO
	char		drive[4];
	FILE		*f;
	char		test[MAX_QPATH];

	if (done)		// don't re-check
		return cddir;

	// no abort/retry/fail errors
	SetErrorMode (SEM_FAILCRITICALERRORS);

	drive[0] = 'c';
	drive[1] = ':';
	drive[2] = '\\';
	drive[3] = 0;

	done = true;

	// scan the drives
	for (drive[0] = 'c' ; drive[0] <= 'z' ; drive[0]++)
	{
		// where activision put the stuff...
		sprintf (cddir, "%sinstall\\data", drive);
		sprintf (test, "%sinstall\\data\\quake2.exe", drive);
		f = fopen(test, "r");
		if (f)
		{
			fclose (f);
			if (GetDriveType (drive) == DRIVE_CDROM)
				return cddir;
		}
	}
#endif

	cddir[0] = 0;
	
	return NULL;
}

/*
================
Sys_CopyProtect -- KP-PORT (retail CD check, preserved, inactive)

Retail kingpin.exe 1.x checked for the original CD before any single-player
or coop game (called from SV_InitGame, like Q2's COPYPROTECT build):

  Sys_CopyProtect   0x449061  runs once per session (flag dword_481D4C)
  Sys_FindKingpinCD 0x448FAC  scans c:..z: for "kingpin\data1.cab" on a
                              DRIVE_CDROM drive
  Sys_CheckCDLength 0x448EB5  opens the drive as MCI "cdaudio" and requires a
                              disc length of 75..99 minutes -- longer than the
                              74-minute CD-R blanks of the day, so a plain
                              copy fails
  Sys_IsCDROMDrive  0x4490DB  GetDriveType == DRIVE_CDROM

Any failure is Com_Error (ERR_FATAL, "You must have the KINGPIN CD in the
drive to play."); an MCI open error is a "Tragic Error" message box + exit.

The later digital (Steam/GOG) release patched it out: the jump at 0x44906C
was NOPed so the function always returns at once. It is kept here for
preservation only. It is compiled only with CD_CHECK defined (not defined
in any build configuration), the SV_InitGame call sites are under the same
define, and nothing else calls it.
================
*/
#ifdef CD_CHECK
static char		kp_cdroot[MAX_OSPATH];		// retail byte_481BC4
static qboolean	kp_cdcheck_passed;			// retail dword_481D4C
static qboolean	kp_cdcheck_skip_length;		// retail dword_45AB84 (always 0, never written)

// retail 0x448FAC
static char *Sys_FindKingpinCD (void)
{
	char	drive[4];
	char	test[MAX_OSPATH];
	FILE	*f;

	SetErrorMode (SEM_FAILCRITICALERRORS);	// no "insert disk" dialogs for empty drives
	strcpy (drive, "c:\\");
	for (drive[0] = 'c' ; drive[0] <= 'z' ; drive[0]++)
	{
		Com_sprintf (kp_cdroot, sizeof(kp_cdroot), "%s", drive);
		Com_sprintf (test, sizeof(test), "%skingpin\\data1.cab", drive);
		f = fopen (test, "r");
		if (f)
		{
			fclose (f);
			if (GetDriveType (drive) == DRIVE_CDROM)
				return kp_cdroot;
		}
	}
	kp_cdroot[0] = 0;
	return NULL;
}

// retail 0x448EB5: the disc must report 75..99 minutes
static qboolean Sys_CheckCDLength (char driveletter)
{
	MCI_OPEN_PARMS		openparms;
	MCI_STATUS_PARMS	statusparms;
	MCIERROR			err;
	char				element[3];
	static char			errbuf[256];	// retail byte_4828E0
	int					minutes;

	if (kp_cdcheck_skip_length)
		return true;

	element[0] = driveletter;
	element[1] = ':';
	element[2] = 0;

	memset (&openparms, 0, sizeof(openparms));
	openparms.lpstrDeviceType = "cdaudio";
	openparms.lpstrElementName = element;
	err = mciSendCommand (0, MCI_OPEN, MCI_OPEN_TYPE | MCI_OPEN_ELEMENT | MCI_OPEN_SHAREABLE, (DWORD_PTR)&openparms);
	if (err)
	{
		mciGetErrorString (err, errbuf, sizeof(errbuf));
		MessageBox (NULL, errbuf, "Tragic Error", MB_OK | MB_ICONERROR);	// retail Sys_FatalError 0x448E96
		exit (1);
	}

	// cdaudio's default time format is MSF: minutes in the low byte
	memset (&statusparms, 0, sizeof(statusparms));
	statusparms.dwItem = MCI_STATUS_LENGTH;
	mciSendCommand (openparms.wDeviceID, MCI_STATUS, MCI_STATUS_ITEM, (DWORD_PTR)&statusparms);
	minutes = MCI_MSF_MINUTE (statusparms.dwReturn);	// retail also splits out seconds and frames, unused

	mciSendCommand (openparms.wDeviceID, MCI_CLOSE, 0, 0);

	return minutes > 74 && minutes < 100;
}

// retail 0x4490DB
static qboolean Sys_IsCDROMDrive (char *root)
{
	return GetDriveType (root) == DRIVE_CDROM;
}
#endif	// CD_CHECK

void	Sys_CopyProtect (void)
{
#ifdef CD_CHECK
	char	*cdroot;

	if (kp_cdcheck_passed)
		return;		// the digital-release patch turned this into an unconditional return

	cdroot = Sys_FindKingpinCD ();
	if (!cdroot)
		Com_Error (ERR_FATAL, "You must have the KINGPIN CD in the drive to play.");
	if (!Sys_CheckCDLength (cdroot[0]))
		Com_Error (ERR_FATAL, "You must have the KINGPIN CD in the drive to play.");
	if (!Sys_IsCDROMDrive (cdroot))
		Com_Error (ERR_FATAL, "You must have the KINGPIN CD in the drive to play.");

	kp_cdcheck_passed = true;
#endif
}


//================================================================


/*
================
Sys_Init
================
*/

/*
================
KP crash reporter (KP-PORT, debug aid -- not retail)

Writes crash.txt next to the exe: exception code/address, the faulting
module + RVA, the registers, and every stack slot that looks like a return
address into a loaded module (module + RVA). Feed the RVAs to the matching
.map file to get function names.
================
*/

static void KP_CrashModule (void *addr, char *outname, int outsize, unsigned *rva)
{
	MEMORY_BASIC_INFORMATION	mbi;
	char						path[MAX_OSPATH];
	char						*p;

	outname[0] = 0;
	*rva = 0;
	if (!VirtualQuery (addr, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT || !mbi.AllocationBase)
		return;
	if (!GetModuleFileNameA ((HMODULE)mbi.AllocationBase, path, sizeof(path)))
		return;
	p = strrchr (path, '\\');
	strncpy (outname, p ? p + 1 : path, outsize - 1);
	outname[outsize - 1] = 0;
	*rva = (unsigned)((byte *)addr - (byte *)mbi.AllocationBase);
}

static char *KP_ExceptionName (DWORD code)
{
	switch (code)
	{
	case EXCEPTION_ACCESS_VIOLATION:		return "access violation";
	case EXCEPTION_STACK_OVERFLOW:			return "stack overflow";
	case EXCEPTION_INT_DIVIDE_BY_ZERO:		return "integer divide by zero";
	case EXCEPTION_ILLEGAL_INSTRUCTION:		return "illegal instruction";
	case EXCEPTION_PRIV_INSTRUCTION:		return "privileged instruction";
	case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:	return "array bounds exceeded";
	case EXCEPTION_IN_PAGE_ERROR:			return "in-page error";
	case EXCEPTION_FLT_DIVIDE_BY_ZERO:		return "float divide by zero";
	case EXCEPTION_FLT_INVALID_OPERATION:	return "float invalid operation";
	case EXCEPTION_FLT_OVERFLOW:			return "float overflow";
	case EXCEPTION_BREAKPOINT:				return "breakpoint";
	case 0xC0000409:						return "stack buffer overrun / fail-fast";
	default:								return "unknown exception";
	}
}

/*
================
KP_WriteMiniDump -- KP-PORT

crash.dmp next to the exe (open in Visual Studio / WinDbg with the build's
.pdb files). dbghelp.dll is loaded at run time so nothing extra is linked.
================
*/
static qboolean KP_WriteMiniDump (EXCEPTION_POINTERS *ep)
{
	typedef BOOL (WINAPI *MiniDumpWriteDump_t)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
		PMINIDUMP_EXCEPTION_INFORMATION, PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
	HMODULE							dbghelp;
	MiniDumpWriteDump_t				pWrite;
	HANDLE							file;
	MINIDUMP_EXCEPTION_INFORMATION	mei;
	BOOL							ok;

	dbghelp = LoadLibraryA ("dbghelp.dll");
	if (!dbghelp)
		return false;
	pWrite = (MiniDumpWriteDump_t)GetProcAddress (dbghelp, "MiniDumpWriteDump");
	if (!pWrite)
		return false;
	file = CreateFileA (Sys_ExeDirFile ("crash.dmp"), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return false;
	mei.ThreadId = GetCurrentThreadId ();
	mei.ExceptionPointers = ep;
	mei.ClientPointers = FALSE;
	ok = pWrite (GetCurrentProcess (), GetCurrentProcessId (), file,
		(MINIDUMP_TYPE)(MiniDumpWithDataSegs | MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo),
		&mei, NULL, NULL);
	CloseHandle (file);
	return ok ? true : false;
}

static LONG WINAPI KP_CrashHandler (EXCEPTION_POINTERS *ep)
{
	static int	entered;
	FILE		*f;
	char		name[MAX_OSPATH];
	char		summary[512] = {0};
	char		box[1024 + 2 * MAX_PATH] = {0};
	unsigned	rva;
	unsigned	*sp;
	int			i, printed;
	DWORD		code;
	qboolean	dumped;

	if (entered++)
		return EXCEPTION_EXECUTE_HANDLER;	// crashed inside the handler: just die

	code = ep->ExceptionRecord->ExceptionCode;
	KP_CrashModule ((void *)ep->ExceptionRecord->ExceptionAddress, name, sizeof(name), &rva);
	_snprintf (summary, sizeof(summary) - 1, "%s (%08x) in %s + 0x%x",
		KP_ExceptionName (code), (unsigned)code, name[0] ? name : "?", rva);

	f = fopen (kp_crash_path, "w");
	if (f)
	{
		KP_WriteReportHeader (f, "exception");
		fprintf (f, "%s\n", summary);
		fprintf (f, "exception %08x at %08x  (%s + 0x%x)\n",
			(unsigned)code, (unsigned)ep->ExceptionRecord->ExceptionAddress, name, rva);
		if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
			fprintf (f, "access violation: %s address %08x\n",
				ep->ExceptionRecord->ExceptionInformation[0] ? "write" : "read",
				(unsigned)ep->ExceptionRecord->ExceptionInformation[1]);

		fprintf (f, "eax=%08x ebx=%08x ecx=%08x edx=%08x esi=%08x edi=%08x\n",
			ep->ContextRecord->Eax, ep->ContextRecord->Ebx, ep->ContextRecord->Ecx,
			ep->ContextRecord->Edx, ep->ContextRecord->Esi, ep->ContextRecord->Edi);
		fprintf (f, "eip=%08x esp=%08x ebp=%08x\n",
			ep->ContextRecord->Eip, ep->ContextRecord->Esp, ep->ContextRecord->Ebp);

		fprintf (f, "\nstack:\n");
		sp = (unsigned *)ep->ContextRecord->Esp;
		printed = 0;
		for (i = 0; i < 1024 && printed < 48; i++)
		{
			if (IsBadReadPtr (sp + i, 4))
				break;
			KP_CrashModule ((void *)sp[i], name, sizeof(name), &rva);
			if (!name[0])
				continue;
			fprintf (f, "  [esp+%04x] %08x  %s + 0x%x\n", i * 4, sp[i], name, rva);
			printed++;
		}
		fflush (f);
	}

	// a stack overflow leaves too little stack for dbghelp and a message box
	dumped = false;
	if (code != EXCEPTION_STACK_OVERFLOW)
		dumped = KP_WriteMiniDump (ep);

	if (f)
	{
		fprintf (f, "\nminidump: %s\n", dumped ? "crash.dmp" : "not written");
		KP_WriteLogTail (f, 8192);
		fclose (f);
	}
	KP_ClearSessionMarker ();

	if (code != EXCEPTION_STACK_OVERFLOW)
	{
		KP_ReleaseScreen ();
		_snprintf (box, sizeof(box) - 1,
			"%s has crashed.\n\n%s\n\n"
			"A crash report was saved to:\n%s\n%s\n\n"
			"Please send crash.txt%s and kp_engine.log (same folder) along with a short note on what you were doing.",
			KP_BUILD_NAME, summary, kp_crash_path,
			dumped ? "(plus crash.dmp in the same folder)" : "",
			dumped ? ", crash.dmp" : "");
		MessageBoxA (NULL, box, KP_BUILD_NAME " - Crash", MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
	}
	return EXCEPTION_EXECUTE_HANDLER;
}

/*
================
KP_CheckPreviousSession -- KP-PORT

Some failures never reach KP_CrashHandler: MSVC's /GS and range checks end
the process through __fastfail, which Windows handles without running any
in-process handler. Those only leave an
"Application Error" (1000) entry in the Windows event log.

So a marker file is written at startup and removed on every orderly exit.
If it is still there on the next launch, look up the most recent Application
Error for this exe since the marker was written, and turn it into crash.txt.
If there's no such event (the game was killed, power loss...) stay quiet.
================
*/
typedef HANDLE (WINAPI *EvtQuery_t)(HANDLE, LPCWSTR, LPCWSTR, DWORD);
typedef BOOL (WINAPI *EvtNext_t)(HANDLE, DWORD, HANDLE *, DWORD, DWORD, PDWORD);
typedef BOOL (WINAPI *EvtRender_t)(HANDLE, HANDLE, DWORD, DWORD, PVOID, PDWORD, PDWORD);
typedef BOOL (WINAPI *EvtClose_t)(HANDLE);

static qboolean KP_ContainsTagValue (char *xml, char *value)
{
	char	pat[MAX_PATH + 4] = {0};

	_snprintf (pat, sizeof(pat) - 1, ">%s<", value);
	pat[sizeof(pat) - 1] = 0;
	return strstr (xml, pat) != NULL;
}

static qboolean KP_FindFailFastEvent (DWORD age_ms, char *exename, FILE *f)
{
	HMODULE		wevt;
	EvtQuery_t	pQuery;
	EvtNext_t	pNext;
	EvtRender_t	pRender;
	EvtClose_t	pClose;
	HANDLE		q, ev;
	DWORD		got, used, props;
	wchar_t		query[512];
	static wchar_t	xml[16384];
	static char	axml[16384];
	char		lowname[MAX_PATH];
	char		*s, *e;
	int			n, i;
	qboolean	found = false;

	wevt = LoadLibraryA ("wevtapi.dll");
	if (!wevt)
		return false;
	pQuery = (EvtQuery_t)GetProcAddress (wevt, "EvtQuery");
	pNext = (EvtNext_t)GetProcAddress (wevt, "EvtNext");
	pRender = (EvtRender_t)GetProcAddress (wevt, "EvtRender");
	pClose = (EvtClose_t)GetProcAddress (wevt, "EvtClose");
	if (!pQuery || !pNext || !pRender || !pClose)
		return false;

	_snwprintf (query, 511, L"*[System[Provider[@Name='Application Error'] and (EventID=1000) and "
		L"TimeCreated[timediff(@SystemTime) <= %lu]]]", (unsigned long)age_ms);
	query[511] = 0;
	q = pQuery (NULL, L"Application", query, 0x1 /* EvtQueryChannelPath */ | 0x200 /* EvtQueryReverseDirection */);
	if (!q)
		return false;

	for (i = 0; i < ARRAYSIZE(lowname) - 1 && exename[i]; i++)
		lowname[i] = (char)tolower ((unsigned char)exename[i]);
	lowname[i] = 0;

	for (n = 0; n < 16 && !found; n++)
	{
		if (!pNext (q, 1, &ev, 2000, 0, &got) || !got)
			break;
		used = 0;
		if (pRender (NULL, ev, 1 /* EvtRenderEventXml */, sizeof(xml) - sizeof(wchar_t), xml, &used, &props))
		{
			xml[ARRAYSIZE(xml) - 1] = 0;
			WideCharToMultiByte (CP_ACP, 0, xml, -1, axml, sizeof(axml), NULL, NULL);
			axml[sizeof(axml) - 1] = 0;
			// match <Data ...>quake2.exe</Data> (case-insensitive)
			{
				static char	low[16384];
				for (i = 0; axml[i] && i < (int)sizeof(low) - 1; i++)
					low[i] = (char)tolower ((unsigned char)axml[i]);
				low[i] = 0;
				if (lowname[0] && KP_ContainsTagValue (low, lowname))
					found = true;
			}
			if (found)
			{
				fprintf (f, "Windows ended the previous session without a crash box (fail-fast).\n");
				fprintf (f, "From the Windows event log (Application Error 1000):\n");
				// print <Data Name='X'>Y</Data> as "X: Y"
				s = axml;
				while ((s = strstr (s, "<Data Name=")) != NULL)
				{
					char	key[64], val[512];
					int		k;

					s += 11;
					if (*s == '\'' || *s == '"')
						s++;
					for (k = 0; *s && *s != '\'' && *s != '"' && k < 63; s++)
						key[k++] = *s;
					key[k] = 0;
					s = strchr (s, '>');
					if (!s)
						break;
					s++;
					e = strstr (s, "</Data>");
					if (!e)
						break;
					k = (int)(e - s);
					if (k > 511)
						k = 511;
					memcpy (val, s, k);
					val[k] = 0;
					fprintf (f, "  %-24s %s\n", key, val);
					s = e;
				}
			}
		}
		pClose (ev);
	}
	pClose (q);
	return found;
}

static void KP_CheckPreviousSession (void)
{
	WIN32_FILE_ATTRIBUTE_DATA	fa;
	FILETIME					now;
	ULARGE_INTEGER				a, b;
	DWORD						age_ms;
	char						exe[MAX_PATH], tmp[MAX_PATH], *p;
	FILE						*f, *mk;
	qboolean					found;

	strcpy (kp_session_path, Sys_ExeDirFile ("kp_session.lck"));

	if (GetFileAttributesExA (kp_session_path, GetFileExInfoStandard, &fa))
	{
		GetSystemTimeAsFileTime (&now);
		a.LowPart = now.dwLowDateTime;			a.HighPart = now.dwHighDateTime;
		b.LowPart = fa.ftLastWriteTime.dwLowDateTime;	b.HighPart = fa.ftLastWriteTime.dwHighDateTime;
		if (a.QuadPart > b.QuadPart && (a.QuadPart - b.QuadPart) / 10000 < 0x7fffffff)
			age_ms = (DWORD)((a.QuadPart - b.QuadPart) / 10000) + 2000;	// marker predates any crash of its session
		else
			age_ms = 0x7fffffff;

		GetModuleFileNameA (NULL, exe, sizeof(exe));
		p = strrchr (exe, '\\');
		p = p ? p + 1 : exe;

		// write to a temp file first: an earlier crash.txt (e.g. from a drop
		// to the console) must survive when there's nothing new to report
		strcpy (tmp, Sys_ExeDirFile ("crash_prev.tmp"));
		f = fopen (tmp, "w");
		if (f)
		{
			KP_WriteReportHeader (f, "previous session ended unexpectedly");
			found = KP_FindFailFastEvent (age_ms, p, f);
			if (found)
				KP_WriteLogTail (f, 8192);	// the old log is still intact at this point
			fclose (f);
			if (!found || !MoveFileExA (tmp, kp_crash_path, MOVEFILE_REPLACE_EXISTING))
				DeleteFileA (tmp);
			if (found)
			{
				char	box[512 + MAX_PATH] = {0};

				_snprintf (box, sizeof(box) - 1,
					"The last %s session crashed before it could show a report.\n\n"
					"Windows' record of the crash was saved to:\n%s\n\n"
					"Please send that file with a short note on what you were doing.",
					KP_BUILD_NAME, kp_crash_path);
				MessageBoxA (NULL, box, KP_BUILD_NAME " - Previous crash", MB_OK | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND);
			}
		}
	}

	mk = fopen (kp_session_path, "w");
	if (mk)
	{
		fprintf (mk, "%s running, pid %u\n", KP_BUILD_NAME, (unsigned)GetCurrentProcessId ());
		fclose (mk);
	}
}

void Sys_Init (void)
{
	OSVERSIONINFO	vinfo;

#if 0
	// allocate a named semaphore on the client so the
	// front end can tell if it is alive

	// mutex will fail if semephore already exists
    qwclsemaphore = CreateMutex(
        NULL,         /* Security attributes */
        0,            /* owner       */
        "qwcl"); /* Semaphore name      */
	if (!qwclsemaphore)
		Sys_Error ("QWCL is already running on this system");
	CloseHandle (qwclsemaphore);

    qwclsemaphore = CreateSemaphore(
        NULL,         /* Security attributes */
        0,            /* Initial count       */
        1,            /* Maximum count       */
        "qwcl"); /* Semaphore name      */
#endif

	timeBeginPeriod( 1 );

	vinfo.dwOSVersionInfoSize = sizeof(vinfo);

	if (!GetVersionEx (&vinfo))
		Sys_Error ("Couldn't get OS info");

	if (vinfo.dwMajorVersion < 4)
		Sys_Error ("Quake2 requires windows version 4 or greater");
	if (vinfo.dwPlatformId == VER_PLATFORM_WIN32s)
		Sys_Error ("Quake2 doesn't run on Win32s");
	else if ( vinfo.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS )
		s_win95 = true;

	if (dedicated->value)
	{
		if (getenv ("KP_NOCONSOLE"))
		{
			// KP headless testing: no dedicated console window
			hinput = NULL;
			houtput = NULL;
		}
		else
		{
			if (!AllocConsole ())
				Sys_Error ("Couldn't create dedicated server console");
			hinput = GetStdHandle (STD_INPUT_HANDLE);
			houtput = GetStdHandle (STD_OUTPUT_HANDLE);
		
			// let QHOST hook in
			InitConProc (argc, argv);
		}
	}
}


static char	console_text[256];
static int	console_textlen;

/*
================
Sys_ConsoleInput
================
*/
char *Sys_ConsoleInput (void)
{
	INPUT_RECORD	recs[1024];
	int		dummy;
	int		ch, numread, numevents;

	if (!hinput)	// KP headless
		return NULL;

	if (!dedicated || !dedicated->value)
		return NULL;


	for ( ;; )
	{
		if (!GetNumberOfConsoleInputEvents (hinput, &numevents))
			Sys_Error ("Error getting # of console events");

		if (numevents <= 0)
			break;

		if (!ReadConsoleInput(hinput, recs, 1, &numread))
			Sys_Error ("Error reading console input");

		if (numread != 1)
			Sys_Error ("Couldn't read console input");

		if (recs[0].EventType == KEY_EVENT)
		{
			if (!recs[0].Event.KeyEvent.bKeyDown)
			{
				ch = recs[0].Event.KeyEvent.uChar.AsciiChar;

				switch (ch)
				{
					case '\r':
						WriteFile(houtput, "\r\n", 2, &dummy, NULL);	

						if (console_textlen)
						{
							console_text[console_textlen] = 0;
							console_textlen = 0;
							return console_text;
						}
						break;

					case '\b':
						if (console_textlen)
						{
							console_textlen--;
							WriteFile(houtput, "\b \b", 3, &dummy, NULL);	
						}
						break;

					default:
						if (ch >= ' ')
						{
							if (console_textlen < sizeof(console_text)-2)
							{
								WriteFile(houtput, &ch, 1, &dummy, NULL);	
								console_text[console_textlen] = ch;
								console_textlen++;
							}
						}

						break;

				}
			}
		}
	}

	return NULL;
}


/*
================
Sys_ConsoleOutput

Print text to the dedicated console
================
*/
void Sys_ConsoleOutput (char *string)
{
	int		dummy;
	char	text[256];

	if (!hinput)	// KP headless
		return;

	if (!dedicated || !dedicated->value)
		return;

	if (console_textlen)
	{
		text[0] = '\r';
		memset(&text[1], ' ', console_textlen);
		text[console_textlen+1] = '\r';
		text[console_textlen+2] = 0;
		WriteFile(houtput, text, console_textlen+2, &dummy, NULL);
	}

	WriteFile(houtput, string, strlen(string), &dummy, NULL);

	if (console_textlen)
		WriteFile(houtput, console_text, console_textlen, &dummy, NULL);
}


/*
================
Sys_SendKeyEvents

Send Key_Event calls
================
*/
void Sys_SendKeyEvents (void)
{
    MSG        msg;

	while (PeekMessage (&msg, NULL, 0, 0, PM_NOREMOVE))
	{
		if (!GetMessage (&msg, NULL, 0, 0))
			Sys_Quit ();
		sys_msg_time = msg.time;
      	TranslateMessage (&msg);
      	DispatchMessage (&msg);
	}

	// grab frame time 
	sys_frame_time = timeGetTime();	// FIXME: should this be at start?
}



/*
================
Sys_GetClipboardData

================
*/
/*
================
Sys_ReadParentalLock

KP-PORT: retail CL_ReadParentalLockPassword 0x40EA50 -- the installer's
parental lock lives in HKLM\Software\Xatrix\Kingpin\1.00.000: a non-empty
"ParentalLock" value turns the lock on and "Password" is what
parental_password has to match to lift it for the session.
================
*/
qboolean Sys_ReadParentalLock (char *password, int size)
{
	HKEY	key;
	DWORD	type, len;
	BYTE	data[256];
	qboolean	locked = false;

	if (RegOpenKeyExA (HKEY_LOCAL_MACHINE, "Software\\Xatrix\\Kingpin\\1.00.000", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
		return false;

	len = sizeof(data);
	if (RegQueryValueExA (key, "ParentalLock", NULL, &type, data, &len) == ERROR_SUCCESS && data[0])
	{
		len = sizeof(data) - 1;
		memset (data, 0, sizeof(data));
		if (RegQueryValueExA (key, "Password", NULL, &type, data, &len) == ERROR_SUCCESS)
		{
			strncpy (password, (char *)data, size - 1);
			password[size - 1] = 0;
			locked = true;
		}
	}
	RegCloseKey (key);
	return locked;
}

/*
================
Sys_PhysicalMemoryMB

KP-PORT: total physical RAM in MB, for retail Mem_Init
(0x40EB20; retail used GlobalMemoryStatus, capped at 4 GB).
================
*/
int Sys_PhysicalMemoryMB (void)
{
	MEMORYSTATUSEX	ms;

	ms.dwLength = sizeof (ms);
	if (!GlobalMemoryStatusEx (&ms))
		return 0;
	return (int)(ms.ullTotalPhys / (1024 * 1024));
}

char *Sys_GetClipboardData( void )
{
	char *data = NULL;
	char *cliptext;

	if ( OpenClipboard( NULL ) != 0 )
	{
		HANDLE hClipboardData;

		if ( ( hClipboardData = GetClipboardData( CF_TEXT ) ) != 0 )
		{
			if ( ( cliptext = GlobalLock( hClipboardData ) ) != 0 ) 
			{
				data = malloc( GlobalSize( hClipboardData ) + 1 );
				strcpy( data, cliptext );
				GlobalUnlock( hClipboardData );
			}
		}
		CloseClipboard();
	}
	return data;
}

/*
==============================================================================

 WINDOWS CRAP

==============================================================================
*/

/*
=================
Sys_AppActivate
=================
*/
void Sys_AppActivate (void)
{
	ShowWindow ( cl_hwnd, SW_RESTORE);
	SetForegroundWindow ( cl_hwnd );
}

/*
========================================================================

GAME DLL

========================================================================
*/

static HINSTANCE	game_library;

/*
=================
Sys_UnloadGame
=================
*/
void Sys_UnloadGame (void)
{
	if (!FreeLibrary (game_library))
		Com_Error (ERR_FATAL, "FreeLibrary failed for game library");
	game_library = NULL;
}

/*
=================
Sys_GetGameAPI

Loads the game dll
=================
*/
void *Sys_GetGameAPI (void *parms)
{
	void	*(*GetGameAPI) (void *);
	char	name[MAX_OSPATH];
	char	*path;
	char	cwd[MAX_OSPATH];
#if defined _M_IX86
	const char *gamename = "gamex86.dll";

#ifdef NDEBUG
	const char *debugdir = "release";
#else
	const char *debugdir = "debug";
#endif

#elif defined _M_ALPHA
	const char *gamename = "gameaxp.dll";

#ifdef NDEBUG
	const char *debugdir = "releaseaxp";
#else
	const char *debugdir = "debugaxp";
#endif

#endif

	if (game_library)
		Com_Error (ERR_FATAL, "Sys_GetGameAPI without Sys_UnloadingGame");

	// check the current debug directory first for development purposes
	_getcwd (cwd, sizeof(cwd));
	Com_sprintf (name, sizeof(name), "%s/%s/%s", cwd, debugdir, gamename);
	game_library = LoadLibrary ( name );
	if (game_library)
	{
		Com_DPrintf ("LoadLibrary (%s)\n", name);
	}
	else
	{
		// retail (0x4495B5) checks the current directory in every build
		Com_sprintf (name, sizeof(name), "%s/%s", cwd, gamename);
		game_library = LoadLibrary ( name );
		if (game_library)
		{
			Com_DPrintf ("LoadLibrary (%s)\n", name);
		}
		else
		{
			// now run through the search paths
			path = NULL;
			while (1)
			{
				path = FS_NextPath (path);
				if (!path)
					return NULL;		// couldn't find one anywhere
				Com_sprintf (name, sizeof(name), "%s/%s", path, gamename);
				game_library = LoadLibrary (name);
				if (game_library)
				{
					Com_DPrintf ("LoadLibrary (%s)\n",name);
					break;
				}
			}
		}
	}

	GetGameAPI = (void *)GetProcAddress (game_library, "GetGameAPI");
	if (!GetGameAPI)
	{
		Sys_UnloadGame ();		
		return NULL;
	}

	return GetGameAPI (parms);
}

//=======================================================================


/*
==================
ParseCommandLine

==================
*/
void ParseCommandLine (LPSTR lpCmdLine)
{
	argc = 1;
	argv[0] = "exe";

	while (*lpCmdLine && (argc < MAX_NUM_ARGVS))
	{
		while (*lpCmdLine && ((*lpCmdLine <= 32) || (*lpCmdLine > 126)))
			lpCmdLine++;

		if (*lpCmdLine)
		{
			argv[argc] = lpCmdLine;
			argc++;

			while (*lpCmdLine && ((*lpCmdLine > 32) && (*lpCmdLine <= 126)))
				lpCmdLine++;

			if (*lpCmdLine)
			{
				*lpCmdLine = 0;
				lpCmdLine++;
			}
			
		}
	}

}

/*
==================
KP_RunIntro

Retail WinMain (0x4498F0) / RunIntro (0x44983E): unless "dedicated" is on
the command line, the first start of an installation with kpintro.exe (no
kingpin.ini yet) writes kingpin.ini with "skipintro=1" and plays the intro,
waiting until it exits. Paths are relative to the current directory.
==================
*/
static void KP_RunIntro (void)
{
	STARTUPINFOA		si;
	PROCESS_INFORMATION	pi;
	FILE				*f;
	int					i;

	for (i = 0; i < argc; i++)
		if (!strcmp (argv[i], "dedicated"))
			return;

	f = fopen ("kpintro.exe", "r");
	if (!f)
		return;
	fclose (f);

	f = fopen ("kingpin.ini", "r");
	if (f)
	{
		fclose (f);
		return;		// not the first start
	}
	f = fopen ("kingpin.ini", "w");
	if (f)
	{
		fprintf (f, "skipintro=1");
		fclose (f);
	}

	memset (&si, 0, sizeof(si));
	si.cb = sizeof(si);
	si.lpTitle = "New Title";
	si.dwX = 100;
	si.dwY = 100;
	si.dwXCountChars = 132;
	si.dwYCountChars = 10;
	si.dwFlags = STARTF_USEPOSITION | STARTF_USECOUNTCHARS;
	memset (&pi, 0, sizeof(pi));
	if (CreateProcessA ("kpintro.exe", NULL, NULL, NULL, TRUE, CREATE_NEW_CONSOLE, NULL, NULL, &si, &pi))
	{
		WaitForSingleObject (pi.hProcess, INFINITE);
		CloseHandle (pi.hProcess);
		CloseHandle (pi.hThread);
	}
}

/*
==================
WinMain

==================
*/
HINSTANCE	global_hInstance;

int WINAPI WinMain (HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
    MSG				msg;
	int				time, oldtime, newtime;
	char			*cddir;

    /* previous instances do not exist in Win32 */
    if (hPrevInstance)
        return 0;

	global_hInstance = hInstance;

	// KP-PORT: crash reporter (see KP_CrashHandler)
	{
		char	*p;

		GetModuleFileNameA (NULL, kp_crash_path, sizeof(kp_crash_path));
		p = strrchr (kp_crash_path, '\\');
		if (p)
			strcpy (p + 1, "crash.txt");
		else
			strcpy (kp_crash_path, "crash.txt");
		SetUnhandledExceptionFilter (KP_CrashHandler);
		KP_CheckPreviousSession ();
	}

	// retail (0x4498F0): the CD autorun checks this mutex to see whether
	// the game is already running
	CreateMutexA (NULL, TRUE, "KingpinAutorunMutex");

	ParseCommandLine (lpCmdLine);

	KP_RunIntro ();		// retail: before Qcommon_Init

	// KP-PORT: retail WinMain has no CD scan (Q2 looked for
	// install\data\quake2.exe on every drive and added +set cddir)
	cddir = NULL;
	if (cddir && argc < MAX_NUM_ARGVS - 3)
	{
		int		i;

		// don't override a cddir on the command line
		for (i=0 ; i<argc ; i++)
			if (!strcmp(argv[i], "cddir"))
				break;
		if (i == argc)
		{
			argv[argc++] = "+set";
			argv[argc++] = "cddir";
			argv[argc++] = cddir;
		}
	}

	Qcommon_Init (argc, argv);
	Com_Printf ("%s, built %s %s\n", KP_BUILD_NAME, __DATE__, __TIME__);	// KP-PORT: identify the build in logs
	oldtime = Sys_Milliseconds ();

    /* main window message loop */
	while (1)
	{
		// if at a full screen console, don't update unless needed
		if (Minimized || (dedicated && dedicated->value) )
		{
			Sleep (1);
		}

		while (PeekMessage (&msg, NULL, 0, 0, PM_NOREMOVE))
		{
			if (!GetMessage (&msg, NULL, 0, 0))
				Com_Quit ();
			sys_msg_time = msg.time;
			TranslateMessage (&msg);
   			DispatchMessage (&msg);
		}

		do
		{
			newtime = Sys_Milliseconds ();
			time = newtime - oldtime;
		} while (time < 1);
//			Con_Printf ("time:%5.2f - %5.2f = %5.2f\n", newtime, oldtime, time);

		//	_controlfp( ~( _EM_ZERODIVIDE /*| _EM_INVALID*/ ), _MCW_EM );
		_controlfp( _PC_24, _MCW_PC );
		Qcommon_Frame (time);

		oldtime = newtime;
	}

	// never gets here
    return TRUE;
}
