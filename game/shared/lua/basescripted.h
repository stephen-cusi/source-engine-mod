//========= Copyright © 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//
//=============================================================================//

#ifndef BASESCRIPTED_H
#define BASESCRIPTED_H

#include "predictable_entity.h"
#include "baseentity_shared.h"

#if defined( CLIENT_DLL )
#include "c_baseanimatingoverlay.h"
#define CBaseScripted C_BaseScripted
#else
#include "BaseAnimatingOverlay.h"

#endif 

#ifndef CLIENT_DLL
#include "physics_bone_follower.h"
// HL2SB GMod compat: ENT:PhysicsCollide( data, physObj ).  Server only, because
// gamevcollisionevent_t and CBaseEntity::VPhysicsCollision exist only there.
struct gamevcollisionevent_t;
class  CDmgAccumulator;	// HL2SB 2026-09-29: TraceAttack override parameter type
#endif

class CBaseScripted : public CBaseAnimatingOverlay
{
public:
	DECLARE_CLASS( CBaseScripted, CBaseAnimatingOverlay );
	DECLARE_PREDICTABLE();
	DECLARE_NETWORKCLASS();
#ifndef CLIENT_DLL
	DECLARE_DATADESC();
#endif

	CBaseScripted();
	~CBaseScripted();

	bool	IsScripted( void ) const { return true; }
	bool OPGM_HasScriptName() const
	{
#ifdef CLIENT_DLL
		return m_iScriptedClassname.Get()[0] != '\0';
#else
		return !m_bLuaScriptBound || m_iScriptedClassname.Get()[0];
#endif
	}
	
	// CBaseEntity overrides.
	bool KeyValue( const char *szKeyName, const char *szValue ) OVERRIDE;
public:
	void	Think();	

	void	Spawn( void );
	void	Precache( void );
	void	LoadScriptedEntity( void );
	// HL2SB: bCallInitialize=false binds the Lua class WITHOUT dispatching
	// ENT:Initialize -- that is the ents.Create path (GMod runs Initialize at
	// Spawn, after the script has set a model).  The Spawn path keeps the
	// default true.
	void	InitScriptedEntity( bool bCallInitialize = true, bool bRestoring = false );

	void	StartTouch( CBaseEntity *pOther );
	void	Touch( CBaseEntity *pOther ); 
	void	EndTouch( CBaseEntity *pOther );

	// GMod ENT contract: OnRemove is called before the entity is deleted.
	virtual void	UpdateOnRemove( void );
	virtual bool TestCollision( const Ray_t &ray, unsigned int mask, trace_t &trace );

#ifdef CLIENT_DLL
	// model specific
	virtual int DrawModel( int flags );

	// HL2SB: the stock C_BaseEntity::ShouldDraw rejects any entity with no
	// model ((model != 0) term).  GMod's widget classes (widget_base and its
	// children) spawn with NO model on purpose and render entirely through
	// ENT:Draw -> widgets.RenderMe -> OverlayRender (render.DrawBeam /
	// DrawQuadEasy), so a modelless scripted entity whose script draws itself
	// must still pass the renderable filter or its ENT:Draw never runs.
	virtual bool ShouldDraw( void );

	// HL2SB GMod compat: answers the script's ENT.RenderGroup, which is what picks
	// between ENTITY:Draw and ENTITY:DrawTranslucent (and sorts the entity
	// translucently).  A sprite entity that only defines DrawTranslucent -- the
	// npc_verity nextbot draws itself with render.DrawQuadEasy -- is invisible
	// without it: it fell through to the inherited ENT:Draw(), which asks for a
	// model it does not have.
	virtual RenderGroup_t GetRenderGroup( void );

	bool m_bLuaRenderGroupRead;		// ENT.RenderGroup has been read (it is a constant)
	int  m_nLuaRenderGroup;			// ... and its value, -1 when the script has none
#endif

	virtual void VPhysicsUpdate( IPhysicsObject *pPhysics );

#ifndef CLIENT_DLL
	int Save( ISave &save ) OVERRIDE;
	void BindAfterRestore();
	void OnRestore() OVERRIDE;
	void HandleAnimEvent( animevent_t *pEvent ) OVERRIDE;

	// HL2SB GMod compat: ENT:PhysicsCollide( data, physObj ) -- the callback
	// weapon_nyangun's bomb entity explodes from.
	virtual void	VPhysicsCollision( int index, gamevcollisionevent_t *pEvent );

	// Entity I/O and transmit policy are server-only. KeyValue runs on both sides.
	virtual bool	AcceptInput( const char *szInputName, CBaseEntity *pActivator, CBaseEntity *pCaller, variant_t Value, int outputID );
	virtual int		UpdateTransmitState( void );

	// HL2SB GMod compat (2026-09-21): ENT:Use( activator, caller ) -- GMod
	// routes +use to every scripted entity; see basescripted.cpp UseHandler.
	virtual int		ObjectCaps( void );
	void	UseHandler( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE useType, float value );

	// HL2SB GMod compat (2026-09-29): ENT:OnTakeDamage( damageInfo ) -- GMod's
	// scripted entities get every damage event through the same CBaseEntity
	// funnel (bullets, radius blasts, util.BlastDamage); the class never
	// overrode it, so minecraft's ENT:OnTakeDamage (TNT ignition) and cod_c4's
	// (shot-to-detonate) never ran and those entities were invulnerable
	// statues.  When the script defines OnTakeDamage the SCRIPT consumes the
	// event (GMod: the base health pipeline is not entered); otherwise the
	// inherited CBaseEntity handler applies, as before.
	virtual int		OnTakeDamage( const CTakeDamageInfo &info );

	// HL2SB GMod compat (2026-09-29): scripted entities default m_takedamage to
	// DAMAGE_NO (nothing sets it), so the base CBaseEntity::TraceAttack `if
	// (m_takedamage)` gate drops BULLET damage on the floor before OnTakeDamage
	// ever dispatches.  The dirt block is provably solid server-side (contents=
	// CONTENTS_SOLID, vcollide solidCount=1, right AABB) yet OnTakeDamage fired
	// zero times per shotgun volley -- the bullets were simply refused entry.
	// A GMod script that defines ENT:OnTakeDamage has opted the entity into the
	// damage system, so open that gate for exactly those entities.  Entities
	// without the handler keep DAMAGE_NO and stay non-targetable (parity).
	virtual void	TraceAttack( const CTakeDamageInfo &info, const Vector &vecDir, trace_t *ptr, CDmgAccumulator *pAccumulator = NULL );

	// Shared "script table defines ENT:OnTakeDamage" test for the two overrides.
	bool			HasLuaOnTakeDamage();
#endif

#ifdef CLIENT_DLL
// IClientThinkable.
public:
	// Called whenever you registered for a think message (with SetNextClientThink).
	virtual void	ClientThink();

	virtual void	OnDataChanged( DataUpdateType_t updateType );
	virtual const char *GetScriptedClassname( void );
	void SetClientsideAnimName( const char *pszName );
#endif

private:
	CBaseScripted( const CBaseScripted & ); // not defined, not accessible

	CNetworkString( m_iScriptedClassname, 255 );
	bool m_bLuaScriptBound : 1;
#ifdef CLIENT_DLL
	bool m_bClientsideAnim : 1;
#else
	bool m_bScriptedAnim : 1;
	CBoneFollowerManager m_BoneFollowerManager;
#endif
};

#ifndef CLIENT_DLL
void OPGM_EnsureScriptedModel( CBaseAnimating *entity );
int OPGM_UpdateScriptedTransmitState( CBaseEntity *entity, int fallback );
#endif

// Bind the instance before returning from either Lua creation entry point.
bool OPGM_BindCreatedScript( CBaseEntity *pEntity );
bool OPGM_WeaponHasScriptName( CBaseCombatWeapon *pWeapon );
bool OPGM_ActorHasScriptName( CBaseEntity *pEntity );

// Invoke the script first. A false result means the native receiver no longer exists.
bool OPGM_NotifyScriptKeyValue( CBaseEntity *pEntity, const char *pszKey, const char *pszValue );

// The native script name is a 64-byte string on both realms. Updating it
// never replaces an existing instance or changes the arguments of KeyValue.
template <class ScriptName>
inline bool OPGM_ApplyScriptName( ScriptName &name, const char *pszKey, const char *pszValue )
{
	if ( !pszKey || Q_stricmp( pszKey, "ScriptName" ) )
		return false;

	char value[64];
	Q_strncpy( value, pszValue ? pszValue : "", sizeof( value ) );
	Q_strlower( value );
	if ( Q_strcmp( name.Get(), value ) )
		Q_strncpy( name.GetForModify(), value, sizeof( value ) );
	return true;
}

template <class ScriptName>
inline bool OPGM_ScriptKeyValue( CBaseEntity *pEntity, ScriptName &name, const char *pszKey, const char *pszValue )
{
	OPGM_ApplyScriptName( name, pszKey, pszValue );
	return OPGM_NotifyScriptKeyValue( pEntity, pszKey, pszValue );
}

void RegisterScriptedEntity( const char *szClassname );
bool LuaNPCBindTable( CBaseEntity *pEntity, const char *pszClassName );
bool OPGM_PrepareScriptTable( CBaseEntity *pEntity, const char *pszClassName );
void OPGM_MergeScriptDefaults( CBaseEntity *pEntity, const char *pszClassName );
void ResetEntityFactoryDatabase( void );

#endif


