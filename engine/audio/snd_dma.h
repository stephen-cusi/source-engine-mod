//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//

#ifndef SND_DMA_H
#define SND_DMA_H
#ifdef _WIN32
#pragma once
#endif


extern bool snd_initialized;

// Local playback flag. This bit is not sent over the network.
enum { SND_NO_DSP = 1 << 30 };

bool SND_IsInGame( void );

#endif // SND_DMA_H
