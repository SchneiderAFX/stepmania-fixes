#include "global.h"
#include "RageDisplay.h"
#include "RageTimer.h"
#include "RageLog.h"
#include "RageMath.h"
#include "RageUtil.h"
#include "RageFile.h"
#include "RageSurface_Save_BMP.h"
#include "RageSurface_Save_JPEG.h"
#include "RageSurface_Save_PNG.h"
#include "RageSurfaceUtils_Zoom.h"
#include "RageSurface.h"
#include "Preference.h"
#include "LocalizedString.h"
#include "DisplaySpec.h"
#include "arch/ArchHooks/ArchHooks.h"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h> // high resolution waitable timer for MaxFPS
#include <dwmapi.h> // DWM_TIMING_INFO; dwmapi.dll itself is loaded at run time
#include "archutils/Win32/GraphicsWindow.h"
#endif


// Statistics stuff
RageTimer	g_LastCheckTimer;
int		g_iNumVerts;
int		g_iFPS, g_iVPF, g_iCFPS;

int RageDisplay::GetFPS() const { return g_iFPS; }
int RageDisplay::GetVPF() const { return g_iVPF; }
int RageDisplay::GetCumFPS() const { return g_iCFPS; }

static int g_iFramesRenderedSinceLastCheck,
	   g_iFramesRenderedSinceLastReset,
	   g_iVertsRenderedSinceLastCheck,
	   g_iNumChecksSinceLastReset;
static RageTimer g_LastFrameEndedAt( RageZeroTimer );

struct Centering
{
	Centering( int iTranslateX = 0, int iTranslateY = 0, int iAddWidth = 0, int iAddHeight = 0 ):
		m_iTranslateX( iTranslateX ),
		m_iTranslateY( iTranslateY ),
		m_iAddWidth( iAddWidth ),
		m_iAddHeight( iAddHeight ) { }

	int m_iTranslateX, m_iTranslateY, m_iAddWidth, m_iAddHeight;
};

static std::vector<Centering> g_CenteringStack( 1, Centering(0, 0, 0, 0) );

RageDisplay*		DISPLAY	= nullptr; // global and accessible from anywhere in our program

Preference<bool>  LOG_FPS( "LogFPS", false );
Preference<float> g_fFrameLimitPercent( "FrameLimitPercent", 0.0f );
/* Most frames per second to draw, with or without vsync. -1 (the default)
 * matches the display's refresh rate, one frame per refresh, without vsync's
 * wait; 0 means no limit. Unlike FrameLimitPercent, this is a number of
 * frames, not a fraction of the refresh rate. Input is read on its own thread
 * and timestamped, so limiting the frame rate doesn't change how steps are
 * judged. */
Preference<int> g_iMaxFPS( "MaxFPS", -1 );

namespace
{
	using FrameClock = std::chrono::steady_clock;
	FrameClock::time_point g_NextFrameAt;
	bool g_bPacingFrames = false;
	/* How long a frame is meant to take, for the frame graph. */
	float g_fTargetSeconds = 1.0f / 60;

	/* The display's refresh timing, for MaxFPS's "match the display" setting. */
	struct RefreshTiming
	{
		FrameClock::duration period{};
		/* A recent vblank, when the platform tells: frames can then be lined
		 * up with the refreshes, not only come at the same rate. */
		bool bHaveVBlank = false;
		FrameClock::time_point vblank;
	};

	FrameClock::duration SecondsToDuration( double fSeconds )
	{
		return std::chrono::duration_cast<FrameClock::duration>( std::chrono::duration<double>(fSeconds) );
	}

#if defined(_WIN32)
	/* Ask the desktop compositor (DWM) for the real refresh timing. Display
	 * modes round the rate to whole hertz (143.98 Hz reads as 143 or 144), and
	 * that difference adds up to a repeated or skipped frame every few seconds.
	 * Returns false where DWM can't tell (Vista with composition off, or no
	 * dwmapi.dll); the display mode's rate is used then. */
	bool GetDwmRefreshTiming( RefreshTiming &out )
	{
		typedef HRESULT (WINAPI *GetTimingInfoFn)( HWND, DWM_TIMING_INFO * );
		static const GetTimingInfoFn pGetTimingInfo = [] {
			HMODULE hDwm = LoadLibraryW( L"dwmapi.dll" );
			return hDwm != nullptr?
				reinterpret_cast<GetTimingInfoFn>( GetProcAddress(hDwm, "DwmGetCompositionTimingInfo") ): nullptr;
		}();
		if( pGetTimingInfo == nullptr )
			return false;

		DWM_TIMING_INFO info;
		ZeroMemory( &info, sizeof(info) );
		info.cbSize = sizeof(info);
		// Windows 8.1 and newer only accept a null window here.
		if( FAILED(pGetTimingInfo(nullptr, &info)) )
			return false;

		LARGE_INTEGER freq, counter;
		if( !QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0 || !QueryPerformanceCounter(&counter) )
			return false;
		const FrameClock::time_point now = FrameClock::now();

		const double fPeriod = double( info.qpcRefreshPeriod ) / double( freq.QuadPart );
		if( !(fPeriod >= 1.0/1000 && fPeriod <= 1.0/20) )
			return false;
		out.period = SecondsToDuration( fPeriod );

		/* qpcVBlank is in QueryPerformanceCounter time; carry it over to
		 * FrameClock through the current time of both.
		 *
		 * The vblank may be old: in fullscreen DWM stops composing and only
		 * updates it now and then (about once a minute was seen). The refresh
		 * keeps its rate meanwhile, and the period is exact (whole counter
		 * ticks, at most 50 ns off per refresh with a 10 MHz counter), so the
		 * pacing counts whole periods on from it: two minutes later it is
		 * under a millisecond off, even at 144 Hz. An older one, or one from
		 * the future, isn't used. */
		const double fSinceVBlank = double( LONGLONG(counter.QuadPart) - LONGLONG(info.qpcVBlank) ) / double( freq.QuadPart );
		out.bHaveVBlank = info.qpcVBlank != 0 && fSinceVBlank > -1.0 && fSinceVBlank < 2 * 60.0;
		out.vblank = now - SecondsToDuration( fSinceVBlank );
		return true;
	}

	/* Refresh rate of the monitor the game window is on, in whole hertz, or 0
	 * if Windows doesn't say. The display mode's rate is the primary monitor's,
	 * and so is DWM's timing; with monitors at different rates (a 60 Hz primary
	 * and the game on a 144 Hz one) both would be wrong. */
	int GetWindowMonitorRate()
	{
		HMONITOR hMonitor = MonitorFromWindow( GraphicsWindow::GetHwnd(), MONITOR_DEFAULTTOPRIMARY );
		/* Looking the mode up can take a moment: only do it when the window
		 * moves to another monitor. */
		static HMONITOR hLastMonitor = nullptr;
		static int iLastRate = 0;
		if( hMonitor == hLastMonitor )
			return iLastRate;
		hLastMonitor = hMonitor;
		iLastRate = 0;

		MONITORINFOEXW info;
		ZeroMemory( &info, sizeof(info) );
		info.cbSize = sizeof(info);
		if( hMonitor == nullptr || !GetMonitorInfoW(hMonitor, &info) )
			return iLastRate;
		DEVMODEW dm;
		ZeroMemory( &dm, sizeof(dm) );
		dm.dmSize = sizeof(dm);
		// 0 and 1 mean "the hardware's default rate": unknown.
		if( EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1 )
			iLastRate = int( dm.dmDisplayFrequency );
		return iLastRate;
	}
#endif

	RefreshTiming g_Refresh;
	FrameClock::time_point g_RefreshCheckedAt;
	bool g_bRefreshChecked = false;

	const RefreshTiming &GetRefreshTiming( int iModeRate )
	{
		/* Asking again now and then keeps the frames lined up with the vblanks
		 * (the two clocks drift apart a little) and notices when the window
		 * moves to another display. */
		const FrameClock::time_point now = FrameClock::now();
		if( g_bRefreshChecked && now - g_RefreshCheckedAt < std::chrono::milliseconds(500) )
			return g_Refresh;
		g_bRefreshChecked = true;
		g_RefreshCheckedAt = now;

		RefreshTiming t;
		RString sSource;
#if defined(_WIN32)
		const int iWindowRate = GetWindowMonitorRate();
		if( iWindowRate > 0 )
			iModeRate = iWindowRate;
		/* DWM's rate is exact (143.98) where the mode's is whole hertz (143 or
		 * 144); more than 2 Hz apart, they're about different monitors. */
		if( GetDwmRefreshTiming(t) && (iWindowRate == 0 ||
			std::abs(1.0 / std::chrono::duration<double>(t.period).count() - iWindowRate) < 2.0) )
			sSource = t.bHaveVBlank? "the compositor, lined up with vblank": "the compositor";
		else
#endif
		{
			t = RefreshTiming();
			/* The display mode's rate: whole hertz, but there on every
			 * platform. 0 and 1 mean "the default rate", so assume 60. */
			const bool bKnown = iModeRate >= 20 && iModeRate <= 1000;
			t.period = SecondsToDuration( 1.0 / (bKnown? iModeRate: 60) );
			sSource = bKnown? "the display mode": "a guess (the display mode doesn't say)";
		}

		/* Log when the source or the rate changes, not every check. */
		static RString sLoggedSource;
		static double fLoggedHz = 0;
		const double fHz = 1.0 / std::chrono::duration<double>( t.period ).count();
		/* DWM measures the rate, so it wavers a little (143.98, 144.00). */
		if( sSource != sLoggedSource || std::abs(fHz - fLoggedHz) > 0.1 )
		{
			LOG->Info( "MaxFPS: matching the display at %.3f Hz, from %s", fHz, sSource.c_str() );
			sLoggedSource = sSource;
			fLoggedHz = fHz;
		}

		g_Refresh = t;
		return g_Refresh;
	}

	/* Wait until tp: sleep for most of the time, then spin for the last part,
	 * because sleeping alone can wake up a millisecond or two late. The spin
	 * doesn't yield: giving up the time slice can lose it for several ms. */
	void WaitUntil( FrameClock::time_point tp )
	{
		using std::chrono::microseconds;
#if defined(_WIN32)
		/* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Windows 10 1803 and newer)
		 * wakes up within about half a millisecond; older Windows don't have
		 * it and use Sleep, which timeBeginPeriod(1) makes ~1 ms accurate. */
		static HANDLE hTimer = [] {
			HANDLE h = CreateWaitableTimerExW( nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS );
			LOG->Info( "MaxFPS: waiting with %s", h != nullptr? "a high resolution timer": "Sleep" );
			return h;
		}();
		const FrameClock::duration margin = hTimer != nullptr? microseconds(700): microseconds(2000);
#else
		const FrameClock::duration margin = microseconds(300);
#endif
		for(;;)
		{
			const FrameClock::time_point now = FrameClock::now();
			if( now >= tp )
				return;
			const FrameClock::duration left = tp - now;
			if( left <= margin )
				continue; // spin

			const FrameClock::duration sleep = left - margin;
#if defined(_WIN32)
			if( hTimer != nullptr )
			{
				LARGE_INTEGER due; // negative: relative, in 100 ns units
				due.QuadPart = -LONGLONG( std::chrono::duration_cast<microseconds>(sleep).count() * 10 );
				if( SetWaitableTimer(hTimer, &due, 0, nullptr, nullptr, FALSE) )
				{
					WaitForSingleObject( hTimer, INFINITE );
					continue;
				}
			}
			const DWORD ms = DWORD( std::chrono::duration_cast<std::chrono::milliseconds>(sleep).count() );
			if( ms > 0 )
				Sleep( ms );
#else
			std::this_thread::sleep_for( sleep );
#endif
		}
	}

	/* Hold each frame back until period has passed since the previous one. */
	void PaceFixed( FrameClock::duration period )
	{
		/* A frame that comes late (a slow frame, a loading screen) starts the
		 * count over, instead of rushing the next ones out to catch up: that
		 * would make frames uneven. Small lateness is tolerated, so the rate
		 * stays exact. */
		const FrameClock::duration tolerance = std::chrono::microseconds(500);
		const FrameClock::time_point now = FrameClock::now();
		if( !g_bPacingFrames || now > g_NextFrameAt + tolerance )
			g_NextFrameAt = now;
		else
			WaitUntil( g_NextFrameAt );

		/* Step from the deadline, not from now, so the rate doesn't drift. */
		g_NextFrameAt += period;
		g_bPacingFrames = true;
	}

	bool g_bPacingToVBlank = false;
	FrameClock::time_point g_LastWake; // when the frame now ending started
	FrameClock::duration g_FrameWork{}; // how long a frame takes, from waking up to here

	/* One frame per refresh, each presented a little before a vblank. Without
	 * vsync nothing makes a frame wait for the display, so frames come at a
	 * steady phase of the refresh instead of drifting through it: every
	 * refresh gets exactly one new frame, none repeated or skipped. */
	void PaceToVBlank( const RefreshTiming &t )
	{
		const FrameClock::duration period = t.period;
		const FrameClock::time_point now = FrameClock::now();

		/* Take the slowest recent frame: rise at once, fall slowly, so one
		 * quick frame doesn't move the timing. A slow one (loading) counts as
		 * one refresh, so the estimate comes back down in a few dozen frames. */
		if( g_bPacingToVBlank )
		{
			const FrameClock::duration work = std::min( FrameClock::duration(now - g_LastWake), period );
			if( work > g_FrameWork )
				g_FrameWork = work;
			else
				g_FrameWork -= (g_FrameWork - work) / 32;
		}
		else
			g_FrameWork = period / 4;

		/* Aim to present a quarter of a refresh before the vblank: late enough
		 * that what's shown is recent, early enough that a slower frame still
		 * makes it in time (one that doesn't shows a refresh late, which looks
		 * like a stutter). Wake up the time a frame takes before that. */
		const FrameClock::duration work = std::min( g_FrameWork, period / 2 );
		const FrameClock::time_point base = t.vblank + (period * 3 / 4 - work);

		/* Never wake twice for the same refresh. */
		FrameClock::time_point earliest = now;
		if( g_bPacingToVBlank && g_LastWake + period / 2 > earliest )
			earliest = g_LastWake + period / 2;

		/* The first base + k * period at or after earliest. */
		const long long iSince = (earliest - base).count(), iPeriod = period.count();
		const long long k = iSince >= 0? (iSince + iPeriod - 1) / iPeriod: -(-iSince / iPeriod);
		WaitUntil( base + period * k );

		g_LastWake = FrameClock::now();
		g_bPacingToVBlank = true;
	}

	/* Hold each frame back as MaxFPS says. */
	void PaceFrame( bool bVsync, int iModeRate )
	{
		const int iMaxFPS = g_iMaxFPS.Get();
		bool bPaced = false, bPacedToVBlank = false;
		if( iModeRate > 0 )
			g_fTargetSeconds = 1.0f / iModeRate;

		if( iMaxFPS == 0 || !HOOKS->AppHasFocus() ) // unfocused, we already sleep below
		{
		}
		else if( iMaxFPS < 0 )
		{
			/* Vsync already holds each frame for the display's refresh. */
			if( !bVsync )
			{
				const RefreshTiming &t = GetRefreshTiming( iModeRate );
				g_fTargetSeconds = std::chrono::duration<float>( t.period ).count();
				if( t.bHaveVBlank )
				{
					PaceToVBlank( t );
					bPacedToVBlank = true;
				}
				else
				{
					// Only the rate is known: a fixed limit at that rate.
					PaceFixed( t.period );
					bPaced = true;
				}
			}
		}
		else
		{
			g_fTargetSeconds = 1.0f / std::max( iMaxFPS, 10 );
			PaceFixed( SecondsToDuration(1.0 / std::max(iMaxFPS, 10)) );
			bPaced = true;
		}

		/* Whichever isn't running starts over the next time it's used. */
		if( !bPaced )
			g_bPacingFrames = false;
		if( !bPacedToVBlank )
			g_bPacingToVBlank = false;
	}
}

namespace
{
	/* FrameTiming: the start of each part of the frame now running, and the
	 * last frames. Only touched from the main thread (see OnFrameThread). */
	std::thread::id g_FrameThread;
	std::atomic<bool> g_bHaveFrameThread{false};
	FrameClock::time_point g_PhaseStart[FrameTiming::NUM_Phase];
	bool g_bPhaseMarked[FrameTiming::NUM_Phase] = {};
	FrameTiming::Sample g_FrameSamples[FrameTiming::NUM_SAMPLES];
	int g_iNextFrameSample = 0, g_iNumFrameSamples = 0;

	bool OnFrameThread()
	{
		return g_bHaveFrameThread.load( std::memory_order_acquire ) && std::this_thread::get_id() == g_FrameThread;
	}

	void MarkPhase( FrameTiming::Phase p )
	{
		// before the first frame there is nothing to add the time to
		if( !OnFrameThread() || !g_bPhaseMarked[FrameTiming::Phase_Update] )
			return;
		g_PhaseStart[p] = FrameClock::now();
		g_bPhaseMarked[p] = true;
	}
}

float FrameTiming::Sample::Total() const
{
	float f = 0;
	for( float fPhase : fSeconds )
		f += fPhase;
	return f;
}

void FrameTiming::MarkUpdate()
{
	/* The game loop's thread is the main thread. */
	if( !g_bHaveFrameThread.load(std::memory_order_acquire) )
	{
		g_FrameThread = std::this_thread::get_id();
		g_bHaveFrameThread.store( true, std::memory_order_release );
	}
	if( !OnFrameThread() )
		return;

	const FrameClock::time_point now = FrameClock::now();
	if( g_bPhaseMarked[Phase_Update] )
	{
		/* Each part lasts until the next one that started (a part that
		 * didn't run, say the drawing of a frame that wasn't drawn, is 0). */
		Sample &sample = g_FrameSamples[g_iNextFrameSample];
		for( int p = 0; p < NUM_Phase; ++p )
		{
			sample.fSeconds[p] = 0;
			if( !g_bPhaseMarked[p] )
				continue;
			FrameClock::time_point end = now;
			for( int q = p + 1; q < NUM_Phase; ++q )
			{
				if( g_bPhaseMarked[q] )
				{
					end = g_PhaseStart[q];
					break;
				}
			}
			sample.fSeconds[p] = std::max( 0.0f, std::chrono::duration<float>(end - g_PhaseStart[p]).count() );
		}
		g_iNextFrameSample = (g_iNextFrameSample + 1) % NUM_SAMPLES;
		g_iNumFrameSamples = std::min( g_iNumFrameSamples + 1, NUM_SAMPLES );
	}

	for( bool &b : g_bPhaseMarked )
		b = false;
	g_PhaseStart[Phase_Update] = now;
	g_bPhaseMarked[Phase_Update] = true;
}

void FrameTiming::MarkDraw() { MarkPhase( Phase_Draw ); }
void FrameTiming::MarkPresent() { MarkPhase( Phase_Present ); }
void FrameTiming::MarkWait() { MarkPhase( Phase_Wait ); }

int FrameTiming::GetSamples( Sample *pOut, int iMax )
{
	const int iCount = std::min( iMax, g_iNumFrameSamples );
	for( int i = 0; i < iCount; ++i )
		pOut[i] = g_FrameSamples[(g_iNextFrameSample - iCount + i + NUM_SAMPLES) % NUM_SAMPLES];
	return iCount;
}

float FrameTiming::GetTargetSeconds()
{
	return g_fTargetSeconds;
}

static const char *RagePixelFormatNames[] = {
	"RGBA8",
	"BGRA8",
	"RGBA4",
	"RGB5A1",
	"RGB5",
	"RGB8",
	"PAL",
	"BGR8",
	"A1BGR5",
	"X1RGB5",
};
XToString( RagePixelFormat );

/* bNeedReloadTextures is set to true if the device was re-created and we need
 * to reload textures.  On failure, an error message is returned.
 * XXX: the renderer itself should probably be the one to try fallback modes */
static LocalizedString SETVIDEOMODE_FAILED ( "RageDisplay", "SetVideoMode failed:" );
RString RageDisplay::SetVideoMode( VideoModeParams p, bool &bNeedReloadTextures )
{
	RString err;
	std::vector<RString> vs;

	if( (err = this->TryVideoMode(p,bNeedReloadTextures)) == "" )
		return RString();
	LOG->Trace( "TryVideoMode failed: %s", err.c_str() );
	vs.push_back( err );

	// fall back to settings that will most likely work
	p.bpp = 16;
	if( (err = this->TryVideoMode(p,bNeedReloadTextures)) == "" )
		return RString();
	vs.push_back( err );

	// "Intel(R) 82810E Graphics Controller" won't accept a 16 bpp surface if
	// the desktop is 32 bpp, so try 32 bpp as well.
	p.bpp = 32;
	if( (err = this->TryVideoMode(p,bNeedReloadTextures)) == "" )
		return RString();
	vs.push_back( err );

	// Fall back on a known resolution good rather than 640 x 480.
	DisplaySpecs dr;
	this->GetDisplaySpecs(dr);
	if( dr.empty() )
	{
		vs.push_back( "No display resolutions" );
		return SETVIDEOMODE_FAILED.GetValue() + " " + join(";",vs);
	}

	DisplaySpec d =  *dr.begin();
	// Try to find DisplaySpec corresponding to requested display
	for (const auto &candidate: dr)
	{
		if (candidate.currentMode() != nullptr)
		{
			d = candidate;
			if (candidate.id() == p.sDisplayId)
			{
				break;
			}
		}
	}

	p.sDisplayId = d.id();
	const DisplayMode supported = d.currentMode() != nullptr ? *d.currentMode() : *d.supportedModes().begin();
	p.width = supported.width;
	p.height = supported.height;
	p.rate = std::round(supported.refreshRate);
	if( (err = this->TryVideoMode(p,bNeedReloadTextures)) == "" )
		return RString();
	vs.push_back( err );

	return SETVIDEOMODE_FAILED.GetValue() + " " + join(";",vs);
}

void RageDisplay::ProcessStatsOnFlip()
{
	g_iFramesRenderedSinceLastCheck++;
	g_iFramesRenderedSinceLastReset++;

	if( g_LastCheckTimer.PeekDeltaTime() >= 1.0f )	// update stats every 1 sec.
	{
		float fActualTime = g_LastCheckTimer.GetDeltaTime();
		g_iNumChecksSinceLastReset++;
		g_iFPS = std::lrint( g_iFramesRenderedSinceLastCheck / fActualTime );
		g_iCFPS = g_iFramesRenderedSinceLastReset / g_iNumChecksSinceLastReset;
		g_iCFPS = std::lrint( g_iCFPS / fActualTime );
		g_iVPF = g_iVertsRenderedSinceLastCheck / g_iFramesRenderedSinceLastCheck;
		g_iFramesRenderedSinceLastCheck = g_iVertsRenderedSinceLastCheck = 0;
		if( LOG_FPS )
		{
			RString sStats = GetStats();
			sStats.Replace( "\n", ", " );
			LOG->Trace( "%s", sStats.c_str() );
		}
	}
}

void RageDisplay::ResetStats()
{
	g_iFPS = g_iVPF = 0;
	g_iFramesRenderedSinceLastCheck = g_iFramesRenderedSinceLastReset = 0;
	g_iNumChecksSinceLastReset = 0;
	g_iVertsRenderedSinceLastCheck = 0;
	g_LastCheckTimer.GetDeltaTime();
}

RString RageDisplay::GetStats() const
{
	RString s;
	// If FPS == 0, we don't have stats yet.
	if( !GetFPS() )
		s = "-- FPS\n-- av FPS\n-- VPF";

	s = ssprintf( "%i FPS\n%i av FPS\n%i VPF", GetFPS(), GetCumFPS(), GetVPF() );

//	#if defined(_WIN32)
	s += "\n"+this->GetApiDescription();
//	#endif

	return s;
}

bool RageDisplay::BeginFrame()
{
	this->SetDefaultRenderStates();

	return true;
}

void RageDisplay::EndFrame()
{
	ProcessStatsOnFlip();

	/* Pace here, after the renderer has presented and finished the frame,
	 * rather than before presenting: how long presenting takes varies (with
	 * OpenGL, glFinish waits for the compositor), and waiting after it
	 * absorbs that, so each frame's update starts at an even interval. */
	const ActualVideoModeParams params = GetActualVideoModeParams();
	FrameTiming::MarkWait();
	PaceFrame( params.vsync, params.rate );
}

void RageDisplay::BeginConcurrentRendering()
{
	this->SetDefaultRenderStates();
}

void RageDisplay::StatsAddVerts( int iNumVertsRendered ) { g_iVertsRenderedSinceLastCheck += iNumVertsRendered; }

/* Draw a line as a quad.  GL_LINES with SmoothLines off can draw line
 * ends at odd angles--they're forced to axis-alignment regardless of the
 * angle of the line. */
void RageDisplay::DrawPolyLine(const RageSpriteVertex &p1, const RageSpriteVertex &p2, float LineWidth )
{
	// soh cah toa strikes strikes again!
	float opp = p2.p.x - p1.p.x;
	float adj = p2.p.y - p1.p.y;
	float hyp = std::pow(opp*opp + adj*adj, 0.5f);

	float lsin = opp/hyp;
	float lcos = adj/hyp;

	RageSpriteVertex v[4];

	v[0] = v[1] = p1;
	v[2] = v[3] = p2;

	float ydist = lsin * LineWidth/2;
	float xdist = lcos * LineWidth/2;

	v[0].p.x += xdist;
	v[0].p.y -= ydist;
	v[1].p.x -= xdist;
	v[1].p.y += ydist;
	v[2].p.x -= xdist;
	v[2].p.y += ydist;
	v[3].p.x += xdist;
	v[3].p.y -= ydist;

	this->DrawQuad(v);
}


void RageDisplay::DrawLineStripInternal( const RageSpriteVertex v[], int iNumVerts, float LineWidth )
{
	ASSERT( iNumVerts >= 2 );

	/* Draw a line strip with rounded corners using polys. This is used on
	 * cards that have strange allergic reactions to antialiased points and
	 * lines. */
	for( int i = 0; i < iNumVerts-1; ++i )
		DrawPolyLine(v[i], v[i+1], LineWidth);

	// Join the lines with circles so we get rounded corners.
	for( int i = 0; i < iNumVerts; ++i )
		DrawCircle( v[i], LineWidth/2 );
}

void RageDisplay::DrawCircleInternal( const RageSpriteVertex &p, float radius )
{
	const int subdivisions = 32;
	RageSpriteVertex v[subdivisions+2];
	v[0] = p;

	for(int i = 0; i < subdivisions+1; ++i)
	{
		const float fRotation = float(i) / subdivisions * 2*PI;
		const float fX = std::cos(fRotation) * radius;
		const float fY = -std::sin(fRotation) * radius;
		v[1+i] = v[0];
		v[1+i].p.x += fX;
		v[1+i].p.y += fY;
	}

	this->DrawFan( v, subdivisions+2 );
}


void RageDisplay::SetDefaultRenderStates()
{
	SetLighting( false );
	SetCullMode( CULL_NONE );
	SetZWrite( false );
	SetZTestMode( ZTEST_OFF );
	SetAlphaTest( true );
	SetBlendMode( BLEND_NORMAL );
	SetTextureFiltering( TextureUnit_1, true );
	SetZBias( 0 );
	LoadMenuPerspective( 0, 640, 480, 320, 240 ); // 0 FOV = ortho
}


// Matrix stuff
class MatrixStack
{
	std::vector<RageMatrix> stack;
public:

	MatrixStack(): stack()
	{
		stack.resize(1);
		LoadIdentity();
	}

	// Pops the top of the stack.
	void Pop()
	{
		stack.pop_back();
		ASSERT( stack.size() > 0 ); // underflow
	}

	// Pushes the stack by one, duplicating the current matrix.
	void Push()
	{
		stack.push_back( stack.back() );
		ASSERT( stack.size() < 100 ); // overflow
	}

	// Loads identity in the current matrix.
	void LoadIdentity()
	{
		RageMatrixIdentity( &stack.back() );
	}

	// Loads the given matrix into the current matrix
	void LoadMatrix( const RageMatrix& m )
	{
		stack.back() = m;
	}

	// Right-Multiplies the given matrix to the current matrix.
	// (transformation is about the current world origin)
	void MultMatrix( const RageMatrix& m )
	{
		RageMatrixMultiply( &stack.back(), &m, &stack.back() );
	}

	// Left-Multiplies the given matrix to the current matrix
	// (transformation is about the local origin of the object)
	void MultMatrixLocal( const RageMatrix& m )
	{
		RageMatrixMultiply( &stack.back(), &stack.back(), &m );
	}

	// Right multiply the current matrix with the computed rotation
	// matrix, counterclockwise about the given axis with the given angle.
	// (rotation is about the current world origin)
	void RotateX( float degrees )
	{
		RageMatrix m;
		RageMatrixRotationX( &m, degrees );
		MultMatrix( m );
	}
	void RotateY( float degrees )
	{
		RageMatrix m;
		RageMatrixRotationY( &m, degrees );
		MultMatrix( m );
	}
	void RotateZ( float degrees )
	{
		RageMatrix m;
		RageMatrixRotationZ( &m, degrees );
		MultMatrix( m );
	}

	// Left multiply the current matrix with the computed rotation
	// matrix. All angles are counterclockwise. (rotation is about the
	// local origin of the object)
	void RotateXLocal( float degrees )
	{
		RageMatrix m;
		RageMatrixRotationX( &m, degrees );
		MultMatrixLocal( m );
	}
	void RotateYLocal( float degrees )
 	{
		RageMatrix m;
		RageMatrixRotationY( &m, degrees );
		MultMatrixLocal( m );
	}
	void RotateZLocal( float degrees )
	{
		RageMatrix m;
		RageMatrixRotationZ( &m, degrees );
		MultMatrixLocal( m );
	}

	// Right multiply the current matrix with the computed scale
	// matrix. (transformation is about the current world origin)
	void Scale( float x, float y, float z )
 	{
		RageMatrix m;
		RageMatrixScaling( &m, x, y, z );
		MultMatrix( m );
	}

	// Left multiply the current matrix with the computed scale
	// matrix. (transformation is about the local origin of the object)
	void ScaleLocal( float x, float y, float z )
 	{
		RageMatrix m;
		RageMatrixScaling( &m, x, y, z );
		MultMatrixLocal( m );
	}

	// Right multiply the current matrix with the computed translation
	// matrix. (transformation is about the current world origin)
	void Translate( float x, float y, float z )
 	{
		RageMatrix m;
		RageMatrixTranslation( &m, x, y, z );
		MultMatrix( m );
	}

	// Left multiply the current matrix with the computed translation
	// matrix. (transformation is about the local origin of the object)
	void TranslateLocal( float x, float y, float z )
 	{
		RageMatrix m;
		RageMatrixTranslation( &m, x, y, z );
		MultMatrixLocal( m );
	}

	void SkewX( float fAmount )
	{
		RageMatrix m;
		RageMatrixSkewX( &m, fAmount );
		MultMatrixLocal( m );
	}

	void SkewY( float fAmount )
	{
		RageMatrix m;
		RageMatrixSkewY( &m, fAmount );
		MultMatrixLocal( m );
	}

	// Obtain the current matrix at the top of the stack
	const RageMatrix* GetTop() const { return &stack.back(); }
	void SetTop( const RageMatrix &m ) { stack.back() = m; }
};


static RageMatrix g_CenteringMatrix;
static MatrixStack g_ProjectionStack;
static MatrixStack g_ViewStack;
static MatrixStack g_WorldStack;
static MatrixStack g_TextureStack;


RageDisplay::RageDisplay()
{
	RageMatrixIdentity( &g_CenteringMatrix );
	g_ProjectionStack = MatrixStack();
	g_ViewStack = MatrixStack();
	g_WorldStack = MatrixStack();
	g_TextureStack = MatrixStack();

	// Register with Lua.
	{
		Lua *L = LUA->Get();
		lua_pushstring( L, "DISPLAY" );
		this->PushSelf( L );
		lua_settable( L, LUA_GLOBALSINDEX );
		LUA->Release( L );
	}
}

RageDisplay::~RageDisplay()
{
	// Unregister with Lua.
	LUA->UnsetGlobal( "DISPLAY" );
}

const RageMatrix* RageDisplay::GetCentering() const
{
	return &g_CenteringMatrix;
}

const RageMatrix* RageDisplay::GetProjectionTop() const
{
	return g_ProjectionStack.GetTop();
}

const RageMatrix* RageDisplay::GetViewTop() const
{
	return g_ViewStack.GetTop();
}

const RageMatrix* RageDisplay::GetWorldTop() const
{
	return g_WorldStack.GetTop();
}

const RageMatrix* RageDisplay::GetTextureTop() const
{
	return g_TextureStack.GetTop();
}

void RageDisplay::PushMatrix()
{
	g_WorldStack.Push();
}

void RageDisplay::PopMatrix()
{
	g_WorldStack.Pop();
}

void RageDisplay::Translate( float x, float y, float z )
{
	g_WorldStack.TranslateLocal(x, y, z);
}

void RageDisplay::TranslateWorld( float x, float y, float z )
{
	g_WorldStack.Translate(x, y, z);
}

void RageDisplay::Scale( float x, float y, float z )
{
	g_WorldStack.ScaleLocal(x, y, z);
}

void RageDisplay::RotateX( float deg )
{
	g_WorldStack.RotateXLocal( deg );
}

void RageDisplay::RotateY( float deg )
{
	g_WorldStack.RotateYLocal( deg );
}

void RageDisplay::RotateZ( float deg )
{
	g_WorldStack.RotateZLocal( deg );
}

void RageDisplay::SkewX( float fAmount )
{
	g_WorldStack.SkewX( fAmount );
}

void RageDisplay::SkewY( float fAmount )
{
	g_WorldStack.SkewY( fAmount );
}

void RageDisplay::PostMultMatrix( const RageMatrix &m )
{
	g_WorldStack.MultMatrix( m );
}

void RageDisplay::PreMultMatrix( const RageMatrix &m )
{
	g_WorldStack.MultMatrixLocal( m );
}

void RageDisplay::LoadIdentity()
{
	g_WorldStack.LoadIdentity();
}


void RageDisplay::TexturePushMatrix()
{
	g_TextureStack.Push();
}

void RageDisplay::TexturePopMatrix()
{
	g_TextureStack.Pop();
}

void RageDisplay::TextureTranslate( float x, float y )
{
	g_TextureStack.TranslateLocal(x, y, 0);
}


void RageDisplay::LoadMenuPerspective( float fovDegrees, float fWidth, float fHeight, float fVanishPointX, float fVanishPointY )
{
	// fovDegrees == 0 gives ortho projection.
	if( fovDegrees == 0 )
	{
 		float left = 0, right = fWidth, bottom = fHeight, top = 0;
		g_ProjectionStack.LoadMatrix( GetOrthoMatrix(left, right, bottom, top, -1000, +1000) );
 		g_ViewStack.LoadIdentity();
	}
	else
	{
		CLAMP( fovDegrees, 0.1f, 179.9f );
		float fovRadians = fovDegrees / 180.f * PI;
		float theta = fovRadians/2;
		float fDistCameraFromImage = fWidth/2 / std::tan( theta );

		fVanishPointX = SCALE( fVanishPointX, 0, fWidth, fWidth, 0 );
		fVanishPointY = SCALE( fVanishPointY, 0, fHeight, fHeight, 0 );

		fVanishPointX -= fWidth/2;
		fVanishPointY -= fHeight/2;

		// It's the caller's responsibility to push first.
		g_ProjectionStack.LoadMatrix(
			GetFrustumMatrix(
			  (fVanishPointX-fWidth/2)/fDistCameraFromImage,
			  (fVanishPointX+fWidth/2)/fDistCameraFromImage,
			  (fVanishPointY+fHeight/2)/fDistCameraFromImage,
			  (fVanishPointY-fHeight/2)/fDistCameraFromImage,
			  1,
			  fDistCameraFromImage+1000	) );

		g_ViewStack.LoadMatrix(
			RageLookAt(
				-fVanishPointX+fWidth/2, -fVanishPointY+fHeight/2, fDistCameraFromImage,
				-fVanishPointX+fWidth/2, -fVanishPointY+fHeight/2, 0,
				0.0f, 1.0f, 0.0f) );
	}
}


void RageDisplay::CameraPushMatrix()
{
	g_ProjectionStack.Push();
	g_ViewStack.Push();
}

void RageDisplay::CameraPopMatrix()
{
	g_ProjectionStack.Pop();
	g_ViewStack.Pop();
}


/* gluLookAt. The result is pre-multiplied to the matrix (M = L * M) instead of
 * post-multiplied. */
void RageDisplay::LoadLookAt( float fFOV, const RageVector3 &Eye, const RageVector3 &At, const RageVector3 &Up )
{
	float fAspect = GetActualVideoModeParams().fDisplayAspectRatio;
	g_ProjectionStack.LoadMatrix( GetPerspectiveMatrix(fFOV, fAspect, 1, 1000) );

	// Flip the Y coordinate, so positive numbers go down.
	g_ProjectionStack.Scale( 1, -1, 1 );

	g_ViewStack.LoadMatrix( RageLookAt(Eye.x, Eye.y, Eye.z, At.x, At.y, At.z, Up.x, Up.y, Up.z) );
}


RageMatrix RageDisplay::GetPerspectiveMatrix(float fovy, float aspect, float zNear, float zFar)
{
	float ymax = zNear * std::tan(fovy * PI / 360.0f);
	float ymin = -ymax;
	float xmin = ymin * aspect;
	float xmax = ymax * aspect;

	return GetFrustumMatrix(xmin, xmax, ymin, ymax, zNear, zFar);
}

RageSurface *RageDisplay::CreateSurfaceFromPixfmt( RagePixelFormat pixfmt,
						void *pixels, int width, int height, int pitch )
{
	const RagePixelFormatDesc *tpf = GetPixelFormatDesc(pixfmt);

	RageSurface *surf = CreateSurfaceFrom(
		width, height, tpf->bpp,
		tpf->masks[0], tpf->masks[1], tpf->masks[2], tpf->masks[3],
		(std::uint8_t *) pixels, pitch );

	return surf;
}

RagePixelFormat RageDisplay::FindPixelFormat( int iBPP, unsigned iRmask, unsigned iGmask, unsigned iBmask, unsigned iAmask, bool bRealtime )
{
	RagePixelFormatDesc tmp = { iBPP, { iRmask, iGmask, iBmask, iAmask } };

	FOREACH_ENUM( RagePixelFormat, iPixFmt )
	{
		const RagePixelFormatDesc *pf = GetPixelFormatDesc( RagePixelFormat(iPixFmt) );
		if( !SupportsTextureFormat(RagePixelFormat(iPixFmt), bRealtime) )
			continue;

		if( memcmp(pf, &tmp, sizeof(tmp)) )
			continue;
		return iPixFmt;
	}

	return RagePixelFormat_Invalid;
}

/* These convert to OpenGL's coordinate system: -1,-1 is the bottom-left,
 * +1,+1 is the top-right, and Z goes from -1 (viewer) to +1 (distance).
 * It's a little odd, but very well-defined. */
RageMatrix RageDisplay::GetOrthoMatrix( float l, float r, float b, float t, float zn, float zf )
{
	RageMatrix m(
		2/(r-l),      0,            0,           0,
		0,            2/(t-b),      0,           0,
		0,            0,            -2/(zf-zn),   0,
		-(r+l)/(r-l), -(t+b)/(t-b), -(zf+zn)/(zf-zn),  1 );
	return m;
}

RageMatrix RageDisplay::GetFrustumMatrix( float l, float r, float b, float t, float zn, float zf )
{
	// glFrustum
	float A = (r+l) / (r-l);
	float B = (t+b) / (t-b);
	float C = -1 * (zf+zn) / (zf-zn);
	float D = -1 * (2*zf*zn) / (zf-zn);
	RageMatrix m(
		2*zn/(r-l), 0,          0,  0,
		0,          2*zn/(t-b), 0,  0,
		A,          B,          C,  -1,
		0,          0,          D,  0 );
	return m;
}

void RageDisplay::ResolutionChanged()
{
	// The centering matrix depends on the resolution.
	UpdateCentering();
}

void RageDisplay::CenteringPushMatrix()
{
	g_CenteringStack.push_back( g_CenteringStack.back() );
	ASSERT( g_CenteringStack.size() < 100 ); // overflow
}

void RageDisplay::CenteringPopMatrix()
{
	g_CenteringStack.pop_back();
	ASSERT( g_CenteringStack.size() > 0 ); // underflow
	UpdateCentering();
}

void RageDisplay::ChangeCentering( int iTranslateX, int iTranslateY, int iAddWidth, int iAddHeight )
{
	g_CenteringStack.back() = Centering( iTranslateX, iTranslateY, iAddWidth, iAddHeight );

	UpdateCentering();
}

RageMatrix RageDisplay::GetCenteringMatrix( float fTranslateX, float fTranslateY, float fAddWidth, float fAddHeight ) const
{
	// in screen space, left edge = -1, right edge = 1, bottom edge = -1. top edge = 1
	float fWidth = (float) GetActualVideoModeParams().windowWidth;
	float fHeight = (float) GetActualVideoModeParams().windowHeight;
	float fPercentShiftX = SCALE( fTranslateX, 0, fWidth, 0, +2.0f );
	float fPercentShiftY = SCALE( fTranslateY, 0, fHeight, 0, -2.0f );
	float fPercentScaleX = SCALE( fAddWidth, 0, fWidth, 1.0f, 2.0f );
	float fPercentScaleY = SCALE( fAddHeight, 0, fHeight, 1.0f, 2.0f );

	RageMatrix m1;
	RageMatrix m2;
	RageMatrixTranslation(
		&m1,
		fPercentShiftX,
		fPercentShiftY,
		0 );
	RageMatrixScaling(
		&m2,
		fPercentScaleX,
		fPercentScaleY,
		1 );
	RageMatrix mOut;
	RageMatrixMultiply( &mOut, &m1, &m2 );
	return mOut;
}

void RageDisplay::UpdateCentering()
{
	const Centering &p = g_CenteringStack.back();
	g_CenteringMatrix = GetCenteringMatrix(
		(float) p.m_iTranslateX, (float) p.m_iTranslateY, (float) p.m_iAddWidth, (float) p.m_iAddHeight );
}

bool RageDisplay::SaveScreenshot( RString sPath, GraphicsFileFormat format )
{
	RageTimer timer;
	RageSurface *surface = this->CreateScreenshot();
//	LOG->Trace( "CreateScreenshot took %f seconds", timer.GetDeltaTime() );

	if (nullptr == surface)
	{
		LOG->Trace("CreateScreenshot failed to return a surface");
		return false;
	}

	/* Unless we're in lossless, resize the image to 640x480.  If we're saving lossy,
	 * there's no sense in saving 1280x960 screenshots, and we don't want to output
	 * screenshots in a strange (non-1) sample aspect ratio. */
	if( format != SAVE_LOSSLESS && format != SAVE_LOSSLESS_SENSIBLE )
	{
		// Maintain the DAR.
		ASSERT( GetActualVideoModeParams().fDisplayAspectRatio > 0 );
		int iHeight = 480;
		// This used to be lrint. However, lrint causes odd resolutions like
		// 639x480 (4:3) and 853x480 (16:9). ceil gives correct values. -aj
		int iWidth = std::ceil( iHeight * GetActualVideoModeParams().fDisplayAspectRatio );
		timer.Touch();
		RageSurfaceUtils::Zoom( surface, iWidth, iHeight );
//		LOG->Trace( "%ix%i -> %ix%i (%.3f) in %f seconds", surface->w, surface->h, iWidth, iHeight, GetActualVideoModeParams().fDisplayAspectRatio, timer.GetDeltaTime() );
	}

	RageFile out;
	if( !out.Open( sPath, RageFile::WRITE ) )
	{
		LOG->Trace("Couldn't write %s: %s", sPath.c_str(), out.GetError().c_str() );
		SAFE_DELETE( surface );
		return false;
	}

	bool bSuccess = false;
	timer.Touch();
	RString strError = "";
	switch( format )
	{
	case SAVE_LOSSLESS:
		bSuccess = RageSurfaceUtils::SaveBMP( surface, out );
		break;
	case SAVE_LOSSLESS_SENSIBLE:
		bSuccess = RageSurfaceUtils::SavePNG( surface, out, strError );
		break;
	case SAVE_LOSSY_LOW_QUAL:
		bSuccess = RageSurfaceUtils::SaveJPEG( surface, out, false );
		break;
	case SAVE_LOSSY_HIGH_QUAL:
		bSuccess = RageSurfaceUtils::SaveJPEG( surface, out, true );
		break;
	DEFAULT_FAIL( format );
	}
//	LOG->Trace( "Saving Screenshot file took %f seconds.", timer.GetDeltaTime() );

	SAFE_DELETE( surface );

	if( !bSuccess )
	{
		LOG->Trace("Couldn't write %s: %s", sPath.c_str(), out.GetError().c_str() );
		return false;
	}

	return true;
}

void RageDisplay::DrawQuads( const RageSpriteVertex v[], int iNumVerts )
{
	ASSERT( (iNumVerts%4) == 0 );

	if(!iNumVerts)
		return;

	this->DrawQuadsInternal(v,iNumVerts);

	StatsAddVerts(iNumVerts);
}

void RageDisplay::DrawQuadStrip( const RageSpriteVertex v[], int iNumVerts )
{
	ASSERT( (iNumVerts%2) == 0 );

	if(iNumVerts < 4)
		return;

	this->DrawQuadStripInternal(v,iNumVerts);

	StatsAddVerts(iNumVerts);
}

void RageDisplay::DrawFan( const RageSpriteVertex v[], int iNumVerts )
{
	ASSERT( iNumVerts >= 3 );

	this->DrawFanInternal(v,iNumVerts);

	StatsAddVerts(iNumVerts);
}

void RageDisplay::DrawStrip( const RageSpriteVertex v[], int iNumVerts )
{
	ASSERT( iNumVerts >= 3 );

	this->DrawStripInternal(v,iNumVerts);

	StatsAddVerts(iNumVerts);
}

void RageDisplay::DrawTriangles( const RageSpriteVertex v[], int iNumVerts )
{
	if( iNumVerts == 0 )
		return;

	ASSERT( iNumVerts >= 3 );

	this->DrawTrianglesInternal(v,iNumVerts);

	StatsAddVerts(iNumVerts);
}

void RageDisplay::DrawCompiledGeometry( const RageCompiledGeometry *p, int iMeshIndex, const std::vector<msMesh> &vMeshes )
{
	this->DrawCompiledGeometryInternal( p, iMeshIndex );

	StatsAddVerts( vMeshes[iMeshIndex].Triangles.size() );
}

void RageDisplay::DrawLineStrip( const RageSpriteVertex v[], int iNumVerts, float LineWidth )
{
	ASSERT( iNumVerts >= 2 );

	this->DrawLineStripInternal( v, iNumVerts, LineWidth );
}

/*
 * Draw a strip of:
 *
 * 0..1..2
 * . /.\ .
 * ./ . \.
 * 3..4..5
 * . /.\ .
 * ./ . \.
 * 6..7..8
 */

void RageDisplay::DrawSymmetricQuadStrip( const RageSpriteVertex v[], int iNumVerts )
{
	ASSERT( iNumVerts >= 3 );

	if( iNumVerts < 6 )
		return;

	this->DrawSymmetricQuadStripInternal( v, iNumVerts );

	StatsAddVerts( iNumVerts );
}

void RageDisplay::DrawCircle( const RageSpriteVertex &v, float radius )
{
	this->DrawCircleInternal( v, radius );
}

void RageDisplay::FrameLimitBeforeVsync( int iFPS )
{
	ASSERT( iFPS != 0 );

	int iDelayMicroseconds = 0;
	if( g_fFrameLimitPercent.Get() > 0.0f && !g_LastFrameEndedAt.IsZero() )
	{
		float fFrameTime = g_LastFrameEndedAt.GetDeltaTime();
		float fExpectedTime = 1.0f / iFPS;

		/* This is typically used to turn some of the delay that would normally
		 * be waiting for vsync and turn it into a usleep, to make sure we give
		 * up the CPU.  If we overshoot the sleep, then we'll miss the vsync,
		 * so allow tweaking the amount of time we expect a frame to take.
		 * Frame limiting is disabled by setting this to 0. */
		fExpectedTime *= g_fFrameLimitPercent.Get();
		float fExtraTime = fExpectedTime - fFrameTime;

		iDelayMicroseconds = int(fExtraTime * 1000000);
	}

	if( !HOOKS->AppHasFocus() )
		iDelayMicroseconds = std::max( iDelayMicroseconds, 10000 ); // give some time to other processes and threads

	if( iDelayMicroseconds > 0 )
		usleep( iDelayMicroseconds );
}

void RageDisplay::FrameLimitAfterVsync()
{
	if( g_fFrameLimitPercent.Get() == 0.0f )
		return;

	g_LastFrameEndedAt.Touch();
}


RageCompiledGeometry::~RageCompiledGeometry()
{
	m_bNeedsNormals = false;
}

void RageCompiledGeometry::Set( const std::vector<msMesh> &vMeshes, bool bNeedsNormals )
{
	m_bNeedsNormals = bNeedsNormals;

	std::size_t totalVerts = 0;
	std::size_t totalTriangles = 0;

	m_bAnyNeedsTextureMatrixScale = false;

	m_vMeshInfo.resize( vMeshes.size() );
	for( unsigned i=0; i<vMeshes.size(); i++ )
	{
		const msMesh& mesh = vMeshes[i];
		const std::vector<RageModelVertex> &Vertices = mesh.Vertices;
		const std::vector<msTriangle> &Triangles = mesh.Triangles;

		MeshInfo& meshInfo = m_vMeshInfo[i];
		meshInfo.m_bNeedsTextureMatrixScale = false;

		meshInfo.iVertexStart = totalVerts;
		meshInfo.iVertexCount = Vertices.size();
		meshInfo.iTriangleStart = totalTriangles;
		meshInfo.iTriangleCount = Triangles.size();

		totalVerts += Vertices.size();
		totalTriangles += Triangles.size();

		for( unsigned j = 0; j < Vertices.size(); ++j )
		{
			if( Vertices[j].TextureMatrixScale.x != 1.0f || Vertices[j].TextureMatrixScale.y != 1.0f )
			{
				meshInfo.m_bNeedsTextureMatrixScale = true;
				m_bAnyNeedsTextureMatrixScale = true;
			}
		}
	}

	this->Allocate( vMeshes );

	Change( vMeshes );
}

// lua start
#include "LuaBinding.h"

// Register with Lua.
static void register_REFRESH_DEFAULT(lua_State *L)
{
	lua_pushstring( L, "REFRESH_DEFAULT" );
	lua_pushinteger( L, REFRESH_DEFAULT );
	lua_settable( L, LUA_GLOBALSINDEX);
}
REGISTER_WITH_LUA_FUNCTION( register_REFRESH_DEFAULT );


/** @brief Allow Lua to have access to the RageDisplay. */
class LunaRageDisplay: public Luna<RageDisplay>
{
public:
	static int GetDisplayWidth( T* p, lua_State *L )
	{
		VideoModeParams params = p->GetActualVideoModeParams();
		LuaHelpers::Push( L, params.width );
		return 1;
	}

	static int GetDisplayHeight( T* p, lua_State *L )
	{
		VideoModeParams params = p->GetActualVideoModeParams();
		LuaHelpers::Push( L, params.height );
		return 1;
	}

	static int GetFPS( T* p, lua_State *L )
	{
		lua_pushnumber(L, p->GetFPS());
		return 1;
	}

	static int GetVPF( T* p, lua_State *L )
	{
		lua_pushnumber(L, p->GetVPF());
		return 1;
	}

	static int GetCumFPS( T* p, lua_State *L )
	{
		lua_pushnumber(L, p->GetCumFPS());
		return 1;
	}

	static int GetDisplaySpecs( T* p, lua_State *L )
	{
		DisplaySpecs s;
		p->GetDisplaySpecs(s);
		pushDisplaySpecs(L, s);
		return 1;
	}

	static int SupportsRenderToTexture( T* p, lua_State *L )
	{
		lua_pushboolean(L, p->SupportsRenderToTexture());
		return 1;
	}

	static int SupportsFullscreenBorderlessWindow( T* p, lua_State *L )
	{
		lua_pushboolean(L, p->SupportsFullscreenBorderlessWindow());
		return 1;
	}

	LunaRageDisplay()
	{
		ADD_METHOD( GetDisplayWidth );
		ADD_METHOD( GetDisplayHeight );
		ADD_METHOD( GetFPS );
		ADD_METHOD( GetVPF );
		ADD_METHOD( GetCumFPS );
		ADD_METHOD( GetDisplaySpecs );
		ADD_METHOD( SupportsRenderToTexture );
		ADD_METHOD( SupportsFullscreenBorderlessWindow );
	}
};

LUA_REGISTER_CLASS( RageDisplay )
// lua end

/*
 * Copyright (c) 2001-2004 Chris Danford, Glenn Maynard
 * All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the
 * "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, and/or sell copies of the Software, and to permit persons to
 * whom the Software is furnished to do so, provided that the above
 * copyright notice(s) and this permission notice appear in all copies of
 * the Software and that both the above copyright notice(s) and this
 * permission notice appear in supporting documentation.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF
 * THIRD PARTY RIGHTS. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR HOLDERS
 * INCLUDED IN THIS NOTICE BE LIABLE FOR ANY CLAIM, OR ANY SPECIAL INDIRECT
 * OR CONSEQUENTIAL DAMAGES, OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS
 * OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR
 * OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
 * PERFORMANCE OF THIS SOFTWARE.
 */

