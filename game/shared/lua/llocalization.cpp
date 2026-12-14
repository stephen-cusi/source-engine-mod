//=============================================================================//
//
// Purpose: Lua "Localizations" library.  Ported from Experiment: Source
//          (src/game/shared/llocalization.cpp) with the binding framework from
//          the same project, so the file body matches upstream.
//
//          Also provides the native language library used by GMod scripts.
//
//=============================================================================//

#include "cbase.h"
#include "filesystem.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "luabinding.h"
#include "llocalization.h"

#include "vgui/ILocalize.h"
#include "tier3/tier3.h"
#include "tier1/utlbuffer.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

LUA_REGISTRATION_INIT( Localizations );

static const wchar_t *FindLocalization( const char *token )
{
	if ( !g_pVGuiLocalize )
		return NULL;

	const wchar_t *pTranslation = g_pVGuiLocalize->Find( token );
	// Older stock scripts use this name for the current weapon_fists phrase.
	const char *pKey = token[0] == '#' ? token + 1 : token;
	if ( !pTranslation && !Q_stricmp( pKey, "GMOD_Fists" ) )
		pTranslation = g_pVGuiLocalize->Find( "weapon_fists" );

	return pTranslation;
}

static void PushUTF8( lua_State *L, const wchar_t *translation )
{
	char utf8[4096];
	V_UnicodeToUTF8( translation, utf8, sizeof( utf8 ) );
	lua_pushstring( L, utf8 );
}

LUA_BINDING_BEGIN( Localizations, Find, "library", "Finds a localized string." )
{
	const char *token = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "string" );
	if ( const wchar_t *translation = FindLocalization( token ) )
		PushUTF8( L, translation );
	else
		lua_pushnil( L );
	return 1;
}
LUA_BINDING_END( "string", "Returns the localized string." )

static void AddLocalization( const char *token, const char *translation )
{
	if ( !g_pVGuiLocalize )
		return;

	wchar_t translationBuffer[4096];
	translationBuffer[0] = 0;
	V_UTF8ToUnicode( translation, translationBuffer, sizeof( translationBuffer ) );

	// Native text drawing reads the localization dictionary directly.
	const char *pKey = token[0] == '#' ? token + 1 : token;
	bool bUpdateLegacyFists = false;
	if ( !Q_stricmp( pKey, "weapon_fists" ) )
	{
		const wchar_t *pLegacy = g_pVGuiLocalize->Find( "GMOD_Fists" );
		const wchar_t *pPrevious = g_pVGuiLocalize->Find( "weapon_fists" );
		bUpdateLegacyFists = !pLegacy || ( pPrevious && !wcscmp( pLegacy, pPrevious ) );
	}

	g_pVGuiLocalize->AddString( token, translationBuffer, "" );
	if ( bUpdateLegacyFists )
		g_pVGuiLocalize->AddString( "GMOD_Fists", translationBuffer, "" );
}

LUA_BINDING_BEGIN( Localizations, AddString, "library", "Adds a localized string." )
{
	const char *token = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "string" );
	const char *translation = LUA_BINDING_ARGUMENT( luaL_checkstring, 2, "string" );
	AddLocalization( token, translation );
	return 0;
}
LUA_BINDING_END()

namespace
{
const char *const kAddedPhrases = "HL2SB.Language.AddedPhrases";
const char *const kResourcePhrases = "HL2SB.Language.ResourcePhrases";
const char *const kResourceLanguage = "HL2SB.Language.ResourceLanguage";

struct LanguageDirectory
{
	const char *name;
	const char *directory;
};

const LanguageDirectory kLanguageDirectories[] =
{
	{ "english", "en" }, { "schinese", "zh-cn" }, { "tchinese", "zh-tw" },
	{ "russian", "ru" }, { "japanese", "ja" }, { "korean", "ko" },
	{ "german", "de" }, { "french", "fr" }, { "spanish", "es-es" },
	{ "italian", "it" }, { "polish", "pl" }, { "dutch", "nl" },
	{ "turkish", "tr" }, { "ukrainian", "uk" }, { "czech", "cs" },
	{ "danish", "da" }, { "finnish", "fi" }, { "greek", "el" },
	{ "hungarian", "hu" }, { "norwegian", "no" }, { "swedish", "sv-se" },
	{ "brazilian", "pt-br" }, { "portuguese", "pt-pt" }, { "romanian", "ro" },
	{ "thai", "th" }, { "vietnamese", "vi" }, { "hebrew", "he" },
	{ "croatian", "hr" }, { "estonian", "et" }, { "lithuanian", "lt" },
	{ "slovak", "sk" }, { "bulgarian", "bg" }
};

void GetLanguage( char *out, int size )
{
	static ConVarRef language( "gmod_language", true );
	const char *value = language.IsValid() ? language.GetString() : "";
	V_strncpy( out, *value ? value : "en", size );
	V_strlower( out );
}

const LanguageDirectory *FindLanguageDirectory( const char *name )
{
	for ( int i = 0; i < ARRAYSIZE( kLanguageDirectories ); ++i )
	{
		const LanguageDirectory &language = kLanguageDirectories[i];
		if ( !V_strcmp( language.name, name ) || !V_strcmp( language.directory, name ) )
			return &language;
	}
	return NULL;
}

const char *StripHash( const char *key )
{
	return key[0] == '#' ? key + 1 : key;
}

void PushPhraseTable( lua_State *L, const char *registryKey )
{
	lua_getfield( L, LUA_REGISTRYINDEX, registryKey );
	if ( lua_istable( L, -1 ) )
		return;

	lua_pop( L, 1 );
	lua_newtable( L );
	lua_pushvalue( L, -1 );
	lua_setfield( L, LUA_REGISTRYINDEX, registryKey );
}

// Leaves the selected translation, or nil, on top of the Lua stack.
void SelectTranslation( lua_State *L, int entry, const char *language )
{
	if ( !lua_istable( L, entry ) )
	{
		lua_pushvalue( L, entry );
		return;
	}

	const LanguageDirectory *alias = FindLanguageDirectory( language );
	const char *const preferences[] =
	{
		language,
		alias ? alias->name : NULL,
		alias ? alias->directory : NULL,
		"en",
		"english"
	};
	for ( int i = 0; i < ARRAYSIZE( preferences ); ++i )
	{
		if ( !preferences[i] )
			continue;
		lua_getfield( L, entry, preferences[i] );
		if ( lua_type( L, -1 ) == LUA_TSTRING )
			return;
		lua_pop( L, 1 );
	}

	lua_pushnil( L );
	while ( lua_next( L, entry ) )
	{
		if ( lua_type( L, -1 ) == LUA_TSTRING )
		{
			lua_remove( L, -2 );
			return;
		}
		lua_pop( L, 1 );
	}
	lua_pushnil( L );
}

void PublishTranslation( lua_State *L, const char *key, int value, const char *language )
{
#ifdef CLIENT_DLL
	SelectTranslation( L, value, language );
	if ( const char *translation = lua_tostring( L, -1 ) )
		AddLocalization( key, translation );
	lua_pop( L, 1 );
#endif
}

void UnescapePropertyValue( char *value )
{
	char *out = value;
	for ( const char *p = value; *p; ++p )
	{
		if ( p[0] == '\\' && ( p[1] == ':' || p[1] == '=' ) )
		{
			*out++ = *++p;
			continue;
		}
		if ( p[0] == '\\' && p[1] == 'u' && isxdigit( (unsigned char)p[2] ) &&
			isxdigit( (unsigned char)p[3] ) && isxdigit( (unsigned char)p[4] ) &&
			isxdigit( (unsigned char)p[5] ) )
		{
			const char hex[] = { p[2], p[3], p[4], p[5], '\0' };
			const unsigned int code = strtoul( hex, NULL, 16 );
			p += 5;
			if ( code < 0x80 )
				*out++ = (char)code;
			else if ( code < 0x800 )
			{
				*out++ = (char)( 0xc0 | ( code >> 6 ) );
				*out++ = (char)( 0x80 | ( code & 0x3f ) );
			}
			else if ( code < 0xd800 || code > 0xdfff )
			{
				*out++ = (char)( 0xe0 | ( code >> 12 ) );
				*out++ = (char)( 0x80 | ( ( code >> 6 ) & 0x3f ) );
				*out++ = (char)( 0x80 | ( code & 0x3f ) );
			}
			continue;
		}
		*out++ = *p;
	}
	*out = '\0';
}

void LoadPropertiesFile( lua_State *L, int phrases, const char *path )
{
	CUtlBuffer buffer;
	if ( !g_pFullFileSystem || !g_pFullFileSystem->ReadFile( path, "GAME", buffer ) )
		return;

	buffer.PutChar( '\0' );
	char *line = static_cast<char *>( buffer.Base() );
	if ( buffer.TellPut() > 3 && !memcmp( line, "\xef\xbb\xbf", 3 ) )
		line += 3;

	while ( *line )
	{
		char *next = line + strcspn( line, "\r\n" );
		if ( *next )
			*next++ = '\0';
		while ( *next == '\r' || *next == '\n' )
			++next;

		while ( isspace( (unsigned char)*line ) )
			++line;
		if ( *line != '#' && *line != '!' )
		{
			char *value = strchr( line, '=' );
			if ( value )
			{
				char *keyEnd = value++;
				while ( keyEnd > line && isspace( (unsigned char)keyEnd[-1] ) )
					--keyEnd;
				*keyEnd = '\0';
				while ( isspace( (unsigned char)*value ) )
					++value;
				if ( *line )
				{
					UnescapePropertyValue( value );
					lua_pushstring( L, value );
					lua_setfield( L, phrases, line );
				}
			}
		}
		line = next;
	}
}

const char *LocalizationGamemode()
{
	static ConVarRef mode( "gamemode", true );
	return mode.IsValid() ? mode.GetString() : "";
}

void LoadGamemodeProperties( lua_State *L, int phrases, const char *directory )
{
	const char *mode = LocalizationGamemode();
	if ( !g_pFullFileSystem || !*mode || strpbrk( mode, "/\\:" ) || !V_strcmp( mode, "." ) || !V_strcmp( mode, ".." ) )
		return;

	// The new-game menu reads settings before the map mounts gamemode content.
	char folder[MAX_PATH], pattern[MAX_PATH];
	V_snprintf( folder, sizeof( folder ), "gamemodes/%s/content/resource/localization/%s", mode, directory );
	V_snprintf( pattern, sizeof( pattern ), "%s/*.properties", folder );
	FileFindHandle_t handle = FILESYSTEM_INVALID_FIND_HANDLE;
	for ( const char *file = g_pFullFileSystem->FindFirstEx( pattern, "GAME", &handle );
		file; file = g_pFullFileSystem->FindNext( handle ) )
	{
		if ( g_pFullFileSystem->FindIsDirectory( handle ) )
			continue;
		char path[MAX_PATH];
		V_snprintf( path, sizeof( path ), "%s/%s", folder, file );
		LoadPropertiesFile( L, phrases, path );
	}
	if ( handle != FILESYSTEM_INVALID_FIND_HANDLE )
		g_pFullFileSystem->FindClose( handle );
}

void LoadProperties( lua_State *L, int phrases, const char *directory )
{
	const char *const files[] =
	{
		"hl2sb.properties", "entities.properties", "spawnmenu.properties", "tool.properties",
		"hints.properties", "postprocessing.properties", "community.properties",
		"context.properties", "main_menu.properties"
	};
	for ( int i = 0; i < ARRAYSIZE( files ); ++i )
	{
		char path[MAX_PATH];
		V_snprintf( path, sizeof( path ), "resource/localization/%s/%s", directory, files[i] );
		LoadPropertiesFile( L, phrases, path );
	}
	LoadGamemodeProperties( L, phrases, directory );
	if ( !V_stricmp( directory, "es-es" ) )
		LoadGamemodeProperties( L, phrases, "es_ES" );
}

void RefreshLanguage( lua_State *L, const char *language )
{
	char resourceKey[MAX_PATH + 32];
	V_snprintf( resourceKey, sizeof( resourceKey ), "%s:%s", language, LocalizationGamemode() );
	lua_getfield( L, LUA_REGISTRYINDEX, kResourceLanguage );
	const char *previous = lua_tostring( L, -1 );
	const bool unchanged = previous && !V_strcmp( previous, resourceKey );
	lua_pop( L, 1 );
	if ( unchanged )
		return;

	lua_pushstring( L, resourceKey );
	lua_setfield( L, LUA_REGISTRYINDEX, kResourceLanguage );
	lua_newtable( L );
	const int phrases = lua_gettop( L );
	LoadProperties( L, phrases, "en" );
	const LanguageDirectory *alias = FindLanguageDirectory( language );
	const char *directory = alias ? alias->directory : language;
	// Locale is a user preference. Only allow a single localization directory.
	if ( V_strcmp( directory, "en" ) && strspn( directory, "abcdefghijklmnopqrstuvwxyz0123456789-" ) == strlen( directory ) )
		LoadProperties( L, phrases, directory );

	lua_setfield( L, LUA_REGISTRYINDEX, kResourcePhrases );
#ifdef CLIENT_DLL
	lua_getfield( L, LUA_REGISTRYINDEX, kResourcePhrases );
	lua_pushnil( L );
	while ( lua_next( L, -2 ) )
	{
		AddLocalization( lua_tostring( L, -2 ), lua_tostring( L, -1 ) );
		lua_pop( L, 1 );
	}
	lua_pop( L, 1 );

	PushPhraseTable( L, kAddedPhrases );
	lua_pushnil( L );
	while ( lua_next( L, -2 ) )
	{
		PublishTranslation( L, lua_tostring( L, -2 ), lua_gettop( L ), language );
		lua_pop( L, 1 );
	}
	lua_pop( L, 1 );
#endif
}

void AddPhrase( lua_State *L, const char *key, int entry, const char *language )
{
	key = StripHash( key );
	PushPhraseTable( L, kAddedPhrases );
	lua_pushvalue( L, entry );
	lua_setfield( L, -2, key );
	lua_pop( L, 1 );
	PublishTranslation( L, key, entry, language );
}

bool PushRegisteredPhrase( lua_State *L, const char *key, const char *language )
{
	const char *const tables[] = { kAddedPhrases, kResourcePhrases };
	for ( int i = 0; i < ARRAYSIZE( tables ); ++i )
	{
		PushPhraseTable( L, tables[i] );
		lua_getfield( L, -1, StripHash( key ) );
		SelectTranslation( L, lua_gettop( L ), language );
		if ( lua_type( L, -1 ) == LUA_TSTRING )
		{
			lua_remove( L, -2 );
			lua_remove( L, -2 );
			return true;
		}
		lua_pop( L, 3 );
	}
	return false;
}

static int HL2SB_language_GetPhrase( lua_State *L )
{
	const char *key = luaL_checkstring( L, 1 );
	char language[32];
	GetLanguage( language, sizeof( language ) );
	RefreshLanguage( L, language );
	if ( !PushRegisteredPhrase( L, key, language ) )
	{
		if ( const wchar_t *translation = FindLocalization( key ) )
			PushUTF8( L, translation );
		else
			lua_pushvalue( L, 1 );
	}
	return 1;
}

static int HL2SB_language_Add( lua_State *L )
{
	for ( int i = 1; i <= 2; ++i )
	{
		if ( lua_type( L, i ) != LUA_TSTRING )
		{
			Warning( "language.Add expects string as %s argument!\n", i == 1 ? "first" : "second" );
			return 0;
		}
	}

	char language[32];
	GetLanguage( language, sizeof( language ) );
	RefreshLanguage( L, language );
	AddPhrase( L, lua_tostring( L, 1 ), 2, language );
	return 0;
}

// The local menu and addons use these extensions for language-dependent tables.
static int HL2SB_language_AddTable( lua_State *L )
{
	if ( !lua_istable( L, 1 ) )
		return 0;
	char language[32];
	GetLanguage( language, sizeof( language ) );
	RefreshLanguage( L, language );
	lua_pushnil( L );
	while ( lua_next( L, 1 ) )
	{
		if ( lua_type( L, -2 ) == LUA_TSTRING &&
			( lua_type( L, -1 ) == LUA_TSTRING || lua_istable( L, -1 ) ) )
			AddPhrase( L, lua_tostring( L, -2 ), lua_gettop( L ), language );
		lua_pop( L, 1 );
	}
	return 0;
}

static int HL2SB_language_HasPhrase( lua_State *L )
{
	const char *key = luaL_checkstring( L, 1 );
	char language[32];
	GetLanguage( language, sizeof( language ) );
	RefreshLanguage( L, language );
	const bool found = PushRegisteredPhrase( L, key, language );
	if ( found )
		lua_pop( L, 1 );
	lua_pushboolean( L, found );
	return 1;
}

#ifdef CLIENT_DLL
static int MenuLanguageThink( lua_State *L )
{
	char language[32];
	GetLanguage( language, sizeof( language ) );
	const char *mode = LocalizationGamemode();
	const char *lastMode = lua_tostring( L, lua_upvalueindex( 2 ) );
	const char *notified = lua_tostring( L, lua_upvalueindex( 1 ) );
	const bool modeChanged = !lastMode || V_strcmp( lastMode, mode );
	const bool languageChanged = !notified || V_strcmp( notified, language );
	if ( !modeChanged && !languageChanged )
		return 0;

	lua_getglobal( L, "IsValid" );
	if ( !lua_isfunction( L, -1 ) )
		return 0;
	lua_getglobal( L, "pnlMainMenu" );
	lua_call( L, 1, 1 );
	const bool hasMenu = lua_toboolean( L, -1 ) != 0;
	lua_pop( L, 1 );
	if ( !hasMenu )
		return 0;

	RefreshLanguage( L, language );
	if ( modeChanged )
	{
		lua_pushstring( L, LocalizationGamemode() );
		lua_replace( L, lua_upvalueindex( 2 ) );
		lua_getglobal( L, "UpdateServerSettings" );
		if ( lua_isfunction( L, -1 ) )
			lua_call( L, 0, 0 );
		else
			lua_pop( L, 1 );
	}
	if ( !languageChanged )
		return 0;
	lua_getglobal( L, "LanguageChanged" );
	if ( !lua_isfunction( L, -1 ) )
		return 0;
	lua_pushstring( L, language );
	lua_replace( L, lua_upvalueindex( 1 ) );
	lua_pushstring( L, language );
	lua_call( L, 1, 0 );
	return 0;
}
#endif

static const luaL_Reg language_funcs[] = {
	{ "GetPhrase", HL2SB_language_GetPhrase },
	{ "Add",       HL2SB_language_Add },
	{ "AddTable",  HL2SB_language_AddTable },
	{ "HasPhrase", HL2SB_language_HasPhrase },
	{ NULL, NULL }
};
}

/*
** Open localization library
*/
LUALIB_API int luaopen_Localizations( lua_State *L )
{
	LUA_REGISTRATION_COMMIT_LIBRARY( Localizations );

	luaL_register( L, "language", language_funcs );
	lua_pop( L, 1 );

	char language[32];
	GetLanguage( language, sizeof( language ) );
	RefreshLanguage( L, language );

	return 1;
}

#ifdef CLIENT_DLL
void HL2SB_InstallMenuLanguageRefresh( lua_State *L )
{
	const int top = lua_gettop( L );
	lua_getglobal( L, "hook" );
	if ( lua_istable( L, -1 ) )
	{
		lua_getfield( L, -1, "Add" );
		if ( lua_isfunction( L, -1 ) )
		{
			char language[32];
			GetLanguage( language, sizeof( language ) );
			lua_pushliteral( L, "Think" );
			lua_pushliteral( L, "HL2SBLanguageChanged" );
			lua_pushstring( L, language );
			lua_pushstring( L, LocalizationGamemode() );
			lua_pushcclosure( L, MenuLanguageThink, 2 );
			luasrc_pcall( L, 3, 0, 0 );
		}
	}
	lua_settop( L, top );
}
#endif
