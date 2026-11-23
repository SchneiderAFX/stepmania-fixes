#include "global.h"
#include "RageSurfacePrefetch.h"
#include "RageSurface.h"
#include "RageSurface_Load.h"
#include "RageSurfaceUtils.h"
#include "RageTextureManager.h"
#include "RageThreads.h"
#include "RageUtil.h"
#include "ActorUtil.h"
#include "LuaManager.h"
#include "Preference.h"

#include <condition_variable>
#include <cstddef>
#include <list>
#include <mutex>

/* Off restores the old behavior: every image is decoded when it's loaded. */
static Preference<bool> g_bTexturePrefetch( "TexturePrefetch", true );

namespace
{
	/* Requests not started yet beyond this are dropped, oldest first; the newest
	 * are the ones the player is about to see. */
	const std::size_t MAX_QUEUED = 4;
	/* Decoded images nobody took yet, for example because the texture was
	 * already loaded, are freed beyond these, oldest first. */
	const std::size_t MAX_READY = 4;
	const std::size_t MAX_READY_BYTES = 32 * 1024 * 1024;

	enum State { QUEUED, DECODING, READY };
	struct Entry
	{
		RString sPath;
		State state;
		RageSurface *pImage;
		std::size_t iBytes;
		int iTraits;
	};

	// Newest first. All of this is guarded by g_Mutex.
	std::list<Entry> g_Entries;
	std::mutex g_Mutex;
	std::condition_variable g_WorkCond; // a request was queued, or stop
	std::condition_variable g_DoneCond; // an image finished decoding
	RageThread *g_pThread = nullptr;
	bool g_bStop = false;

	RString NormalizePath( const RString &sPath )
	{
		RString s = sPath;
		s.Replace( "\\", "/" );
		return s;
	}

	std::list<Entry>::iterator Find_Locked( const RString &sPath )
	{
		for( std::list<Entry>::iterator it = g_Entries.begin(); it != g_Entries.end(); ++it )
			if( it->sPath == sPath )
				return it;
		return g_Entries.end();
	}

	void Trim_Locked()
	{
		std::size_t iQueued = 0, iReady = 0, iReadyBytes = 0;
		for( std::list<Entry>::iterator it = g_Entries.begin(); it != g_Entries.end(); )
		{
			bool bDrop = false;
			if( it->state == QUEUED )
				bDrop = ++iQueued > MAX_QUEUED;
			else if( it->state == READY )
			{
				iReadyBytes += it->iBytes;
				bDrop = ++iReady > MAX_READY || iReadyBytes > MAX_READY_BYTES;
			}
			// Images being decoded are never dropped; Take may be waiting for them.

			if( bDrop )
			{
				delete it->pImage;
				it = g_Entries.erase( it );
			}
			else
				++it;
		}
	}

	int ThreadMain( void * )
	{
		std::unique_lock<std::mutex> lock( g_Mutex );
		for(;;)
		{
			std::list<Entry>::iterator it;
			g_WorkCond.wait( lock, [&it] {
				if( g_bStop )
					return true;
				for( it = g_Entries.begin(); it != g_Entries.end(); ++it )
					if( it->state == QUEUED )
						return true;
				return false;
			} );
			if( g_bStop )
				return 0;

			// The newest request first.
			it->state = DECODING;
			const RString sPath = it->sPath;

			lock.unlock();
			RString sError;
			RageSurface *pImage = RageSurfaceUtils::LoadFile( sPath, sError );
			/* The two passes over the pixels RageBitmapTexture makes on an
			 * image it doesn't change; they don't depend on the display. */
			int iTraits = 0;
			if( pImage != nullptr )
			{
				RageSurfaceUtils::FixHiddenAlpha( pImage );
				iTraits = RageSurfaceUtils::FindSurfaceTraits( pImage );
			}
			lock.lock();

			// Entries being decoded are never removed, so it is still valid.
			it->state = READY;
			it->pImage = pImage;
			it->iTraits = iTraits;
			it->iBytes = pImage != nullptr? std::size_t(pImage->pitch) * pImage->h: 0;
			Trim_Locked();
			g_DoneCond.notify_all();
		}
	}
}

bool RageSurfacePrefetch::Request( const RString &sPath_ )
{
	if( !g_bTexturePrefetch.Get() || sPath_.empty() )
		return false;
	const RString sPath = NormalizePath( sPath_ );
	if( ActorUtil::GetFileType(sPath) != FT_Bitmap )
		return false; // movies and the like are loaded differently
	if( TEXTUREMAN != nullptr && TEXTUREMAN->IsTextureRegistered(RageTextureID(sPath)) )
		return false; // already a texture; nothing to decode

	{
		std::lock_guard<std::mutex> lock( g_Mutex );
		if( g_bStop )
			return false;
		std::list<Entry>::iterator it = Find_Locked( sPath );
		if( it != g_Entries.end() )
		{
			// Requested again: move it to the front, so it isn't dropped.
			if( it->state == QUEUED )
				g_Entries.splice( g_Entries.begin(), g_Entries, it );
			return false;
		}

		Entry e;
		e.sPath = sPath;
		e.state = QUEUED;
		e.pImage = nullptr;
		e.iBytes = 0;
		e.iTraits = 0;
		g_Entries.push_front( e );
		Trim_Locked();

		if( g_pThread == nullptr )
		{
			g_pThread = new RageThread;
			g_pThread->SetName( "Texture prefetch" );
			g_pThread->Create( ThreadMain, nullptr );
		}
	}
	g_WorkCond.notify_one();
	return true;
}

RageSurface *RageSurfacePrefetch::Take( const RString &sPath_, int &iTraitsOut )
{
	iTraitsOut = 0;
	const RString sPath = NormalizePath( sPath_ );

	std::unique_lock<std::mutex> lock( g_Mutex );
	if( g_Entries.empty() )
		return nullptr;

	std::list<Entry>::iterator it = Find_Locked( sPath );
	if( it == g_Entries.end() )
		return nullptr;

	if( it->state == QUEUED )
	{
		// Not started; decoding it here is as fast as waiting for it.
		g_Entries.erase( it );
		return nullptr;
	}

	// Being decoded right now: waiting for it is faster than starting over.
	while( it->state == DECODING )
	{
		g_DoneCond.wait( lock );
		it = Find_Locked( sPath );
		if( it == g_Entries.end() )
			return nullptr;
	}

	RageSurface *pImage = it->pImage;
	iTraitsOut = it->iTraits;
	g_Entries.erase( it );
	return pImage;
}

void RageSurfacePrefetch::Shutdown()
{
	{
		std::lock_guard<std::mutex> lock( g_Mutex );
		g_bStop = true;
	}
	g_WorkCond.notify_all();

	if( g_pThread != nullptr )
	{
		g_pThread->Wait();
		delete g_pThread;
		g_pThread = nullptr;
	}

	std::lock_guard<std::mutex> lock( g_Mutex );
	for( Entry &e : g_Entries )
		delete e.pImage;
	g_Entries.clear();
}

// Lua: PrefetchImage(path) decodes an image in the background before it's loaded.
LuaFunction( PrefetchImage, RageSurfacePrefetch::Request( SArg(1) ) );

/*
 * Copyright (c) 2026 StepMania team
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
