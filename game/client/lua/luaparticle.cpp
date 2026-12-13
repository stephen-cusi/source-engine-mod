//========= Copyright HL2SB, all rights reserved. ============//
//
// Purpose: GMod's standalone Lua particle system -- ParticleEmitter() /
//          CSEmitter / CLuaParticle -- on top of the stock CParticleEffect
//          machinery (particlemgr + particle_util), the same layer every
//          engine particle effect uses.
//
//          Needed by the Nuke Pack addon (2026-09-20 audit):
//
//              local emitter = ParticleEmitter( Pos )
//              local particle = emitter:Add( "particles/smokey", Pos )
//              particle:SetDieTime( 4 ); particle:SetStartAlpha( 255 ) ...
//              emitter:Finish()
//
//          Realms: client only (GMod realm; this file is only in the client
//          .vpc and the luaopen entry is under #ifdef CLIENT_DLL).
//
// $NoKeywords: $
//===========================================================================//

#include "cbase.h"
#include "particlemgr.h"
#include "particles_simple.h"
#include "particle_util.h"
#include "particledraw.h"
#include "model_types.h"
#include "c_tracer.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "luabinding.h"
#include "mathlib/lvector.h"
#include "tier1/utlvector.h"
#include "utlstring.h"	// HL2SB: CUtlString for the Add() failure diagnostics
#include "cdll_client_int.h"   // extern IEngineTrace *enginetrace
#include "materialsystem/limaterial.h"   // HL2SB: GetMaterial/SetMaterial
#include "view.h"              // HL2SB: CurrentViewOrigin for SetNearClip fading

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern ConVar hl2sb_dev_msgs;

// ---------------------------------------------------------------------------
// The particle memory lives in the particle manager's pool and is recycled the
// moment the sim iterator removes it.  So a Lua particle wrapper carries two
// things: the pointer AND a per-particle serial number.  When the simulator
// removes a particle it records the serial as dead; a wrapper whose serial is
// dead goes inert (setters no-op, getters return last values), which is what
// keeps a script that holds a particle across frames from scribbling into a
// recycled pool slot.
// ---------------------------------------------------------------------------
struct CLuaParticleX : public SimpleParticle
{
	int m_iSerial;
	bool m_bRemoveRequested;   // set by CLuaParticle:Remove()
	Vector m_vecGravity;
	float m_flAirResistance;
	bool m_bCollide;
	float m_flBounce;
	bool m_bVelocityDecay;
	float m_flStartLength;
	float m_flEndLength;
	// HL2SB (2026-10-19): the reference implementation stores the Lua particle's
	// sizes as FLOATS (its SetStartSize writes a float), while SimpleParticle
	// only carries bytes.  Keep the exact value here and let the renderer prefer
	// it; the byte fields stay as the fallback for engine-created particles.
	float m_flStartSize;
	float m_flEndSize;
	int m_nThinkRef;         // LUA_REFNIL when none
	float m_flNextThink;
	// HL2SB (2026-09-21, particle gap audit): the rest of the GMod surface.
	QAngle m_angAngles;      // SetAngles / GetAngles (3D orientation)
	QAngle m_vecAngVelocity; // SetAngleVelocity / GetAngleVelocity
	bool m_bLighting;
	bool m_bLightValid;
	Vector m_vecLight;
	bool m_bVelocityScale;   // SetVelocityScale -- length = speed * lerp(lengths)
	int m_nCollideRef;       // SetCollideCallback -- LUA_REFNIL when none
};

// HL2SB: the particle pool's per-particle stride is PARTICLE_SIZE in
// game/client/particlemgr.cpp (raised from 96 to 256 for this struct on
// 2026-09-21 -- at 96 every emitter:Add() was silently rejected and no Lua
// particle effect could ever render).  Keep the two in sync: if this struct
// grows past that budget every Lua particle dies again with
// "ParticleEmitter:Add(...): particle allocation failed".
static_assert( sizeof( CLuaParticleX ) <= 256, "CLuaParticleX exceeds particlemgr.cpp PARTICLE_SIZE -- raise it" );

class CLuaEmitter;
static void CLuaParticle_PushWrapper( CLuaEmitter *pEmitter, CLuaParticleX *pParticle );

static const float PARTICLE_DEFAULT_DIETIME = 0.4f;

static int s_iLuaParticleSerial = 0;

class CLuaEmitter : public CParticleEffect
{
public:
	DECLARE_CLASS_NOBASE( CLuaEmitter );

	static CSmartPtr<CLuaEmitter> Create( const Vector &origin, bool b3D )
	{
		CLuaEmitter *pRet = new CLuaEmitter( "CSEmitter" );
		pRet->SetDynamicallyAllocated( true );
		pRet->SetSortOrigin( origin );
		pRet->m_b3D = b3D;
		pRet->GetBinding().SetEffectCameraSpace( !b3D );
		return pRet;
	}

	CLuaEmitter( const char *pDebugName ) : CParticleEffect( pDebugName )
	{
		// An empty emitter must stay alive until the script calls Finish();
		// after that the stock binding reaps it once the last particle dies.
		SetDontRemove( true );
		m_bFinished = false;
		m_bNoDraw = false;
		m_bManualDraw = false;
		m_flNearClipMin = 0.0f;
		m_flNearClipMax = 0.0f;
	}

	// GMod: "Removes the emitter, making it no longer usable from Lua. If
	// particles remain, the emitter will be removed when all particles die."
	void Finish()
	{
		m_bFinished = true;
		SetDontRemove( false );
	}

	bool IsSerialAlive( int iSerial ) const
	{
		for ( int i = 0; i < m_aDeadSerials.Count(); ++i )
		{
			if ( m_aDeadSerials[i] == iSerial )
				return false;
		}
		return true;
	}

	bool m_bFinished;
	bool m_b3D;
	bool m_bNoDraw;   // CLuaEmitter:SetNoDraw -- RenderParticles bails out
	bool m_bManualDraw;
	CUtlVector< int > m_aDeadSerials;
	// HL2SB: CLuaEmitter:SetNearClip( min, max ) -- particles fade out between
	// these camera distances (both 0 = disabled).
	float m_flNearClipMin;
	float m_flNearClipMax;

	virtual void Update( float flTimeDelta )
	{
		// While the script still owns the emitter (pre-Finish) it must not be
		// reaped even if it holds no particles at the moment.
		if ( !m_bFinished )
			return;
		CParticleEffect::Update( flTimeDelta );
	}

	virtual void SimulateParticles( CParticleSimulateIterator *pIterator )
	{
		CLuaParticleX *pParticle = (CLuaParticleX *)pIterator->GetFirst();
		float flDt = pIterator->GetTimeDelta();
		while ( pParticle )
		{
			pParticle->m_flLifetime += flDt;
				if ( pParticle->m_bRemoveRequested ||
					 pParticle->m_flLifetime >= pParticle->m_flDieTime )
				{
					if ( pParticle->m_nThinkRef != LUA_REFNIL )
						luaL_unref( L, LUA_REGISTRYINDEX, pParticle->m_nThinkRef );
					if ( pParticle->m_nCollideRef != LUA_REFNIL )
						luaL_unref( L, LUA_REGISTRYINDEX, pParticle->m_nCollideRef );
					m_aDeadSerials.AddToTail( pParticle->m_iSerial );
				pIterator->RemoveParticle( pParticle );
				pParticle = (CLuaParticleX *)pIterator->GetNext();
				continue;
			}

			// CLuaParticle:Think -- SetThinkFunction schedules via SetNextThink,
			// which uses CurTime(); after a run the script must re-arm it.
			if ( pParticle->m_nThinkRef != LUA_REFNIL && L != NULL && pParticle->m_flNextThink != 0.0f &&
				 gpGlobals->curtime >= pParticle->m_flNextThink )
			{
				pParticle->m_flNextThink = 0.0f;
				lua_rawgeti( L, LUA_REGISTRYINDEX, pParticle->m_nThinkRef );
				CLuaParticle_PushWrapper( this, pParticle );   // keeps emitter alive during the call
				luasrc_pcall( L, 1, 0, 0 );
			}

			pParticle->m_vecVelocity += pParticle->m_vecGravity * flDt;
			if ( pParticle->m_flAirResistance != 0.0f )
			{
				float flScale = 100.0f / ( 100.0f + pParticle->m_flAirResistance * flDt );
				pParticle->m_vecVelocity *= flScale * flScale;
			}
			if ( pParticle->m_bVelocityDecay )
			{
				pParticle->m_vecVelocity *= MAX( 0.0f, 1.0f - flDt );
			}
			pParticle->m_angAngles += pParticle->m_vecAngVelocity * flDt;
			if ( pParticle->m_bLighting )
			{
				const bool moving = pParticle->m_vecVelocity != vec3_origin;
				if ( moving || !pParticle->m_bLightValid )
				{
					const Vector light = WorldGetLightForPoint( pParticle->m_Pos, true );
					if ( !moving && !pParticle->m_bLightValid )
						pParticle->m_vecLight = light;
					else
						pParticle->m_vecLight = ( pParticle->m_vecLight * 3.0f + light ) * 0.25f;
					pParticle->m_bLightValid = true;
				}
			}

			Vector vDest = pParticle->m_Pos + pParticle->m_vecVelocity * flDt;
			if ( pParticle->m_bCollide && pParticle->m_vecVelocity != vec3_origin )
			{
				Ray_t ray;
				ray.Init( pParticle->m_Pos, vDest );
				trace_t tr;
				enginetrace->TraceRay( ray, MASK_SOLID, NULL, &tr );
				if ( tr.fraction < 1.0f )
				{
					if ( pParticle->m_bLighting )
						pParticle->m_vecLight = WorldGetLightForPoint( pParticle->m_Pos, true );
					vDest = tr.endpos + tr.plane.normal * 0.5f;
					// reflect around the hit normal, scaled by bounciness
					float flDot = DotProduct( pParticle->m_vecVelocity, tr.plane.normal );
					pParticle->m_vecVelocity -= ( 2.0f * flDot ) * tr.plane.normal;
					pParticle->m_vecVelocity *= pParticle->m_flBounce;

					// CLuaParticle:SetCollideCallback( fn ) -- fn( particle, hitPos, hitNormal ).
					if ( pParticle->m_nCollideRef != LUA_REFNIL && L != NULL )
					{
						lua_rawgeti( L, LUA_REGISTRYINDEX, pParticle->m_nCollideRef );
						CLuaParticle_PushWrapper( this, pParticle );
						lua_pushvector( L, tr.endpos );
						lua_pushvector( L, tr.plane.normal );
						luasrc_pcall( L, 3, 0, 0 );
					}
				}
			}
			pParticle->m_Pos = vDest;

			pParticle = (CLuaParticleX *)pIterator->GetNext();
		}
	}

	virtual void RenderParticles( CParticleRenderIterator *pIterator )
	{
		if ( m_bNoDraw && !m_bManualDraw )
			return;

		const CLuaParticleX *pParticle = (const CLuaParticleX *)pIterator->GetFirst();
		while ( pParticle )
		{
			float flT = 0.0f;
			if ( pParticle->m_flDieTime > 0.001f )
				flT = clamp( pParticle->m_flLifetime / pParticle->m_flDieTime, 0.0f, 1.0f );

			float flSize = pParticle->m_flStartSize +
				( pParticle->m_flEndSize - pParticle->m_flStartSize ) * flT;
			float flAlpha = ( (int)pParticle->m_uchStartAlpha +
				( (int)pParticle->m_uchEndAlpha - (int)pParticle->m_uchStartAlpha ) * flT ) / 255.0f;
			Vector vColor( pParticle->m_uchColor[0] / 255.0f,
				pParticle->m_uchColor[1] / 255.0f, pParticle->m_uchColor[2] / 255.0f );
			if ( pParticle->m_bLighting )
			{
				vColor.x *= pParticle->m_vecLight.x;
				vColor.y *= pParticle->m_vecLight.y;
				vColor.z *= pParticle->m_vecLight.z;
			}
			float flRoll = pParticle->m_angAngles.x;

			// Billboard vertices must be in camera space: the particle manager
			// loads identity model/view matrices for this rendering mode.
			Vector vView;
			TransformParticle( ParticleMgr()->GetModelView(), pParticle->m_Pos, vView );
			float flSortKey = m_b3D ?
				DotProduct( CurrentViewForward(), CurrentViewOrigin() - pParticle->m_Pos ) : vView.z;
			if ( !m_b3D && m_flNearClipMax > m_flNearClipMin )
				flAlpha *= GetAlphaDistanceFade( vView, m_flNearClipMin, m_flNearClipMax );

			ParticleDraw *pDraw = pIterator->GetParticleDraw();
			if ( flAlpha >= 0.001f && pDraw->GetMeshBuilder() &&
				 pIterator->GetQuadsLeftInBatch() > 0 )
			{
				if ( m_b3D )
				{
					// The world-space helper takes a corner and a full width.
					Vector vRight, vUp;
					AngleVectors( pParticle->m_angAngles, NULL, &vRight, &vUp );
					Vector vCorner = pParticle->m_Pos - ( vRight + vUp ) * flSize;
					RenderParticle_ColorSizeAngles( pDraw, vCorner, vColor, flAlpha,
						flSize * 2.0f, pParticle->m_angAngles );
				}
				else if ( pParticle->m_flStartLength != 0.0f || pParticle->m_flEndLength != 0.0f )
				{
					float flLength = pParticle->m_flStartLength +
						( pParticle->m_flEndLength - pParticle->m_flStartLength ) * flT;
					Vector vDelta = ParticleMgr()->GetModelView().VMul3x3( pParticle->m_vecVelocity );
					if ( !pParticle->m_bVelocityScale )
						VectorNormalize( vDelta );
					vDelta *= flLength;
					float color[4] = { vColor.x, vColor.y, vColor.z, flAlpha };
					if ( flLength != 0.0f && flSize != 0.0f )
						Tracer_Draw( pDraw, vView, vDelta, flSize, color );
				}
				else
				{
					RenderParticle_ColorSizeAngle( pDraw, vView, vColor, flAlpha, flSize, flRoll );
				}
			}

			pParticle = (const CLuaParticleX *)pIterator->GetNext( flSortKey );
		}
	}

private:
	friend struct CLuaParticleX;
};

// ---------------------------------------------------------------------------
// Lua wrappers.  One userdata layout for both: the wrapper holds the emitter
// via CSmartPtr (so the effect outlives the script's reference) and, for
// particles, the serial used for the liveness check.
// ---------------------------------------------------------------------------
struct LuaParticleUD
{
	CSmartPtr<CLuaEmitter> m_pEmitter;
	int m_iSerial;
	CLuaParticleX *m_pParticle;
};

static int LuaEmitter_gc( lua_State *Lstate )
{
	LuaParticleUD *pUD = (LuaParticleUD *)lua_touserdata( Lstate, 1 );
	if ( pUD )
		pUD->~LuaParticleUD();
	return 0;
}

static LuaParticleUD *LuaEmitter_checkudata( lua_State *Lstate, int iArg )
{
	LuaParticleUD *pUD = (LuaParticleUD *)luaL_checkudata( Lstate, iArg, "CSEmitter" );
	if ( pUD == NULL )
		luaL_argerror( Lstate, iArg, "CSEmitter expected" );
	return pUD;
}

static CLuaParticleX *LuaParticle_checkalive( lua_State *Lstate, int iArg, LuaParticleUD **ppOut = NULL )
{
	LuaParticleUD *pUD = (LuaParticleUD *)luaL_checkudata( Lstate, iArg, "CLuaParticle" );
	if ( pUD == NULL )
		luaL_argerror( Lstate, iArg, "CLuaParticle expected" );
	if ( ppOut )
		*ppOut = pUD;
	if ( pUD->m_pEmitter.GetObject() == NULL || !pUD->m_pEmitter->IsSerialAlive( pUD->m_iSerial ) )
		return NULL;   // dead particle: getters return what they remember,
					   // setters no-op (below all guard this)
	return pUD->m_pParticle;
}

// Push a fresh wrapper for a live particle (used by Add() and by Think calls).
static void CLuaParticle_PushWrapper( CLuaEmitter *pEmitter, CLuaParticleX *pParticle )
{
	LuaParticleUD *pUD = (LuaParticleUD *)lua_newuserdata( L, sizeof( LuaParticleUD ) );
	new ( &pUD->m_pEmitter ) CSmartPtr<CLuaEmitter>( pEmitter );
	pUD->m_iSerial = pParticle->m_iSerial;
	pUD->m_pParticle = pParticle;
	luaL_getmetatable( L, "CLuaParticle" );
	lua_setmetatable( L, -2 );
}

// HL2SB (2026-09-21, the nuke SIGABRT): push a DEAD-particle wrapper -- one
// whose serial never matches, so every setter no-ops and every getter answers
// the stored defaults.  GMod's emitter:Add() ALWAYS returns a particle object
// even when the material or the particle allocation fails, and the Nuke Pack
// effects do exactly what the wiki implies:
//     local particle = emitter:Add( "particles/smokey", pos )
//     particle:SetVelocity( ... )     -- <- indexed nil here before this fix
static void CLuaParticle_PushDeadWrapper( void )
{
	LuaParticleUD *pUD = (LuaParticleUD *)lua_newuserdata( L, sizeof( LuaParticleUD ) );
	new ( &pUD->m_pEmitter ) CSmartPtr<CLuaEmitter>( NULL );
	pUD->m_iSerial = 0;                     // serials start at 1: 0 is never alive
	pUD->m_pParticle = NULL;
	luaL_getmetatable( L, "CLuaParticle" );
	lua_setmetatable( L, -2 );
}

LUA_REGISTRATION_INIT( CSEmitterReg );
LUA_REGISTRATION_INIT( CLuaParticleReg );

// ---------------------------------------------------------------------------
// CSEmitter methods
// ---------------------------------------------------------------------------

// CSEmitter:Add( material, position ) -> CLuaParticle
LUA_BINDING_BEGIN( CSEmitterReg, Add, "method", "Creates a new CLuaParticle with the given material and position.", "client" )
{
	LuaParticleUD *pUD = LuaEmitter_checkudata( L, 1 );
	CLuaEmitter *pEmitter = pUD->m_pEmitter.GetObject();
	if ( pEmitter == NULL || pEmitter->m_bFinished )
	{
		// GMod: unusable after Finish() -- but still hand back a particle
		// object, never nil (see CLuaParticle_PushDeadWrapper).
		CLuaParticle_PushDeadWrapper();
		return 1;
	}

	const char *pszMaterial = luaL_checkstring( L, 2 );
	Vector vecPos = luaL_checkvector( L, 3 );

	PMaterialHandle hMaterial = ParticleMgr()->GetPMaterial( pszMaterial );

	CLuaParticleX *pParticle = (CLuaParticleX *)pEmitter->AddParticle( sizeof( CLuaParticleX ), hMaterial, vecPos );
	if ( pParticle == NULL )
	{
		// HL2SB diagnostic: the two nil paths -- an unloadable material or a
		// refused allocation.  One line per material name, so a missing
		// particles/*.vmt in the mount is a name in the log, not a silent
		// black hole (and, before the dead-wrapper fix, a script-killing nil).
		static CUtlVector<CUtlString> s_FailedMaterials;
		bool bSeen = false;
		for ( int i = 0; i < s_FailedMaterials.Count(); ++i )
		{
			if ( !Q_stricmp( s_FailedMaterials[i], pszMaterial ) ) { bSeen = true; break; }
		}
		if ( hl2sb_dev_msgs.GetBool() && !bSeen && s_FailedMaterials.Count() < 16 )
		{
			s_FailedMaterials.AddToTail( pszMaterial );
			luasrc_LuaInfoMsgF( "[HL2SB] ParticleEmitter:Add('%s'): particle allocation failed (material not loadable or effect removed) -- returning an inert particle, like GMod\n",
				pszMaterial );
		}
		CLuaParticle_PushDeadWrapper();
		return 1;
	}

	pParticle->m_iSerial = ++s_iLuaParticleSerial;
	pParticle->m_bRemoveRequested = false;
	pParticle->m_Pos = vecPos;
	pParticle->m_vecVelocity.Init();
	pParticle->m_flRoll = 0.0f;
	pParticle->m_flRollDelta = 0.0f;
	pParticle->m_flLifetime = 0.0f;
	pParticle->m_flDieTime = PARTICLE_DEFAULT_DIETIME;
	pParticle->m_uchColor[0] = pParticle->m_uchColor[1] = pParticle->m_uchColor[2] = 255;
	pParticle->m_uchStartAlpha = 255;
	pParticle->m_uchEndAlpha = 0;
	pParticle->m_uchStartSize = 1;
	pParticle->m_uchEndSize = 1;
	pParticle->m_flStartSize = 1.0f;
	pParticle->m_flEndSize = 1.0f;
	pParticle->m_iFlags = 0;
	pParticle->m_vecGravity.Init();
	pParticle->m_flAirResistance = 0.0f;
	pParticle->m_bCollide = false;
	pParticle->m_flBounce = 1.0f;
	pParticle->m_bVelocityDecay = false;
	pParticle->m_flStartLength = 0.0f;
	pParticle->m_flEndLength = 0.0f;
	pParticle->m_nThinkRef = LUA_REFNIL;
	pParticle->m_flNextThink = 0.0f;
	pParticle->m_angAngles.Init();
	pParticle->m_vecAngVelocity.Init();
	pParticle->m_bLighting = false;
	pParticle->m_bLightValid = false;
	pParticle->m_vecLight.Init();
	pParticle->m_bVelocityScale = false;
	pParticle->m_nCollideRef = LUA_REFNIL;

	CLuaParticle_PushWrapper( pEmitter, pParticle );
	return 1;
}
LUA_BINDING_END( "CLuaParticle", "The created particle, or nil." )

// CSEmitter:Finish()
LUA_BINDING_BEGIN( CSEmitterReg, Finish, "method", "Removes the emitter, making it no longer usable from Lua. If particles remain, the emitter will be removed when all particles die.", "client" )
{
	LuaParticleUD *pUD = LuaEmitter_checkudata( L, 1 );
	if ( pUD->m_pEmitter.GetObject() != NULL )
	{
		pUD->m_pEmitter->Finish();
		pUD->m_pEmitter = (CLuaEmitter *)NULL;
	}
	return 0;
}
LUA_BINDING_END()

// ---------------------------------------------------------------------------
// HL2SB (2026-09-21 particle gap audit): the rest of GMod's CLuaEmitter surface.
// ---------------------------------------------------------------------------

// Manual drawing is independent of the automatic rendering switch.
LUA_BINDING_BEGIN( CSEmitterReg, Draw, "method", "Manually renders the emitter's particles.", "client" )
{
	LuaParticleUD *pUD = LuaEmitter_checkudata( L, 1 );
	CLuaEmitter *pEmitter = pUD->m_pEmitter.GetObject();
	if ( pEmitter == NULL )
		return luaL_error( L, "Tried to use a NULL CLuaEmitter!" );
	if ( pEmitter != NULL )
	{
		const bool bWasManualDraw = pEmitter->m_bManualDraw;
		pEmitter->m_bManualDraw = true;
		pEmitter->GetBinding().DrawModel( STUDIO_RENDER );
		pEmitter->m_bManualDraw = bWasManualDraw;
	}
	return 0;
}
LUA_BINDING_END()

// CSEmitter:GetNumActiveParticles()
LUA_BINDING_BEGIN( CSEmitterReg, GetNumActiveParticles, "method", "Returns the number of active particles this emitter owns.", "client" )
{
	LuaParticleUD *pUD = LuaEmitter_checkudata( L, 1 );
	int nCount = 0;
	if ( pUD->m_pEmitter.GetObject() != NULL )
		nCount = pUD->m_pEmitter->GetBinding().GetNumActiveParticles();
	lua_pushnumber( L, nCount );
	return 1;
}
LUA_BINDING_END()

// CSEmitter:GetPos() -- the sort origin handed to ParticleEmitter/SetPos.
LUA_BINDING_BEGIN( CSEmitterReg, GetPos, "method", "Returns the emitter's position.", "client" )
{
	LuaParticleUD *pUD = LuaEmitter_checkudata( L, 1 );
	if ( pUD->m_pEmitter.GetObject() == NULL )
		return luaL_error( L, "Tried to use a NULL CLuaEmitter!" );
	Vector vecPos = pUD->m_pEmitter->GetSortOrigin();
	lua_pushvector( L, vecPos );
	return 1;
}
LUA_BINDING_END()

// CSEmitter:Is3D()
LUA_BINDING_BEGIN( CSEmitterReg, Is3D, "method", "Returns whether this emitter renders 3D (non-billboarded) particles.", "client" )
{
	LuaParticleUD *pUD = LuaEmitter_checkudata( L, 1 );
	lua_pushboolean( L, ( pUD->m_pEmitter.GetObject() != NULL && pUD->m_pEmitter->m_b3D ) ? 1 : 0 );
	return 1;
}
LUA_BINDING_END()

// CSEmitter:IsValid() -- false once the effect object was reaped.
LUA_BINDING_BEGIN( CSEmitterReg, IsValid, "method", "Returns whether this emitter is still valid.", "client" )
{
	LuaParticleUD *pUD = LuaEmitter_checkudata( L, 1 );
	lua_pushboolean( L, ( pUD->m_pEmitter.GetObject() != NULL ) ? 1 : 0 );
	return 1;
}
LUA_BINDING_END()

// CSEmitter:SetBBox( mins, maxs ) -- overrides the auto bounding box.
LUA_BINDING_BEGIN( CSEmitterReg, SetBBox, "method", "Sets an explicit bounding box for the emitter's particles.", "client" )
{
	LuaParticleUD *pUD = LuaEmitter_checkudata( L, 1 );
	if ( pUD->m_pEmitter.GetObject() != NULL )
		pUD->m_pEmitter->GetBinding().SetBBox( luaL_checkvector( L, 2 ), luaL_checkvector( L, 3 ), true );
	return 0;
}
LUA_BINDING_END()

// CSEmitter:SetNearClip( distanceMin, distanceMax ) -- fade particles in
// between these camera distances.
LUA_BINDING_BEGIN( CSEmitterReg, SetNearClip, "method", "Sets the camera distances at which particles fade (alpha 0 at min, alpha 1 at max).", "client" )
{
	LuaParticleUD *pUD = LuaEmitter_checkudata( L, 1 );
	if ( pUD->m_pEmitter.GetObject() != NULL )
	{
		pUD->m_pEmitter->m_flNearClipMin = MAX( 0.0f, (float)luaL_checknumber( L, 2 ) );
		pUD->m_pEmitter->m_flNearClipMax = MAX( 0.0f, (float)luaL_checknumber( L, 3 ) );
	}
	return 0;
}
LUA_BINDING_END()

// CSEmitter:SetNoDraw( noDraw )
LUA_BINDING_BEGIN( CSEmitterReg, SetNoDraw, "method", "Prevents the emitter's particles from automatically drawing.", "client" )
{
	LuaParticleUD *pUD = LuaEmitter_checkudata( L, 1 );
	if ( pUD->m_pEmitter.GetObject() == NULL )
		return luaL_error( L, "Tried to use a NULL CLuaEmitter!" );
	pUD->m_pEmitter->m_bNoDraw = lua_toboolean( L, 2 ) != 0;
	return 0;
}
LUA_BINDING_END()

// CSEmitter:SetParticleCullRadius( radius ) -- inflates the auto bounding box.
LUA_BINDING_BEGIN( CSEmitterReg, SetParticleCullRadius, "method", "Applies a radius to every particle for bounding box construction.", "client" )
{
	LuaParticleUD *pUD = LuaEmitter_checkudata( L, 1 );
	if ( pUD->m_pEmitter.GetObject() != NULL )
		pUD->m_pEmitter->GetBinding().SetParticleCullRadius( (float)luaL_checknumber( L, 2 ) );
	return 0;
}
LUA_BINDING_END()

// CSEmitter:SetPos( position )
LUA_BINDING_BEGIN( CSEmitterReg, SetPos, "method", "Sets the emitter's position (particle draw order).", "client" )
{
	LuaParticleUD *pUD = LuaEmitter_checkudata( L, 1 );
	if ( pUD->m_pEmitter.GetObject() == NULL )
		return luaL_error( L, "Tried to use a NULL CLuaEmitter!" );
	pUD->m_pEmitter->SetSortOrigin( luaL_checkvector( L, 2 ) );
	return 0;
}
LUA_BINDING_END()

// ---------------------------------------------------------------------------
// GMod reports an error for methods on a particle whose native object expired.
// ---------------------------------------------------------------------------

#define LUA_PARTICLE_SETTER_BEGIN( name )                                       \
	LUA_BINDING_BEGIN( CLuaParticleReg, name, "method", "", "client" )          \
	{                                                                            \
		CLuaParticleX *pParticle = LuaParticle_checkalive( L, 1 );               \
		if ( !pParticle )                                                        \
			return luaL_error( L, "Tried to use a NULL CLuaParticle!" );            \
		if ( pParticle )                                                         \
		{

#define LUA_PARTICLE_SETTER_END( nret ) \
		}                        \
		return nret;             \
	}                            \
	LUA_BINDING_END()

LUA_PARTICLE_SETTER_BEGIN( SetStartAlpha )
	pParticle->m_uchStartAlpha = (unsigned char)(int)luaL_checknumber( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( GetStartAlpha )
	lua_pushnumber( L, pParticle->m_uchStartAlpha );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( SetEndAlpha )
	pParticle->m_uchEndAlpha = (unsigned char)(int)luaL_checknumber( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( GetEndAlpha )
	lua_pushnumber( L, pParticle->m_uchEndAlpha );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( SetVelocity )
	pParticle->m_vecVelocity = luaL_checkvector( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( SetStartSize )
	pParticle->m_flStartSize = (float)luaL_checknumber( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( SetEndSize )
	pParticle->m_flEndSize = (float)luaL_checknumber( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( SetDieTime )
	// GMod wiki: "Sets the time where the particle will be removed" -- relative
	// to now, since lifetime counts up from 0 at creation.
	pParticle->m_flDieTime = (float)luaL_checknumber( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( GetDieTime )
	lua_pushnumber( L, pParticle->m_flDieTime );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( SetLifeTime )
	pParticle->m_flLifetime = (float)luaL_checknumber( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( GetLifeTime )
	lua_pushnumber( L, pParticle->m_flLifetime );
LUA_PARTICLE_SETTER_END( 1 )

// ---------------------------------------------------------------------------
// HL2SB (2026-09-21 particle gap audit): the rest of GMod's CLuaParticle
// getters.  All read the stored value; dead particles answer their defaults.
// ---------------------------------------------------------------------------

LUA_PARTICLE_SETTER_BEGIN( GetAirResistance )
	lua_pushnumber( L, pParticle->m_flAirResistance );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetAngleVelocity )
	lua_pushangle( L, pParticle->m_vecAngVelocity );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetAngles )
	lua_pushangle( L, pParticle->m_angAngles );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetBounce )
	lua_pushnumber( L, pParticle->m_flBounce );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetColor )
	lua_pushnumber( L, pParticle->m_uchColor[0] );
	lua_pushnumber( L, pParticle->m_uchColor[1] );
	lua_pushnumber( L, pParticle->m_uchColor[2] );
LUA_PARTICLE_SETTER_END( 3 )

LUA_PARTICLE_SETTER_BEGIN( GetEndLength )
	lua_pushnumber( L, pParticle->m_flEndLength );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetEndSize )
	lua_pushnumber( L, pParticle->m_flEndSize );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetGravity )
	lua_pushvector( L, pParticle->m_vecGravity );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetMaterial )
	// The subtexture is the particle's material slot; the page material is the
	// IMaterial GMod would hand back.
	if ( pParticle->m_pSubTexture != NULL && pParticle->m_pSubTexture->m_pMaterial != NULL )
		lua_pushmaterial( L, pParticle->m_pSubTexture->m_pMaterial );
	else
		lua_pushnil( L );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetPos )
	lua_pushvector( L, pParticle->m_Pos );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetRoll )
	lua_pushnumber( L, pParticle->m_angAngles.x );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetRollDelta )
	lua_pushnumber( L, pParticle->m_vecAngVelocity.x );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetStartLength )
	lua_pushnumber( L, pParticle->m_flStartLength );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetStartSize )
	lua_pushnumber( L, pParticle->m_flStartSize );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( GetVelocity )
	lua_pushvector( L, pParticle->m_vecVelocity );
LUA_PARTICLE_SETTER_END( 1 )

LUA_PARTICLE_SETTER_BEGIN( SetColor )
	pParticle->m_uchColor[0] = (unsigned char)(int)luaL_checknumber( L, 2 );
	pParticle->m_uchColor[1] = (unsigned char)(int)luaL_checknumber( L, 3 );
	pParticle->m_uchColor[2] = (unsigned char)(int)luaL_checknumber( L, 4 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( SetRoll )
	pParticle->m_angAngles.x = (float)luaL_checknumber( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( SetRollDelta )
	pParticle->m_vecAngVelocity.x = (float)luaL_checknumber( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( SetAirResistance )
	pParticle->m_flAirResistance = (float)luaL_checknumber( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( SetGravity )
	pParticle->m_vecGravity = luaL_checkvector( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( SetCollide )
	pParticle->m_bCollide = lua_toboolean( L, 2 ) != 0;
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( SetBounce )
	pParticle->m_flBounce = (float)luaL_checknumber( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( SetStartLength )
	pParticle->m_flStartLength = MAX( 0.0f, (float)luaL_checknumber( L, 2 ) );
LUA_PARTICLE_SETTER_END( 0 )

LUA_PARTICLE_SETTER_BEGIN( SetEndLength )
	pParticle->m_flEndLength = MAX( 0.0f, (float)luaL_checknumber( L, 2 ) );
LUA_PARTICLE_SETTER_END( 0 )

// CLuaParticle:SetVelocityScale( doScale ) -- GMod: the particle's length axis
// becomes speed * lerp( StartLength, EndLength, T ); width stays Start/EndSize.
// (Replaces this host's old non-GMod "VelocityDecay" binding.)
LUA_PARTICLE_SETTER_BEGIN( SetVelocityScale )
	pParticle->m_bVelocityScale = luaL_checkboolean( L, 2 ) ? true : false;
LUA_PARTICLE_SETTER_END( 0 )

// CLuaParticle:SetLighting( useLighting )
LUA_PARTICLE_SETTER_BEGIN( SetLighting )
	pParticle->m_bLighting = lua_toboolean( L, 2 ) != 0;
LUA_PARTICLE_SETTER_END( 0 )

// CLuaParticle:SetPos( pos ) -- teleports the particle.
LUA_PARTICLE_SETTER_BEGIN( SetPos )
	pParticle->m_Pos = luaL_checkvector( L, 2 );
	pParticle->m_bLightValid = false;
LUA_PARTICLE_SETTER_END( 0 )

// CLuaParticle:SetAngles( ang ) -- 3D quad orientation.
LUA_PARTICLE_SETTER_BEGIN( SetAngles )
	pParticle->m_angAngles = luaL_checkangle( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

// CLuaParticle:SetAngleVelocity( angVel ) -- degrees/sec added to the angles.
LUA_PARTICLE_SETTER_BEGIN( SetAngleVelocity )
	pParticle->m_vecAngVelocity = luaL_checkangle( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

// CLuaParticle:SetMaterial( IMaterial ) -- swaps the subtexture at runtime.
LUA_PARTICLE_SETTER_BEGIN( SetMaterial )
	IMaterial *pMaterial = luaL_checkmaterial( L, 2 );
	if ( pMaterial != NULL )
		pParticle->m_pSubTexture = (CParticleSubTexture *)ParticleMgr()->GetPMaterial( pMaterial->GetName() );
LUA_PARTICLE_SETTER_END( 0 )

// CLuaParticle:SetCollideCallback( fn ) -- fn( particle, hitPos, hitNormal ),
// fired from the simulate loop when the SetCollide trace hits the world.
LUA_PARTICLE_SETTER_BEGIN( SetCollideCallback )
	if ( pParticle->m_nCollideRef != LUA_REFNIL )
	{
		luaL_unref( L, LUA_REGISTRYINDEX, pParticle->m_nCollideRef );
		pParticle->m_nCollideRef = LUA_REFNIL;
	}
	if ( lua_isfunction( L, 2 ) )
	{
		lua_pushvalue( L, 2 );
		pParticle->m_nCollideRef = luaL_ref( L, LUA_REGISTRYINDEX );
	}
LUA_PARTICLE_SETTER_END( 0 )

// CLuaParticle:SetThinkFunction( fn )
LUA_PARTICLE_SETTER_BEGIN( SetThinkFunction )
	if ( pParticle->m_nThinkRef != LUA_REFNIL )
	{
		luaL_unref( L, LUA_REGISTRYINDEX, pParticle->m_nThinkRef );
		pParticle->m_nThinkRef = LUA_REFNIL;
	}
	if ( lua_isfunction( L, 2 ) )
	{
		lua_pushvalue( L, 2 );
		pParticle->m_nThinkRef = luaL_ref( L, LUA_REGISTRYINDEX );
	}
LUA_PARTICLE_SETTER_END( 0 )

// CLuaParticle:SetNextThink( time ) -- absolute CurTime(), per the wiki.
LUA_PARTICLE_SETTER_BEGIN( SetNextThink )
	pParticle->m_flNextThink = (float)luaL_checknumber( L, 2 );
LUA_PARTICLE_SETTER_END( 0 )

// CLuaParticle:Remove() -- GMod lets a think function kill its particle.
LUA_PARTICLE_SETTER_BEGIN( Remove )
	// Marked dead by serial; the simulator reaps it on its next pass.
	LuaParticleUD *pUD = NULL;
	LuaParticle_checkalive( L, 1, &pUD );
	if ( pUD && pUD->m_pEmitter.GetObject() != NULL && pUD->m_pParticle )
		pUD->m_pParticle->m_bRemoveRequested = true;
LUA_PARTICLE_SETTER_END( 0 )

// ---------------------------------------------------------------------------
// Global ParticleEmitter( position, use3D )
// ---------------------------------------------------------------------------
static int LuaGlobal_ParticleEmitter( lua_State *Lstate )
{
	Vector vecPos = luaL_checkvector( Lstate, 1 );
	bool b3D = luaL_optboolean( Lstate, 2, 0 ) ? true : false;

	CSmartPtr<CLuaEmitter> pEmitter = CLuaEmitter::Create( vecPos, b3D );

	// GMod primes the emitter's render binding at creation: a 256-unit particle
	// cull radius plus a +/-16 box around the sort origin, before any particle
	// exists (reference client.dll ParticleEmitter -- the SetParticleCullRadius
	// 256 call and the 0/16 pair in its constructor).  The stock binding starts
	// with a degenerate box at the world origin, so until the first simulate
	// recalculates it the leaf system files the emitter under the wrong leaves
	// and every quad it owns draws nowhere -- the "effect runs, nothing renders"
	// symptom with no error anywhere.
	pEmitter->GetBinding().SetParticleCullRadius( 256.0f );
	pEmitter->GetBinding().SetBBox( vecPos - Vector( 16, 16, 16 ), vecPos + Vector( 16, 16, 16 ), false );

	LuaParticleUD *pUD = (LuaParticleUD *)lua_newuserdata( Lstate, sizeof( LuaParticleUD ) );
	new ( &pUD->m_pEmitter ) CSmartPtr<CLuaEmitter>( pEmitter );
	pUD->m_iSerial = 0;
	pUD->m_pParticle = NULL;
	luaL_getmetatable( Lstate, "CSEmitter" );
	lua_setmetatable( Lstate, -2 );
	return 1;
}

// ---------------------------------------------------------------------------
// luaopen: registers the two metatables and the ParticleEmitter global.
// ---------------------------------------------------------------------------
LUALIB_API int luaopen_CSEmitter( lua_State *Lstate )
{
	luaL_newmetatable( Lstate, "CSEmitter" );
	LUA_REGISTRATION_COMMIT( CSEmitterReg );
	lua_pushvalue( Lstate, -1 );
	lua_setfield( Lstate, -2, "__index" );
	lua_pushcfunction( Lstate, LuaEmitter_gc );
	lua_setfield( Lstate, -2, "__gc" );
	lua_pop( Lstate, 1 );

	luaL_newmetatable( Lstate, "CLuaParticle" );
	LUA_REGISTRATION_COMMIT( CLuaParticleReg );
	lua_pushvalue( Lstate, -1 );
	lua_setfield( Lstate, -2, "__index" );
	lua_pushcfunction( Lstate, LuaEmitter_gc );
	lua_setfield( Lstate, -2, "__gc" );
	lua_pop( Lstate, 1 );

	lua_pushcfunction( Lstate, LuaGlobal_ParticleEmitter );
	lua_setglobal( Lstate, "ParticleEmitter" );
	return 0;
}
