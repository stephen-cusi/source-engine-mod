//========= Copyright Valve Corporation, All rights reserved. ============//

#ifndef OPTIONS_SUB_TOUCH_H
#define OPTIONS_SUB_TOUCH_H
#ifdef _WIN32
#pragma once
#endif

#include <vgui_controls/PropertyPage.h>

namespace vgui
{
	class Button;
	class CheckButton;
	class Label;
	class Slider;
}

class COptionsSubTouch : public vgui::PropertyPage
{
	DECLARE_CLASS_SIMPLE( COptionsSubTouch, vgui::PropertyPage );

public:
	explicit COptionsSubTouch( vgui::Panel *parent );

	void OnResetData() override;
	void OnApplyChanges() override;
	bool CanEditLayout() const;

protected:
	void PerformLayout() override;
	void OnThink() override;

	MESSAGE_FUNC( OnToggleChanged, "CheckButtonChecked" );
	MESSAGE_FUNC( OnSliderMoved, "SliderMoved" );

private:
	enum Toggle
	{
		TouchEnabled,
		DrawButtons,
		AnimateButtons,
		ReverseTouch,
		FilterTouch,
		AccelerateTouch,
		ToggleCount
	};

	enum Sensitivity
	{
		LookSensitivity,
		HorizontalSensitivity,
		VerticalSensitivity,
		AccelerationExponent,
		SensitivityCount
	};

	void UpdateSliderValues();

	vgui::CheckButton *m_pToggles[ToggleCount];
	bool m_bInitialToggles[ToggleCount];

	vgui::Slider *m_pSliders[SensitivityCount];
	vgui::Label *m_pSliderLabels[SensitivityCount];
	vgui::Label *m_pSliderValues[SensitivityCount];
	int m_nInitialSliders[SensitivityCount];

	vgui::Button *m_pEditLayout;
	vgui::Label *m_pEditHint;
};

#endif // OPTIONS_SUB_TOUCH_H
