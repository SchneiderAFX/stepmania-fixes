#ifndef RAGE_SURFACE_PREFETCH_H
#define RAGE_SURFACE_PREFETCH_H

/* Decodes image files on a background thread before they're loaded as textures.
 *
 * Decoding the file is most of the cost of loading a full size image: a 512x512
 * PNG jacket takes several milliseconds, a 256x80 banner a fraction of that.
 * Request a file shortly before it's needed (the music wheel does this for the
 * song it stops on) and the texture load that follows only has to upload it.
 *
 * Nothing changes for files that weren't requested, or when the
 * "TexturePrefetch" preference is off: they're decoded when loaded, as before. */

struct RageSurface;

namespace RageSurfacePrefetch
{
	/* Decode sPath in the background, if it isn't already loaded or requested.
	 * Requests that haven't started yet are kept, newest first, up to a few;
	 * older ones are dropped. Returns true if the file was queued. */
	bool Request( const RString &sPath );

	/* Take the decoded image of sPath, if it was requested; the caller owns it.
	 * Waits if it's being decoded right now. Returns nullptr if it wasn't
	 * requested or couldn't be decoded; the caller then loads it itself.
	 * The image has already been through RageSurfaceUtils::FixHiddenAlpha, and
	 * iTraitsOut is set to its RageSurfaceUtils::FindSurfaceTraits; both are
	 * only valid as long as the caller doesn't change the image. */
	RageSurface *Take( const RString &sPath, int &iTraitsOut );

	/* Stop the thread and free what wasn't used. Called at shutdown. */
	void Shutdown();
}

#endif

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
