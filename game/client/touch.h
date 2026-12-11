#pragma once

#include "utllinkedlist.h"
#include "vgui/ISurface.h"
#include "vgui/VGUI.h"
#include <vgui_controls/Panel.h>
#include "cbase.h"
#include "kbutton.h"
#include "usercmd.h"
#include "inputsystem/ButtonCode.h"

extern ConVar touch_enable;

#define CMD_SIZE 64

#define TOUCH_FL_HIDE                   (1U << 0)
#define TOUCH_FL_NOEDIT                 (1U << 1)
#define TOUCH_FL_CLIENT                 (1U << 2)
#define TOUCH_FL_MP                             (1U << 3)
#define TOUCH_FL_SP                             (1U << 4)
#define TOUCH_FL_DEF_SHOW               (1U << 5)
#define TOUCH_FL_DEF_HIDE               (1U << 6)
#define TOUCH_FL_DRAW_ADDITIVE  (1U << 7)
#define TOUCH_FL_STROKE                 (1U << 8)
#define TOUCH_FL_PRECISION              (1U << 9)

enum ETouchButtonType
{
	touch_command = 0, // Tap button
	touch_move,    // Like a joystick stick.
	touch_joy,     // Like a joystick stick, centered.
	touch_dpad,    // Only two directions.
	touch_look,     // Like a touchpad.
	touch_key
};

enum ETouchState
{
	state_none = 0,
	state_edit,
	state_edit_move
};

enum ETouchRound
{
	round_none = 0,
	round_grid,
	round_aspect
};

struct rgba_t
{
	rgba_t(	unsigned char r, unsigned char g, unsigned char b, unsigned char a = 255 ) : r( r ), g( g ), b( b ), a( a ) { }
	rgba_t() : r( 0 ), g( 0 ), b( 0 ), a( 0 ) { }
	rgba_t( unsigned char *x ) : r( x[0] ), g( x[1] ), b( x[2] ), a( x[3] ) { }

	operator unsigned char*() { return &r; }

	unsigned char r, g, b, a; 
};

struct event_clientcmd_t
{
	char buf[CMD_SIZE];
};

struct event_s
{
	int type;
	float x,y,dx,dy;
	int fingerid;
} typedef touch_event_t;


struct CTouchTexture
{
	int id = 0;
	int wide = 0, tall = 0;
	bool loaded = false;
	char name[256];
};

class CTouchButton
{
public:
	// Touch button type: tap, stick or slider
	ETouchButtonType type;

	// Field of button in pixels
	float x1, y1, x2, y2;

	rgba_t color;
	char texturefile[256];
	char command[256];
	char name[32];
	int finger;
	int flags;
	float fade;
	float fadespeed;
	float fadeend;
	float aspect;
	CTouchTexture* texture;
	ButtonCode_t key;
	bool toggle;
	bool animate;
	bool lookOnDrag;
	bool showInSpawnMenu;
	bool active;
	float pressAmount;
	double pulseUntil;
};

class CTouchPanel : public vgui::Panel
{
	DECLARE_CLASS_SIMPLE( CTouchPanel, vgui::Panel );

public:
	CTouchPanel( vgui::VPANEL parent );
	virtual			~CTouchPanel( void ) {};
	virtual void	Paint();
	virtual void    ApplySchemeSettings(vgui::IScheme *pScheme);

protected:
	MESSAGE_FUNC_INT_INT( OnScreenSizeChanged, "OnScreenSizeChanged", oldwide, oldtall );
};

abstract_class ITouchPanel
{
public:
	virtual void		Create( vgui::VPANEL parent ) = 0;
	virtual void		Destroy( void ) = 0;
};

class VTouchPanel : public ITouchPanel
{
private:
	CTouchPanel *touchPanel;
public:
	VTouchPanel( void )
	{
		touchPanel = NULL;
	}

	void Create( vgui::VPANEL parent )
	{
		touchPanel = new CTouchPanel( parent );
	}

	void Destroy( void )
	{
		if ( touchPanel )
		{
			touchPanel->SetParent( (vgui::Panel *)NULL );
			touchPanel->MarkForDeletion();
			touchPanel = NULL;
		}
	}
};

class CTouchControls
{
public:
	void Init( );
	void LevelInit( );
	void Shutdown( );

	void Paint( );
	void Frame( );

	void AddButton( const char *name, const char *texturefile, const char *command, float x1, float y1, float x2, float y2, rgba_t color = rgba_t(255, 255, 255, 255), int round = 2, float aspect = 1.f, int flags = 0, ButtonCode_t key = BUTTON_CODE_NONE, bool toggle = false, bool animate = true, int lookOnDrag = -1, bool showInSpawnMenu = false );
	void RemoveButton( const char *name );
	void ResetToDefaults();
	void HideButton( const char *name );
	void ShowButton( const char *name );
	void ListButtons();
	void RemoveButtons();

	CTouchButton *FindButton( const char *name );
	void SetTexture( const char *name, const char *file );
	void SetColor( const char *name, rgba_t color );
	void SetCommand( const char *name, const char *cmd );
	void SetFlags( const char *name, int flags );
	void WriteConfig();
	void ReloadConfig();

	void IN_CheckCoords( float *x1, float *y1, float *x2, float *y2  );
	void InitGrid();

	void Move( float frametime, CUserCmd *cmd );
	void IN_Look( );

	void ProcessEvent( touch_event_t *ev );
	void FingerPress( touch_event_t *ev );
	void FingerMotion( touch_event_t *ev );
	void GetTouchAccumulators( float *forward, float *side, float *yaw, float *pitch );
	void GetTouchDelta( float yaw, float pitch, float *dx, float *dy );
	void EditEvent( touch_event_t *ev );
	void EnableTouchEdit(bool enable);
	void ToggleVisibilityEdit();
	void SetTextFont( vgui::HFont font ) { textfont = font; }
	bool IsEditing() const { return state == state_edit; }
	bool HandleOverlayTouch( const touch_event_t &event );
	void CancelInput( bool preserveToggle = false );

	CTouchPanel *touchPanel;
	float screen_h, screen_w;
	float forward, side;
	float yaw, pitch;
	rgba_t gridcolor;

private:
	bool initialized = false;
	void EnsureConfig( bool createMissingProfile = true );
	void ClearInputState();
	void UseDefaultButtons( bool migrating = false );
	bool UpgradeLegacyButtons( bool legacyCFG = false );
	bool AddDefaultSpawnMenuControls();
	bool LoadJSONProfile( const char *path );
	bool LoadLegacyProfile( const char *path );
	CTouchTexture *FindTexture( const char *name );
	int LoadTexture( CTouchTexture *texture );
	void SetButtonActive( CTouchButton *button, bool active );
	bool ButtonIsVisible( const CTouchButton *button ) const;
	float GridStep() const;
	float EditorHandleSize() const;
	void PaintEditorGrid();
	void PaintJoystick( const CTouchButton &moveButton, float returnStep );
	void UpdateEditorDrag( const touch_event_t &event );
	void UpdateJoystick( const touch_event_t &event );
	float JoystickRadius() const;
	void StartLook( const touch_event_t &event );
	ETouchState state;
	CUtlLinkedList<CTouchButton*> btns;
	CUtlVector<CTouchTexture*> textureList;

	int look_finger, move_finger;

	float move_start_x, move_start_y;
	float m_flJoystickX, m_flJoystickY, m_flJoystickEngagement;
	float look_start_x, look_start_y;
	bool m_bLookDragging;
	float m_flPreviousYaw, m_flPreviousPitch;

	// editing
	CTouchButton *selection;
	float m_flDragBounds[4];
	int resize_finger;
	char m_szLoadedProfile[MAX_PATH];
	bool m_bEditVisibility;
	bool m_bInvalidProfile;
	int m_nEditorLanguage;
	vgui::HFont textfont = vgui::INVALID_FONT;
	double m_flLastPaint;

	bool m_bCutScene;
	float m_flHideTouch;
	int m_AlphaDiff;
};

extern CTouchControls gTouch;
extern VTouchPanel *touch_panel;
