//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
//=============================================================================//
#include "cbase.h"
#include "decals.h"
#include "igamesystem.h"
#include "utlsymbol.h"
#include "utldict.h"
#include "KeyValues.h"
#include "filesystem.h"

#ifdef CLIENT_DLL
#include "iefx.h"
#include "materialsystem/MaterialSystemUtil.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialvar.h"
#include "texture_group_names.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#define DECAL_LIST_FILE "scripts/decals_subrect.txt"
//#define DECAL_LIST_FILE "scripts/decals.txt"
#define TRANSLATION_DATA_SECTION "TranslationData"

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
class CDecalEmitterSystem : public IDecalEmitterSystem, public CAutoGameSystem
{
public:
	CDecalEmitterSystem( char const *name ) : CAutoGameSystem( name ), m_bLevelInitialized( false )
	{
	}

	virtual bool		Init();
	virtual void		Shutdown();
	virtual void		LevelInitPreEntity();
	virtual void		LevelShutdownPostEntity();

	// Public interface
	virtual int			GetDecalIndexForName( char const *decalname );
	virtual const char *GetDecalNameForIndex( int nIndex );
	virtual char const *TranslateDecalForGameMaterial( char const *decalName, unsigned char gamematerial );
	const char *GetMaterialForName( const char *decalName );
	void AddCustomDecal( const char *name, const char *const *materials, int count );

private:
	char const		*ImpactDecalForGameMaterial( int gamematerial );
	void			LoadDecalsFromScript( char const *filename );
	void			Clear();

	struct DecalListEntry
	{
		DecalListEntry()
		{
			name			= UTL_INVAL_SYMBOL;
			precache_index	= -1;
			weight			= 1.0f;
		}

		CUtlSymbol	name;
		int			precache_index;
		float		weight;
#ifdef CLIENT_DLL
		CMaterialReference modelMaterial;
#endif
	};

	void PrecacheEntry( DecalListEntry &entry );
	int SelectDecalSlot( const char *decalName );

	struct DecalEntry
	{
		DecalEntry() = default;

		DecalEntry( const DecalEntry& src )
		{
			int c = src.indices.Count();
			for ( int i = 0; i < c; i++ )
			{
				indices.AddToTail( src.indices[ i ] );
			}
		}

		DecalEntry& operator = ( const DecalEntry& src )
		{
			if ( this == &src )
				return *this;

			int c = src.indices.Count();
			for ( int i = 0; i < c; i++ )
			{
				indices.AddToTail( src.indices[ i ] );
			}

			return *this;
		}

		CUtlVector< int >	indices;
	};

	CUtlVector< DecalListEntry >	m_AllDecals;
	CUtlDict< DecalEntry, int >		m_Decals;
	CUtlSymbolTable					m_DecalFileNames;
	CUtlDict< int, int >			m_GameMaterialTranslation;
	bool							m_bLevelInitialized;
};

static CDecalEmitterSystem g_DecalSystem( "CDecalEmitterSystem" );
IDecalEmitterSystem *decalsystem = &g_DecalSystem;

void HL2SB_AddCustomDecal( const char *name, const char *const *materials, int count )
{
	g_DecalSystem.AddCustomDecal( name, materials, count );
}

void CDecalEmitterSystem::PrecacheEntry( DecalListEntry &entry )
{
	const char *path = m_DecalFileNames.String( entry.name );
	if ( !path || !path[0] )
		return;

	// Lua autorun can register decals before the level's string table is ready.
	// Resolve those IDs in script order during LevelInitPreEntity instead.
	if ( m_bLevelInitialized )
	{
#ifdef CLIENT_DLL
		entry.precache_index = effects->Draw_DecalIndexFromName( const_cast<char *>( path ) );
#else
		entry.precache_index = engine->PrecacheDecal( path );
#endif
	}

#ifdef CLIENT_DLL
	// The engine owns the registered decal, but StudioRender substitutes a
	// borrowed $modelmaterial when projecting it onto a model. Keep that
	// separate material alive on the main thread for the life of the entry.
	IMaterial *model = NULL;
	IMaterial *decal = materials->FindMaterial( path, TEXTURE_GROUP_DECAL, false );
	if ( !IsErrorMaterial( decal ) )
	{
		bool found = false;
		IMaterialVar *var = decal->FindVar( "$modelmaterial", &found, false );
		const char *modelPath = found && var ? var->GetStringValue() : NULL;
		if ( modelPath && modelPath[0] )
			model = materials->FindMaterial( modelPath, TEXTURE_GROUP_DECAL, false );
	}
	entry.modelMaterial.Init( IsErrorMaterial( model ) ? NULL : model );
#endif
}

void CDecalEmitterSystem::AddCustomDecal( const char *name, const char *const *materials, int count )
{
	if ( !name || !name[0] || !materials || count <= 0 )
		return;

	if ( m_Decals.Find( name ) != m_Decals.InvalidIndex() )
		return;

	for ( int i = 0; i < count; ++i )
	{
		if ( !materials[i] || !materials[i][0] )
			return;
	}

	int index = m_Decals.Insert( name );
	DecalEntry &entry = m_Decals[index];
	for ( int i = 0; i < count; ++i )
	{
		int slot = m_AllDecals.AddToTail();
		DecalListEntry &item = m_AllDecals[slot];
		item.name = m_DecalFileNames.AddString( materials[i] );
		PrecacheEntry( item );
		entry.indices.AddToTail( slot );
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : *decalname - 
// Output : int
//-----------------------------------------------------------------------------
int CDecalEmitterSystem::SelectDecalSlot( const char *decalname )
{
	if ( !decalname  || !decalname[ 0 ] )
		return -1;

	int idx = m_Decals.Find( decalname );
	if ( idx == m_Decals.InvalidIndex() )
		return -1;

	DecalEntry *e = &m_Decals[ idx ];
	Assert( e );
	int count = e->indices.Count();
	if ( count <= 0 )
		return -1;

	float totalweight = 0.0f;
	int slot = 0;

	for ( int i = 0; i < count; i++ )
	{
		int idx = e->indices[ i ];
		DecalListEntry *item = &m_AllDecals[ idx ];
		Assert( item );
		
		if ( !totalweight )
		{
			slot = idx;
		}

		// Always assume very first slot will match
		totalweight += item->weight;
		if ( !totalweight || random->RandomFloat(0,totalweight) < item->weight )
		{
			slot = idx;
		}
	}

	return slot;
}

int CDecalEmitterSystem::GetDecalIndexForName( const char *decalName )
{
	const int slot = SelectDecalSlot( decalName );
	return slot < 0 ? -1 : m_AllDecals[slot].precache_index;
}

const char *CDecalEmitterSystem::GetMaterialForName( const char *decalName )
{
	// util.DecalMaterial can run in autorun before there are any network IDs.
	const int slot = SelectDecalSlot( decalName );
	return slot < 0 ? NULL : m_DecalFileNames.String( m_AllDecals[slot].name );
}

const char *GetDecalMaterialForName( const char *decalName )
{
	return g_DecalSystem.GetMaterialForName( decalName );
}

const char *CDecalEmitterSystem::GetDecalNameForIndex( int nIndex )
{
	for ( int nDecal = 0; nDecal < m_AllDecals.Count(); ++nDecal )
	{
		if ( m_AllDecals[ nDecal ].precache_index == nIndex )
		{
			return m_DecalFileNames.String( m_AllDecals[ nDecal ].name );
		}
	}

	return "";
}

//-----------------------------------------------------------------------------
// Purpose: 
// Output : Returns true on success, false on failure.
//-----------------------------------------------------------------------------
bool CDecalEmitterSystem::Init()
{
	LoadDecalsFromScript( DECAL_LIST_FILE );
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CDecalEmitterSystem::LevelInitPreEntity()
{
	m_bLevelInitialized = true;
	// Precache all entries
	int c = m_AllDecals.Count();
	for ( int i = 0 ; i < c; i++ )
	{
		PrecacheEntry( m_AllDecals[i] );
	}
}

void CDecalEmitterSystem::LevelShutdownPostEntity()
{
	// Drop map-specific Lua registrations and their model material refs.
	// Restore the same script order on both sides before the next Lua init.
	Clear();
	LoadDecalsFromScript( DECAL_LIST_FILE );
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : *filename - 
//-----------------------------------------------------------------------------
void CDecalEmitterSystem::LoadDecalsFromScript( char const *filename )
{
	KeyValues *kv = new KeyValues( filename );
	Assert( kv );
	if ( kv )
	{
		KeyValues *translation = NULL;
#ifndef _XBOX
		if ( kv->LoadFromFile( filesystem, filename ) )
#else
		if ( kv->LoadFromFile( filesystem, filename, "GAME" ) )
#endif
		{
			KeyValues *p = kv;
			while ( p )
			{
				if ( p->GetFirstSubKey() )
				{
					char const *keyname = p->GetName();

					if ( !Q_stricmp( keyname, TRANSLATION_DATA_SECTION ) )
					{
						translation = p;
					}
					else
					{
						DecalEntry entry;

						for ( KeyValues *sub = p->GetFirstSubKey(); sub != NULL; sub = sub->GetNextKey() )
						{
							MEM_ALLOC_CREDIT();

							int idx = m_AllDecals.AddToTail();
							DecalListEntry &decal = m_AllDecals[idx];
							decal.name = m_DecalFileNames.AddString( sub->GetName() );
							decal.weight = sub->GetFloat();

							// Add index only to local list
							entry.indices.AddToTail( idx );
						}

						// Add entry to main dictionary
						m_Decals.Insert( keyname, entry );
					}
				}
				p = p->GetNextKey();
			}
		}
		else
		{
			Msg( "CDecalEmitterSystem::LoadDecalsFromScript:  Unable to load '%s'\n", filename );
		}

		if ( !translation )
		{
			Msg( "CDecalEmitterSystem::LoadDecalsFromScript:  Script '%s' missing section '%s'\n",
				filename,
				TRANSLATION_DATA_SECTION );
		}
		else
		{
			// Now parse game material to entry translation table
			for ( KeyValues *sub = translation->GetFirstSubKey(); sub != NULL; sub = sub->GetNextKey() )
			{
				// Don't add NULL string to list
				if ( !Q_stricmp( sub->GetString(), "" ) )
					continue;

				int idx = m_Decals.Find( sub->GetString() );
				if ( idx != m_Decals.InvalidIndex() )
				{
					m_GameMaterialTranslation.Insert( sub->GetName(), idx );
				}
				else
				{
					Msg( "CDecalEmitterSystem::LoadDecalsFromScript:  Translation for game material type '%s' references unknown decal '%s'\n",
						sub->GetName(), sub->GetString() );
				}
			}
		}

		kv->deleteThis();
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : gamematerial - 
// Output : char const
//-----------------------------------------------------------------------------
char const *CDecalEmitterSystem::ImpactDecalForGameMaterial( int gamematerial )
{
	char gm[ 2 ];
	gm[0] = (char)gamematerial;
	gm[1] = 0;

	int idx = m_GameMaterialTranslation.Find( gm );
	if ( idx == m_GameMaterialTranslation.InvalidIndex() )
		return NULL;

	return m_Decals.GetElementName( m_GameMaterialTranslation.Element(idx) );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CDecalEmitterSystem::Shutdown()
{
	Clear();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CDecalEmitterSystem::Clear()
{
	m_bLevelInitialized = false;
	m_DecalFileNames.RemoveAll();
	m_Decals.Purge();
	m_AllDecals.Purge();
	m_GameMaterialTranslation.Purge();
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : *decalName - 
//			gamematerial - 
// Output : char const
//-----------------------------------------------------------------------------
char const *CDecalEmitterSystem::TranslateDecalForGameMaterial( char const *decalName, unsigned char gamematerial )
{
	if ( gamematerial == CHAR_TEX_CONCRETE )
		return decalName;

	if ( !Q_stricmp( decalName, "Impact.Concrete" ) )
	{
		if ( gamematerial == '-' )
			return "";

		char const *d = ImpactDecalForGameMaterial( gamematerial );
		if ( d )
		{
			return d;
		}
	}

	return decalName;
}


