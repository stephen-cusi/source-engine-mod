#include "cbase.h"
#include "filesystem.h"
#include "luamanager.h"
#include "tier1/utlbuffer.h"
#include <climits>
#include <cstdlib>
#include <cstring>

#include "tier0/memdbgon.h"

namespace
{
const char *const kProgressFile = "data/hl2sb_achievements.txt";
const char *const kProgressPath = "DEFAULT_WRITE_PATH";
const int kMaxProgressBytes = 4096;

// Preserve the old NoSteam catalog order and one-based IDs on disk.
const struct AchievementInfo
{
	const char *name;
	const char *description;
	int goal;
} kCatalog[] = {
	{ "Play Multiplayer", "Play multiplayer at least once", 1 },
	{ "Play Around", "Play a gamemode that isn't sandbox", 1 },
	{ "Play Singleplayer", "Play singleplayer at least once", 1 },
	{ "Bad Coder", "Experience 500 Lua programming errors", 500 },
	{ "Map Loader", "Play 20 different maps", 20 },
	{ "One Day", "24 hours of your life wasted", 1 },
	{ "Procreator", "Spawn 1000 NPCs", 1000 },
	{ "Half Marathon", "Play on the same server & map for 4 hours", 1 },
	{ "Ball Eater", "Eat 200 balls", 200 },
	{ "War Zone", "Killed 1000 Baddies", 1000 },
	{ "Marathon", "Play on the same server & map for 8 hours", 1 },
	{ "One Week", "One whole week of your life wasted", 1 },
	{ "Bad Friend", "Kill 1000 friendly NPCs", 1000 },
	{ "Secret Phrase", "Say the secret phrase", 1 },
	{ "Innocent Bystander", "Kill 1000 innocent animals", 1000 },
	{ "Creator", "Spawn 5000 props", 5000 },
	{ "One Month", "One whole month of your life wasted", 1 },
	{ "Popper", "Burst 1000 balloons", 1000 },
	{ "Startup Millenium", "Start Garry's Mod 1000 times", 1000 },
	{ "Dollhouse", "Spawn 2000 ragdolls", 2000 },
	{ "Menu User", "Open the spawnmenu 100,000 times", 100000 },
	{ "Destroyer", "Remove 5000 things", 5000 },
	{ "Friendly", "Play with 10 friends", 1 },
	{ "Yes, I am the real garry!", "Play on the same server as garry", 1 },
	{ "10 Thumbs", "Your Workshop uploads got 10 thumbs", 1 },
	{ "Addict", "You have wasted a year of your life playing GMod!", 1 },
	{ "100 Thumbs", "Your Workshop uploads got 100 thumbs", 1 },
	{ "1000 Thumbs", "Your Workshop uploads got 1000 thumbs", 1 },
};

int s_Progress[ARRAYSIZE( kCatalog )];
bool s_Loaded = false;

bool ReadProgressValue( char *&cursor, int &value )
{
	if ( *cursor < '0' || *cursor > '9' )
		return false;

	char *end;
	const long parsed = std::strtol( cursor, &end, 10 );
	cursor = end;
	// Large counts from an existing file are bounded to a Lua-visible integer.
	value = parsed > INT_MAX ? INT_MAX : static_cast<int>( parsed );
	return true;
}

void LoadProgress()
{
	if ( s_Loaded || !filesystem )
		return;
	s_Loaded = true;

	CUtlBuffer contents;
	if ( !filesystem->ReadFile( kProgressFile, kProgressPath, contents, kMaxProgressBytes + 1 ) ||
		contents.TellPut() > kMaxProgressBytes )
		return;
	contents.PutChar( '\0' );

	char *line = static_cast<char *>( contents.Base() );
	while ( line )
	{
		char *next = std::strchr( line, '\n' );
		if ( next )
			*next++ = '\0';

		char *cursor = line;
		int id, count;
		if ( ReadProgressValue( cursor, id ) && ( *cursor == ' ' || *cursor == '\t' ) )
		{
			while ( *cursor == ' ' || *cursor == '\t' )
				++cursor;
			if ( ReadProgressValue( cursor, count ) &&
				 ( !*cursor || ( *cursor == '\r' && !cursor[1] ) ) &&
				 id > 0 && id <= ARRAYSIZE( kCatalog ) )
				s_Progress[id - 1] = count;
		}
		line = next;
	}
}

void SaveProgress()
{
	CUtlBuffer contents( 0, 0, CUtlBuffer::TEXT_BUFFER );
	for ( int i = 0; i < ARRAYSIZE( kCatalog ); ++i )
		contents.Printf( "%d %d\n", i + 1, s_Progress[i] );

	filesystem->CreateDirHierarchy( "data", kProgressPath );
	if ( !filesystem->WriteFile( kProgressFile, kProgressPath, contents ) )
		Warning( "Could not save local achievement progress.\n" );
}

int CheckIndex( lua_State *state )
{
	const lua_Number index = luaL_checknumber( state, 1 );
	if ( !( index > -1 && index < ARRAYSIZE( kCatalog ) ) )
		return -1;
	return static_cast<int>( index );
}

int AchievementCount( lua_State *state )
{
	lua_pushinteger( state, ARRAYSIZE( kCatalog ) );
	return 1;
}

int AchievementName( lua_State *state )
{
	const int index = CheckIndex( state );
	if ( index < 0 )
		return 0;
	lua_pushstring( state, kCatalog[index].name );
	return 1;
}

int AchievementDescription( lua_State *state )
{
	const int index = CheckIndex( state );
	if ( index < 0 )
		return 0;
	lua_pushstring( state, kCatalog[index].description );
	return 1;
}

int AchievementGoal( lua_State *state )
{
	const int index = CheckIndex( state );
	if ( index < 0 )
		return 0;
	lua_pushinteger( state, kCatalog[index].goal );
	return 1;
}

int AchievementProgress( lua_State *state )
{
	const int index = CheckIndex( state );
	if ( index < 0 )
		return 0;
	LoadProgress();
	lua_pushinteger( state, s_Progress[index] );
	return 1;
}

int AchievementIsAchieved( lua_State *state )
{
	const int index = CheckIndex( state );
	if ( index < 0 )
		return 0;
	LoadProgress();
	lua_pushboolean( state, s_Progress[index] >= kCatalog[index].goal );
	return 1;
}

int RecordProgress( lua_State *state )
{
	const int index = static_cast<int>( lua_tointeger( state, lua_upvalueindex( 1 ) ) );
	if ( !filesystem )
		return 0;

	LoadProgress();
	if ( s_Progress[index] < INT_MAX )
	{
		++s_Progress[index];
		SaveProgress();
	}
	return 0;
}
} // namespace

void HL2SB_RegisterAchievements( lua_State *state, bool menu )
{
	static const luaL_Reg readers[] = {
		{ "Count", AchievementCount }, { "GetName", AchievementName },
		{ "GetDesc", AchievementDescription }, { "GetGoal", AchievementGoal },
		{ "GetCount", AchievementProgress }, { "IsAchieved", AchievementIsAchieved },
		{ NULL, NULL },
	};
	luaL_register( state, "achievements", readers );
	if ( !menu )
	{
		static const struct Tracker
		{
			const char *name;
			int localId;
		} trackers[] = {
			{ "BalloonPopped", 18 }, { "EatBall", 9 }, { "IncBaddies", 10 },
			{ "IncBystander", 15 }, { "IncGoodies", 13 }, { "Remover", 22 },
			{ "SpawnedNPC", 7 }, { "SpawnedProp", 16 }, { "SpawnedRagdoll", 20 },
			{ "SpawnMenuOpen", 21 },
		};
		for ( int i = 0; i < ARRAYSIZE( trackers ); ++i )
		{
			lua_pushinteger( state, trackers[i].localId - 1 );
			lua_pushcclosure( state, RecordProgress, 1 );
			lua_setfield( state, -2, trackers[i].name );
		}
	}
	lua_pop( state, 1 );
}
