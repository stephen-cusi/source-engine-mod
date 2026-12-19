//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose:
//
//=============================================================================//

#include "cbase.h"
#include "hl2mp_hud_chat.h"
#include "hud_macros.h"
#include "text_message.h"
#include "vguicenterprint.h"
#include "vgui/ILocalize.h"
#include "c_team.h"
#include "c_playerresource.h"
#include "c_hl2mp_player.h"
#include "hl2mp_gamerules.h"

#if defined( LUA_SDK )
#include "luamanager.h"
#include "lbaseentity_shared.h"
#endif


DECLARE_HUDELEMENT( CHudChat );

DECLARE_HUD_MESSAGE( CHudChat, SayText );
DECLARE_HUD_MESSAGE( CHudChat, SayText2 );
DECLARE_HUD_MESSAGE( CHudChat, TextMsg );


//=====================
//CHudChatLine
//=====================

void CHudChatLine::ApplySchemeSettings(vgui::IScheme *pScheme)
{
	BaseClass::ApplySchemeSettings( pScheme );
}

//=====================
//CHudChatInputLine
//=====================

void CHudChatInputLine::ApplySchemeSettings(vgui::IScheme *pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);
}

//=====================
//CHudChat
//=====================

CHudChat::CHudChat( const char *pElementName ) : BaseClass( pElementName )
{
	
}

void CHudChat::CreateChatInputLine( void )
{
	m_pChatInput = new CHudChatInputLine( this, "ChatInputLine" );
	m_pChatInput->SetVisible( false );
}

void CHudChat::CreateChatLines( void )
{
	m_ChatLine = new CHudChatLine( this, "ChatLine1" );
	m_ChatLine->SetVisible( false );	
}

void CHudChat::ApplySchemeSettings( vgui::IScheme *pScheme )
{
	BaseClass::ApplySchemeSettings( pScheme );
}


void CHudChat::Init( void )
{
	BaseClass::Init();

	HOOK_HUD_MESSAGE( CHudChat, SayText );
	HOOK_HUD_MESSAGE( CHudChat, SayText2 );
	HOOK_HUD_MESSAGE( CHudChat, TextMsg );
}

//-----------------------------------------------------------------------------
// Purpose: Overrides base reset to not cancel chat at round restart
//-----------------------------------------------------------------------------
void CHudChat::Reset( void )
{
}

int CHudChat::GetChatInputOffset( void )
{
	if ( m_pChatInput->IsVisible() )
	{
		return m_iFontHeight;
	}
	else
		return 0;
}

Color CHudChat::GetClientColor( int clientIndex )
{
#if defined( LUA_SDK )
	if ( L != NULL && clientIndex >= 0 && clientIndex < NUM_ENT_ENTRIES )
	{
		BEGIN_LUA_CALL_HOOK( "GetTeamColor" );
			lua_pushentity( L, C_BaseEntity::Instance( clientIndex ) );
		END_LUA_CALL_HOOK( 1, 1 );

		if ( lua_istable( L, -1 ) )
		{
			Color color( 255, 255, 255, 255 );
			const char *fields[] = { "r", "g", "b", "a" };
			for ( int i = 0; i < ARRAYSIZE( fields ); ++i )
			{
				luasrc_PushScriptField( L, -1, fields[i] );
				if ( lua_isnumber( L, -1 ) )
				{
					const float flValue = lua_tonumber( L, -1 );
					color[i] = flValue >= -2147483648.0f && flValue < 2147483648.0f ?
						static_cast<unsigned char>( static_cast<int>( flValue ) ) : 0;
				}
				lua_pop( L, 1 );
			}
			lua_pop( L, 1 );
			return color;
		}
		lua_pop( L, 1 );
	}
#endif

	if ( clientIndex == 0 ) // console msg
	{
		return g_ColorYellow;
	}
	else if( g_PR )
	{
		switch ( g_PR->GetTeam( clientIndex ) )
		{
		case TEAM_COMBINE	: return g_ColorBlue;
		case TEAM_REBELS	: return g_ColorRed;
		case TEAM_SPECTATOR	: return g_ColorGrey;
		default	: return g_ColorYellow;
		}
	}

	return g_ColorYellow;
}
