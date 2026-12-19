//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: GMod-style raw image textures (.png / .jpg / .tga / .bmp).
//
//          See hl2sb_pngtexture.h.  The image is decoded with stb_image (a
//          single-header decoder already vendored under thirdparty/, used by
//          gameui/PNGImagePanel.cpp) and expanded into a mip chain, which is
//          then uploaded through the ordinary procedural-texture path.
//
//=======================================================================================//

#include <stdlib.h>
#include <string.h>

#include "basetypes.h"
#include "tier0/basetypes.h"
#include "tier0/dbg.h"
#include "tier0/threadtools.h"
#include "tier1/utlvector.h"
#include "utlbuffer.h"
#include "convar.h"
#include "filesystem.h"
#include "filesystem/ifilesystemprobe.h"
#include "bitmap/imageformat.h"
#include "pixelwriter.h"
#include "materialsystem/itexture.h"
#include "materialsystem/imaterialsystem.h"
#include "vtf/vtf.h"
#include "hl2sb_pngtexture.h"

// stb_image is a single-header decoder.  Disable what we do not need; PNG/JPG/
// TGA/BMP stay enabled so a GMod material can point at any of them.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_GIF
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "../thirdparty/stb/stb_image.h"

#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// Extensions we are willing to load straight from disk.  GMod's resources.dll
// whitelist is png/jpg/jpeg/tga/cache (content sniffing decides the real
// decoder); .bmp stays as a harmless superset for local content.
//-----------------------------------------------------------------------------
static const char *s_pImageExtensions[] =
{
	".png",
	".jpg",
	".jpeg",
	".tga",
	".cache",
	".bmp",
};

bool HL2SB_IsImageFileName( const char *pFileName )
{
	if ( !pFileName || !pFileName[0] )
		return false;

	for ( int i = 0; i < ARRAYSIZE( s_pImageExtensions ); ++i )
	{
		int nNameLen = Q_strlen( pFileName );
		int nExtLen = Q_strlen( s_pImageExtensions[i] );
		if ( nNameLen > nExtLen && !Q_stricmp( pFileName + nNameLen - nExtLen, s_pImageExtensions[i] ) )
			return true;
	}

	return false;
}

//-----------------------------------------------------------------------------
// HL2SB (2026-10-03): set to 1 before loading an addon to trace every image
// texture resolution: thread id, raw requested name and dictionary verdict.
//
// A generic image-load message cannot
// distinguish these, which is how 35/35 PNGs double-decoded for two rounds
// without the funnel becoming visible.
//-----------------------------------------------------------------------------
ConVar hl2sb_image_debug(
	"hl2sb_image_debug", "0", 0,
	"Trace image texture loads and source decoding." );

//-----------------------------------------------------------------------------
// "materials/<name>" is how texture files are addressed through the search
// paths (CTexture::GetFilename does the same thing with a .vtf suffix).
//-----------------------------------------------------------------------------
static int HL2SB_FindImageSource( const FileProbe_t *pFiles, int nCount )
{
	// Keep the regular filesystem path for explicit images and for older
	// filesystem modules that do not support a batched lookup.
	if ( nCount > 4 )
	{
		IFileSystemProbe *pProbe = static_cast<IFileSystemProbe *>(
			g_pFullFileSystem->QueryInterface( FILESYSTEM_PROBE_VERSION ) );
		if ( pProbe )
			return pProbe->FindFirstExisting( pFiles, nCount );
	}
	for ( int i = 0; i < nCount; ++i )
	{
		if ( g_pFullFileSystem->FileExists( pFiles[i].path, pFiles[i].pathID ) )
			return i;
	}
	return -1;
}

//-----------------------------------------------------------------------------
// "!<digits><path>" parameterised image texture names (GMod's FreeImage
// material naming).  The digit string is exactly HL2SB_IMAGE_PARAMS_DIGITS
// chars of '0'..'9'; everything after it is the plain path.
//-----------------------------------------------------------------------------
bool HL2SB_SplitImageTextureName( const char *pTextureName,
	char *pOutDigits, int nOutDigitsSize,
	char *pOutPath, int nOutPathSize )
{
	if ( pOutDigits && nOutDigitsSize > 0 )
		pOutDigits[0] = '\0';
	if ( pOutPath && nOutPathSize > 0 )
		pOutPath[0] = '\0';

	if ( !pTextureName || pTextureName[0] != '!' )
	{
		if ( pOutPath )
			Q_strncpy( pOutPath, pTextureName ? pTextureName : "", nOutPathSize );
		return false;
	}

	const char *pDigits = pTextureName + 1;
	for ( int i = 0; i < HL2SB_IMAGE_PARAMS_DIGITS; ++i )
	{
		if ( pDigits[i] < '0' || pDigits[i] > '9' )
		{
			// Not our shape - hand the whole name back untouched.
			if ( pOutPath )
				Q_strncpy( pOutPath, pTextureName, nOutPathSize );
			return false;
		}
	}

	if ( pOutDigits && nOutDigitsSize > HL2SB_IMAGE_PARAMS_DIGITS )
	{
		Q_memcpy( pOutDigits, pDigits, HL2SB_IMAGE_PARAMS_DIGITS );
		pOutDigits[ HL2SB_IMAGE_PARAMS_DIGITS ] = '\0';
	}
	if ( pOutPath )
		Q_strncpy( pOutPath, pDigits + HL2SB_IMAGE_PARAMS_DIGITS, nOutPathSize );
	return true;
}

unsigned int HL2SB_ImageTextureFlags( const char *pDigits )
{
	// Default mirrors GMod's CResources::CreateMaterialFromTextureFile.
	unsigned int nFlags = TEXTUREFLAGS_SINGLECOPY | TEXTUREFLAGS_PROCEDURAL |
		TEXTUREFLAGS_NOLOD | TEXTUREFLAGS_NOMIP |
		TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT | TEXTUREFLAGS_POINTSAMPLE;

	char szDigits[ HL2SB_IMAGE_PARAMS_DIGITS + 1 ] = { 0 };
	if ( pDigits )
		Q_strncpy( szDigits, pDigits, sizeof( szDigits ) );

	// digits[3] "mips": clear NOMIP | NOLOD so the engine builds a mip chain.
	if ( szDigits[3] != '0' && szDigits[3] != '\0' )
		nFlags &= ~(unsigned)( TEXTUREFLAGS_NOMIP | TEXTUREFLAGS_NOLOD );
	// digits[4] "noclamp": no CLAMPS | CLAMPT.
	if ( szDigits[4] != '0' && szDigits[4] != '\0' )
		nFlags &= ~(unsigned)( TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT );
	// digits[5] "smooth": linear filtering instead of point sampling.
	if ( szDigits[5] != '0' && szDigits[5] != '\0' )
		nFlags &= ~(unsigned)( TEXTUREFLAGS_POINTSAMPLE | TEXTUREFLAGS_NOLOD );

	return nFlags;
}

bool HL2SB_ResolveImageTexture( const char *pTextureName, char *pOutLogicalName, int nOutLogicalNameSize,
	HL2SBImageSource *pSource )
{
	if ( !pTextureName || !pTextureName[0] || !pOutLogicalName )
		return false;

	// Strip a "!<digits>" parameter prefix first; the path under it is what
	// names the actual file.
	char szDigits[ HL2SB_IMAGE_PARAMS_DIGITS + 1 ];
	char szBare[MAX_PATH];
	HL2SB_SplitImageTextureName( pTextureName, szDigits, sizeof( szDigits ), szBare, sizeof( szBare ) );

	// Texture names are addressed relative to materials/, but accept a name
	// that already carries the prefix (vgui passes some through verbatim).
	const char *pName = szBare;
	if ( !Q_strnicmp( pName, "materials/", 10 ) )
		pName += 10;
	if ( !Q_strnicmp( pName, "materials\\", 10 ) )
		pName += 10;

	// Extension order takes precedence over mount IDs and prefixes.
	const bool bExplicit = HL2SB_IsImageFileName( pName );
	const int nCandidates = bExplicit ? 1 : ARRAYSIZE( s_pImageExtensions );
	char logical[ARRAYSIZE( s_pImageExtensions )][MAX_PATH];
	char prefixed[ARRAYSIZE( s_pImageExtensions )][MAX_PATH];
	FileProbe_t files[ARRAYSIZE( s_pImageExtensions ) * 4];
	int count = 0;
	for ( int i = 0; i < nCandidates; ++i )
	{
		Q_snprintf( logical[i], sizeof( logical[i] ), "%s%s", pName, bExplicit ? "" : s_pImageExtensions[i] );
		Q_snprintf( prefixed[i], sizeof( prefixed[i] ), "materials/%s", logical[i] );
		// Spawnicons are MOD-first. The decoder uses the narrower prefix.
		const bool bModFirst = !Q_strnicmp( logical[i], "spawnicons", 10 ) &&
			( !pSource || !Q_strnicmp( logical[i], "spawnicons/", 11 ) );
		for ( int j = 0; j < 2; ++j )
		{
			const char *pPathID = ( bModFirst == ( j == 0 ) ) ? "MOD" : "GAME";
			files[count++] = FileProbe_t{ prefixed[i], pPathID };
			files[count++] = FileProbe_t{ logical[i], pPathID };
		}
	}

	int match = HL2SB_FindImageSource( files, count );
	if ( match < 0 )
		return false;
	Q_strncpy( pOutLogicalName, logical[match / 4], nOutLogicalNameSize );
	if ( pSource )
	{
		Q_strncpy( pSource->path, files[match].path, sizeof( pSource->path ) );
		pSource->pathID = files[match].pathID;
	}
	return true;
}

//-----------------------------------------------------------------------------
// Holds the decoded image and paints it into whatever region the engine
// actually allocated for the texture.
//
// IMPORTANT (issue #41): every dimension used for *writing* comes from the
// IVTFTexture (or the pSubRect the engine hands us), never from the source
// image.  CTexture::ReconstructProceduralBits() runs ComputeActualSize()
// first, which shrinks the texture for mat_picmip, texture-group dimension
// limits and the hardware max texture size - so the allocated buffer is
// routinely *smaller* than the PNG we decoded.  The previous version wrote
// m_nWidth x m_nHeight pixels no matter what, walked off the end of the VTF
// buffer, and after a handful of images corrupted the bionic heap badly enough
// that the GL driver jumped through a clobbered function pointer in
// libtogl.so.
//-----------------------------------------------------------------------------
class CImageTextureRegenerator : public ITextureRegenerator
{
public:
	CImageTextureRegenerator( int nWidth, int nHeight, CUtlVector<unsigned char> &bits ) :
		m_nWidth( nWidth ), m_nHeight( nHeight )
	{
		m_RGBA.Swap( bits );
	}

	virtual void RegenerateTextureBits( ITexture *pTexture, IVTFTexture *pVTFTexture, Rect_t *pSubRect )
	{
		if ( !pVTFTexture )
			return;

		const int nTexW = pVTFTexture->Width();
		const int nTexH = pVTFTexture->Height();
		const int nTexD = pVTFTexture->Depth();
		if ( nTexW <= 0 || nTexH <= 0 || nTexD <= 0 )
			return;

		if ( m_nWidth <= 0 || m_nHeight <= 0 )
			return;
		if ( m_RGBA.Count() < m_nWidth * m_nHeight * 4 )
			return;

		// Fill region in mip-0 texels, clamped inside the texture.  For the
		// normal (non-partial) download the engine passes m_dimsActual here;
		// that is exactly what pSubRect is for.
		int nFillX = 0, nFillY = 0, nFillW = nTexW, nFillH = nTexH;
		if ( pSubRect && pSubRect->width > 0 && pSubRect->height > 0 )
		{
			nFillX = Clamp( pSubRect->x, 0, nTexW );
			nFillY = Clamp( pSubRect->y, 0, nTexH );
			nFillW = Clamp( pSubRect->width, 1, nTexW - nFillX );
			nFillH = Clamp( pSubRect->height, 1, nTexH - nFillY );
		}

		// Report successful resizing only when diagnostic messages are enabled.
		if ( nFillW != m_nWidth || nFillH != m_nHeight )
		{
			static int s_nClampReports = 0;
			const ConVarRef devMsgs( "hl2sb_dev_msgs", true );
			if ( s_nClampReports < 16 && devMsgs.IsValid() && devMsgs.GetBool() )
			{
				++s_nClampReports;
				Msg( "[HL2SB] image texture clamped %dx%d -> %dx%d (picmip / dimension limit / hw max)\n",
					m_nWidth, m_nHeight, nFillW, nFillH );
			}
		}

		const int nPixelSize = ImageLoader::SizeInBytes( pVTFTexture->Format() );
		if ( nPixelSize <= 0 )
			return;

		const int nMipCount = pVTFTexture->MipCount();
		const int nFrameCount = pVTFTexture->FrameCount();
		const int nFaceCount = pVTFTexture->FaceCount();

		for ( int iFrame = 0; iFrame < nFrameCount; ++iFrame )
		{
			for ( int iFace = 0; iFace < nFaceCount; ++iFace )
			{
				// NOTE: the source image is re-read from m_RGBA for every face
				// and frame.  The old code shuffled a local buffer down the mip
				// chain and then restarted the loops with the *full* source
				// dimensions, so face/frame 1 indexed a 1x1 buffer as if it
				// were still the base level.
				for ( int iMip = 0; iMip < nMipCount; ++iMip )
				{
					int nMipW = 0, nMipH = 0, nMipD = 0;
					pVTFTexture->ComputeMipLevelDimensions( iMip, &nMipW, &nMipH, &nMipD );
					if ( nMipW <= 0 || nMipH <= 0 )
						continue;

					// Where the fill region lands in this mip.
					const int nShift = iMip;
					int nDstX = nFillX >> nShift;
					int nDstY = nFillY >> nShift;
					int nDstW = ( ( nFillX + nFillW + ( 1 << nShift ) - 1 ) >> nShift ) - nDstX;
					int nDstH = ( ( nFillY + nFillH + ( 1 << nShift ) - 1 ) >> nShift ) - nDstY;

					if ( nDstX < 0 ) { nDstW += nDstX; nDstX = 0; }
					if ( nDstY < 0 ) { nDstH += nDstY; nDstY = 0; }
					if ( nDstX >= nMipW || nDstY >= nMipH )
						continue;

					nDstW = Min( nDstW, nMipW - nDstX );
					nDstH = Min( nDstH, nMipH - nDstY );
					if ( nDstW <= 0 || nDstH <= 0 )
						continue;

					// Hard ceiling: never put more texels along a row than the
					// row actually has room for, whatever the dimensions say.
					const int nRowBytes = pVTFTexture->RowSizeInBytes( iMip );
					const int nMaxPixels = nRowBytes / nPixelSize;
					if ( nDstX + nDstW > nMaxPixels )
						nDstW = nMaxPixels - nDstX;
					if ( nDstW <= 0 )
						continue;

					const int nDepth = Min( nMipD, nTexD );

					// Fill-relative start of this mip's rect, so the resampler
					// indexes the source without caring about offsets.
					const int nRelX = nDstX - ( nFillX >> nShift );
					const int nRelY = nDstY - ( nFillY >> nShift );

					for ( int z = 0; z < nDepth; ++z )
					{
						// Native RGBA thumbnails already match the destination. Respect
						// row pitch and keep the resampler for clamped textures and mips.
						if ( iMip == 0 && pVTFTexture->Format() == IMAGE_FORMAT_RGBA8888 &&
							nDstW == m_nWidth && nDstH == m_nHeight &&
							nFillW == m_nWidth && nFillH == m_nHeight && !nRelX && !nRelY )
						{
							unsigned char *dst = pVTFTexture->ImageData( iFrame, iFace, iMip, nDstX, nDstY, z );
							const int rowBytes = m_nWidth * 4;
							for ( int y = 0; y < m_nHeight; ++y )
								Q_memcpy( dst + y * nRowBytes, m_RGBA.Base() + y * rowBytes, rowBytes );
							continue;
						}

						CPixelWriter pixelWriter;
						pixelWriter.SetPixelMemory( pVTFTexture->Format(),
							pVTFTexture->ImageData( iFrame, iFace, iMip, nDstX, nDstY, z ),
							nRowBytes );

						for ( int y = 0; y < nDstH; ++y )
						{
							pixelWriter.Seek( 0, y );
							for ( int x = 0; x < nDstW; ++x )
							{
								int nR, nG, nB, nA;
								ReadTexel( nRelX + x, nRelY + y, nShift, nFillW, nFillH, nR, nG, nB, nA );
								pixelWriter.WritePixel( nR, nG, nB, nA );
							}
						}
					}
				}
			}
		}
	}

	virtual void Release() { delete this; }

private:
	// Box-averaged read of the source image for one destination texel.
	// nDstX/nDstY are fill-relative texel coords of the mip being written and
	// nShift is that mip's level, so the texel covers [nDstX<<nShift,
	// (nDstX+1)<<nShift) of the fill region in mip-0 texels.  The fill region
	// maps linearly onto the whole decoded image, which makes this an exact
	// copy at the native size and a proper box filter otherwise.
	void ReadTexel( int nDstX, int nDstY, int nShift, int nFillW, int nFillH,
		int &nR, int &nG, int &nB, int &nA ) const
	{
		int nU0 = nDstX << nShift;
		int nU1 = ( nDstX + 1 ) << nShift;
		int nV0 = nDstY << nShift;
		int nV1 = ( nDstY + 1 ) << nShift;

		if ( nU0 >= nFillW ) { nU0 = nFillW - 1; nU1 = nFillW; }
		if ( nV0 >= nFillH ) { nV0 = nFillH - 1; nV1 = nFillH; }
		if ( nU1 > nFillW ) { nU1 = nFillW; }
		if ( nV1 > nFillH ) { nV1 = nFillH; }

		int nX0 = nU0 * m_nWidth / nFillW;
		int nX1 = ( nU1 * m_nWidth + nFillW - 1 ) / nFillW;      // ceil
		int nY0 = nV0 * m_nHeight / nFillH;
		int nY1 = ( nV1 * m_nHeight + nFillH - 1 ) / nFillH;

		nX0 = Clamp( nX0, 0, m_nWidth - 1 );
		nY0 = Clamp( nY0, 0, m_nHeight - 1 );
		nX1 = Max( nX1, nX0 + 1 );
		nY1 = Max( nY1, nY0 + 1 );
		nX1 = Min( nX1, m_nWidth );
		nY1 = Min( nY1, m_nHeight );

		int64_t nSumR = 0, nSumG = 0, nSumB = 0, nSumA = 0;
		int nCount = 0;
		for ( int y = nY0; y < nY1; ++y )
		{
			for ( int x = nX0; x < nX1; ++x )
			{
				const unsigned char *pSrc = &m_RGBA[ ( y * m_nWidth + x ) * 4 ];
				nSumR += pSrc[0];
				nSumG += pSrc[1];
				nSumB += pSrc[2];
				nSumA += pSrc[3];
				++nCount;
			}
		}

		if ( nCount <= 0 )
		{
			nR = nG = nB = nA = 0;
			return;
		}

		nR = (int)( nSumR / nCount );
		nG = (int)( nSumG / nCount );
		nB = (int)( nSumB / nCount );
		nA = (int)( nSumA / nCount );
	}

	int m_nWidth;
	int m_nHeight;
	CUtlVector<unsigned char> m_RGBA;
};

// stb_image keeps its failure reason in a file-scope global, so two decodes
// running at once would scribble over each other.  Async texture loads and the
// main thread both land here, so serialise the decode (issue #41, 7.4).
//
// HL2SB (2026-10-02, second issue): the lock is now EXPORTED
// (HL2SB_ImageDecodeMutex) and taken by CTextureManager::LoadTexture around
// the WHOLE image branch - dictionary re-check included.  Locking only the
// decode left the check/insert window open: two resolver threads (material
// precache vs the queued/vgui-side bind) both passed the "is it already in
// the dictionary?" probe while the first was still decoding, and every addon
// PNG loaded exactly twice.  Do NOT re-lock it inside this file - the only
// caller is LoadTexture, which already holds it, and CThreadFastMutex is not
// recursive.
CThreadFastMutex g_HL2SBImageDecodeMutex;

CThreadFastMutex &HL2SB_ImageDecodeMutex()
{
	return g_HL2SBImageDecodeMutex;
}

ITextureRegenerator *HL2SB_CreateImageTextureRegenerator( const char *pLogicalName, const HL2SBImageSource &source,
	int *pOutWidth, int *pOutHeight )
{
	if ( !pLogicalName || !pLogicalName[0] )
		return NULL;

	const bool bDbg = hl2sb_image_debug.GetBool();

	CUtlVector< unsigned char > bits;
	int nWidth = 0, nHeight = 0;
	const char *pSource = "none";

	CUtlBuffer bufFile;
	if ( g_pFullFileSystem->ReadFile( source.path, source.pathID, bufFile ) && bufFile.TellPut() > 0 )
	{
		int nChannels = 0;
		unsigned char *pRGBA = stbi_load_from_memory( (const stbi_uc *)bufFile.Base(),
			bufFile.TellPut(), &nWidth, &nHeight, &nChannels, 4 );
		if ( pRGBA && nWidth > 0 && nHeight > 0 && (int64)nWidth * nHeight * 4 <= 0x7fffffff )
		{
			bits.SetSize( nWidth * nHeight * 4 );
			Q_memcpy( bits.Base(), pRGBA, (size_t)nWidth * nHeight * 4 );
			pSource = "decode";
		}
		if ( pRGBA ) stbi_image_free( pRGBA );
	}

	if ( bits.Count() <= 0 || nWidth <= 0 || nHeight <= 0 )
	{
		if ( bDbg )
			Msg( "[HL2SB imgdb] tid=%u FAILED read/decode '%s' from %s:%s\n",
				( unsigned )ThreadGetCurrentId(), pLogicalName, source.pathID, source.path );
		return NULL;
	}

	// CImageTextureRegenerator sizes its buffer with a 32-bit count; reject
	// anything that would overflow it rather than wrap to a tiny allocation.
	if ( (int64)nWidth * (int64)nHeight * 4 > (int64)0x7fffffff )
	{
		Warning( "[HL2SB] image \"%s\" is %dx%d - too large, skipped\n", pLogicalName, nWidth, nHeight );
		return NULL;
	}

	if ( bDbg )
		Msg( "[HL2SB imgdb] tid=%u '%s' %dx%d via %s\n",
			( unsigned )ThreadGetCurrentId(), pLogicalName, nWidth, nHeight, pSource );

	CImageTextureRegenerator *pRegenerator = new CImageTextureRegenerator( nWidth, nHeight, bits );

	if ( pOutWidth )
		*pOutWidth = nWidth;
	if ( pOutHeight )
		*pOutHeight = nHeight;

	return pRegenerator;
}
