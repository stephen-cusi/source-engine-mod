#include "cbase.h"
#include "convar.h"
#include <string.h>
#include "vgui/IInputInternal.h"
#include "vgui/IPanel.h"
#include "VGuiMatSurface/IMatSystemSurface.h"
#include "vgui/ISurface.h"
#include "touch.h"
#include "cdll_int.h"
#include "cdll_client_int.h"
#include "ienginevgui.h"
#include "in_buttons.h"
#include "filesystem.h"
#include "tier0/icommandline.h"
#include "vgui_controls/Button.h"
#include "viewrender.h"
#include "inputsystem/iinputsystem.h"
#include "inputsystem/TouchInputEvents.h"
#include "tier1/keyvaluesjson.h"
#include "tier1/utlbuffer.h"
#include "vgui/IScheme.h"

// Keep the PNG decoder private to this translation unit. Other client features
// may build their own stb_image implementation with different enabled formats.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_MAX_DIMENSIONS 1024
#include "../thirdparty/stb/stb_image.h"

extern ConVar cl_sidespeed;
extern ConVar cl_forwardspeed;
extern ConVar cl_upspeed;
extern ConVar default_fov;

extern IMatSystemSurface *g_pMatSystemSurface;

#ifdef ANDROID
#define TOUCH_DEFAULT "1"
#else
#define TOUCH_DEFAULT "0"
#endif

extern ConVar touch_sensitivity;
extern ConVar touch_reverse;
extern ConVar touch_enable_accel;
extern ConVar touch_accel;

#define MIN_ALPHA_IN_CUTSCENE 20

ConVar touch_enable( "touch_enable", TOUCH_DEFAULT, FCVAR_ARCHIVE );
ConVar touch_draw( "touch_draw", "1", FCVAR_ARCHIVE );
ConVar touch_button_animation( "touch_button_animation", "1", FCVAR_ARCHIVE, "animate touch button presses" );
ConVar touch_hide_in_spawnmenu( "touch_hide_in_spawnmenu", "1", FCVAR_ARCHIVE,
	"hide touch controls outside the profile's spawn menu allowlist" );
ConVar touch_filter( "touch_filter", "0", FCVAR_ARCHIVE );
ConVar touch_forwardzone( "touch_forwardzone", "0.06", FCVAR_ARCHIVE, "forward touch zone", true, 0.005f, true, 1.0f );
ConVar touch_sidezone( "touch_sidezone", "0.06", FCVAR_ARCHIVE, "side touch zone", true, 0.005f, true, 1.0f );
ConVar touch_joystick( "touch_joystick", "1", FCVAR_ARCHIVE, "use the touch movement joystick" );
ConVar touch_joystick_deadzone( "touch_joystick_deadzone", "0.15", FCVAR_ARCHIVE,
	"fraction of joystick travel ignored near its center", true, 0.0f, true, 0.8f );
ConVar touch_joystick_size( "touch_joystick_size", "0.125", FCVAR_ARCHIVE,
	"joystick radius relative to the shorter screen dimension", true, 0.06f, true, 0.24f );
ConVar touch_pitch( "touch_pitch", "90", FCVAR_ARCHIVE, "touch pitch sensitivity", true, 1.0f, true, 720.0f );
ConVar touch_yaw( "touch_yaw", "120", FCVAR_ARCHIVE, "touch yaw sensitivity", true, 1.0f, true, 720.0f );
ConVar touch_config_file( "touch_config_file", "default.json", FCVAR_ARCHIVE, "current touch profile filename in touch/" );
ConVar touch_grid_count( "touch_grid_count", "24", FCVAR_ARCHIVE, "touch editor grid columns", true, 8, true, 128 );
ConVar touch_grid_enable( "touch_grid_enable", "1", FCVAR_ARCHIVE, "snap touch buttons to the editor grid" );
ConVar touch_grid_draw( "touch_grid_draw", "1", FCVAR_ARCHIVE, "show the grid in the touch editor" );
ConVar touch_precise_amount( "touch_precise_amount", "0.5", FCVAR_ARCHIVE, "sensitivity multiplier for precise-look" );

ConVar touch_button_info( "touch_button_info", "0", FCVAR_ARCHIVE );

static const rgba_t kEditorGridColor( 145, 201, 215, 85 );
static constexpr int kMaxProfileButtons = 128;

struct TouchEditorAction
{
	const char *name;
	const char *image;
	const char *command;
	const wchar_t *labels[3];
};

static const TouchEditorAction kEditorActions[] =
{
	{ "__touch_editor_visibility", "touch/visibility.png", "touch_togglevisibilitymode",
		{ L"Visibility", L"\u53ef\u89c1\u6027", L"\u53ef\u898b\u6027" } },
	{ "__touch_editor_grid", "", "touch_toggleeditgrid",
		{ L"Grid", L"\u7f51\u683c", L"\u7db2\u683c" } },
	{ "__touch_editor_snap", "", "touch_toggleeditsnap",
		{ L"Snap", L"\u5438\u9644", L"\u5438\u9644" } },
	{ "__touch_editor_done", "touch/done.png", "touch_disableedit",
		{ L"Save", L"\u4fdd\u5b58", L"\u5132\u5b58" } },
};

extern IVEngineClient *engine;

CTouchControls gTouch;
static VTouchPanel g_TouchPanel;
VTouchPanel *touch_panel = &g_TouchPanel;

CTouchPanel::CTouchPanel( vgui::VPANEL parent ) : BaseClass( NULL, "TouchPanel" )
{
	SetParent( parent );

	int w, h;
	engine->GetScreenSize(w, h);
	SetBounds( 0, 0, w, h );

	SetFgColor( Color( 0, 0, 0, 255 ) );
	SetPaintBackgroundEnabled( false );

	SetKeyBoardInputEnabled( false );
	SetMouseInputEnabled( false );

	SetVisible( true );
	// Draw the retained controls in front of the Lua spawn-menu popup. This
	// panel paints only; finger hit testing takes place before VGUI routing.
	vgui::ipanel()->SetTopmostPopup( GetVPanel(), true );
	vgui::surface()->CreatePopup( GetVPanel(), false, false, false, false, false );
}

void CTouchPanel::Paint()
{
	gTouch.Frame();
}

void CTouchPanel::OnScreenSizeChanged(int iOldWide, int iOldTall)
{
	BaseClass::OnScreenSizeChanged(iOldWide, iOldTall);

	int w,h;
	w = ScreenWidth();
	h = ScreenHeight();
	gTouch.screen_w = MAX( 1, w );
	gTouch.screen_h = MAX( 1, h );

	SetBounds( 0, 0, w, h );
}

void CTouchPanel::ApplySchemeSettings(vgui::IScheme *pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);
	gTouch.SetTextFont( pScheme->GetFont( "Default" ) );

	int w,h;
	w = ScreenWidth();
	h = ScreenHeight();
	gTouch.screen_w = MAX( 1, w );
	gTouch.screen_h = MAX( 1, h );

	SetBounds( 0, 0, w, h );
}

static void AddButtonFromCommand( const CCommand &args, bool preserveBounds = false )
{
	rgba_t color;
	int argc = args.ArgC();

	if( argc >= 12 )
	{
		float aspect = 1.f;
		int flags = 0;

		if( argc >= 13 )
			flags = Q_atoi( args[12] );
		if( argc >= 14 )
			aspect = Q_atof( args[13] );

		color = rgba_t(Q_atoi(args[8]), Q_atoi(args[9]), Q_atoi(args[10]), Q_atoi(args[11])); 
		gTouch.AddButton( args[1], args[2], args[3],
			Q_atof( args[4] ), Q_atof( args[5] ), 
			Q_atof( args[6] ), Q_atof( args[7] ) ,
			color, preserveBounds ? round_none : round_aspect, aspect, flags );

		return;
	}

	if( argc >= 8 )
	{
		color = rgba_t(255,255,255);

		gTouch.AddButton( args[1], args[2], args[3],
			Q_atof( args[4] ), Q_atof( args[5] ), 
			Q_atof( args[6] ), Q_atof( args[7] ),
			color );
		return;
	}
	if( argc >= 4 )
	{
		color = rgba_t(255,255,255);
		gTouch.AddButton( args[1], args[2], args[3], 0.4, 0.4, 0.6, 0.6 );
		return;
	}

	Msg( "Usage: touch_addbutton <name> <texture> <command> [<x1> <y1> <x2> <y2> [ r g b a ] ]\n" );
}

CON_COMMAND( touch_addbutton, "add native touch button" )
{
	AddButtonFromCommand( args );
}

CON_COMMAND( touch_removebutton, "remove native touch button" )
{
	if( args.ArgC() > 1 )
		gTouch.RemoveButton( args[1] );
	else
		Msg( "Usage: touch_removebutton <name>\n" );
}

CON_COMMAND( touch_settexture, "set button texture" )
{
	if( args.ArgC() >= 3 )
	{
		gTouch.SetTexture( args[1], args[2] );
		return;
	}
	Msg( "Usage: touch_settexture <name> <file>\n" );
}

CON_COMMAND( touch_enableedit, "enable button editing mode" )
{
	gTouch.EnableTouchEdit(true);
}

CON_COMMAND( touch_togglevisibilitymode, "toggle visibility editing for individual touch buttons" )
{
	gTouch.ToggleVisibilityEdit();
}

CON_COMMAND( touch_toggleeditgrid, "toggle the touch editor grid guides" )
{
	touch_grid_draw.SetValue( !touch_grid_draw.GetBool() );
}

CON_COMMAND( touch_toggleeditsnap, "toggle touch editor snapping" )
{
	touch_grid_enable.SetValue( !touch_grid_enable.GetBool() );
}

CON_COMMAND( touch_disableedit, "disable button editing mode" )
{
	gTouch.EnableTouchEdit(false);
}

CON_COMMAND( touch_setcolor, "change button color" )
{
	if( args.ArgC() >= 6 )
	{
		rgba_t color( Q_atoi( args[2] ), Q_atoi( args[3] ), Q_atoi( args[4] ), Q_atoi( args[5] ) );
		gTouch.SetColor( args[1], color );
	}
	else
		Msg( "Usage: touch_setcolor <name> <r> <g> <b> <a>\n" );
}

CON_COMMAND( touch_setcommand, "change button command" )
{
	if( args.ArgC() >= 3 )
		gTouch.SetCommand( args[1], args[2] );
	else
		Msg( "Usage: touch_setcommand <name> <command>\n" );
}

CON_COMMAND( touch_setflags, "change button flags" )
{
	if( args.ArgC() >= 3 )
		gTouch.SetFlags( args[1], Q_atoi(args[2]) );
	else
		Msg( "Usage: touch_setflags <name> <flags>\n" );
}

CON_COMMAND( touch_show, "show button" )
{
	if( args.ArgC() >= 2 )
		gTouch.ShowButton( args[1] );
	else
		Msg( "Usage: touch_show <name>\n" );
}

CON_COMMAND( touch_hide, "hide button" )
{
	if( args.ArgC() >= 2 )
		gTouch.HideButton( args[1] );
	else
		Msg( "Usage: touch_hide <name>\n" );
}

CON_COMMAND( touch_list, "list buttons" )
{
	gTouch.ListButtons();
}

CON_COMMAND( touch_removeall, "remove all buttons" )
{
	gTouch.RemoveButtons();
}

CON_COMMAND( touch_writeconfig, "save current config" )
{
	gTouch.WriteConfig();
}


CON_COMMAND( touch_loaddefaults, "generate config from defaults" )
{
	gTouch.ResetToDefaults();
}

CON_COMMAND( touch_setgridcolor, "change grid color" )
{
	if( args.ArgC() >= 5 )
		gTouch.gridcolor = rgba_t( Q_atoi( args[1] ), Q_atoi( args[2] ), Q_atoi( args[3] ), Q_atoi( args[4] ) );
	else
		Msg( "Usage: touch_setgridcolor <r> <g> <b> <a>\n" );
}

CON_COMMAND( touch_reloadconfig, "reload the touch profile" )
{
	gTouch.ReloadConfig();
}

void CTouchControls::GetTouchAccumulators( float *side, float *forward, float *yaw, float *pitch )
{
	*forward = this->forward;
	*side = this->side;
	*pitch = this->pitch;
	*yaw = this->yaw;
	this->yaw = 0.f;
	this->pitch = 0.f;
}

void CTouchControls::GetTouchDelta( float yaw, float pitch, float *dx, float *dy )
{
	// Apply filtering?
	if( touch_filter.GetBool() )
	{
		// Average over last two samples
		*dx = ( yaw + m_flPreviousYaw ) * 0.5f;
		*dy = ( pitch + m_flPreviousPitch ) * 0.5f;
	}
	else
	{
		*dx = yaw;
		*dy = pitch;
	}

	// Latch previous
	m_flPreviousYaw = yaw;
	m_flPreviousPitch = pitch;
}

static bool DefaultSpawnMenuControl( ButtonCode_t key, const char *image, const char *command )
{
	return (key == KEY_F1 && !V_strcmp( image, "touch/spawnmenu_toggle.png" )) ||
		(!V_strcmp( command, "gameui_activate" ) &&
			(!V_strcmp( image, "touch/menu.png" ) || !V_strcmp( image, "vgui/touch/menu" ))) ||
		(!V_strcmp( command, "touch_enableedit" ) &&
			(!V_strcmp( image, "touch/edit.png" ) || !V_strcmp( image, "vgui/touch/settings" )));
}

// The controls use real binding keys so Sandbox and addons receive their
// normal PlayerBindPress and button-up events.
void CTouchControls::UseDefaultButtons( bool migrating )
{
	const rgba_t color( 255, 255, 255, 205 );
	const int locked = TOUCH_FL_NOEDIT;
	if ( !migrating )
	{
		AddButton( "move", "", "_move", 0, 0, 0.5f, 1, color, 0, 1, locked );
		AddButton( "look", "", "_look", 0.5f, 0, 1, 1, color, 0, 1, locked );
	}

	struct DefaultButton
	{
		const char *name;
		const char *texture;
		const char *command;
		ButtonCode_t key;
		float x, y;
		const char *legacyTexture;
		const char *legacyCommand;
	};

	const DefaultButton buttons[] =
	{
		{ "menu",       "touch/menu.png",       "gameui_activate", BUTTON_CODE_NONE, .025f, .04f, "vgui/touch/menu", "gameui_activate" },
		{ "spawnmenu",  "touch/spawnmenu.png",  "", KEY_Q,            .11f, .04f, NULL, NULL },
		{ "undo",       "touch/undo.png",       "", KEY_Z,            .19f, .04f, NULL, NULL },
		{ "spawnmenu_toggle", "touch/spawnmenu_toggle.png", "", KEY_F1, .275f, .04f, NULL, NULL },
		{ "edit",       "touch/edit.png", "touch_enableedit", BUTTON_CODE_NONE, .355f, .04f, NULL, NULL },
		{ "flashlight", "touch/flashlight.png", "", KEY_F,            .90f, .04f, "vgui/touch/flash_light_filled", "impulse 100" },
		{ "invprev",    "touch/invprev.png",    "", MOUSE_WHEEL_UP,   .825f, .23f, "vgui/touch/prev_weap", "invprev" },
		{ "invnext",    "touch/invnext.png",    "", MOUSE_WHEEL_DOWN, .90f, .23f, "vgui/touch/next_weap", "invnext" },
		{ "use",        "touch/use.png",        "", KEY_E,            .90f, .40f, "vgui/touch/use", "+use" },
		{ "attack2",    "touch/attack2.png",    "", MOUSE_RIGHT,      .81f, .55f, "vgui/touch/shoot_alt", "+attack2" },
		{ "attack",     "touch/attack.png",     "", MOUSE_LEFT,       .90f, .59f, "vgui/touch/shoot", "+attack" },
		{ "duck",       "touch/duck.png",       "", KEY_LCONTROL,     .025f, .80f, "vgui/touch/crouch", "+duck" },
		{ "reload",     "touch/reload.png",     "", KEY_R,            .81f, .80f, "vgui/touch/reload", "+reload" },
		{ "jump",       "touch/jump.png",       "", KEY_SPACE,        .90f, .80f, "vgui/touch/jump", "+jump" },
	};
	const float size = .103f * MIN( screen_w, screen_h );
	const float width = clamp( size / screen_w, .035f, .07f );
	const float height = clamp( size / screen_h, .055f, .103f );
	for ( const DefaultButton &button : buttons )
	{
		if ( migrating )
		{
			CTouchButton *old = FindButton( button.name );
			if ( old )
			{
				if ( button.legacyTexture && !V_strcmp( old->texturefile, button.legacyTexture ) &&
					!V_strcmp( old->command, button.legacyCommand ) )
				{
					SetTexture( old->name, button.texture );
					old->showInSpawnMenu = DefaultSpawnMenuControl( button.key, button.texture, button.command );
					if ( button.key != BUTTON_CODE_NONE )
					{
						old->key = button.key;
						old->type = touch_key;
					}
				}
				continue;
			}
			if ( (button.key != KEY_Q && button.key != KEY_Z) || btns.Count() >= kMaxProfileButtons )
				continue;
		}
		AddButton( button.name, button.texture, button.command, button.x, button.y,
			button.x + width, button.y + height, color, 0, 1, 0, button.key, false, true, -1,
			DefaultSpawnMenuControl( button.key, button.texture, button.command ) );
	}
}

bool CTouchControls::AddDefaultSpawnMenuControls()
{
	// Add the new keys only to the default layout when its stock Q control
	// is still identifiable. Preserve bindings, placement and named profiles.
	const CTouchButton *q = FindButton( "spawnmenu" );
	if ( !q || q->key != KEY_Q || V_strcmp( q->texturefile, "touch/spawnmenu.png" ) )
		return false;

	const float size = .103f * MIN( screen_w, screen_h );
	const float width = clamp( size / screen_w, .035f, .07f );
	const float height = clamp( size / screen_h, .055f, .103f );
	const rgba_t color( 255, 255, 255, 205 );
	const float available[][2] = {
		{ .275f, .04f }, { .355f, .04f }, { .435f, .04f }, { .515f, .04f }, { .595f, .04f },
		{ .275f, .16f }, { .355f, .16f }, { .435f, .16f }, { .515f, .16f }, { .595f, .16f },
	};
	auto add = [&]( const char *name, const char *image, const char *command, ButtonCode_t key )
	{
		if ( FindButton( name ) || btns.Count() >= kMaxProfileButtons )
			return false;
		for ( auto it = btns.begin(); it != btns.end(); ++it )
		{
			const CTouchButton *button = *it;
			if ( key != BUTTON_CODE_NONE ? button->key == key : !V_strcmp( button->command, command ) )
				return false;
		}

		for ( const auto &position : available )
		{
			const float left = position[0], top = position[1];
			const float right = left + width, bottom = top + height;
			bool overlaps = false;
			for ( auto it = btns.begin(); it != btns.end(); ++it )
			{
				const CTouchButton *button = *it;
				if ( button->type != touch_move && button->type != touch_look &&
					left < button->x2 && right > button->x1 && top < button->y2 && bottom > button->y1 )
				{
					overlaps = true;
					break;
				}
			}
			if ( overlaps )
				continue;
			AddButton( name, image, command, left, top, right, bottom, color, 0, 1, 0, key,
				false, true, 0, true );
			return true;
		}
		return false;
	};
	const bool addedToggle = add( "spawnmenu_toggle", "touch/spawnmenu_toggle.png", "", KEY_F1 );
	const bool addedEditor = add( "edit", "touch/edit.png", "touch_enableedit", BUTTON_CODE_NONE );
	return addedToggle || addedEditor;
}

bool CTouchControls::UpgradeLegacyButtons( bool legacyCFG )
{
	struct LegacyButton
	{
		const char *name;
		const char *image;
		const char *command;
		const char *replacement;
	};
	const LegacyButton stock[] =
	{
		{ "tduck", "vgui/touch/tduck", ";+duck", "touch/tduck.png" },
		{ "zoom", "vgui/touch/zoom", "+zoom", "touch/zoom.png" },
		{ "speed", "vgui/touch/speed", "+speed", "touch/speed.png" },
		{ "edit", "vgui/touch/settings", "touch_enableedit", "touch/edit.png" },
		{ "loadquick", "vgui/touch/load", "load quick", NULL },
		{ "savequick", "vgui/touch/save", "save quick", NULL },
	};
	bool upgraded = false;
	for ( const LegacyButton &legacy : stock )
	{
		CTouchButton *button = FindButton( legacy.name );
		if ( !button || button->type != touch_command || V_strcmp( button->texturefile, legacy.image ) ||
			V_strcmp( button->command, legacy.command ) )
			continue;

		upgraded = true;
		if ( !legacy.replacement )
		{
			RemoveButton( button->name );
			continue;
		}

		SetTexture( button->name, legacy.replacement );
		if ( legacyCFG )
			button->showInSpawnMenu = DefaultSpawnMenuControl( button->key, button->texturefile, button->command );
		if ( !V_strcmp( legacy.name, "tduck" ) )
		{
			button->type = touch_key;
			button->key = KEY_LCONTROL;
			button->toggle = true;
			button->command[0] = '\0';
		}
	}
	return upgraded;
}

void CTouchControls::ResetToDefaults()
{
	if ( !initialized )
		return;

	if ( IsEditing() )
	{
		state = state_none;
		m_bEditVisibility = false;
	}

	EnsureConfig( false );
	m_bInvalidProfile = false;
	RemoveButtons();
	gridcolor = kEditorGridColor;
	UseDefaultButtons();
	WriteConfig();
}

void CTouchControls::Init()
{
	int wide, tall;
	engine->GetScreenSize( wide, tall );
	screen_w = MAX( 1, wide );
	screen_h = MAX( 1, tall );
	btns.EnsureCapacity( 64 );
	ClearInputState();
	state = state_none;
	m_bEditVisibility = false;
	m_bInvalidProfile = false;
	m_szLoadedProfile[0] = '\0';
	m_flLastPaint = 0;
	gridcolor = kEditorGridColor;
	LevelInit();
	initialized = true;
}

void CTouchControls::LevelInit()
{
	CancelInput();
	m_bCutScene = false;
	m_AlphaDiff = 0;
	m_flHideTouch = 0;
}

void CTouchControls::Shutdown()
{
	RemoveButtons();
	for ( int i = 0; i < textureList.Count(); ++i )
	{
		if ( textureList[i]->id )
			vgui::surface()->DeleteTextureByID( textureList[i]->id );
	}
	textureList.PurgeAndDeleteElements();
	initialized = false;
}

void CTouchControls::RemoveButtons()
{
	CancelInput();
	btns.PurgeAndDeleteElements();
}

CTouchTexture *CTouchControls::FindTexture( const char *name )
{
	if ( !name[0] )
		return NULL;

	for ( int i = 0; i < textureList.Count(); ++i )
	{
		if ( !V_stricmp( textureList[i]->name, name ) )
			return textureList[i];
	}

	CTouchTexture *texture = new CTouchTexture;
	V_strncpy( texture->name, name, sizeof( texture->name ) );
	textureList.AddToTail( texture );
	return texture;
}

int CTouchControls::LoadTexture( CTouchTexture *texture )
{
	if ( !texture )
		return 0;
	if ( texture->loaded )
		return texture->id;

	texture->loaded = true;
	const char *extension = V_GetFileExtension( texture->name );
	if ( extension && !V_stricmp( extension, "png" ) )
	{
		const int maxBytes = 4 * 1024 * 1024;
		const int fileSize = filesystem->Size( texture->name, "GAME" );
		if ( fileSize <= 0 || fileSize > maxBytes )
			return 0;

		CUtlBuffer data;
		if ( !filesystem->ReadFile( texture->name, "GAME", data, maxBytes ) )
			return 0;

		int wide, tall, channels;
		unsigned char *rgba = stbi_load_from_memory( static_cast<const stbi_uc *>( data.Base() ),
			data.TellPut(), &wide, &tall, &channels, 4 );
		if ( !rgba )
			return 0;

		texture->id = vgui::surface()->CreateNewTextureID( true );
		vgui::surface()->DrawSetTextureRGBA( texture->id, rgba, wide, tall, 1, true );
		texture->wide = wide;
		texture->tall = tall;
		stbi_image_free( rgba );
	}
	else
	{
		char material[MAX_PATH];
		V_snprintf( material, sizeof( material ), "materials/%s.vmt", texture->name );
		if ( filesystem->FileExists( material, "GAME" ) )
		{
			texture->id = vgui::surface()->CreateNewTextureID();
			vgui::surface()->DrawSetTextureFile( texture->id, texture->name, 1, false );
		}
	}
	return texture->id;
}

void CTouchControls::ListButtons()
{
	CUtlLinkedList<CTouchButton*>::iterator it;
	for( it = btns.begin(); it != btns.end(); it++ )
	{
		CTouchButton *b = *it;
	
		Msg( "%s %s %s %f %f %f %f %d %d %d %d %d\n",
			b->name, b->texturefile, b->command,
			b->x1, b->y1, b->x2, b->y2,
			b->color.r, b->color.g, b->color.b, b->color.a, b->flags );
	}
}

void CTouchControls::IN_CheckCoords( float *x1, float *y1, float *x2, float *y2  )
{
	const float step = GridStep();
	const float gridX = step / screen_w, gridY = step / screen_h;
	const float minPixels = EditorHandleSize();
	const float wide = clamp( *x2 - *x1, MIN( 1.0f, minPixels / screen_w ), 1.0f );
	const float tall = clamp( *y2 - *y1, MIN( 1.0f, minPixels / screen_h ), 1.0f );
	*x1 = clamp( *x1, 0.0f, 1.0f - wide );
	*y1 = clamp( *y1, 0.0f, 1.0f - tall );
	*x2 = *x1 + wide;
	*y2 = *y1 + tall;

	if ( touch_grid_enable.GetBool() )
	{
		*x1 = clamp( roundf( *x1 / gridX ) * gridX, 0.0f, 1.0f - wide );
		*y1 = clamp( roundf( *y1 / gridY ) * gridY, 0.0f, 1.0f - tall );
		*x2 = clamp( roundf( *x2 / gridX ) * gridX, *x1 + MIN( wide, gridX ), 1.0f );
		*y2 = clamp( roundf( *y2 / gridY ) * gridY, *y1 + MIN( tall, gridY ), 1.0f );
	}
}

float CTouchControls::GridStep() const
{
	return MAX( screen_w / touch_grid_count.GetFloat(), MAX( 16.0f, MIN( screen_w, screen_h ) / 28.0f ) );
}

float CTouchControls::EditorHandleSize() const
{
	return clamp( MIN( screen_w, screen_h ) * .026f, 16.0f, 42.0f );
}

void CTouchControls::Move( float /*frametime*/, CUserCmd *cmd )
{
}

void CTouchControls::IN_Look()
{
}

bool CTouchControls::ButtonIsVisible( const CTouchButton *button ) const
{
	if ( button->flags & TOUCH_FL_HIDE )
		return false;

	const bool multiplayer = gpGlobals->maxClients > 1;
	if ( (button->flags & TOUCH_FL_MP) && !multiplayer )
		return false;
	return !(button->flags & TOUCH_FL_SP) || !multiplayer;
}

void CTouchControls::Frame()
{
	if ( !initialized )
		return;

	if ( !touch_enable.GetBool() || !engine->IsInGame() )
	{
		CancelInput();
		if ( IsEditing() )
			EnableTouchEdit( false );
		return;
	}

	EnsureConfig();
	const bool gameUI = enginevgui->IsGameUIVisible();
	const bool cursor = !IsEditing() && vgui::surface()->IsCursorVisible();
	if ( gameUI || cursor )
		CancelInput( !gameUI );

	C_BasePlayer *pPlayer = C_BasePlayer::GetLocalPlayer();
	m_bCutScene = pPlayer && ((pPlayer->GetFlags() & FL_FROZEN) || g_pIntroData != NULL);
	if ( !pPlayer )
	{
		m_AlphaDiff = 0;
		m_flHideTouch = 0;
	}

	if ( (touch_draw.GetBool() || IsEditing()) && !gameUI )
		Paint();
}

void CTouchControls::PaintEditorGrid()
{
	vgui::ISurface *surface = vgui::surface();
	surface->DrawSetColor( 5, 15, 25, 82 );
	surface->DrawFilledRect( 0, 0, screen_w, screen_h );
	if ( !touch_grid_draw.GetBool() )
		return;

	const float step = GridStep();
	for ( int axis = 0; axis < 2; ++axis )
	{
		const int extent = axis == 0 ? screen_w : screen_h;
		for ( int i = 1; i * step < extent; ++i )
		{
			const int position = int( i * step + .5f );
			const bool major = i % 4 == 0;
			const int alpha = major ? MIN( 255, int( gridcolor.a ) * 2 ) : gridcolor.a;
			if ( major )
			{
				surface->DrawSetColor( 0, 0, 0, 164 );
				if ( axis == 0 )
					surface->DrawLine( position + 1, 0, position + 1, screen_h );
				else
					surface->DrawLine( 0, position + 1, screen_w, position + 1 );
			}
			surface->DrawSetColor( gridcolor.r, gridcolor.g, gridcolor.b, alpha );
			if ( axis == 0 )
				surface->DrawLine( position, 0, position, screen_h );
			else
				surface->DrawLine( 0, position, screen_w, position );
		}
	}
}

float CTouchControls::JoystickRadius() const
{
	return MIN( screen_w, screen_h ) * touch_joystick_size.GetFloat();
}

void CTouchControls::PaintJoystick( const CTouchButton &moveButton, float returnStep )
{
	const bool held = !IsEditing() && move_finger != -1;
	if ( !held )
	{
		m_flJoystickX = Lerp( returnStep, m_flJoystickX, 0.0f );
		m_flJoystickY = Lerp( returnStep, m_flJoystickY, 0.0f );
		m_flJoystickEngagement = Lerp( returnStep, m_flJoystickEngagement, 0.0f );
	}

	const float radius = JoystickRadius();
	const float idleX = Lerp( .39f, moveButton.x1, moveButton.x2 ) * screen_w;
	const float idleY = Lerp( .76f, moveButton.y1, moveButton.y2 ) * screen_h;
	const float activeX = clamp( move_start_x * screen_w, radius, screen_w - radius );
	const float activeY = clamp( move_start_y * screen_h, radius, screen_h - radius );
	const float x = clamp( Lerp( m_flJoystickEngagement, idleX, activeX ), radius, screen_w - radius );
	const float y = clamp( Lerp( m_flJoystickEngagement, idleY, activeY ), radius, screen_h - radius );
	const float travel = radius * .56f;
	const float thumbX = x + m_flJoystickX * travel;
	const float thumbY = y + m_flJoystickY * travel;
	const float thumbRadius = radius * .41f;
	const int baseAlpha = MAX( 45, (held ? 220 : 158) - m_AlphaDiff );
	const int thumbAlpha = MAX( 55, (held ? 255 : 205) - m_AlphaDiff );

	vgui::ISurface *surface = vgui::surface();
	auto drawPart = [&]( const char *image, float centerX, float centerY, float partRadius, int alpha )
	{
		const int texture = LoadTexture( FindTexture( image ) );
		surface->DrawSetColor( 255, 255, 255, alpha );
		if ( texture )
		{
			surface->DrawSetTexture( texture );
			surface->DrawTexturedRect( centerX - partRadius, centerY - partRadius,
				centerX + partRadius, centerY + partRadius );
		}
		else
			surface->DrawOutlinedCircle( centerX, centerY, partRadius, 40 );
	};
	drawPart( "touch/joystick_base.png", x, y, radius, baseAlpha );
	drawPart( "touch/joystick_thumb.png", thumbX, thumbY, thumbRadius, thumbAlpha );
}

void CTouchControls::Paint()
{
	const bool editing = IsEditing();
	const double now = Plat_FloatTime();
	const float animationStep = clamp( float( now - m_flLastPaint ) * 14, 0.0f, 1.0f );
	m_flLastPaint = now;
	vgui::ISurface *surface = vgui::surface();
	const bool spawnMenuVisible = HL2SB_IsSpawnMenuVisible();
	const bool cursorVisible = spawnMenuVisible || surface->IsCursorVisible();
	const bool showAllInSpawnMenu = spawnMenuVisible && !touch_hide_in_spawnmenu.GetBool();
	if ( editing )
		PaintEditorGrid();

	if ( touch_joystick.GetBool() && (editing || !cursorVisible || showAllInSpawnMenu) )
	{
		const CTouchButton *moveButton = NULL;
		for ( auto it = btns.begin(); it != btns.end(); ++it )
		{
			const CTouchButton *button = *it;
			if ( button->type != touch_move || !ButtonIsVisible( button ) )
				continue;
			if ( !moveButton )
				moveButton = button;
			if ( move_finger != -1 && button->finger == move_finger )
			{
				moveButton = button;
				break;
			}
		}
		if ( moveButton )
			PaintJoystick( *moveButton, animationStep );
	}

	for ( auto it = btns.begin(); it != btns.end(); ++it )
	{
		CTouchButton *button = *it;
		const bool region = button->type == touch_move || button->type == touch_look;
		if ( region && (!editing || selection != button) )
			continue;
		const bool visible = ButtonIsVisible( button );
		if ( !editing && cursorVisible && !showAllInSpawnMenu &&
			!(spawnMenuVisible && button->showInSpawnMenu) &&
			!(button->active && button->toggle && button->key == KEY_Q) )
			continue;
		if ( !visible && !editing )
			continue;

		const int left = button->x1 * screen_w, right = button->x2 * screen_w;
		const int top = button->y1 * screen_h, bottom = button->y2 * screen_h;
		if ( editing && (button->flags & TOUCH_FL_CLIENT) && textfont != vgui::INVALID_FONT )
		{
			bool editorControl = false;
			for ( int action = 0; action < ARRAYSIZE( kEditorActions ); ++action )
			{
				if ( V_strcmp( button->name, kEditorActions[action].name ) )
					continue;
				const bool active = (action == 0 && m_bEditVisibility) ||
					(action == 1 && touch_grid_draw.GetBool()) ||
					(action == 2 && touch_grid_enable.GetBool());
				surface->DrawSetColor( active ? Color( 44, 102, 112, 250 ) : Color( 24, 42, 56, 250 ) );
				surface->DrawFilledRect( left, top, right, bottom );
				surface->DrawSetColor( active ? Color( 128, 239, 222, 255 ) : Color( 115, 151, 170, 237 ) );
				surface->DrawOutlinedRect( left, top, right, bottom );
				const wchar_t *label = kEditorActions[action].labels[m_nEditorLanguage];
				int wide, tall;
				surface->GetTextSize( textfont, label, wide, tall );
				surface->DrawSetTextFont( textfont );
				surface->DrawSetTextColor( 238, 253, 255, 255 );
				surface->DrawSetTextPos( (left + right - wide) / 2, (top + bottom - tall) / 2 );
				surface->DrawPrintText( label, V_wcslen( label ) );
				editorControl = true;
				break;
			}
			if ( editorControl )
				continue;
		}
		const bool animate = !editing && touch_button_animation.GetBool() && button->animate;
		const float target = button->active || now < button->pulseUntil ? 1.0f : 0.0f;
		button->pressAmount = animate ? Lerp( animationStep, button->pressAmount, target ) : 0.0f;
		const int insetX = (right - left) * button->pressAmount * .045f;
		const int insetY = (bottom - top) * button->pressAmount * .045f;
		int alpha = button->color.a;
		if ( editing && !visible )
			alpha /= 3;
		else if ( !editing && alpha > MIN_ALPHA_IN_CUTSCENE )
			alpha = MAX( MIN_ALPHA_IN_CUTSCENE, alpha - m_AlphaDiff );
		alpha = Lerp( button->pressAmount * .35f, float( alpha ), 255.0f );

		const int texture = LoadTexture( button->texture );
		if ( texture )
		{
			vgui::surface()->DrawSetTexture( texture );
			vgui::surface()->DrawSetColor( button->color.r, button->color.g, button->color.b, alpha );
			int wide = button->texture->wide, tall = button->texture->tall;
			if ( wide > 0 && tall > 0 )
			{
				const float scale = MIN( float( right - left - 2 * insetX ) / wide,
					float( bottom - top - 2 * insetY ) / tall );
				wide = MAX( 1, int( wide * scale ) );
				tall = MAX( 1, int( tall * scale ) );
				const int x = (left + right - wide) / 2, y = (top + bottom - tall) / 2;
				vgui::surface()->DrawTexturedRect( x, y, x + wide, y + tall );
			}
			else
				vgui::surface()->DrawTexturedRect( left + insetX, top + insetY, right - insetX, bottom - insetY );
		}
		else if ( !region )
		{
			const char *label = button->key != BUTTON_CODE_NONE ?
				inputsystem->ButtonCodeToString( button->key ) : button->name;
			g_pMatSystemSurface->DrawColoredText( textfont, left + 5 + insetX, top + 5 + insetY,
				0, 0, 0, alpha, "%s", label ? label : button->name );
			g_pMatSystemSurface->DrawColoredText( textfont, left + 4 + insetX, top + 4 + insetY,
				245, 252, 255, alpha, "%s", label ? label : button->name );
		}

		if ( editing )
		{
			if ( selection == button )
				surface->DrawSetColor( 156, 255, 226, 255 );
			else if ( !visible )
				surface->DrawSetColor( 255, 142, 120, 190 );
			else
				surface->DrawSetColor( 142, 205, 218, 148 );
			surface->DrawOutlinedRect( left, top, right, bottom );

			if ( selection == button )
			{
				const int handle = MAX( 4, int( EditorHandleSize() * .35f ) );
				surface->DrawOutlinedRect( left - 1, top - 1, right + 1, bottom + 1 );
				surface->DrawFilledRect( right - handle, bottom - handle, right + handle, bottom + handle );
			}
			if ( selection == button || touch_button_info.GetBool() )
				g_pMatSystemSurface->DrawColoredText( textfont, left, bottom,
					245, 252, 255, 245, "%s", button->name );
		}
	}

	if ( m_flHideTouch < gpGlobals->curtime )
	{
		if ( m_bCutScene && m_AlphaDiff < 255 - MIN_ALPHA_IN_CUTSCENE )
			++m_AlphaDiff;
		else if ( !m_bCutScene && m_AlphaDiff > 0 )
			--m_AlphaDiff;
		m_flHideTouch = gpGlobals->curtime + .002f;
	}
}

static bool DefaultLookOnDrag( ButtonCode_t key, const char *command, bool toggle )
{
	if ( toggle )
		return false;
	if ( key != BUTTON_CODE_NONE )
		return key == MOUSE_LEFT || key == MOUSE_RIGHT || key == KEY_LCONTROL ||
			key == KEY_RCONTROL || key == KEY_E || key == KEY_SPACE;
	return !V_stricmp( command, "+attack" ) || !V_stricmp( command, "+attack2" ) ||
		!V_stricmp( command, "+zoom" ) || !V_stricmp( command, "+duck" ) ||
		!V_stricmp( command, "+use" ) || !V_stricmp( command, "+jump" ) ||
		!V_stricmp( command, "+speed" );
}

void CTouchControls::AddButton( const char *name, const char *texture, const char *command,
	float x1, float y1, float x2, float y2, rgba_t color, int round, float aspect, int flags,
	ButtonCode_t key, bool toggle, bool animate, int lookOnDrag, bool showInSpawnMenu )
{
	if ( !name[0] || !IsFinite( x1 ) || !IsFinite( y1 ) || !IsFinite( x2 ) || !IsFinite( y2 ) ||
		!IsFinite( aspect ) || x1 >= x2 || y1 >= y2 )
		return;
	if ( round )
	{
		if ( round == round_aspect )
			y2 = y1 + (x2 - x1) * screen_w / screen_h * aspect;
		IN_CheckCoords( &x1, &y1, &x2, &y2 );
	}
	else
	{
		x1 = clamp( x1, 0.0f, 1.0f );
		y1 = clamp( y1, 0.0f, 1.0f );
		x2 = clamp( x2, 0.0f, 1.0f );
		y2 = clamp( y2, 0.0f, 1.0f );
		if ( x1 >= x2 || y1 >= y2 )
			return;
	}

	CTouchButton *button = new CTouchButton{};
	V_strncpy( button->name, name, sizeof( button->name ) );
	V_strncpy( button->texturefile, texture, sizeof( button->texturefile ) );
	V_strncpy( button->command, command, sizeof( button->command ) );
	button->x1 = x1;
	button->y1 = y1;
	button->x2 = x2;
	button->y2 = y2;
	button->flags = flags;
	button->color = color;
	button->aspect = aspect;
	button->finger = -1;
	button->texture = FindTexture( texture );
	button->key = key;
	button->toggle = toggle;
	button->animate = animate;
	button->lookOnDrag = lookOnDrag < 0 ? DefaultLookOnDrag( key, command, toggle ) : lookOnDrag != 0;
	button->showInSpawnMenu = showInSpawnMenu;

	if ( key != BUTTON_CODE_NONE )
		button->type = touch_key;
	else if ( !V_strcmp( command, "_look" ) )
		button->type = touch_look;
	else if ( !V_strcmp( command, "_move" ) )
		button->type = touch_move;
	else
		button->type = touch_command;

	RemoveButton( button->name );
	btns.AddToTail( button );
}

void CTouchControls::ShowButton( const char *name )
{
	if ( CTouchButton *button = FindButton( name ) )
		button->flags &= ~TOUCH_FL_HIDE;
}

void CTouchControls::HideButton( const char *name )
{
	if ( CTouchButton *button = FindButton( name ) )
		SetFlags( name, button->flags | TOUCH_FL_HIDE );
}

void CTouchControls::SetTexture( const char *name, const char *file )
{
	if ( CTouchButton *button = FindButton( name ) )
	{
		V_strncpy( button->texturefile, file, sizeof( button->texturefile ) );
		button->texture = FindTexture( button->texturefile );
	}
}

void CTouchControls::SetColor( const char *name, rgba_t color )
{
	if ( CTouchButton *button = FindButton( name ) )
		button->color = color;
}

void CTouchControls::SetCommand( const char *name, const char *command )
{
	if ( CTouchButton *button = FindButton( name ) )
		AddButton( button->name, button->texturefile, command, button->x1, button->y1,
			button->x2, button->y2, button->color, 0, button->aspect, button->flags,
			BUTTON_CODE_NONE, button->toggle, button->animate, button->lookOnDrag, button->showInSpawnMenu );
}

void CTouchControls::SetFlags( const char *name, int flags )
{
	if ( CTouchButton *button = FindButton( name ) )
	{
		button->flags = flags;
		if ( !ButtonIsVisible( button ) && (button->finger != -1 || button->active) )
			CancelInput();
	}
}

void CTouchControls::RemoveButton( const char *name )
{
	for ( auto index = btns.Head(); index != btns.InvalidIndex(); index = btns.Next( index ) )
	{
		CTouchButton *button = btns[index];
		if ( V_strcmp( button->name, name ) )
			continue;
		if ( button->active || button->finger != -1 || selection == button )
			CancelInput();
		btns.Remove( index );
		delete button;
		return;
	}
}

CTouchButton *CTouchControls::FindButton( const char *name )
{
	CUtlLinkedList<CTouchButton*>::iterator it;
	for( it = btns.begin(); it != btns.end(); it++ )
	{
		CTouchButton *button = *it;

		if( Q_strncmp( button->name, name, sizeof(button->name)) == 0 )
			return button;
	}
	return NULL;
}

static bool TouchContains( const CTouchButton *button, const touch_event_t &event )
{
	return event.x >= button->x1 && event.x < button->x2 &&
		event.y >= button->y1 && event.y < button->y2;
}

void CTouchControls::ClearInputState()
{
	forward = side = pitch = yaw = 0;
	move_start_x = move_start_y = 0;
	m_flJoystickX = m_flJoystickY = m_flJoystickEngagement = 0;
	look_start_x = look_start_y = 0;
	m_bLookDragging = false;
	m_flPreviousYaw = m_flPreviousPitch = 0;
	look_finger = move_finger = resize_finger = -1;
	selection = NULL;
}

void CTouchControls::SetButtonActive( CTouchButton *button, bool active )
{
	if ( button->active == active )
		return;
	button->active = active;
	if ( active )
		button->pulseUntil = Plat_FloatTime() + .075;

	if ( button->type == touch_key )
	{
		// Multiple buttons can map to one key. Only emit the first down and
		// the last up; the engine separately merges touch and hardware keys.
		for ( auto it = btns.begin(); it != btns.end(); ++it )
		{
			CTouchButton *other = *it;
			if ( other != button && other->key == button->key && other->active )
				return;
		}

		InputEvent_t event = {};
		event.m_nType = active ? IE_TouchButtonPressed : IE_TouchButtonReleased;
		event.m_nTick = inputsystem->GetPollTick();
		event.m_nData = event.m_nData2 = button->key;
		inputsystem->PostUserEvent( event );
		return;
	}

	if ( button->type != touch_command )
		return;

	if ( active )
		engine->ClientCmd_Unrestricted( button->command );
	else if ( button->command[0] == '+' )
	{
		char command[sizeof( button->command )];
		V_snprintf( command, sizeof( command ), "-%s", button->command + 1 );
		engine->ClientCmd_Unrestricted( command );
	}
}

void CTouchControls::CancelInput( bool preserveMenu )
{
	for ( auto it = btns.begin(); it != btns.end(); ++it )
	{
		CTouchButton *button = *it;
		if ( preserveMenu && button->key == KEY_Q && button->active )
			continue;
		SetButtonActive( button, false );
		button->finger = -1;
	}
	ClearInputState();
}

bool CTouchControls::HandleOverlayTouch( const touch_event_t &event )
{
	if ( !touch_enable.GetBool() || !touch_draw.GetBool() || event.type != IE_FingerDown )
		return false;

	const bool spawnMenuVisible = HL2SB_IsSpawnMenuVisible();
	for ( auto index = btns.Tail(); index != btns.InvalidIndex(); index = btns.Previous( index ) )
	{
		CTouchButton *button = btns[index];
		if ( !ButtonIsVisible( button ) || !TouchContains( button, event ) )
			continue;
		if ( button->key == KEY_Q && button->toggle && button->active )
		{
			SetButtonActive( button, false );
			return true;
		}
		if ( spawnMenuVisible && button->showInSpawnMenu &&
			(button->type == touch_key || button->type == touch_command) )
		{
			// An overlay tap consumes this contact. Use the same key-binding
			// events as gameplay and do not turn it into a click through.
			if ( !button->active )
			{
				SetButtonActive( button, true );
				SetButtonActive( button, false );
			}
			return true;
		}
	}
	return false;
}

void CTouchControls::ProcessEvent( touch_event_t *event )
{
	if ( !initialized || !touch_enable.GetBool() )
		return;
	EnsureConfig();

	if ( IsEditing() )
		EditEvent( event );
	else if ( event->type == IE_FingerMotion )
		FingerMotion( event );
	else
		FingerPress( event );
}

void CTouchControls::EditEvent( touch_event_t *event )
{
	if ( event->type == IE_FingerDown )
	{
		// Toolbar controls take precedence over any layout buttons behind them.
		for ( const TouchEditorAction &action : kEditorActions )
		{
			CTouchButton *button = FindButton( action.name );
			if ( button && TouchContains( button, *event ) )
			{
				engine->ClientCmd_Unrestricted( button->command );
				return;
			}
		}

		if ( selection && !m_bEditVisibility && resize_finger == -1 )
		{
			const float radius = EditorHandleSize() * .75f;
			const bool resizeHandle = fabsf( (event->x - selection->x2) * screen_w ) <= radius &&
				fabsf( (event->y - selection->y2) * screen_h ) <= radius;
			if ( resizeHandle || (move_finger != -1 && TouchContains( selection, *event )) )
			{
				if ( move_finger == -1 )
				{
					m_flDragBounds[0] = selection->x1;
					m_flDragBounds[1] = selection->y1;
					m_flDragBounds[2] = selection->x2;
					m_flDragBounds[3] = selection->y2;
				}
				resize_finger = event->fingerid;
				return;
			}
		}
		if ( move_finger != -1 || resize_finger != -1 )
			return;

		for ( auto index = btns.Tail(); index != btns.InvalidIndex(); index = btns.Previous( index ) )
		{
			CTouchButton *button = btns[index];
			if ( (button->flags & (TOUCH_FL_CLIENT | TOUCH_FL_NOEDIT)) || !TouchContains( button, *event ) )
				continue;
			if ( m_bEditVisibility )
			{
				// Visibility mode is persistent even for legacy buttons with
				// old default-show/default-hide flags.
				button->flags &= ~(TOUCH_FL_DEF_SHOW | TOUCH_FL_DEF_HIDE);
				button->flags ^= TOUCH_FL_HIDE;
			}
			else
			{
				move_finger = event->fingerid;
				selection = button;
				m_flDragBounds[0] = button->x1;
				m_flDragBounds[1] = button->y1;
				m_flDragBounds[2] = button->x2;
				m_flDragBounds[3] = button->y2;
			}
			return;
		}
		selection = NULL;
	}
	else if ( event->type == IE_FingerUp )
	{
		if ( event->fingerid == move_finger )
			move_finger = -1;
		else if ( event->fingerid == resize_finger )
			resize_finger = -1;
	}
	else if ( event->type == IE_FingerMotion && selection )
		UpdateEditorDrag( *event );
}

void CTouchControls::UpdateEditorDrag( const touch_event_t &event )
{
	const float gridX = GridStep() / screen_w;
	const float gridY = GridStep() / screen_h;
	const bool snap = touch_grid_enable.GetBool();
	if ( move_finger == event.fingerid )
	{
		m_flDragBounds[0] += event.dx;
		m_flDragBounds[1] += event.dy;
		m_flDragBounds[2] += event.dx;
		m_flDragBounds[3] += event.dy;

		const float width = clamp( m_flDragBounds[2] - m_flDragBounds[0], 0.0f, 1.0f );
		const float height = clamp( m_flDragBounds[3] - m_flDragBounds[1], 0.0f, 1.0f );
		const float x = snap ? roundf( m_flDragBounds[0] / gridX ) * gridX : m_flDragBounds[0];
		const float y = snap ? roundf( m_flDragBounds[1] / gridY ) * gridY : m_flDragBounds[1];
		selection->x1 = clamp( x, 0.0f, 1.0f - width );
		selection->y1 = clamp( y, 0.0f, 1.0f - height );
		selection->x2 = selection->x1 + width;
		selection->y2 = selection->y1 + height;
	}
	else if ( resize_finger == event.fingerid )
	{
		m_flDragBounds[2] += event.dx;
		m_flDragBounds[3] += event.dy;
		const float x = snap ? roundf( m_flDragBounds[2] / gridX ) * gridX : m_flDragBounds[2];
		const float y = snap ? roundf( m_flDragBounds[3] / gridY ) * gridY : m_flDragBounds[3];
		const float minWidth = EditorHandleSize() / screen_w;
		const float minHeight = EditorHandleSize() / screen_h;
		selection->x2 = clamp( x, MIN( 1.0f, selection->x1 + minWidth ), 1.0f );
		selection->y2 = clamp( y, MIN( 1.0f, selection->y1 + minHeight ), 1.0f );
	}
}

void CTouchControls::StartLook( const touch_event_t &event )
{
	look_finger = event.fingerid;
	look_start_x = event.x;
	look_start_y = event.y;
	m_bLookDragging = false;
}

void CTouchControls::UpdateJoystick( const touch_event_t &event )
{
	const float dx = (event.x - move_start_x) * screen_w;
	const float dy = (event.y - move_start_y) * screen_h;
	const float length = sqrtf( dx * dx + dy * dy );
	const float travel = JoystickRadius() * .56f;
	const float deadzone = touch_joystick_deadzone.GetFloat();
	if ( length <= travel * deadzone || length <= 0.0f )
	{
		m_flJoystickX = m_flJoystickY = forward = side = 0;
		return;
	}

	const float magnitude = clamp( (length / travel - deadzone) / (1.0f - deadzone), 0.0f, 1.0f );
	m_flJoystickX = dx / length * magnitude;
	m_flJoystickY = dy / length * magnitude;

	// Keep the old per-axis sensitivity controls while limiting diagonal
	// movement to the same maximum speed as a cardinal direction.
	const float x = m_flJoystickX * .06f / touch_sidezone.GetFloat();
	const float y = m_flJoystickY * .06f / touch_forwardzone.GetFloat();
	const float speed = MAX( 1.0f, sqrtf( x * x + y * y ) );
	side = -x / speed;
	forward = -y / speed;
}

void CTouchControls::FingerMotion( touch_event_t *event )
{
	if ( event->fingerid == move_finger )
	{
		if ( touch_joystick.GetBool() )
			UpdateJoystick( *event );
		else
		{
			forward = clamp( (move_start_y - event->y) / touch_forwardzone.GetFloat(), -1.0f, 1.0f );
			side = clamp( (move_start_x - event->x) / touch_sidezone.GetFloat(), -1.0f, 1.0f );
		}
	}
	else if ( event->fingerid == look_finger )
	{
		float dx = event->x - look_start_x;
		float dy = event->y - look_start_y;
		if ( !m_bLookDragging )
		{
			const float slop = clamp( MIN( screen_w, screen_h ) * .008f, 4.0f, 12.0f );
			const float pixelsX = dx * screen_w, pixelsY = dy * screen_h;
			const float distance = sqrtf( pixelsX * pixelsX + pixelsY * pixelsY );
			if ( distance <= slop )
				return;
			m_bLookDragging = true;
			const float excess = (distance - slop) / distance;
			dx *= excess;
			dy *= excess;
		}
		look_start_x = event->x;
		look_start_y = event->y;
		yaw += dx;
		pitch += dy;
	}
	else if ( look_finger == -1 )
	{
		// A held action can take over from a look finger that lifted. Its
		// current touch position becomes the new origin, so no stale delta
		// from the old owner or this button's original press is applied.
		for ( auto it = btns.begin(); it != btns.end(); ++it )
		{
			const CTouchButton *button = *it;
			if ( button->finger == event->fingerid && button->lookOnDrag &&
				(button->type == touch_command || button->type == touch_key) )
			{
				StartLook( *event );
				break;
			}
		}
	}
}

void CTouchControls::FingerPress( touch_event_t *event )
{
	if ( event->type == IE_FingerUp )
	{
		if ( look_finger == event->fingerid )
		{
			look_finger = -1;
			m_bLookDragging = false;
		}
		for ( auto it = btns.begin(); it != btns.end(); ++it )
		{
			CTouchButton *button = *it;
			if ( button->finger != event->fingerid )
				continue;
			button->finger = -1;
			if ( button->type == touch_move )
			{
				move_finger = -1;
				forward = side = 0;
			}
			else if ( button->type != touch_look && !button->toggle )
				SetButtonActive( button, false );
		}
		return;
	}

	// Draw order defines hit priority. A finger pressing an action should
	// never simultaneously capture the movement or look region underneath.
	for ( auto index = btns.Tail(); index != btns.InvalidIndex(); index = btns.Previous( index ) )
	{
		CTouchButton *button = btns[index];
		if ( !ButtonIsVisible( button ) || !TouchContains( button, *event ) )
			continue;
		if ( button->finger != -1 )
			return;
		if ( button->type == touch_look && look_finger != -1 )
			return;
		if ( button->type == touch_move && move_finger != -1 )
			return;

		button->finger = event->fingerid;
		if ( button->type == touch_move )
		{
			move_start_x = event->x;
			move_start_y = event->y;
			move_finger = event->fingerid;
			m_flJoystickX = m_flJoystickY = 0;
			m_flJoystickEngagement = 1;
		}
		else if ( button->type == touch_look )
			StartLook( *event );
		else
		{
			if ( button->lookOnDrag && look_finger == -1 )
				StartLook( *event );
			SetButtonActive( button, !button->toggle || !button->active );
			if ( button->key == MOUSE_WHEEL_UP || button->key == MOUSE_WHEEL_DOWN )
				SetButtonActive( button, false );
		}
		return;
	}
}

void CTouchControls::EnableTouchEdit( bool enable )
{
	if ( enable == IsEditing() )
		return;
	if ( enable && (!initialized || !touch_enable.GetBool() || !engine->IsInGame()) )
	{
		Msg( "Enable touch and enter a map before opening the touch editor.\n" );
		return;
	}

	CancelInput();
	const int editorFlags = TOUCH_FL_NOEDIT | TOUCH_FL_CLIENT;
	if ( enable )
	{
		if ( HL2SB_IsSpawnMenuVisible() )
			engine->ClientCmd_Unrestricted( "spawnmenu\n" );
		EnsureConfig();
		state = state_edit;
		m_bEditVisibility = false;
		char language[64];
		engine->GetUILanguage( language, sizeof( language ) );
		m_nEditorLanguage = !V_stricmp( language, "schinese" ) ? 1 : (!V_stricmp( language, "tchinese" ) ? 2 : 0);
		for ( int i = 0; i < ARRAYSIZE( kEditorActions ); ++i )
		{
			const TouchEditorAction &action = kEditorActions[i];
			const float left = .14f + i * .18f;
			AddButton( action.name, action.image, action.command, left, .92f, left + .17f, .99f,
				rgba_t( 255, 255, 255 ), 0, 1, editorFlags );
		}
	}
	else
	{
		WriteConfig();
		state = state_none;
		m_bEditVisibility = false;
		for ( const TouchEditorAction &action : kEditorActions )
			RemoveButton( action.name );
	}
}

void CTouchControls::ToggleVisibilityEdit()
{
	if ( IsEditing() )
	{
		m_bEditVisibility = !m_bEditVisibility;
		CancelInput();
	}
}

namespace
{
constexpr int kProfileVersion = 1;
constexpr int kMaxProfileBytes = 128 * 1024;

struct TouchProfileSetting
{
	const char *name;
	ConVar *var;
};

const TouchProfileSetting profileSettings[] =
{
	{ "sensitivity_x", &touch_yaw },
	{ "sensitivity_y", &touch_pitch },
	{ "sensitivity", &touch_sensitivity },
	{ "move_x", &touch_sidezone },
	{ "move_y", &touch_forwardzone },
	{ "virtual_joystick", &touch_joystick },
	{ "joystick_deadzone", &touch_joystick_deadzone },
	{ "joystick_size", &touch_joystick_size },
	{ "hide_in_spawnmenu", &touch_hide_in_spawnmenu },
	{ "grid_size", &touch_grid_count },
	{ "snap_to_grid", &touch_grid_enable },
	{ "show_grid", &touch_grid_draw },
	{ "button_info", &touch_button_info },
	{ "precise_amount", &touch_precise_amount },
	{ "reverse", &touch_reverse },
	{ "filter", &touch_filter },
	{ "acceleration_enabled", &touch_enable_accel },
	{ "acceleration", &touch_accel },
	{ "button_animation", &touch_button_animation },
};

struct TouchProfilePaths
{
	char active[MAX_PATH];
	char legacyJSON[MAX_PATH];
	char legacyCFG[MAX_PATH];
	bool isDefault;
};

TouchProfilePaths GetProfilePaths()
{
	const char *name = touch_config_file.GetString();
	if ( !V_strnicmp( name, "touch/", 6 ) )
		name += 6;
	const char *extension = V_GetFileExtension( name );
	const bool validExtension = extension && (!V_stricmp( extension, "cfg" ) || !V_stricmp( extension, "json" ));
	if ( !validExtension || V_strlen( name ) >= 96 || strstr( name, ".." ) ||
		name[strspn( name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._" )] )
		name = "default.json";

	char base[96];
	V_StripExtension( name, base, sizeof( base ) );
	TouchProfilePaths paths;
	paths.isDefault = !base[0] || !V_stricmp( base, "touch" ) || !V_stricmp( base, "default" );
	V_snprintf( paths.active, sizeof( paths.active ), "touch/%s.json", paths.isDefault ? "default" : base );
	V_snprintf( paths.legacyJSON, sizeof( paths.legacyJSON ), "cfg/%s.json", paths.isDefault ? "touch" : base );
	V_snprintf( paths.legacyCFG, sizeof( paths.legacyCFG ), "cfg/%s.cfg", paths.isDefault ? "touch" : base );
	return paths;
}

bool ReadProfile( const char *path, CUtlBuffer &data )
{
	const unsigned bytes = filesystem->Size( path, "MOD" );
	return bytes > 0 && bytes <= kMaxProfileBytes &&
		filesystem->ReadFile( path, "MOD", data, kMaxProfileBytes ) &&
		data.TellPut() == static_cast<int>( bytes );
}

// KeyValuesJSONParser handles normal JSON tokenization and decoding. Limit
// nesting before invoking its recursive parser on hand-edited input.
bool IsSupportedJSON( const char *start, int size )
{
	bool quoted = false;
	int depth = 0;
	for ( const char *end = start + size; start < end; ++start )
	{
		const char ch = *start;
		if ( !ch )
			return false;
		if ( quoted && ch == '\\' )
		{
			if ( ++start == end )
				return false;
		}
		else if ( ch == '"' )
			quoted = !quoted;
		else if ( !quoted && (ch == '[' || ch == '{') && ++depth > 8 )
			return false;
		else if ( !quoted && (ch == ']' || ch == '}') && --depth < 0 )
			return false;
	}
	return !quoted && !depth;
}

void WriteJSONString( CUtlBuffer &output, const char *str )
{
	output.PutChar( '"' );
	for ( ; *str; ++str )
	{
		const unsigned char ch = *str;
		if ( ch == '"' || ch == '\\' )
		{
			output.PutChar( '\\' );
			output.PutChar( ch );
		}
		else if ( ch < 0x20 )
			output.Printf( "\\u%04x", static_cast<unsigned>( ch ) );
		else
			output.PutChar( ch );
	}
	output.PutChar( '"' );
}

float GetProfileNumber( KeyValues *values, const char *name, float fallback )
{
	const float value = values->GetFloat( name, fallback );
	return IsFinite( value ) ? value : fallback;
}

rgba_t GetProfileColor( KeyValues *value, rgba_t fallback )
{
	if ( !value )
		return fallback;
	return rgba_t( clamp( value->GetInt( "0", fallback.r ), 0, 255 ),
		clamp( value->GetInt( "1", fallback.g ), 0, 255 ),
		clamp( value->GetInt( "2", fallback.b ), 0, 255 ),
		clamp( value->GetInt( "3", fallback.a ), 0, 255 ) );
}

rgba_t UpgradeEditorGridColor( rgba_t color )
{
	// An older release saved its faint red default into every profile.
	if ( color.r == 255 && color.g == 0 && color.b == 0 && color.a == 30 )
		return kEditorGridColor;
	return color;
}
}

bool CTouchControls::LoadJSONProfile( const char *path )
{
	CUtlBuffer data;
	if ( !ReadProfile( path, data ) )
		return false;

	const char *start = static_cast<const char *>( data.Base() );
	int size = data.TellPut();
	if ( size >= 3 && !memcmp( start, "\xef\xbb\xbf", 3 ) )
	{
		start += 3;
		size -= 3;
	}
	if ( !IsSupportedJSON( start, size ) )
		return false;

	KeyValuesJSONParser parser( start, size );
	KeyValues *profile = parser.ParseFile();
	KeyValues::AutoDelete cleanup( profile );
	if ( !profile || profile->GetInt( "version" ) != kProfileVersion )
		return false;
	KeyValues *buttons = profile->FindKey( "buttons" );
	if ( !buttons || buttons->GetDataType() != KeyValues::TYPE_NONE )
		return false;

	// Build the replacement only after validating every entry. An invalid
	// profile falls back to built-in controls and stays on disk for repair.
	CUtlVector<CTouchButton> validated;
	for ( KeyValues *entry = buttons->GetFirstSubKey(); entry; entry = entry->GetNextKey() )
	{
		if ( validated.Count() == kMaxProfileButtons )
			return false;
		KeyValues *bounds = entry->FindKey( "bounds" );
		if ( !bounds )
			return false;

		CTouchButton button = {};
		button.x1 = GetProfileNumber( bounds, "0", -1 );
		button.y1 = GetProfileNumber( bounds, "1", -1 );
		button.x2 = GetProfileNumber( bounds, "2", -1 );
		button.y2 = GetProfileNumber( bounds, "3", -1 );
		if ( button.x1 < 0 || button.y1 < 0 || button.x2 > 1 || button.y2 > 1 ||
			button.x2 <= button.x1 || button.y2 <= button.y1 )
			return false;

		const char *name = entry->GetString( "name" );
		const char *image = entry->GetString( "image" );
		if ( !name[0] || V_strlen( name ) >= sizeof( button.name ) ||
			V_strlen( image ) >= sizeof( button.texturefile ) )
			return false;
		V_strncpy( button.name, name, sizeof( button.name ) );
		V_strncpy( button.texturefile, image, sizeof( button.texturefile ) );

		const char *type = entry->GetString( "type", "command" );
		button.key = BUTTON_CODE_NONE;
		if ( !V_strcmp( type, "key" ) )
		{
			button.key = inputsystem->StringToButtonCode( entry->GetString( "key" ) );
			if ( button.key <= BUTTON_CODE_NONE || button.key >= BUTTON_CODE_LAST )
				return false;
		}
		else if ( !V_strcmp( type, "move" ) || !V_strcmp( type, "look" ) )
			V_strncpy( button.command, !V_strcmp( type, "move" ) ? "_move" : "_look", sizeof( button.command ) );
		else if ( !V_strcmp( type, "command" ) )
		{
			const char *command = entry->GetString( "command" );
			if ( V_strlen( command ) >= sizeof( button.command ) )
				return false;
			V_strncpy( button.command, command, sizeof( button.command ) );
		}
		else
			return false;

		button.color = GetProfileColor( entry->FindKey( "rgba" ), rgba_t( 255, 255, 255 ) );
		button.flags = entry->GetInt( "flags" ) & ~(TOUCH_FL_HIDE | TOUCH_FL_CLIENT);
		if ( !entry->GetBool( "visible", true ) )
			button.flags |= TOUCH_FL_HIDE;
		button.toggle = entry->GetBool( "toggle" );
		button.animate = entry->GetBool( "animate", true );
		button.lookOnDrag = entry->GetBool( "look_on_drag",
			DefaultLookOnDrag( button.key, button.command, button.toggle ) );
		button.showInSpawnMenu = entry->GetBool( "show_in_spawnmenu",
			DefaultSpawnMenuControl( button.key, button.texturefile, button.command ) );

		for ( int i = 0; i < validated.Count(); ++i )
		{
			if ( !V_strcmp( button.name, validated[i].name ) )
				return false;
		}
		validated.AddToTail( button );
	}

	RemoveButtons();
	if ( KeyValues *settings = profile->FindKey( "settings" ) )
	{
		for ( const TouchProfileSetting &setting : profileSettings )
			setting.var->SetValue( GetProfileNumber( settings, setting.name, setting.var->GetFloat() ) );

		gridcolor = UpgradeEditorGridColor( GetProfileColor( settings->FindKey( "grid_rgba" ), gridcolor ) );
	}

	for ( int i = 0; i < validated.Count(); ++i )
	{
		const CTouchButton &button = validated[i];
		AddButton( button.name, button.texturefile, button.command, button.x1, button.y1, button.x2, button.y2,
			button.color, 0, 1, button.flags, button.key, button.toggle, button.animate, button.lookOnDrag,
			button.showInSpawnMenu );
	}
	return true;
}

bool CTouchControls::LoadLegacyProfile( const char *path )
{
	CUtlBuffer data;
	if ( !ReadProfile( path, data ) )
		return false;
	data.PutChar( 0 );

	// Migrate saved layout directives without executing an old console
	// script. The original .cfg remains available for other clients.
	RemoveButtons();
	char *line = static_cast<char *>( data.Base() );
	int buttons = 0;
	while ( line && *line )
	{
		char *next = strchr( line, '\n' );
		if ( next )
			*next++ = 0;
		CCommand args;
		if ( args.Tokenize( line ) && args.ArgC() && V_strncmp( args[0], "//", 2 ) )
		{
			if ( !V_stricmp( args[0], "touch_addbutton" ) && args.ArgC() >= 4 && buttons < kMaxProfileButtons )
			{
				AddButtonFromCommand( args, true );
				++buttons;
			}
			else if ( !V_stricmp( args[0], "touch_removeall" ) )
			{
				RemoveButtons();
				buttons = 0;
			}
			else if ( !V_stricmp( args[0], "touch_setgridcolor" ) && args.ArgC() >= 5 )
				gridcolor = rgba_t( clamp( atoi( args[1] ), 0, 255 ), clamp( atoi( args[2] ), 0, 255 ),
					clamp( atoi( args[3] ), 0, 255 ), clamp( atoi( args[4] ), 0, 255 ) );
			else if ( args.ArgC() == 2 )
			{
				for ( const TouchProfileSetting &setting : profileSettings )
				{
					if ( !V_stricmp( args[0], setting.var->GetName() ) )
						setting.var->SetValue( args[1] );
				}
			}
		}
		line = next;
	}
	gridcolor = UpgradeEditorGridColor( gridcolor );
	return !btns.IsEmpty();
}

void CTouchControls::EnsureConfig( bool createMissingProfile )
{
	const TouchProfilePaths paths = GetProfilePaths();
	if ( m_szLoadedProfile[0] && (IsEditing() || !V_strcmp( paths.active, m_szLoadedProfile )) )
		return;

	V_strncpy( m_szLoadedProfile, paths.active, sizeof( m_szLoadedProfile ) );
	m_bInvalidProfile = false;
	gridcolor = kEditorGridColor;

	const bool hasCurrentProfile = filesystem->FileExists( paths.active, "MOD" );
	const char *json = paths.active;
	if ( !hasCurrentProfile )
	{
		json = paths.legacyJSON;
		if ( paths.isDefault && !filesystem->FileExists( json, "MOD" ) )
			json = "cfg/default.json";
	}
	if ( hasCurrentProfile || filesystem->FileExists( json, "MOD" ) )
	{
		if ( LoadJSONProfile( json ) )
		{
			const bool upgraded = UpgradeLegacyButtons();
			const bool addedMenu = paths.isDefault && AddDefaultSpawnMenuControls();
			if ( (!hasCurrentProfile || upgraded || addedMenu) && createMissingProfile )
				WriteConfig();
			return;
		}
		m_bInvalidProfile = true;
		Warning( "Could not load touch profile %s. Using the built-in layout.\n", json );
	}
	else if ( LoadLegacyProfile( paths.legacyCFG ) ||
		(paths.isDefault && (LoadLegacyProfile( "cfg/default.cfg" ) || LoadLegacyProfile( "cfg/touch_default.cfg" ))) )
	{
		UseDefaultButtons( true );
		UpgradeLegacyButtons( true );
		if ( paths.isDefault )
			AddDefaultSpawnMenuControls();
		if ( createMissingProfile )
			WriteConfig();
		return;
	}

	RemoveButtons();
	UseDefaultButtons();
	if ( createMissingProfile && !m_bInvalidProfile )
		WriteConfig();
}

void CTouchControls::ReloadConfig()
{
	if ( !initialized || IsEditing() )
		return;
	m_szLoadedProfile[0] = '\0';
	EnsureConfig();
}

void CTouchControls::WriteConfig()
{
	if ( !initialized || CommandLine()->FindParm( "-nowriteconfig" ) )
		return;

	// The Options dialog applies cvars before asking us to save. If this is
	// the first time touch is enabled, retain those just-applied values
	// while loading the layout from an existing profile.
	if ( !m_szLoadedProfile[0] || (!IsEditing() && V_strcmp( m_szLoadedProfile, GetProfilePaths().active )) )
	{
		float values[ARRAYSIZE( profileSettings )];
		for ( int i = 0; i < ARRAYSIZE( profileSettings ); ++i )
			values[i] = profileSettings[i].var->GetFloat();
		EnsureConfig( false );
		for ( int i = 0; i < ARRAYSIZE( profileSettings ); ++i )
			profileSettings[i].var->SetValue( values[i] );
	}
	if ( m_bInvalidProfile )
		return;

	CUtlBuffer json( 0, 0, CUtlBuffer::TEXT_BUFFER );
	json.Printf( "{\n  \"version\": %d,\n  \"settings\": {\n", kProfileVersion );
	for ( const TouchProfileSetting &setting : profileSettings )
		json.Printf( "    \"%s\": %.9g,\n", setting.name, setting.var->GetFloat() );
	json.Printf( "    \"grid_rgba\": [%d, %d, %d, %d]\n  },\n  \"buttons\": [",
		gridcolor.r, gridcolor.g, gridcolor.b, gridcolor.a );

	bool first = true;
	for ( auto it = btns.begin(); it != btns.end(); ++it )
	{
		const CTouchButton *button = *it;
		if ( button->flags & TOUCH_FL_CLIENT )
			continue;

		json.Printf( first ? "\n    {\"name\": " : ",\n    {\"name\": " );
		first = false;
		WriteJSONString( json, button->name );

		if ( button->type == touch_key )
		{
			json.PutString( ", \"type\": \"key\", \"key\": " );
			WriteJSONString( json, inputsystem->ButtonCodeToString( button->key ) );
		}
		else if ( button->type == touch_move )
			json.PutString( ", \"type\": \"move\"" );
		else if ( button->type == touch_look )
			json.PutString( ", \"type\": \"look\"" );
		else
		{
			json.PutString( ", \"type\": \"command\", \"command\": " );
			WriteJSONString( json, button->command );
		}
		json.PutString( ", \"image\": " );
		WriteJSONString( json, button->texturefile );

		const int flags = button->flags & ~TOUCH_FL_HIDE;
		json.Printf( ", \"bounds\": [%.9g, %.9g, %.9g, %.9g], \"rgba\": [%d, %d, %d, %d], "
			"\"flags\": %d, \"visible\": %s, \"toggle\": %s, \"animate\": %s, \"look_on_drag\": %s, "
			"\"show_in_spawnmenu\": %s}",
			button->x1, button->y1, button->x2, button->y2, button->color.r, button->color.g,
			button->color.b, button->color.a, flags, (button->flags & TOUCH_FL_HIDE) ? "false" : "true",
			button->toggle ? "true" : "false", button->animate ? "true" : "false",
			button->lookOnDrag ? "true" : "false", button->showInSpawnMenu ? "true" : "false" );
	}
	json.PutString( "\n  ]\n}\n" );

	filesystem->CreateDirHierarchy( "touch", "MOD" );
	const char *path = m_szLoadedProfile;
	char pending[MAX_PATH], backup[MAX_PATH];
	V_snprintf( pending, sizeof( pending ), "%s.new", path );
	V_snprintf( backup, sizeof( backup ), "%s.bak", path );
	if ( !filesystem->WriteFile( pending, "MOD", json ) )
	{
		Warning( "Could not write touch profile %s.\n", path );
		return;
	}

	const bool existing = filesystem->FileExists( path, "MOD" );
	if ( existing )
	{
		filesystem->RemoveFile( backup, "MOD" );
		if ( !filesystem->RenameFile( path, backup, "MOD" ) )
		{
			Warning( "Could not back up touch profile %s.\n", path );
			filesystem->RemoveFile( pending, "MOD" );
			return;
		}
	}
	if ( !filesystem->RenameFile( pending, path, "MOD" ) )
	{
		if ( existing )
			filesystem->RenameFile( backup, path, "MOD" );
		Warning( "Could not replace touch profile %s.\n", path );
	}
}
