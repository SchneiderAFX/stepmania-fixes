/* ScreenStatsOverlay - credits and statistics drawn on top of everything else. */

#ifndef ScreenStatsOverlay_H
#define ScreenStatsOverlay_H

#include "Screen.h"
#include "BitmapText.h"
#include "Quad.h"
#include "RageDisplay.h"
#include <array>
#include <vector>

const int NUM_SKIPS_TO_SHOW = 5;

/* The time of each of the last frames (FrameTiming), as a bar split into the
 * parts of the frame, with lines at the time a frame is meant to take and at
 * twice that. Drawn from (0,0), the top left, to (width,height). */
class FrameGraph : public Actor
{
public:
	void SetGraphSize( float fWidth, float fHeight ) { m_fWidth = fWidth; m_fHeight = fHeight; }
	// The scale: the time at the top of the graph.
	void SetTopSeconds( float fSeconds ) { m_fTopSeconds = fSeconds; }
	void SetSamples( const FrameTiming::Sample *pSamples, int iCount );
	virtual void DrawPrimitives() override;

private:
	void AddQuad( float fLeft, float fTop, float fRight, float fBottom, const RageColor &color );

	float m_fWidth = 240, m_fHeight = 70, m_fTopSeconds = 0.05f;
	std::vector<FrameTiming::Sample> m_Samples;
	std::vector<RageSpriteVertex> m_Vertices;
};

class ScreenStatsOverlay : public Screen
{
public:
	virtual void Init();
	
	void Update( float fDeltaTime );

private:
	void AddTimestampLine( const RString &txt, const RageColor &color );
	void UpdateSkips();
	void UpdateFrameGraph();
	void LayoutFrameGraph();
	void MoveSkips( float fOffsetY );

	BitmapText m_textStats;
	Quad m_quadSkipBackground;
	std::array<BitmapText, NUM_SKIPS_TO_SHOW> m_textSkips;
	RageTimer m_timerSkip;
	int m_LastSkip;
	RectF m_rectSkips; // where the skips go, before MoveSkips
	std::array<float, NUM_SKIPS_TO_SHOW> m_fSkipY{};

	FrameGraph m_FrameGraph;
	Quad m_quadFrameGraphBackground;
	RectF m_rectFrameGraph; // where the graph is (the text goes above it)
	bool m_bFrameGraphFromMetrics = false; // the theme placed it
	float m_fFrameGraphWidth = 360, m_fFrameGraphHeight = 60;
	BitmapText m_textFrameGraph;
	RageTimer m_timerFrameGraphText;
	std::vector<FrameTiming::Sample> m_FrameSamples;

	ThemeMetric<bool>  SHOW_SKIPS;
	ThemeMetric<float> SKIP_X;
	ThemeMetric<float> SKIP_Y;
	ThemeMetric<float> SKIP_SPACING_Y;
	ThemeMetric<float> SKIP_WIDTH;
};


#endif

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
