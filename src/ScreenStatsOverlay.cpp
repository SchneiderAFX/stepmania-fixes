#include "global.h"
#include "ScreenStatsOverlay.h"
#include "ActorUtil.h"
#include "PrefsManager.h"
#include "RageDisplay.h"
#include "RageLog.h"
#include "ScreenDimensions.h"
#include "ThemeManager.h"

#include <algorithm>

REGISTER_SCREEN_CLASS( ScreenStatsOverlay );

void ScreenStatsOverlay::Init()
{
	Screen::Init();

 	m_textStats.LoadFromFont( THEME->GetPathF(m_sName,"stats") );
	m_textStats.SetName( "Stats" );
	LOAD_ALL_COMMANDS_AND_SET_XY_AND_ON_COMMAND( m_textStats ); 
	this->AddChild( &m_textStats );

	/* "Was that a skip?"  This displays a message when an update takes
	 * abnormally long, to quantify skips more precisely, verify them
	 * when they're subtle, and show the time it happened, so you can pinpoint
	 * the time in the log. */
	m_LastSkip = 0;

	SHOW_SKIPS.Load( m_sName, "ShowSkips" );
	if( SHOW_SKIPS )
	{
		SKIP_X.Load( m_sName, "SkipX" );
		SKIP_Y.Load( m_sName, "SkipY" );
		SKIP_SPACING_Y.Load( m_sName, "SkipSpacingY" );
		SKIP_WIDTH.Load( m_sName, "SkipWidth" );

		RectF rectSkips = RectF(
			SKIP_X-SKIP_WIDTH/2, 
			SKIP_Y-(SKIP_SPACING_Y*NUM_SKIPS_TO_SHOW)/2 - 10, 
			SKIP_X+SKIP_WIDTH/2, 
			SKIP_Y+(SKIP_SPACING_Y*NUM_SKIPS_TO_SHOW)/2 + 10
			);
		m_rectSkips = rectSkips;
		m_quadSkipBackground.StretchTo( rectSkips );
		m_quadSkipBackground.SetDiffuse( RageColor(0,0,0,0.4f) );
		this->AddChild(&m_quadSkipBackground);

		for( int i=0; i<NUM_SKIPS_TO_SHOW; i++ )
		{
			/* This is somewhat big.  Let's put it on the right side, where it'll
			 * obscure the 2P side during gameplay; there's nowhere to put it that
			 * doesn't obscure something, and it's just a diagnostic. */
			m_textSkips[i].LoadFromFont( THEME->GetPathF("Common","normal") );
			m_textSkips[i].SetX( SKIP_X );
			m_fSkipY[i] = SCALE( i, 0, NUM_SKIPS_TO_SHOW-1, rectSkips.top + 10, rectSkips.bottom - 10 );
			m_textSkips[i].SetY( m_fSkipY[i] );
			m_textSkips[i].SetDiffuse( RageColor(1,1,1,0) );
			m_textSkips[i].SetShadowLength( 0 );
			this->AddChild( &m_textSkips[i] );
		}
	}

	/* The frame graph (preference ShowFrameGraph). It goes in the lower right
	 * corner, with the skips moved up over it, so the left side (player 1's)
	 * stays clear. A theme may place it with the metrics FrameGraphX and
	 * FrameGraphY (its top left) and size it with FrameGraphWidth and
	 * FrameGraphHeight; the skips then stay where they are. */
	auto Metric = [this]( const char *sName, float fDefault )
	{
		return THEME->HasMetric( m_sName, sName )? THEME->GetMetricF( m_sName, sName ): fDefault;
	};
	m_fFrameGraphWidth = Metric( "FrameGraphWidth", 360 );
	m_fFrameGraphHeight = Metric( "FrameGraphHeight", 60 );
	m_bFrameGraphFromMetrics = THEME->HasMetric( m_sName, "FrameGraphX" ) && THEME->HasMetric( m_sName, "FrameGraphY" );
	if( m_bFrameGraphFromMetrics )
	{
		const float fGraphX = THEME->GetMetricF( m_sName, "FrameGraphX" );
		const float fGraphY = THEME->GetMetricF( m_sName, "FrameGraphY" );
		m_rectFrameGraph = RectF( fGraphX, fGraphY, fGraphX + m_fFrameGraphWidth, fGraphY + m_fFrameGraphHeight );
	}

	m_quadFrameGraphBackground.SetDiffuse( RageColor(0,0,0,0.85f) );
	this->AddChild( &m_quadFrameGraphBackground );

	m_FrameGraph.SetGraphSize( m_fFrameGraphWidth, m_fFrameGraphHeight );
	this->AddChild( &m_FrameGraph );

	m_textFrameGraph.LoadFromFont( THEME->GetPathF("Common","normal") );
	m_textFrameGraph.SetHorizAlign( align_left );
	m_textFrameGraph.SetVertAlign( align_bottom );
	m_textFrameGraph.SetZoom( 0.4f );
	m_textFrameGraph.SetShadowLength( 0 );
	this->AddChild( &m_textFrameGraph );

	LayoutFrameGraph();

	m_FrameSamples.resize( FrameTiming::NUM_SAMPLES );

	this->SubscribeToMessage( "ShowStatsChanged" );
}

void ScreenStatsOverlay::Update( float fDeltaTime )
{
	Screen::Update(fDeltaTime);

	static bool bShowStatsWasOn = false;

	if( PREFSMAN->m_bShowStats && !bShowStatsWasOn )
	{
		// Reset skip timer when we toggle Stats on so we don't show a large skip
		// from the span when stats were turned off.
		m_timerSkip.Touch();
	}
	bShowStatsWasOn = PREFSMAN->m_bShowStats.Get();

	const bool bShowStats = PREFSMAN->m_bShowStats.Get();
	const bool bShowFrameGraph = PREFSMAN->m_bShowFrameGraph.Get();
	this->SetVisible( bShowStats || bShowFrameGraph );

	m_textStats.SetVisible( bShowStats );
	m_quadSkipBackground.SetVisible( bShowStats );
	for( BitmapText &text : m_textSkips )
		text.SetVisible( bShowStats );
	if( bShowStats )
	{
		m_textStats.SetText( DISPLAY->GetStats() );
		if ( SHOW_SKIPS )
			UpdateSkips();
	}

	m_FrameGraph.SetVisible( bShowFrameGraph );
	m_quadFrameGraphBackground.SetVisible( bShowFrameGraph );
	m_textFrameGraph.SetVisible( bShowFrameGraph );
	float fSkipOffsetY = 0;
	if( bShowFrameGraph )
	{
		UpdateFrameGraph();
		LayoutFrameGraph();

		/* The skips go right over the graph, which takes their corner. */
		if( SHOW_SKIPS && !m_bFrameGraphFromMetrics )
		{
			const float fPanelTop = m_rectFrameGraph.top - std::max( m_textFrameGraph.GetZoomedHeight(), 20.0f ) - 6;
			fSkipOffsetY = std::min( 0.0f, fPanelTop - 4 - m_rectSkips.bottom );
		}
	}
	if( SHOW_SKIPS )
		MoveSkips( fSkipOffsetY );
}

void ScreenStatsOverlay::MoveSkips( float fOffsetY )
{
	RectF rect = m_rectSkips;
	rect.top += fOffsetY;
	rect.bottom += fOffsetY;
	m_quadSkipBackground.StretchTo( rect );
	for( int i = 0; i < NUM_SKIPS_TO_SHOW; ++i )
		m_textSkips[i].SetY( m_fSkipY[i] + fOffsetY );
}

void ScreenStatsOverlay::LayoutFrameGraph()
{
	// room for the graph's text, above it
	const float fTextHeight = std::max( m_textFrameGraph.GetZoomedHeight(), 20.0f ) + 2;

	/* The lower right corner, unless the theme placed it. */
	if( !m_bFrameGraphFromMetrics )
	{
		const float fRight = SCREEN_RIGHT - 8, fBottom = SCREEN_BOTTOM - 8;
		m_rectFrameGraph = RectF( fRight - m_fFrameGraphWidth, fBottom - m_fFrameGraphHeight, fRight, fBottom );
	}

	/* The text goes above the graph; the background covers both, however
	 * wide the text is (wider than the graph, it reaches further left). */
	const float fPanelLeft = std::min( m_rectFrameGraph.left, m_rectFrameGraph.right - m_textFrameGraph.GetZoomedWidth() );
	m_FrameGraph.SetXY( m_rectFrameGraph.left, m_rectFrameGraph.top );
	m_textFrameGraph.SetXY( fPanelLeft, m_rectFrameGraph.top - 2 );
	m_quadFrameGraphBackground.StretchTo( RectF(fPanelLeft - 4, m_rectFrameGraph.top - fTextHeight - 4,
		m_rectFrameGraph.right + 4, m_rectFrameGraph.bottom + 4) );
}

namespace
{
	/* The colors of the parts of a frame (FrameTiming::Phase), in the graph
	 * and in its text. */
	const RageColor g_PhaseColors[FrameTiming::NUM_Phase] =
	{
		RageColor( 0.35f, 0.75f, 1.0f, 1 ),	// update: light blue
		RageColor( 0.45f, 0.95f, 0.45f, 1 ),	// draw: green
		RageColor( 1.0f, 0.65f, 0.2f, 1 ),	// present: orange
		RageColor( 0.55f, 0.55f, 0.6f, 1 ),	// wait: gray
	};
	const char *const g_PhaseNames[FrameTiming::NUM_Phase] = { "update", "draw", "present", "wait" };
}

void ScreenStatsOverlay::UpdateFrameGraph()
{
	const int iCount = FrameTiming::GetSamples( m_FrameSamples.data(), static_cast<int>(m_FrameSamples.size()) );
	m_FrameGraph.SetSamples( m_FrameSamples.data(), iCount );

	/* The top of the graph is three times the time a frame is meant to take,
	 * so a frame that takes too long stands out; a longer one is cut off. */
	const float fTarget = std::max( FrameTiming::GetTargetSeconds(), 0.001f );
	m_FrameGraph.SetTopSeconds( fTarget * 3 );

	/* The numbers change a few times a second, so they can be read. */
	if( iCount == 0 || m_timerFrameGraphText.PeekDeltaTime() < 0.25f )
		return;
	m_timerFrameGraphText.Touch();

	std::vector<float> vTotals( iCount );
	float fPhaseSum[FrameTiming::NUM_Phase] = {};
	for( int i = 0; i < iCount; ++i )
	{
		vTotals[i] = m_FrameSamples[i].Total();
		for( int p = 0; p < FrameTiming::NUM_Phase; ++p )
			fPhaseSum[p] += m_FrameSamples[i].fSeconds[p];
	}
	float fSum = 0;
	for( float f : vTotals )
		fSum += f;
	std::sort( vTotals.begin(), vTotals.end() );
	const float fP99 = vTotals[std::min( iCount - 1, iCount * 99 / 100 )];

	RString sLine1 = ssprintf( "frame %.2f ms  p99 %.2f  max %.2f  target %.2f (%.0f Hz)",
		1000 * fSum / iCount, 1000 * fP99, 1000 * vTotals.back(), 1000 * fTarget, 1 / fTarget );
	RString sLine2;
	std::size_t iPhaseStart[FrameTiming::NUM_Phase], iPhaseLength[FrameTiming::NUM_Phase];
	for( int p = 0; p < FrameTiming::NUM_Phase; ++p )
	{
		if( p != 0 )
			sLine2 += "  ";
		const RString sPhase = ssprintf( "%s %.2f", g_PhaseNames[p], 1000 * fPhaseSum[p] / iCount );
		iPhaseStart[p] = sLine2.size();
		iPhaseLength[p] = sPhase.size();
		sLine2 += sPhase;
	}
	m_textFrameGraph.SetText( sLine1 + "\n" + sLine2 );

	/* Each part's average in that part's color (positions in the whole
	 * text, line break included). */
	m_textFrameGraph.ClearAttributes();
	for( int p = 0; p < FrameTiming::NUM_Phase; ++p )
	{
		BitmapText::Attribute attr = m_textFrameGraph.GetDefaultAttribute();
		attr.length = static_cast<int>( iPhaseLength[p] );
		RageColor color = g_PhaseColors[p];
		color.a = 1;
		if( p == FrameTiming::Phase_Wait )
			color = RageColor( 0.7f, 0.7f, 0.7f, 1 );
		for( RageColor &c : attr.diffuse )
			c = color;
		m_textFrameGraph.AddAttribute( sLine1.size() + 1 + iPhaseStart[p], attr );
	}
}

void FrameGraph::SetSamples( const FrameTiming::Sample *pSamples, int iCount )
{
	m_Samples.assign( pSamples, pSamples + iCount );
}

void FrameGraph::AddQuad( float fLeft, float fTop, float fRight, float fBottom, const RageColor &color )
{
	RageSpriteVertex v[4];
	v[0].p = RageVector3( fLeft, fTop, 0 );		// top left
	v[1].p = RageVector3( fLeft, fBottom, 0 );	// bottom left
	v[2].p = RageVector3( fRight, fBottom, 0 );	// bottom right
	v[3].p = RageVector3( fRight, fTop, 0 );	// top right
	for( RageSpriteVertex &vertex : v )
		vertex.c = color;
	m_Vertices.insert( m_Vertices.end(), v, v + 4 );
}

void FrameGraph::DrawPrimitives()
{
	m_Vertices.clear();
	const float fScale = m_fHeight / std::max( m_fTopSeconds, 0.0001f );
	const float fBarWidth = m_fWidth / FrameTiming::NUM_SAMPLES;

	/* The newest frame is on the right. */
	const int iFirstSlot = FrameTiming::NUM_SAMPLES - static_cast<int>( m_Samples.size() );
	for( std::size_t i = 0; i < m_Samples.size(); ++i )
	{
		const float fLeft = (iFirstSlot + i) * fBarWidth;
		const float fRight = fLeft + fBarWidth;
		float fY = m_fHeight;
		for( int p = 0; p < FrameTiming::NUM_Phase && fY > 0; ++p )
		{
			const float fTop = std::max( fY - m_Samples[i].fSeconds[p] * fScale, 0.0f );
			if( fTop < fY )
				AddQuad( fLeft, fTop, fRight, fY, g_PhaseColors[p] );
			fY = fTop;
		}
		// cut off: a red mark at the top
		if( m_Samples[i].Total() > m_fTopSeconds )
			AddQuad( fLeft, 0, fRight, 3, RageColor(1, 0.2f, 0.2f, 1) );
	}

	/* The time a frame is meant to take (a third of the way up) and twice it. */
	AddQuad( 0, m_fHeight * 2 / 3 - 0.5f, m_fWidth, m_fHeight * 2 / 3 + 0.5f, RageColor(1, 1, 1, 0.8f) );
	AddQuad( 0, m_fHeight / 3 - 0.5f, m_fWidth, m_fHeight / 3 + 0.5f, RageColor(1, 1, 0.3f, 0.6f) );

	DISPLAY->ClearAllTextures();
	DISPLAY->SetTextureMode( TextureUnit_1, TextureMode_Modulate );
	Actor::SetTextureRenderStates();
	DISPLAY->DrawQuads( m_Vertices.data(), static_cast<int>(m_Vertices.size()) );
}

void ScreenStatsOverlay::AddTimestampLine( const RString &txt, const RageColor &color )
{
	m_textSkips[m_LastSkip].SetText( txt );
	m_textSkips[m_LastSkip].StopTweening();
	m_textSkips[m_LastSkip].SetDiffuse( RageColor(1,1,1,1) );
	m_textSkips[m_LastSkip].BeginTweening( 0.2f );
	m_textSkips[m_LastSkip].SetDiffuse( color );
	m_textSkips[m_LastSkip].BeginTweening( 3.0f );
	m_textSkips[m_LastSkip].BeginTweening( 0.2f );
	m_textSkips[m_LastSkip].SetDiffuse( RageColor(1,1,1,0) );

	m_LastSkip++;
	m_LastSkip %= NUM_SKIPS_TO_SHOW;
}

void ScreenStatsOverlay::UpdateSkips()
{
	/* Use our own timer, so we ignore `/tab. */
	const float UpdateTime = m_timerSkip.GetDeltaTime();

	/* FPS is 0 for a little while after we load a screen; don't report
	 * during this time. Do clear the timer, though, so we don't report
	 * a big "skip" after this period passes. */
	if( !DISPLAY->GetFPS() )
		return;

	/* We want to display skips.  We expect to get updates of about 1.0/FPS ms. */
	const float ExpectedUpdate = 1.0f / DISPLAY->GetFPS();

	/* These are thresholds for severity of skips.  The smallest
	 * is slightly above expected, to tolerate normal jitter. */
	const float Thresholds[] =
	{
		ExpectedUpdate * 2.0f, ExpectedUpdate * 4.0f, 0.1f, -1
	};

	int skip = 0;
	while( Thresholds[skip] != -1 && UpdateTime > Thresholds[skip] )
		skip++;

	if( skip )
	{
		RString sTime( SecondsToMMSSMsMs(RageTimer::GetTimeSinceStartFast()) );

		static const RageColor colors[] =
		{
			RageColor(0,0,0,0),			/* unused */
			RageColor(1.0f,1.0f,1.0f,1),	/* white*/
			RageColor(1.0f,1.0f,0.0f,1),	/* yellow */
			RageColor(1.0f,0.4f,0.4f,1)		/* light red */
		};

		AddTimestampLine( ssprintf("%s: %.0fms (%.0f)", sTime.c_str(), 1000*UpdateTime, UpdateTime/ExpectedUpdate), colors[skip] );

		if( PREFSMAN->m_bLogSkips )
			LOG->Trace( "Frame skip: %.0fms (%.0f)", 1000*UpdateTime, UpdateTime/ExpectedUpdate );
	}
}

/*
 * (c) 2001-2005 Chris Danford, Glenn Maynard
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
