//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Backend-agnostic plumbing shared by every IRenderDevice:
//          frame packet pools, generation-tagged handle tables with deferred
//          destruction, and packet validation/debug statistics.
//
//          Nothing in here talks to a graphics API.
//
//===========================================================================//

#ifndef RENDERCORE_H
#define RENDERCORE_H
#ifdef _WIN32
#pragma once
#endif

#include "tier0/platform.h"
#include "tier0/basetypes.h"
#include "tier1/utlvector.h"
#include "renderbackend/irenderdevice.h"

//-----------------------------------------------------------------------------
// Frame packet pools.  Owned by the recorder, attached to RenderFrame_t.
// Sized once at startup; adding past capacity is a silent drop that the
// validator reports, never a realloc mid-frame.
//-----------------------------------------------------------------------------
struct RenderFramePoolConfig_t
{
	uint32	m_nPasses;
	uint32	m_nDraws;
	uint32	m_nBindings;
	uint32	m_nVertexStreams;
	uint32	m_nUploads;
	uint32	m_nPushConstantBytes;

	RenderFramePoolConfig_t()
	{
		m_nPasses				= RD_MAX_FRAME_PASSES;
		m_nDraws				= RD_MAX_FRAME_DRAWS;
		m_nBindings				= RD_MAX_FRAME_BINDINGS;
		m_nVertexStreams		= RD_MAX_FRAME_DRAWS * RD_MAX_VERTEX_BUFFERS;
		m_nUploads				= RD_MAX_FRAME_UPLOADS;
		m_nPushConstantBytes	= RD_MAX_FRAME_PUSHCONST_BYTES;
	}
};

class CRenderFramePools
{
public:
	CRenderFramePools();
	~CRenderFramePools();

	bool	Init( const RenderFramePoolConfig_t &config );
	void	Shutdown();

	// Points the packet at our memory and resets the counters.
	void	AttachTo( RenderFrame_t &frame );

	// Copies bytes into the push-constant arena; returns the byte offset or
	// 0xFFFFFFFF on overflow (callers compare against RD_INVALID_PUSHCONST).
	uint32	AllocPushConstants( const void *pData, uint32 nBytes );

	// Rewinds the push-constant arena (called by AttachTo and by the recorder).
	void	ResetPushConstants( RenderFrame_t &frame );

	// Debug: reports any capacity that was hit since the last call.
	uint32	GetOverflowCount() const		{ return m_nOverflows; }
	void	ResetOverflowCount()			{ m_nOverflows = 0; }

private:
	CUtlVector<RenderPassDesc_t>	m_Passes;
	CUtlVector<RenderDrawItem_t>	m_Draws;
	CUtlVector<RenderBinding_t>		m_Bindings;
	CUtlVector<RenderVertexStream_t> m_VertexStreams;
	CUtlVector<RenderUpload_t>		m_Uploads;
	CUtlVector<uint8>				m_PushConstants;
	uint32							m_nPushedBytes;
	uint32							m_nOverflows;
};

enum
{
	RD_INVALID_PUSHCONST = 0xFFFFFFFF
};

//-----------------------------------------------------------------------------
// Generation-tagged handle table with deferred destruction.
//
// The GPU may still read a resource that the recorder released this frame, so
// Release() only marks the slot; CollectGarbage() frees it once the device has
// completed a frame that is at least nFramesInFlight newer.  A stale handle can
// therefore never resurrect a live object: the generation check fails first.
//-----------------------------------------------------------------------------
template < class T >
class CRenderHandleTable
{
public:
	typedef void ( *DestroyFunc_t )( T &value );

	struct Entry_t
	{
		T			m_Value;
		uint32		m_nGeneration;
		uint8		m_bLive;
		uint8		m_bPendingDelete;
		uint64		m_nDeleteFrame;
	};

	CRenderHandleTable()
		: m_nLiveCount( 0 )
		, m_pfnDestroy( NULL )
		, m_nTypeTag( 0xFFFFFFFF )
	{
	}

	void SetDestroyFunc( DestroyFunc_t pfnDestroy )	{ m_pfnDestroy = pfnDestroy; }

	// Stamps every handle this table hands out with a RenderResourceType_t so
	// that Destroy(handle) can pick the right table.  0xFFFFFFFF disables the
	// check (used by tables that are never addressed through the public API).
	void SetTypeTag( uint32 nTypeTag )				{ m_nTypeTag = nTypeTag; }
	uint32 GetTypeTag() const						{ return m_nTypeTag; }

	RenderHandle_t Insert( const T &value )
	{
		uint32 nIndex = FindFreeSlot();

		if ( nIndex == (uint32)-1 )
		{
			nIndex = (uint32)m_Entries.AddToTail();
			Entry_t &entry = m_Entries[nIndex];
			entry.m_nGeneration = 0;
			entry.m_bLive = 0;
			entry.m_bPendingDelete = 0;
			entry.m_nDeleteFrame = 0;
		}

		Entry_t &entry = m_Entries[nIndex];
		entry.m_Value = value;
		entry.m_nGeneration = ( entry.m_nGeneration + 1 ) & 0x7FFFFFFF;
		if ( entry.m_nGeneration == 0 )
		{
			entry.m_nGeneration = 1;
		}
		entry.m_bLive = 1;
		entry.m_bPendingDelete = 0;
		m_nLiveCount++;

		RenderHandle_t handle;
		handle.m_nIndex = nIndex;
		handle.m_nGeneration = entry.m_nGeneration;
		handle.m_nType = m_nTypeTag;
		return handle;
	}

	// Returns NULL for stale/invalid/pending-delete handles.
	T *Get( RenderHandle_t handle )
	{
		if ( !RenderHandle_IsValid( handle ) || handle.m_nIndex >= (uint32)m_Entries.Count() )
			return NULL;
		if ( m_nTypeTag != 0xFFFFFFFF && handle.m_nType != m_nTypeTag )
			return NULL;

		Entry_t &entry = m_Entries[handle.m_nIndex];
		if ( !entry.m_bLive || entry.m_bPendingDelete || entry.m_nGeneration != handle.m_nGeneration )
			return NULL;

		return &entry.m_Value;
	}

	const T *Get( RenderHandle_t handle ) const
	{
		return const_cast< CRenderHandleTable<T> * >( this )->Get( handle );
	}

		// Marks the slot for destruction once nCompletedFrame reaches the deadline.
		bool Release( RenderHandle_t handle, uint64 nCurrentFrame, uint32 nFramesInFlight )
		{
			if ( !RenderHandle_IsValid( handle ) || handle.m_nIndex >= (uint32)m_Entries.Count() )
				return false;
			if ( m_nTypeTag != 0xFFFFFFFF && handle.m_nType != m_nTypeTag )
				return false;

			Entry_t &entry = m_Entries[handle.m_nIndex];
			if ( !entry.m_bLive || entry.m_nGeneration != handle.m_nGeneration )
				return false;

			entry.m_bPendingDelete = 1;
			entry.m_nDeleteFrame = nCurrentFrame + nFramesInFlight;
			m_PendingDelete.AddToTail( handle.m_nIndex );
			return true;
		}

		// Frees every slot whose deadline has passed.  Only the pending list is
		// visited, so a device may call this once per submission: the list is in
		// release order and every release gets the same grace period, which
		// makes the deadlines monotonic and lets the scan stop early.
		void CollectGarbage( uint64 nCompletedFrame )
		{
			int nFreed = 0;
			while ( nFreed < m_PendingDelete.Count() )
			{
				Entry_t &entry = m_Entries[m_PendingDelete[nFreed]];
				if ( entry.m_nDeleteFrame > nCompletedFrame )
					break;

				if ( m_pfnDestroy )
				{
					m_pfnDestroy( entry.m_Value );
				}

				entry.m_bPendingDelete = 0;
				entry.m_bLive = 0;
				entry.m_nDeleteFrame = 0;
				if ( m_nLiveCount > 0 )
				{
					m_nLiveCount--;
				}
				nFreed++;
			}

			if ( nFreed > 0 )
				m_PendingDelete.RemoveMultiple( 0, nFreed );
		}

		// Immediate release, used by Shutdown() only.
		void ReleaseAll()
		{
			for ( int i = 0; i < m_Entries.Count(); i++ )
			{
				Entry_t &entry = m_Entries[i];
				if ( !entry.m_bLive )
					continue;

				if ( m_pfnDestroy )
				{
					m_pfnDestroy( entry.m_Value );
				}

				entry.m_bLive = 0;
				entry.m_bPendingDelete = 0;
			}
			m_nLiveCount = 0;
			m_PendingDelete.RemoveAll();
		}

	uint32 Count() const			{ return m_nLiveCount; }
	uint32 PendingDeleteCount() const
	{
		uint32 nCount = 0;
		for ( int i = 0; i < m_Entries.Count(); i++ )
		{
			if ( m_Entries[i].m_bPendingDelete )
				nCount++;
		}
		return nCount;
	}

private:
	uint32 FindFreeSlot()
	{
		for ( int i = 0; i < m_Entries.Count(); i++ )
		{
			if ( !m_Entries[i].m_bLive && !m_Entries[i].m_bPendingDelete )
				return (uint32)i;
		}
		return (uint32)-1;
	}

	CUtlVector< Entry_t >	m_Entries;
	CUtlVector< uint32 >	m_PendingDelete;		// indices of entries awaiting their deadline
	uint32					m_nLiveCount;
	DestroyFunc_t			m_pfnDestroy;
	uint32					m_nTypeTag;
};

//-----------------------------------------------------------------------------
// Packet validation.  Runs in debug builds and in the null device; reports the
// first problem it finds and returns false.
//-----------------------------------------------------------------------------
bool RenderFrame_Validate( const RenderFrame_t &frame, char *pErrorBuffer, int nErrorBufferSize );

// Human-readable dump, for `mat_renderdevice_dump 1`.
void RenderFrame_Dump( const RenderFrame_t &frame, char *pOutBuffer, int nOutBufferSize );

#endif // RENDERCORE_H

