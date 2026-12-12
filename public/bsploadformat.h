#ifndef BSPLOADFORMAT_H
#define BSPLOADFORMAT_H

#include "bspfile.h"

inline bool BSP_LumpDirectoryFitsFile( const dheader_t &header, uint64 fileSize, bool versionFirst )
{
	for ( int i = 0; i < HEADER_LUMPS; ++i )
	{
		const lump_t &lump = header.lumps[i];
		const int length = versionFirst ? lump.version : lump.filelen;
		const int offset = versionFirst ? lump.filelen : lump.fileofs;
		if ( length < 0 )
			return false;
		if ( length != 0 && ( offset < static_cast<int>( sizeof( dheader_t ) ) ||
			static_cast<uint64>( offset ) + length > fileSize ) )
			return false;
	}
	return true;
}

// Desktop Source branches share BSP version 21. Left 4 Dead writes the lump
// version first, followed by the file offset and length. Keep the regular
// directory if it fits, and normalize the alternate ordering in memory only.
inline bool BSP_NormalizeLumpDirectory( dheader_t &header, uint64 fileSize )
{
	if ( fileSize < sizeof( header ) )
		return false;
	if ( BSP_LumpDirectoryFitsFile( header, fileSize, false ) )
		return true;
	if ( header.version != 21 || !BSP_LumpDirectoryFitsFile( header, fileSize, true ) )
		return false;

	for ( int i = 0; i < HEADER_LUMPS; ++i )
	{
		lump_t &lump = header.lumps[i];
		const int version = lump.fileofs;
		lump.fileofs = lump.filelen;
		lump.filelen = lump.version;
		lump.version = version;
	}
	return true;
}

#endif
