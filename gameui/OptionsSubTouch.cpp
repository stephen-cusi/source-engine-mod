//========= Copyright Valve Corporation, All rights reserved. ============//

#include "OptionsSubTouch.h"

#include "EngineInterface.h"
#include "GameUI_Interface.h"
#include "tier1/KeyValues.h"
#include "tier1/convar.h"
#include "tier1/strtools.h"
#include "tier3/tier3.h"
#include "vgui/ILocalize.h"
#include "vgui/IScheme.h"
#include "vgui_controls/Button.h"
#include "vgui_controls/CheckButton.h"
#include "vgui_controls/Label.h"
#include "vgui_controls/Slider.h"

#include "tier0/memdbgon.h"

using namespace vgui;

namespace
{
const struct ToggleSetting
{
	const char *cvar;
	const char *label;
} s_ToggleSettings[] = {
	{ "touch_enable", "#HL2SB_Touch_Enable" },
	{ "touch_draw", "#HL2SB_Touch_Draw" },
	{ "touch_button_animation", "#HL2SB_Touch_Animate" },
	{ "touch_reverse", "#HL2SB_Touch_Reverse" },
	{ "touch_filter", "#HL2SB_Touch_Filter" },
	{ "touch_enable_accel", "#HL2SB_Touch_Accelerate" },
};

const struct SliderSetting
{
	const char *cvar;
	const char *label;
	int minimum;
	int maximum;
	float scale;
	const char *valueFormat;
} s_SliderSettings[] = {
	{ "touch_sensitivity", "#HL2SB_Touch_Sensitivity", 10, 600, 100.0f, "%.2f" },
	{ "touch_yaw", "#HL2SB_Touch_Horizontal", 0, 300, 1.0f, "%.0f" },
	{ "touch_pitch", "#HL2SB_Touch_Vertical", 0, 300, 1.0f, "%.0f" },
	{ "touch_accel", "#HL2SB_Touch_Exponent", 100, 150, 100.0f, "%.2f" },
};

void RegisterTouchLocalization()
{
	char language[64];
	engine->GetUILanguage( language, sizeof( language ) );
	const bool simplified = !Q_stricmp( language, "schinese" );
	const bool traditional = !Q_stricmp( language, "tchinese" );
	struct
	{
		const char *token;
		wchar_t english[80];
		wchar_t simplified[80];
		wchar_t traditional[80];
	} translations[] = {
		{ "HL2SB_Touch", L"Touch", L"\u89e6\u6478", L"\u89f8\u63a7" },
		{ "HL2SB_Touch_Enable", L"Enable touch controls", L"\u542f\u7528\u89e6\u63a7", L"\u555f\u7528\u89f8\u63a7" },
		{ "HL2SB_Touch_Draw", L"Show on-screen buttons", L"\u663e\u793a\u5c4f\u5e55\u6309\u952e", L"\u986f\u793a\u87a2\u5e55\u6309\u9375" },
		{ "HL2SB_Touch_Animate", L"Animate button presses", L"\u64ad\u653e\u6309\u952e\u52a8\u753b", L"\u64ad\u653e\u6309\u9375\u52d5\u756b" },
		{ "HL2SB_Touch_Reverse", L"Reverse look", L"\u53cd\u8f6c\u89c6\u89d2", L"\u53cd\u8f49\u8996\u89d2" },
		{ "HL2SB_Touch_Filter", L"Smooth look", L"\u5e73\u6ed1\u89c6\u89d2", L"\u5e73\u6ed1\u8996\u89d2" },
		{ "HL2SB_Touch_Accelerate", L"Enable look acceleration", L"\u542f\u7528\u89c6\u89d2\u52a0\u901f", L"\u555f\u7528\u8996\u89d2\u52a0\u901f" },
		{ "HL2SB_Touch_Sensitivity", L"Overall sensitivity", L"\u603b\u4f53\u7075\u654f\u5ea6", L"\u6574\u9ad4\u9748\u654f\u5ea6" },
		{ "HL2SB_Touch_Horizontal", L"Horizontal sensitivity (X)", L"\u6c34\u5e73\u7075\u654f\u5ea6 (X)", L"\u6c34\u5e73\u9748\u654f\u5ea6 (X)" },
		{ "HL2SB_Touch_Vertical", L"Vertical sensitivity (Y)", L"\u5782\u76f4\u7075\u654f\u5ea6 (Y)", L"\u5782\u76f4\u9748\u654f\u5ea6 (Y)" },
		{ "HL2SB_Touch_Exponent", L"Acceleration exponent", L"\u52a0\u901f\u6307\u6570", L"\u52a0\u901f\u6307\u6578" },
		{ "HL2SB_Touch_Edit", L"Apply and edit layout", L"\u5e94\u7528\u5e76\u7f16\u8f91\u5e03\u5c40", L"\u5957\u7528\u4e26\u7de8\u8f2f\u914d\u7f6e" },
		{ "HL2SB_Touch_EditHint", L"Open a map and enable touch and on-screen buttons to edit the layout.",
			L"\u8bf7\u5148\u8fdb\u5165\u5730\u56fe\uff0c\u5e76\u542f\u7528\u89e6\u63a7\u548c\u5c4f\u5e55\u6309\u952e\u3002",
			L"\u8acb\u5148\u9032\u5165\u5730\u5716\uff0c\u4e26\u555f\u7528\u89f8\u63a7\u8207\u87a2\u5e55\u6309\u9375\u3002" },
	};
	for ( auto &entry : translations )
	{
		if ( !g_pVGuiLocalize->Find( entry.token ) )
		{
			wchar_t *label = simplified ? entry.simplified : ( traditional ? entry.traditional : entry.english );
			g_pVGuiLocalize->AddString( entry.token, label, "" );
		}
	}
}
}

COptionsSubTouch::COptionsSubTouch( Panel *parent )
	: PropertyPage( parent, "OptionsSubTouch" )
{
	RegisterTouchLocalization();
	static_assert( ARRAYSIZE( s_ToggleSettings ) == ToggleCount, "Touch toggle count must match" );
	static_assert( ARRAYSIZE( s_SliderSettings ) == SensitivityCount, "Touch slider count must match" );

	int tab = 1;
	for ( int i = 0; i < ToggleCount; ++i )
	{
		const auto &setting = s_ToggleSettings[i];
		m_pToggles[i] = new CheckButton( this, setting.cvar, setting.label );
		m_pToggles[i]->AddActionSignalTarget( this );
		m_pToggles[i]->SetTabPosition( tab++ );
	}

	for ( int i = 0; i < SensitivityCount; ++i )
	{
		const auto &setting = s_SliderSettings[i];
		m_pSliderLabels[i] = new Label( this, nullptr, setting.label );
		m_pSliders[i] = new Slider( this, setting.cvar );
		m_pSliders[i]->SetRange( setting.minimum, setting.maximum );
		m_pSliders[i]->SetNumTicks( 5 );
		m_pSliders[i]->SetDragOnRepositionNob( true );
		m_pSliders[i]->AddActionSignalTarget( this );
		m_pSliders[i]->SetTabPosition( tab++ );
		m_pSliderValues[i] = new Label( this, nullptr, "" );
		m_pSliderValues[i]->SetContentAlignment( Label::a_east );
	}

	m_pEditLayout = new Button( this, "EditTouchLayout", "#HL2SB_Touch_Edit", parent, "EditTouchLayout" );
	m_pEditLayout->SetTabPosition( tab );
	m_pEditHint = new Label( this, "EditTouchHint", "#HL2SB_Touch_EditHint" );
	m_pEditHint->SetWrap( true );
	m_pEditHint->SetContentAlignment( Label::a_northwest );
	OnResetData();
}

void COptionsSubTouch::PerformLayout()
{
	BaseClass::PerformLayout();

	auto scale = [this]( int value )
	{
		return IsProportional() ? scheme()->GetProportionalScaledValueEx( GetScheme(), value ) : value;
	};

	const int inset = scale( 18 );
	const int contentWidth = GetWide() - 2 * inset;
	const int columnWidth = contentWidth / 2;
	for ( int i = 0; i < ToggleCount; ++i )
	{
		const int x = inset + ( i % 2 ) * columnWidth;
		const int y = scale( 12 + ( i / 2 ) * 27 );
		m_pToggles[i]->SetBounds( x, y, columnWidth - scale( 6 ), scale( 25 ) );
	}

	const int valueWidth = scale( 40 );
	const int captionWidth = scale( 160 );
	const int sliderWidth = MAX( 0, contentWidth - captionWidth - valueWidth - scale( 8 ) );
	for ( int i = 0; i < SensitivityCount; ++i )
	{
		const int y = scale( 102 + i * 33 );
		m_pSliderLabels[i]->SetBounds( inset, y, captionWidth, scale( 26 ) );
		m_pSliders[i]->SetBounds( inset + captionWidth, y, sliderWidth, scale( 26 ) );
		m_pSliderValues[i]->SetBounds( GetWide() - inset - valueWidth, y, valueWidth, scale( 26 ) );
	}

	m_pEditLayout->SetBounds( inset, scale( 244 ), scale( 160 ), scale( 28 ) );
	m_pEditHint->SetBounds( inset, scale( 279 ), contentWidth, scale( 36 ) );
}

void COptionsSubTouch::OnResetData()
{
	for ( int i = 0; i < ToggleCount; ++i )
	{
		ConVarRef setting( s_ToggleSettings[i].cvar, true );
		const bool enabled = setting.IsValid() && setting.GetBool();
		m_bInitialToggles[i] = enabled;
		m_pToggles[i]->SetEnabled( setting.IsValid() );
		m_pToggles[i]->SetSilentMode( true );
		m_pToggles[i]->SetSelected( enabled );
		m_pToggles[i]->SetSilentMode( false );
	}

	for ( int i = 0; i < SensitivityCount; ++i )
	{
		const auto &slider = s_SliderSettings[i];
		ConVarRef setting( slider.cvar, true );
		const float scaled = setting.IsValid() ? setting.GetFloat() * slider.scale : slider.minimum;
		int value = slider.minimum;
		if ( scaled >= slider.maximum )
			value = slider.maximum;
		else if ( scaled > slider.minimum )
			value = static_cast<int>( scaled + 0.5f );
		m_nInitialSliders[i] = value;
		m_pSliders[i]->SetEnabled( setting.IsValid() );
		m_pSliders[i]->SetValue( value, false );
	}

	UpdateSliderValues();
	OnThink();
}

void COptionsSubTouch::OnApplyChanges()
{
	bool changed = false;
	for ( int i = 0; i < ToggleCount; ++i )
	{
		ConVarRef setting( s_ToggleSettings[i].cvar, true );
		const bool enabled = m_pToggles[i]->IsSelected();
		if ( setting.IsValid() && enabled != m_bInitialToggles[i] )
		{
			setting.SetValue( enabled );
			changed = true;
		}
	}
	for ( int i = 0; i < SensitivityCount; ++i )
	{
		const auto &slider = s_SliderSettings[i];
		ConVarRef setting( slider.cvar, true );
		const int value = m_pSliders[i]->GetValue();
		if ( setting.IsValid() && value != m_nInitialSliders[i] )
		{
			setting.SetValue( value / slider.scale );
			changed = true;
		}
	}

	if ( changed )
		engine->ClientCmd_Unrestricted( "touch_writeconfig\n" );
	OnResetData();
}

bool COptionsSubTouch::CanEditLayout() const
{
	return GameUI().IsInLevel() && m_pToggles[TouchEnabled]->IsSelected() && m_pToggles[DrawButtons]->IsSelected();
}

void COptionsSubTouch::OnThink()
{
	BaseClass::OnThink();
	const bool canEdit = CanEditLayout();
	m_pEditLayout->SetEnabled( canEdit );
	m_pEditHint->SetVisible( !canEdit );
}

void COptionsSubTouch::OnToggleChanged()
{
	UpdateSliderValues();
	PostActionSignal( new KeyValues( "ApplyButtonEnable" ) );
}

void COptionsSubTouch::OnSliderMoved()
{
	UpdateSliderValues();
	PostActionSignal( new KeyValues( "ApplyButtonEnable" ) );
}

void COptionsSubTouch::UpdateSliderValues()
{
	m_pSliders[AccelerationExponent]->SetEnabled( m_pToggles[AccelerateTouch]->IsSelected() );
	for ( int i = 0; i < SensitivityCount; ++i )
	{
		const auto &slider = s_SliderSettings[i];
		char value[24];
		Q_snprintf( value, sizeof( value ), slider.valueFormat, m_pSliders[i]->GetValue() / slider.scale );
		m_pSliderValues[i]->SetText( value );
	}
}
