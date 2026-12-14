//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Independent physgun effects for world, mirror and first-person views.
//
//=============================================================================//

#include "cbase.h"
#include "model_types.h"
#include "beamdraw.h"
#include "c_baseplayer.h"
#include "c_basecombatweapon.h"
#include "c_baseviewmodel.h"
#include "view.h"
#include "viewrender.h"
#include "luamanager.h"		// HL2SB: the DrawPhysgunBeam Lua hook dispatch
#include "luasrclib.h"
#include "lbaseplayer_shared.h"	// HL2SB: lua_pushplayer
#include "lbaseentity_shared.h"	// HL2SB: lua_pushentity / lua_pushvector
#include "mathlib/lvector.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern bool HL2SB_PhysgunGetPhysicsBoneMatrix( C_BaseEntity *pEntity, int physicsbone, matrix3x4_t &matrix );
extern bool HL2SB_IsActivePhysgunBeam( C_BaseCombatWeapon *pWeapon, C_BaseEntity *pBeam );
extern ConVar physgun_drawbeams;
extern ConVar physgun_maxrange;
Vector HL2SB_GetWeaponColor( int iUserID );

class C_PhysBeam : public C_BaseEntity
{
	DECLARE_CLASS( C_PhysBeam, C_BaseEntity );

public:
	DECLARE_CLIENTCLASS();

	C_PhysBeam( void );

	bool ShouldDraw() override { return !IsEffectActive( EF_NODRAW ); }
	virtual bool	IsTransparent( void ) { return true; }
	virtual int		DrawModel( int flags );

	// SetParent preserves the old world position. Center the existing beam
	// bounds and translucent sort origin on the holder even far from map zero.
	virtual const Vector &GetRenderOrigin() override
	{
		C_BaseEntity *pHolder = m_hPlayer.Get();
		return pHolder ? pHolder->GetRenderOrigin() : BaseClass::GetRenderOrigin();
	}

	virtual void	GetRenderBounds( Vector& mins, Vector& maxs )
	{
		mins.Init( -4096.0f, -4096.0f, -4096.0f );
		maxs.Init( 4096.0f, 4096.0f, 4096.0f );
	}

private:
	void DrawEffects( C_BasePlayer *pOwner, const Vector &vecMuzzle, const QAngle &angMuzzle );

	EHANDLE			m_hPlayer;
	EHANDLE			m_hTargetEnt;
	Vector			m_HoldPos;
	bool			m_bIsOn;
	int				m_iPhysBone;

	CMaterialReference	m_hGlow1;	// sprites/physg_glow1 - the end dot
	CMaterialReference	m_hGlow2;	// sprites/physg_glow2 - the claw sprites
	IMaterial			*m_pBeamMaterial;	// sprites/physbeam
	IMaterial			*m_pBeamMaterialA;	// sprites/physbeama - bone holds
};

IMPLEMENT_CLIENTCLASS_DT( C_PhysBeam, DT_PhysBeam, CPhysBeam )
	RecvPropEHandle( RECVINFO( m_hPlayer ) ),
	RecvPropEHandle( RECVINFO( m_hTargetEnt ) ),
	RecvPropVector( RECVINFO( m_HoldPos ) ),
	RecvPropInt( RECVINFO( m_bIsOn ) ),
	RecvPropInt( RECVINFO( m_iPhysBone ) ),
END_RECV_TABLE()

C_PhysBeam::C_PhysBeam( void )
{
	m_hPlayer = NULL;
	m_hTargetEnt = NULL;
	m_HoldPos.Init();
	m_bIsOn = false;
	m_iPhysBone = 0;

	m_hGlow1.Init( "sprites/physg_glow1", TEXTURE_GROUP_CLIENT_EFFECTS );
	m_hGlow2.Init( "sprites/physg_glow2", TEXTURE_GROUP_CLIENT_EFFECTS );
	m_pBeamMaterial = materials->FindMaterial( "sprites/physbeam", TEXTURE_GROUP_CLIENT_EFFECTS );
	m_pBeamMaterialA = materials->FindMaterial( "sprites/physbeama", TEXTURE_GROUP_CLIENT_EFFECTS );
}

static void HL2SB_DrawPhysgunRibbon( const Vector &start, const Vector &control, const Vector &end, float width, const Vector &color, float scroll )
{
	// 17-point quadratic Bezier with black endpoints; the texture scroll is
	// scaled by the span length (texcoord = fmod(scroll,1) - len * t * 0.02),
	// which the engine's unit-speed DrawBeamQuadratic cannot express.
	const int subdivisions = 16;
	const float flSpan = start.DistTo( end );

	CMatRenderContextPtr pRenderContext( materials );
	CBeamSegDraw beamDraw;
	beamDraw.Start( pRenderContext, subdivisions + 1, NULL );

	BeamSeg_t seg;
	seg.m_flAlpha = 1.0f;
	seg.m_flWidth = width;

	float u = fmod( scroll, 1.0f );
	float dt = 1.0f / (float)subdivisions;
	float t = 0.0f;
	for ( int i = 0; i <= subdivisions; i++, t += dt )
	{
		float omt = ( 1.0f - t );
		seg.m_vPos = omt * omt * start + 2.0f * t * omt * control + t * t * end;
		seg.m_flTexCoord = u - flSpan * t * 0.02f;
		seg.m_vColor = ( i == 0 || i == subdivisions ) ? vec3_origin : color;
		beamDraw.NextSeg( &seg );
	}

	beamDraw.End();
}

static void HL2SB_DrawPhysgunSprites( IMaterial *pMaterial, const Vector &pos, const Vector &fwd, int nCount, float flDrift, byte r, byte g, byte b, float flSizeMin, float flSizeMax, int nAlphaMin, int nAlphaMax )
{
	CMatRenderContextPtr pRenderContext( materials );
	Vector vecPos = pos;
	for ( int i = 0; i < nCount; i++ )
	{
		float flSize = random->RandomFloat( flSizeMin, flSizeMax );
		color32 clr;
		clr.r = r; clr.g = g; clr.b = b;
		clr.a = (byte)random->RandomInt( nAlphaMin, nAlphaMax );
		pRenderContext->Bind( pMaterial );
		DrawSprite( vecPos, flSize, flSize, clr );
		vecPos += fwd * flDrift;
	}
}

static bool PhysgunAnchorVisible( C_BaseEntity *pEntity )
{
	return pEntity && !pEntity->IsDormant() && pEntity->ShouldDraw() &&
		pEntity->GetRenderMode() != kRenderNone &&
		( pEntity->GetRenderMode() == kRenderNormal || pEntity->GetRenderColor().a != 0 );
}

int C_PhysBeam::DrawModel( int flags )
{
	if ( !( flags & STUDIO_TRANSPARENCY ) || ( flags & STUDIO_SHADOWDEPTHTEXTURE ) ||
		CurrentViewID() == VIEW_3DSKY )
		return 0;

	C_BasePlayer *pOwner = ToBasePlayer( m_hPlayer );
	if ( !pOwner || pOwner->IsDormant() )
		return 0;

	C_BaseCombatWeapon *pWeapon = pOwner->GetActiveWeapon();
	if ( !HL2SB_IsActivePhysgunBeam( pWeapon, this ) || pWeapon->GetOwner() != pOwner )
		return 0;

	const bool firstPerson = pWeapon->ShouldDrawUsingViewModel();
	C_BaseAnimating *pAnchor = pWeapon;
	if ( firstPerson )
	{
		C_BaseViewModel *pViewModel = pOwner->GetViewModel( 0 );
		if ( !pOwner->m_Local.m_bDrawViewmodel || !pViewModel || pViewModel->GetOwningWeapon() != pWeapon )
			return 0;
		pAnchor = pViewModel;
	}
	else if ( !PhysgunAnchorVisible( pOwner ) )
		return 0;

	if ( !PhysgunAnchorVisible( pAnchor ) )
		return 0;

	// GM:DrawPhysgunBeam( ply, weapon, bOn, target, boneid, pos ) - a literal
	// false suppresses the entire visual.
	bool bSuppressed = false;
	if ( L != NULL )
	{
		BEGIN_LUA_CALL_HOOK( "DrawPhysgunBeam" );
			lua_pushplayer( L, pOwner );
			lua_pushentity( L, pWeapon );
			lua_pushboolean( L, m_bIsOn );
			lua_pushentity( L, m_hTargetEnt.Get() );
			lua_pushinteger( L, m_iPhysBone );
			lua_pushvector( L, m_HoldPos );
		END_LUA_CALL_HOOK( 6, 1 );

		if ( lua_gettop( L ) > 0 )
		{
			bSuppressed = ( lua_isboolean( L, -1 ) && lua_toboolean( L, -1 ) == 0 );
			lua_pop( L, 1 );
		}
	}

	if ( bSuppressed )
		return 0;

	if ( m_bIsOn && !physgun_drawbeams.GetBool() )
		return 0;

	// The viewmodel may still be changing after a vehicle exit. Never place
	// muzzle sprites at the eye position when the attachment is unavailable.
	Vector vecMuzzle;
	QAngle angMuzzle;
	if ( !pAnchor->GetAttachment( 1, vecMuzzle, angMuzzle ) || !vecMuzzle.IsValid() || !angMuzzle.IsValid() )
		return 0;
	if ( firstPerson && DotProduct( vecMuzzle - CurrentViewOrigin(), CurrentViewForward() ) <= VIEW_NEARZ )
		return 0;

	// This runs in the translucent world pass. Only the local viewmodel
	// uses the compressed range, including the idle muzzle sprites.
	CMatRenderContextPtr context( materials );
	if ( firstPerson )
		context->DepthRange( 0.0f, 0.01f );
	DrawEffects( pOwner, vecMuzzle, angMuzzle );
	if ( firstPerson )
		context->DepthRange( 0.0f, 1.0f );
	return 1;
}

void C_PhysBeam::DrawEffects( C_BasePlayer *pOwner, const Vector &vecMuzzle, const QAngle &angMuzzle )
{
	// Every sprite and the ribbon carry the HOLDER's weapon colour.  The sprite
	// path is a byte pipeline (as the reference engine's sprites are), so HDR
	// components above 1 clamp here - only the material proxies keep the float.
	Vector vW = HL2SB_GetWeaponColor( pOwner->GetUserID() );
	byte r = (byte)clamp( vW.x * 255.0f, 0.0f, 255.0f );
	byte g = (byte)clamp( vW.y * 255.0f, 0.0f, 255.0f );
	byte b = (byte)clamp( vW.z * 255.0f, 0.0f, 255.0f );

	// IDLE (scan beam off): 3 pulsing claw sprites at the muzzle only.
	// HL2SB (2026-10-03, reference alignment): the reference's idle call site
	// hands the sprite pass the VIEWMODEL MUZZLE attachment angles (it reads
	// GetAttachment(1) pos AND ang), so the drift rides the barrel and sways
	// with the view model - the player's eye aim is only the holding-path
	// direction. The reference sprite helper and DrawSprite both take the
	// full quad width and height.
	if ( !m_bIsOn )
	{
		CMatRenderContextPtr pRenderContext( materials );
		Vector vecPos = vecMuzzle;
		Vector vecDrift;
		AngleVectors( angMuzzle, &vecDrift );
		for ( int i = 0; i < 3; i++ )
		{
			float flSize = sinf( gpGlobals->curtime * 5.0f + (float)i * 15.0f ) * 8.0f + 48.0f;
			color32 clr;
			clr.r = r; clr.g = g; clr.b = b;
			clr.a = (byte)random->RandomInt( 120, 255 );
			pRenderContext->Bind( m_hGlow2 );
			DrawSprite( vecPos, flSize, flSize, clr );
			vecPos += vecDrift * 5.0f;
		}
		return;
	}

	// The ribbon direction is the PLAYER'S AIM - the eye angles (body angles
	// in a vehicle).  Not the muzzle attachment's angles, which sway with
	// the view-model animation.
	Vector vecAimDir;
	if ( pOwner->GetVehicle() != NULL )
		AngleVectors( pOwner->GetAbsAngles(), &vecAimDir );
	else
		AngleVectors( pOwner->EyeAngles(), &vecAimDir );

	const bool bBoneTarget = ( m_hTargetEnt != NULL );

	// The beam end: m_HoldPos transformed back by the target, or the scan
	// trace endpos when nothing is held.
	// For multi-bone ragdolls, bone-matrix transform is used.
	// For standard props, EntityToWorldSpace mirrors server's WorldToLocal exactly.
	C_BaseEntity *pTarget = m_hTargetEnt;
	Vector vecEnd;
	if ( pTarget != NULL )
	{
		if ( pTarget->GetMoveType() == MOVETYPE_VPHYSICS )
		{
			matrix3x4_t bodyToWorld;
			if ( HL2SB_PhysgunGetPhysicsBoneMatrix( pTarget, m_iPhysBone, bodyToWorld ) )
				VectorTransform( m_HoldPos, bodyToWorld, vecEnd );
			else
				pTarget->EntityToWorldSpace( m_HoldPos, &vecEnd );
		}
		else
		{
			pTarget->EntityToWorldSpace( m_HoldPos, &vecEnd );
		}
	}
	else
	{
		trace_t tr;
		Vector start = pOwner->Weapon_ShootPosition();
		UTIL_TraceLine( start, start + vecAimDir * ( physgun_maxrange.GetFloat() * 0.5f ),
			MASK_SHOT_HULL, pOwner, COLLISION_GROUP_NONE, &tr );
		vecEnd = tr.endpos;
	}

	// ACTIVE: claw sprites (2, or 7 with a target) marching along the aim
	// direction at 2 units each.
	int nClaw = bBoneTarget ? 7 : 2;
	{
		CMatRenderContextPtr pSpriteContext( materials );
		Vector vecPos = vecMuzzle;
		for ( int i = 0; i < nClaw; i++ )
		{
			float flSize = random->RandomFloat( 16.0f, 64.0f );
			color32 clr;
			clr.r = r; clr.g = g; clr.b = b;
			clr.a = (byte)random->RandomInt( 100, 255 );
			pSpriteContext->Bind( m_hGlow2 );
			DrawSprite( vecPos, flSize, flSize, clr );
			vecPos += vecAimDir * 2.0f;
		}
	}

	// The control point follows the aim ray while the end follows the held body.
	Vector vecControl = pTarget != NULL
		? pOwner->Weapon_ShootPosition() + vecAimDir * vecMuzzle.DistTo( vecEnd ) * 0.6f
		: vecEnd;

	CMatRenderContextPtr pRenderContext( materials );
	pRenderContext->Bind( bBoneTarget ? m_pBeamMaterialA : m_pBeamMaterial );
	Vector vecRibbonColor( r / 255.0f, g / 255.0f, b / 255.0f );

	float flScroll = gpGlobals->curtime * ( bBoneTarget ? 10.0f : -2.0f );
	HL2SB_DrawPhysgunRibbon( vecMuzzle, vecControl, vecEnd, 2.0f, vecRibbonColor, flScroll );
	HL2SB_DrawPhysgunRibbon( vecEnd, vecControl, vecMuzzle, random->RandomFloat( 2.0f, 5.0f ), vecRibbonColor, flScroll * 1.1f );
	HL2SB_DrawPhysgunRibbon( vecEnd, vecControl, vecMuzzle, random->RandomFloat( 2.0f, 6.0f ), vecRibbonColor, flScroll * -0.9f );

	// End dot at the hold point - the "aim dot"; idle shows NOTHING there.
	int nEnd = bBoneTarget ? 7 : 2;
	HL2SB_DrawPhysgunSprites( m_hGlow1, vecEnd, vecAimDir, nEnd, 0.0f, r, g, b, 1.0f, 16.0f, 100, 255 );
}
