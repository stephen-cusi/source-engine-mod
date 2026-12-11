#ifndef INPUTSYSTEM_TOUCHINPUTEVENTS_H
#define INPUTSYSTEM_TOUCHINPUTEVENTS_H

enum
{
	MAX_TOUCH_CONTACTS = 10,
};

// Touch's input-system event range follows the engine/VGUI ranges.
enum TouchInputEventType_t
{
	IE_FingerCancel = 3000,
	IE_TouchButtonPressed,
	IE_TouchButtonReleased,
	IE_MouseButtonPosition,
};

#endif
