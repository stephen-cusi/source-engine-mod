#include "cbase.h"
#include "steam_browser_profile.h"
#include "filesystem.h"
#include "steam/steam_api.h"
#include "tier1/utlbuffer.h"
#include "vgui/ISurface.h"
#include "vgui_controls/Controls.h"

#include "tier0/memdbgon.h"

extern int CreateNewAutoDestroyTextureId( bool procedural );
extern bool HL2SB_UploadSteamBrowserAvatar( int texture, const char *path );

namespace
{
const char kProfilePath[] = "cfg/hl2sb_steam_profile.vdf";
const int kMaxProfileSize = 2048;

struct SteamBrowserProfile
{
	char steamID[18];
	char name[513];
	char avatar[MAX_PATH];
	time_t avatarTime;
};

SteamBrowserProfile s_profile = {};
double s_nextRead;
int s_avatarTexture = -1;
bool s_avatarNeedsUpload = true;
bool s_avatarReady;

bool ReadQuotedString( CUtlBuffer &input, char *value, int capacity )
{
	input.EatWhiteSpace();
	if ( input.TellGet() >= input.TellMaxPut() || *static_cast<const char *>( input.PeekGet() ) != '"' )
		return false;
	input.GetDelimitedString( GetCStringCharConversion(), value, capacity );
	return input.IsValid();
}

bool IsSteamBrowserID( const char *value )
{
	if ( Q_strlen( value ) != 17 || strspn( value, "0123456789" ) != 17 )
		return false;
	const CSteamID id( Q_atoui64( value ) );
	return id.IsValid() && id.GetEUniverse() == k_EUniversePublic &&
		id.GetEAccountType() == k_EAccountTypeIndividual && id.GetUnAccountInstance() == 1;
}

bool IsDisplayName( const char *value )
{
	if ( Q_strlen( value ) > 512 || !Q_UnicodeValidate( value ) )
		return false;
	for ( const unsigned char *c = reinterpret_cast<const unsigned char *>( value ); *c; ++c )
	{
		if ( *c < 32 || *c == 127 )
			return false;
	}
	return true;
}

void ReadProfile( SteamBrowserProfile &profile )
{
	if ( !engine || !g_pFullFileSystem || !engine->GetGameDirectory()[0] )
		return;

	char path[MAX_PATH];
	// Use the active mod's loose directory, without resolving this through addon mounts.
	V_ComposeFileName( engine->GetGameDirectory(), kProfilePath, path, sizeof( path ) );
	FileHandle_t file = g_pFullFileSystem->Open( path, "rb" );
	if ( !file )
		return;
	char data[kMaxProfileSize];
	const unsigned size = g_pFullFileSystem->Size( file );
	const int bytes = size <= sizeof( data ) ? g_pFullFileSystem->Read( data, size, file ) : 0;
	g_pFullFileSystem->Close( file );
	if ( bytes <= 0 || static_cast<unsigned>( bytes ) != size || memchr( data, 0, bytes ) )
		return;

	// Read just this small profile format. A local file cannot resolve VDF includes or bases.
	CUtlBuffer input( data, bytes, CUtlBuffer::TEXT_BUFFER | CUtlBuffer::READ_ONLY );
	char field[kMaxProfileSize + 1];
	if ( !ReadQuotedString( input, field, sizeof( field ) ) || Q_strcmp( field, "SteamBrowserProfile" ) )
		return;
	input.EatWhiteSpace();
	if ( input.GetChar() != '{' )
		return;

	SteamBrowserProfile parsed = {};
	char avatarFile[MAX_PATH] = {};
	while ( ReadQuotedString( input, field, sizeof( field ) ) )
	{
		char value[kMaxProfileSize + 1];
		if ( !ReadQuotedString( input, value, sizeof( value ) ) )
			return;
		if ( !Q_strcmp( field, "steamid64" ) && IsSteamBrowserID( value ) )
			V_strncpy( parsed.steamID, value, sizeof( parsed.steamID ) );
		else if ( !Q_strcmp( field, "personaname" ) && IsDisplayName( value ) )
			V_strncpy( parsed.name, value, sizeof( parsed.name ) );
		else if ( !Q_strcmp( field, "avatar" ) && Q_strlen( value ) < sizeof( avatarFile ) )
			V_strncpy( avatarFile, value, sizeof( avatarFile ) );
	}
	if ( input.GetChar() != '}' || !parsed.steamID[0] )
		return;

	char expectedAvatar[64];
	V_snprintf( expectedAvatar, sizeof( expectedAvatar ), "hl2sb_steam_avatar_%s.jpg", parsed.steamID );
	if ( !Q_strcmp( avatarFile, expectedAvatar ) )
	{
		char relativeAvatar[sizeof( expectedAvatar ) + 4];
		V_snprintf( relativeAvatar, sizeof( relativeAvatar ), "cfg/%s", expectedAvatar );
		V_ComposeFileName( engine->GetGameDirectory(), relativeAvatar, parsed.avatar, sizeof( parsed.avatar ) );
		parsed.avatarTime = g_pFullFileSystem->GetFileTime( parsed.avatar );
	}
	profile = parsed;
}

const SteamBrowserProfile &GetProfile()
{
	const double now = Plat_FloatTime();
	if ( now >= s_nextRead )
	{
		s_nextRead = now + 1.0;
		SteamBrowserProfile updated = {};
		ReadProfile( updated );
		if ( Q_strcmp( updated.avatar, s_profile.avatar ) || updated.avatarTime != s_profile.avatarTime )
			s_avatarNeedsUpload = true;
		s_profile = updated;
	}
	return s_profile;
}

bool HasNativeSteamIdentity()
{
	return steamapicontext && steamapicontext->SteamUser() && steamapicontext->SteamUser()->BLoggedOn();
}
}

const char *HL2SB_GetLocalSteamBrowserName()
{
	return HasNativeSteamIdentity() ? "" : GetProfile().name;
}

bool HL2SB_PaintLocalSteamBrowserAvatar( int wide, int tall )
{
	if ( HasNativeSteamIdentity() )
		return false;

	const SteamBrowserProfile &profile = GetProfile();
	if ( !profile.avatarTime || !vgui::surface() )
		return false;
	if ( s_avatarTexture == -1 || !vgui::surface()->IsTextureIDValid( s_avatarTexture ) )
	{
		s_avatarTexture = CreateNewAutoDestroyTextureId( true );
		s_avatarNeedsUpload = true;
	}
	if ( s_avatarNeedsUpload )
	{
		s_avatarReady = s_avatarTexture != -1 && HL2SB_UploadSteamBrowserAvatar( s_avatarTexture, profile.avatar );
		s_avatarNeedsUpload = false;
	}
	if ( !s_avatarReady )
		return false;

	vgui::surface()->DrawSetColor( 255, 255, 255, 255 );
	vgui::surface()->DrawSetTexture( s_avatarTexture );
	vgui::surface()->DrawTexturedRect( 0, 0, wide, tall );
	return true;
}

CON_COMMAND( hl2sb_steam_profile, "Show the locally imported Steam browser profile." )
{
	const SteamBrowserProfile &profile = GetProfile();
	if ( !profile.steamID[0] )
	{
		Msg( "No Steam browser profile. Open the separate Steam sign-in tool from the game directory.\n" );
		return;
	}
	Msg( "Steam browser profile\nSteamID64: %s\nName: %s\nAvatar: %s\n", profile.steamID,
		profile.name[0] ? profile.name : "Unavailable", profile.avatarTime ? "Cached" : "Unavailable" );
}
