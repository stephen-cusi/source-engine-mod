#include "cbase.h"
#include "lua_saverestore.h"
#include "isaverestore.h"
#include "saverestoretypes.h"
#include "luamanager.h"
#include "lbaseentity_shared.h"
#ifndef CLIENT_DLL
#include "basescripted.h"
#endif
#include "mathlib/lvector.h"

#include "tier0/memdbgon.h"

bool HL2SB_IsEntityUserdata( lua_State *state, int index );

namespace
{
	const int MAX_LUA_SAVE_BLOCK_DEPTH = 64;
	// Lua tables can exceed the 16-bit Source record size. Prefix only those
	// records with the high length bits and a symbol outside the token table.
	const unsigned short LUA_EXTENDED_BLOCK = 0xffff;
#ifndef CLIENT_DLL
	const unsigned OPGM_LUA_INLINE_ENTITY_TABLE_TAG = 0x4953544c;
#endif

	struct LuaSave
	{
		ISave *stream;
		int depth;
		int blockStart[MAX_LUA_SAVE_BLOCK_DEPTH];
	};

#ifdef CLIENT_DLL
	class CEntityTableLinks;
#else
	// ReadTable publishes its ID after reading its children. A child pointing
	// back to the entity's own table therefore loses that value. Remember the
	// path during the normal read and link it to the live table after LoadEntity
	// has merged the data. Do not change the stream or intercept Lua errors.
	class CEntityTableLinks
	{
		struct Key
		{
			const char *text;
			float number;
			bool valid;
		};

		struct Frame
		{
			Key key;
			bool readingKey;
			bool active;
		};

		Frame m_Path[MAX_LUA_SAVE_BLOCK_DEPTH / 2];
		CUtlVector<Key> m_Keys;
		CUtlVector<int> m_Ends;
		double m_Root;
		enum ReadKind { READ_NONE, ROOT_ID, REF_ID, STRING_KEY, NUMBER_KEY };
		ReadKind m_Read;

	public:
		CEntityTableLinks() : m_Path(), m_Root( 0 ), m_Read( READ_NONE ) {}

		void StartBlock( int depth, const char *name )
		{
			m_Read = READ_NONE;
			if ( depth == 1 )
			{
				m_Root = !Q_strcmp( name, "EntityTable" ) ? -1 : 0;
				return;
			}
			if ( depth == 2 )
			{
				if ( m_Root == -1 && !Q_strcmp( name, "Table" ) )
					m_Read = ROOT_ID;
				else
					m_Root = 0;
				m_Path[0].active = m_Read == ROOT_ID;
				m_Path[0].readingKey = false;
				return;
			}
			if ( m_Root <= 0 )
				return;

			// EntityTable / Table / key or value / Table or TableRef / ...
			const int index = ( depth - 3 ) / 2;
			Frame &frame = m_Path[index];
			if ( depth & 1 )
			{
				frame.readingKey = !frame.readingKey;
				if ( !frame.active || !frame.readingKey )
					return;

				frame.key = Key();
				if ( !Q_strcmp( name, "string" ) )
					m_Read = STRING_KEY;
				else if ( !Q_strcmp( name, "number" ) )
					m_Read = NUMBER_KEY;
				return;
			}

			Frame &child = m_Path[index + 1];
			child.readingKey = false;
			child.active = frame.active && !frame.readingKey && frame.key.valid;
			if ( child.active && !Q_strcmp( name, "TableRef" ) )
				m_Read = REF_ID;
		}

		void ReadKey( int depth, const char *text, float number )
		{
			if ( depth < 3 || m_Read != ( text ? STRING_KEY : NUMBER_KEY ) )
				return;
			Key &key = m_Path[( depth - 3 ) / 2].key;
			key.text = text;
			key.number = number;
			key.valid = text || IsFinite( number );
			m_Read = READ_NONE;
		}

		void ReadInt( int depth, double value )
		{
			const ReadKind kind = m_Read;
			m_Read = READ_NONE;
			if ( kind == ROOT_ID )
				m_Root = value;
			if ( kind != REF_ID || value != m_Root || depth < 4 )
				return;
			const int index = ( depth - 3 ) / 2;
			for ( int i = 0; i <= index; ++i )
				m_Keys.AddToTail( m_Path[i].key );
			m_Ends.AddToTail( m_Keys.Count() );
		}

		void Resolve( int reference )
		{
			if ( !m_Ends.Count() || !L || reference <= 0 || !lua_checkstack( L, 5 ) || !lua_isrefvalid( L, reference ) )
				return;
			const int top = lua_gettop( L );
			lua_getref( L, reference );
			for ( int n = 0; n < m_Ends.Count(); ++n )
			{
				lua_pushvalue( L, top + 1 );
				for ( int i = n ? m_Ends[n - 1] : 0; i < m_Ends[n] && lua_istable( L, -1 ); ++i )
				{
					const Key &key = m_Keys[i];
					if ( key.text )
						lua_pushstring( L, key.text );
					else
						lua_pushnumber( L, key.number );
					if ( i + 1 == m_Ends[n] )
					{
						lua_pushvalue( L, -1 );
						lua_rawget( L, -3 );
						if ( lua_isnil( L, -1 ) )
						{
							lua_pop( L, 1 );
							lua_pushvalue( L, top + 1 );
							lua_rawset( L, -3 );
						}
						break;
					}
					lua_rawget( L, -2 );
					lua_remove( L, -2 );
				}
				lua_settop( L, top + 1 );
			}
			lua_settop( L, top );
		}
	};
#endif

	struct LuaRestore
	{
		IRestore *stream;
		bool legacyIntEncoding;
#ifndef CLIENT_DLL
		CEntityTableLinks *links;
#endif
		int depth;
		int end;
		int blockEnd[MAX_LUA_SAVE_BLOCK_DEPTH];
	};

	LuaSave &CheckSave( lua_State *state )
	{
		LuaSave *context = static_cast<LuaSave *>( luaL_checkudata( state, 1, "ISave" ) );
		if ( !context->stream )
			luaL_error( state, "ISave is valid only during its save callback" );
		return *context;
	}

	LuaRestore &CheckRestore( lua_State *state, int bytes = 0 )
	{
		LuaRestore *context = static_cast<LuaRestore *>( luaL_checkudata( state, 1, "IRestore" ) );
		if ( !context->stream )
			luaL_error( state, "IRestore is valid only during its restore callback" );
		const int end = context->depth > 0 ? context->blockEnd[context->depth - 1] : context->end;
		if ( bytes > end - context->stream->GetReadPos() )
			luaL_error( state, "IRestore tried to read past the end of a save block" );
		return *context;
	}

	int SaveStartBlock( lua_State *state )
	{
		LuaSave &context = CheckSave( state );
		if ( context.depth == MAX_LUA_SAVE_BLOCK_DEPTH )
			return luaL_error( state, "ISave blocks are nested too deeply" );
		context.stream->StartBlock( luaL_checkstring( state, 2 ) );
		context.blockStart[context.depth++] = context.stream->GetWritePos();
		return 0;
	}

	int SaveEndBlock( lua_State *state )
	{
		LuaSave &context = CheckSave( state );
		if ( context.depth == 0 )
			return luaL_error( state, "ISave has no open block" );
		const int begin = context.blockStart[context.depth - 1];
		const int length = context.stream->GetWritePos() - begin;
		context.stream->EndBlock();
		--context.depth;
		if ( length > 0xffff )
		{
			CSaveRestoreData *data = static_cast<CSaveRestoreData *>( context.stream->GetGameSaveRestoreInfo() );
			const SaveRestoreRecordHeader_t prefix = { static_cast<unsigned short>( length >> 16 ), LUA_EXTENDED_BLOCK };
			if ( data->SizeSymbolTable() > LUA_EXTENDED_BLOCK || data->BytesAvailable() <= static_cast<int>( sizeof( prefix ) ) )
				return luaL_error( state, "ISave cannot extend Lua block" );

			// EndBlock has patched the low 16 bits. Open parents still count
			// from their original positions, so their lengths include this prefix.
			char *header = data->GetBuffer() + begin - sizeof( SaveRestoreRecordHeader_t );
			memmove( header + sizeof( prefix ), header, length + sizeof( SaveRestoreRecordHeader_t ) );
			memcpy( header, &prefix, sizeof( prefix ) );
			data->MoveCurPos( sizeof( prefix ) );
		}
		return 0;
	}

	int SaveInt( lua_State *state )
	{
		LuaSave &context = CheckSave( state );
		const float value = static_cast<float>( luaL_checknumber( state, 2 ) );
		context.stream->WriteFloat( &value );
		return 0;
	}

	int SaveFloat( lua_State *state )
	{
		const float value = static_cast<float>( luaL_checknumber( state, 2 ) );
		CheckSave( state ).stream->WriteFloat( &value );
		return 0;
	}

	int SaveBool( lua_State *state )
	{
		const bool value = lua_toboolean( state, 2 ) != 0;
		CheckSave( state ).stream->WriteBool( &value );
		return 0;
	}

	int SaveString( lua_State *state )
	{
		const char *value = luaL_checkstring( state, 2 );
		CheckSave( state ).stream->WriteString( value );
		return 0;
	}

	int SaveEntity( lua_State *state )
	{
		LuaSave &context = CheckSave( state );
		if ( !lua_isnil( state, 2 ) && !HL2SB_IsEntityUserdata( state, 2 ) )
			return luaL_typerror( state, 2, "Entity" );
		CBaseEntity *entity = lua_toentity( state, 2 );
		context.stream->WriteEntityPtr( &entity );
		return 0;
	}

	int SaveVector( lua_State *state )
	{
		CheckSave( state ).stream->WriteVector( luaL_checkvector( state, 2 ) );
		return 0;
	}

	int SaveAngle( lua_State *state )
	{
		const QAngle &angle = luaL_checkangle( state, 2 );
		CheckSave( state ).stream->WriteVector( Vector( angle.x, angle.y, angle.z ) );
		return 0;
	}

	int RestoreStartBlock( lua_State *state )
	{
		LuaRestore &context = CheckRestore( state, sizeof( SaveRestoreRecordHeader_t ) );
		if ( context.depth == MAX_LUA_SAVE_BLOCK_DEPTH )
			return luaL_error( state, "IRestore blocks are nested too deeply" );
		SaveRestoreRecordHeader_t header;
		context.stream->ReadHeader( &header );
		int length = header.size;
		CSaveRestoreData *data = static_cast<CSaveRestoreData *>( context.stream->GetGameSaveRestoreInfo() );
		if ( header.symbol == LUA_EXTENDED_BLOCK && data->SizeSymbolTable() <= LUA_EXTENDED_BLOCK )
		{
			if ( !length || length > 0x7fff )
				return luaL_error( state, "Invalid extended Lua block length" );
			CheckRestore( state, sizeof( header ) );
			context.stream->ReadHeader( &header );
			length = ( length << 16 ) | header.size;
		}
		if ( header.symbol >= data->SizeSymbolTable() )
			return luaL_error( state, "Invalid Lua block symbol" );
		CheckRestore( state, length );
		context.blockEnd[context.depth++] = context.stream->GetReadPos() + length;
		const char *name = context.stream->StringFromHeaderSymbol( header.symbol );
#ifndef CLIENT_DLL
		if ( context.links )
			context.links->StartBlock( context.depth, name );
#endif
		lua_pushstring( state, name );
		return 1;
	}

	int RestoreEndBlock( lua_State *state )
	{
		LuaRestore &context = CheckRestore( state );
		if ( context.depth == 0 )
			return luaL_error( state, "IRestore has no open block" );
		context.stream->SetReadPos( context.blockEnd[--context.depth] );
		return 0;
	}

	int RestoreInt( lua_State *state )
	{
		LuaRestore &context = CheckRestore( state, sizeof( float ) );
		double value;
		if ( context.legacyIntEncoding )
			value = context.stream->ReadInt();
		else
		{
			float stored = 0.0f;
			context.stream->ReadFloat( &stored );
			value = stored;
		}
#ifndef CLIENT_DLL
		if ( context.links )
			context.links->ReadInt( context.depth, value );
#endif
		lua_pushnumber( state, value );
		return 1;
	}

	int RestoreFloat( lua_State *state )
	{
		float value = 0;
		LuaRestore &context = CheckRestore( state, sizeof( value ) );
		context.stream->ReadFloat( &value );
#ifndef CLIENT_DLL
		if ( context.links )
			context.links->ReadKey( context.depth, NULL, value );
#endif
		lua_pushnumber( state, value );
		return 1;
	}

	int RestoreBool( lua_State *state )
	{
		char value = 0;
		CheckRestore( state, sizeof( value ) ).stream->ReadData( &value, sizeof( value ), sizeof( value ) );
		lua_pushboolean( state, value != 0 );
		return 1;
	}

	int RestoreString( lua_State *state )
	{
		LuaRestore &context = CheckRestore( state, 1 );
		const int end = context.depth > 0 ? context.blockEnd[context.depth - 1] : context.end;
		CSaveRestoreData *data = static_cast<CSaveRestoreData *>( context.stream->GetGameSaveRestoreInfo() );
		const char *begin = data->AccessCurPos();
		const char *terminator = static_cast<const char *>( memchr( begin, '\0', end - data->GetCurPos() ) );
		if ( !terminator )
			return luaL_error( state, "IRestore string has no terminator in this block" );
#ifndef CLIENT_DLL
		if ( context.links )
			context.links->ReadKey( context.depth, begin, 0.0f );
#endif
		lua_pushlstring( state, begin, terminator - begin );
		context.stream->SetReadPos( data->GetCurPos() + static_cast<int>( terminator - begin ) + 1 );
		return 1;
	}

	int RestoreEntity( lua_State *state )
	{
		CBaseEntity *entity = NULL;
		CheckRestore( state, sizeof( int ) ).stream->ReadEntityPtr( &entity );
		lua_pushentity( state, entity );
		return 1;
	}

	int RestoreVector( lua_State *state )
	{
		Vector value;
		CheckRestore( state, sizeof( value ) ).stream->ReadVector( &value, 1, sizeof( value ) );
		lua_pushvector( state, value );
		return 1;
	}

	int RestoreAngle( lua_State *state )
	{
		Vector value;
		CheckRestore( state, sizeof( value ) ).stream->ReadVector( &value, 1, sizeof( value ) );
		lua_pushangle( state, QAngle( value.x, value.y, value.z ) );
		return 1;
	}

	bool PushSaveRestoreFunction( const char *name )
	{
		if ( !L || !lua_checkstack( L, 8 ) )
			return false;
		lua_getglobal( L, "saverestore" );
		if ( lua_istable( L, -1 ) )
		{
			lua_getfield( L, -1, name );
			lua_remove( L, -2 );
			if ( lua_isfunction( L, -1 ) )
				return true;
		}
		lua_pop( L, 1 );
		return false;
	}

	void RunSaveRestoreFunction( const char *name )
	{
		if ( PushSaveRestoreFunction( name ) )
			luasrc_pcall( L, 0, 0, 0 );
	}

	bool SaveLuaData( const char *function, ISave &stream, CBaseEntity *entity = NULL )
	{
		if ( !PushSaveRestoreFunction( function ) )
			return false;

		LuaSave *context = static_cast<LuaSave *>( lua_newuserdata( L, sizeof( LuaSave ) ) );
		context->stream = &stream;
		context->depth = 0;
		luaL_getmetatable( L, "ISave" );
		lua_setmetatable( L, -2 );
		lua_insert( L, -2 );
		const int retained = lua_gettop( L ) - 1;
		if ( entity )
			lua_pushentity( L, entity );
		lua_pushvalue( L, retained );
		const bool ok = luasrc_pcall( L, entity ? 2 : 1, 0, 0 ) == 0 && context->depth == 0;
		while ( context->depth > 0 )
		{
			stream.EndBlock();
			--context->depth;
		}
		context->stream = NULL;
		lua_pop( L, 1 );
		return ok;
	}

	bool RestoreLuaData( const char *function, IRestore &stream, int end, bool legacyIntEncoding,
		CBaseEntity *entity = NULL, CEntityTableLinks *links = NULL )
	{
		if ( !PushSaveRestoreFunction( function ) )
			return false;

		LuaRestore *context = static_cast<LuaRestore *>( lua_newuserdata( L, sizeof( LuaRestore ) ) );
		context->stream = &stream;
		context->legacyIntEncoding = legacyIntEncoding;
		context->depth = 0;
		context->end = end;
#ifndef CLIENT_DLL
		context->links = links;
#endif
		luaL_getmetatable( L, "IRestore" );
		lua_setmetatable( L, -2 );
		lua_insert( L, -2 );
		const int retained = lua_gettop( L ) - 1;
		if ( entity )
			lua_pushentity( L, entity );
		lua_pushvalue( L, retained );
		const bool ok = luasrc_pcall( L, entity ? 2 : 1, 0, 0 ) == 0 && context->depth == 0;
		context->stream = NULL;
#ifndef CLIENT_DLL
		context->links = NULL;
#endif
		lua_pop( L, 1 );
		return ok;
	}

	void RegisterStream( lua_State *state, const char *name, const luaL_Reg *methods )
	{
		luaL_newmetatable( state, name );
		luaL_register( state, NULL, methods );
		lua_pushvalue( state, -1 );
		lua_setfield( state, -2, "__index" );
		lua_pushstring( state, name );
		lua_setfield( state, -2, "__type" );
		lua_pop( state, 1 );
	}

	class CLuaSaveRestoreBlockHandler : public CDefSaveRestoreBlockHandler
	{
	public:
		const char *GetBlockName() OVERRIDE { return "HL2SBLua"; }

		void PreSave( CSaveRestoreData * ) OVERRIDE { RunSaveRestoreFunction( "PreSave" ); }
		void PreRestore() OVERRIDE { RunSaveRestoreFunction( "PreRestore" ); }

		void Save( ISave *save ) OVERRIDE
		{
			int length = 0;
			const int header = save->GetWritePos();
			save->WriteInt( &length );
			const int begin = save->GetWritePos();
			const bool saved = SaveLuaData( "SaveGlobal", *save );
			if ( !saved )
				save->SetWritePos( begin );
			save->StartBlock( "EndGlobal" );
			save->EndBlock();
			const int end = save->GetWritePos();
			// Positive lengths identify older payloads with integer-encoded WriteInt.
			length = begin - end;
			save->SetWritePos( header );
			save->WriteInt( &length );
			save->SetWritePos( end );

			if ( saved )
			{
				BEGIN_LUA_CALL_HOOK( "Saved" );
				END_LUA_CALL_HOOK( 0, 0 );
			}
		}

		void Restore( IRestore *restore, bool createPlayers ) OVERRIDE
		{
#ifndef CLIENT_DLL
			// The incoming level supplies campaign globals. Its destination's old
			// map state must not replace those globals on a return visit.
			if ( gpGlobals->eLoadType == MapLoad_Transition && createPlayers )
				return;
#endif
			CSaveRestoreData *data = static_cast<CSaveRestoreData *>( restore->GetGameSaveRestoreInfo() );
			if ( data->BytesAvailable() < static_cast<int>( sizeof( int ) ) )
				return;
			const int encodedLength = restore->ReadInt();
			if ( encodedLength < -data->BytesAvailable() )
				return;
			const bool legacyIntEncoding = encodedLength >= 0;
			const int length = legacyIntEncoding ? encodedLength : -encodedLength;
			if ( length < static_cast<int>( sizeof( SaveRestoreRecordHeader_t ) ) || length > data->BytesAvailable() )
				return;
			const int end = restore->GetReadPos() + length;
			if ( !RestoreLuaData( "LoadGlobal", *restore, end, legacyIntEncoding ) )
				return;

			BEGIN_LUA_CALL_HOOK( "Restored" );
			END_LUA_CALL_HOOK( 0, 0 );
		}
	};
}

int luaopen_SaveRestore( lua_State *state )
{
	static const luaL_Reg saveMethods[] = {
		{ "StartBlock", SaveStartBlock }, { "EndBlock", SaveEndBlock }, { "WriteInt", SaveInt },
		{ "WriteFloat", SaveFloat }, { "WriteBool", SaveBool }, { "WriteString", SaveString },
		{ "WriteEntity", SaveEntity }, { "WriteVector", SaveVector }, { "WriteAngle", SaveAngle },
		{ NULL, NULL }
	};
	static const luaL_Reg restoreMethods[] = {
		{ "StartBlock", RestoreStartBlock }, { "EndBlock", RestoreEndBlock }, { "ReadInt", RestoreInt },
		{ "ReadFloat", RestoreFloat }, { "ReadBool", RestoreBool }, { "ReadString", RestoreString },
		{ "ReadEntity", RestoreEntity }, { "ReadVector", RestoreVector }, { "ReadAngle", RestoreAngle },
		{ NULL, NULL }
	};
	RegisterStream( state, "ISave", saveMethods );
	RegisterStream( state, "IRestore", restoreMethods );
	return 0;
}

ISaveRestoreBlockHandler *HL2SB_GetLuaSaveRestoreBlockHandler()
{
	static CLuaSaveRestoreBlockHandler handler;
	return &handler;
}

#ifndef CLIENT_DLL
namespace
{
	struct EntityLuaRestoreScope
	{
		CBaseEntity *entity;
		IRestore *stream;
		int end;
	};

	EntityLuaRestoreScope *s_EntityLuaRestoreScope;
}

void OPGM_SaveEntityLuaFields( CBaseEntity *entity, ISave &save )
{
	if ( !L || entity->m_nTableReference < 0 || !lua_isrefvalid( L, entity->m_nTableReference ) )
		return;

	const int record = save.GetWritePos();
	save.WriteInt( &OPGM_LUA_INLINE_ENTITY_TABLE_TAG );
	const int lengthOffset = save.GetWritePos();
	int length = 0;
	save.WriteInt( &length );
	const int begin = save.GetWritePos();
	if ( !SaveLuaData( "SaveEntity", save, entity ) )
	{
		save.SetWritePos( record );
		return;
	}
	const int end = save.GetWritePos();
	length = end - begin;
	save.SetWritePos( lengthOffset );
	save.WriteInt( &length );
	save.SetWritePos( end );
}

void OPGM_RestoreEntityWithLuaBounds( CBaseEntity *entity, IRestore &restore, int entityEnd )
{
	EntityLuaRestoreScope scope = { entity, &restore, entityEnd };
	EntityLuaRestoreScope *previous = s_EntityLuaRestoreScope;
	s_EntityLuaRestoreScope = &scope;
	entity->Restore( restore );
	s_EntityLuaRestoreScope = previous;
}

void OPGM_RestoreEntityLuaFields( CBaseEntity *entity, IRestore &restore )
{
	EntityLuaRestoreScope *scope = s_EntityLuaRestoreScope;
	if ( !scope || scope->entity != entity || scope->stream != &restore )
		return;

	// Other entities can use this class in OnRestore even without saved Lua fields.
	if ( CBaseScripted *scripted = dynamic_cast<CBaseScripted *>( entity ) )
		scripted->BindAfterRestore();

	const int record = restore.GetReadPos();
	if ( scope->end - record < static_cast<int>( sizeof( unsigned ) + sizeof( int ) ) )
		return;
	if ( static_cast<unsigned>( restore.ReadInt() ) != OPGM_LUA_INLINE_ENTITY_TABLE_TAG )
	{
		restore.SetReadPos( record );
		return;
	}
	const int length = restore.ReadInt();
	const int begin = restore.GetReadPos();
	if ( length < 0 || length > scope->end - begin )
	{
		restore.SetReadPos( record );
		return;
	}

	const int end = begin + length;
	EHANDLE target = entity;
	CEntityTableLinks links;
	if ( RestoreLuaData( "LoadEntity", restore, end, false, entity, &links ) && target.Get() == entity )
		links.Resolve( entity->m_nTableReference );
	// Lua may leave unread fields. Continue directly at the derived native data.
	restore.SetReadPos( end );
}
#endif
