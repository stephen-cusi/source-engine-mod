#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <objc/runtime.h>

#include "include/cef_application_mac.h"
#include "mac_cef_host.h"

namespace {
Class g_cefApplicationClass;
using SendEvent = void (*)(NSApplication *, SEL, NSEvent *);
SendEvent g_sendEvent;
BOOL g_handlingSendEvent;

BOOL IsHandlingSendEvent(NSApplication *, SEL) { return g_handlingSendEvent; }
void SetHandlingSendEvent(NSApplication *, SEL, BOOL handling) { g_handlingSendEvent = handling; }

void SendEventWithScope(NSApplication *application, SEL selector, NSEvent *event) {
  CefScopedSendingEvent scope;
  g_sendEvent(application, selector, event);
}

struct MacKey {
  int scanCode;
  char16_t character;
  char16_t shifted = 0;
};

MacKey TranslateVirtualKey(int key) {
  if (key >= 'A' && key <= 'Z') {
    static constexpr int letters[] = {
      kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F,
      kVK_ANSI_G, kVK_ANSI_H, kVK_ANSI_I, kVK_ANSI_J, kVK_ANSI_K, kVK_ANSI_L,
      kVK_ANSI_M, kVK_ANSI_N, kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R,
      kVK_ANSI_S, kVK_ANSI_T, kVK_ANSI_U, kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X,
      kVK_ANSI_Y, kVK_ANSI_Z,
    };
    return {letters[key - 'A'], static_cast<char16_t>(key - 'A' + 'a'), static_cast<char16_t>(key)};
  }
  if (key >= '0' && key <= '9') {
    static constexpr int digits[] = {
      kVK_ANSI_0, kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4,
      kVK_ANSI_5, kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9,
    };
    return {digits[key - '0'], static_cast<char16_t>(key), u")!@#$%^&*("[key - '0']};
  }
  if (key >= 0x60 && key <= 0x69) {
    static constexpr int keypad[] = {
      kVK_ANSI_Keypad0, kVK_ANSI_Keypad1, kVK_ANSI_Keypad2, kVK_ANSI_Keypad3, kVK_ANSI_Keypad4,
      kVK_ANSI_Keypad5, kVK_ANSI_Keypad6, kVK_ANSI_Keypad7, kVK_ANSI_Keypad8, kVK_ANSI_Keypad9,
    };
    return {keypad[key - 0x60], static_cast<char16_t>(key - 0x60 + '0')};
  }
  if (key >= 0x70 && key <= 0x7b) {
    static constexpr int functions[] = {
      kVK_F1, kVK_F2, kVK_F3, kVK_F4, kVK_F5, kVK_F6,
      kVK_F7, kVK_F8, kVK_F9, kVK_F10, kVK_F11, kVK_F12,
    };
    return {functions[key - 0x70], static_cast<char16_t>(NSF1FunctionKey + key - 0x70)};
  }

  // Windows virtual key values from the HTML ABI mapped to Cocoa scan codes.
  switch (key) {
    case 0x08: return {kVK_Delete, NSDeleteCharacter};
    case 0x09: return {kVK_Tab, u'\t', NSBackTabCharacter};
    case 0x0d: return {kVK_Return, u'\r'};
    case 0x13: return {kVK_F15, NSPauseFunctionKey};
    case 0x14: return {kVK_CapsLock, 0};
    case 0x1b: return {kVK_Escape, 0x1b};
    case 0x20: return {kVK_Space, u' '};
    case 0x21: return {kVK_PageUp, NSPageUpFunctionKey};
    case 0x22: return {kVK_PageDown, NSPageDownFunctionKey};
    case 0x23: return {kVK_End, NSEndFunctionKey};
    case 0x24: return {kVK_Home, NSHomeFunctionKey};
    case 0x25: return {kVK_LeftArrow, NSLeftArrowFunctionKey};
    case 0x26: return {kVK_UpArrow, NSUpArrowFunctionKey};
    case 0x27: return {kVK_RightArrow, NSRightArrowFunctionKey};
    case 0x28: return {kVK_DownArrow, NSDownArrowFunctionKey};
    case 0x2d: return {kVK_Help, NSInsertFunctionKey};
    case 0x2e: return {kVK_ForwardDelete, NSDeleteFunctionKey};
    case 0x5b: return {kVK_Command, 0};
    case 0x5c: return {kVK_RightCommand, 0};
    case 0x6a: return {kVK_ANSI_KeypadMultiply, u'*'};
    case 0x6b: return {kVK_ANSI_KeypadPlus, u'+'};
    case 0x6d: return {kVK_ANSI_KeypadMinus, u'-'};
    case 0x6e: return {kVK_ANSI_KeypadDecimal, u'.'};
    case 0x6f: return {kVK_ANSI_KeypadDivide, u'/'};
    case 0x90: return {kVK_ANSI_KeypadClear, NSClearLineFunctionKey};
    case 0x91: return {kVK_F14, NSScrollLockFunctionKey};
    case 0xa0: return {kVK_Shift, 0};
    case 0xa1: return {kVK_RightShift, 0};
    case 0xa2: return {kVK_Control, 0};
    case 0xa3: return {kVK_RightControl, 0};
    case 0xa4: return {kVK_Option, 0};
    case 0xa5: return {kVK_RightOption, 0};
    case 0xba: return {kVK_ANSI_Semicolon, u';', u':'};
    case 0xbb: return {kVK_ANSI_Equal, u'=', u'+'};
    case 0xbc: return {kVK_ANSI_Comma, u',', u'<'};
    case 0xbd: return {kVK_ANSI_Minus, u'-', u'_'};
    case 0xbe: return {kVK_ANSI_Period, u'.', u'>'};
    case 0xbf: return {kVK_ANSI_Slash, u'/', u'?'};
    case 0xc0: return {kVK_ANSI_Grave, u'`', u'~'};
    case 0xdb: return {kVK_ANSI_LeftBracket, u'[', u'{'};
    case 0xdc: return {kVK_ANSI_Backslash, u'\\', u'|'};
    case 0xdd: return {kVK_ANSI_RightBracket, u']', u'}'};
    case 0xde: return {kVK_ANSI_Quote, u'\'', u'"'};
    default: return {-1, 0};
  }
}
}  // namespace

MacCefAutoreleasePool::MacCefAutoreleasePool() : pool_([NSAutoreleasePool new]) {}
MacCefAutoreleasePool::~MacCefAutoreleasePool() { [static_cast<NSAutoreleasePool *>(pool_) drain]; }

bool MacCefInstallApplicationProtocol() {
  if (![NSThread isMainThread]) return false;
  NSApplication *application = [NSApplication sharedApplication];
  if ([application conformsToProtocol:@protocol(CefAppProtocol)]) return true;

  // SDL already owns NSApp and its delegate. Adapt its existing class so SDL
  // keeps receiving events through its original sendEvent: implementation.
  Class baseClass = object_getClass(application);
  if (!g_cefApplicationClass) {
    Method sendEvent = class_getInstanceMethod(baseClass, @selector(sendEvent:));
    if (!sendEvent) return false;
    Class adapted = objc_allocateClassPair(baseClass, "HL2SBCefApplication", 0);
    if (!adapted) return false;
    const char *getter = protocol_getMethodDescription(@protocol(CrAppProtocol),
        @selector(isHandlingSendEvent), YES, YES).types;
    const char *setter = protocol_getMethodDescription(@protocol(CrAppControlProtocol),
        @selector(setHandlingSendEvent:), YES, YES).types;
    if (!getter || !setter || !class_addProtocol(adapted, @protocol(CefAppProtocol)) ||
        !class_addMethod(adapted, @selector(isHandlingSendEvent),
                         reinterpret_cast<IMP>(&IsHandlingSendEvent), getter) ||
        !class_addMethod(adapted, @selector(setHandlingSendEvent:),
                         reinterpret_cast<IMP>(&SetHandlingSendEvent), setter) ||
        !class_addMethod(adapted, @selector(sendEvent:),
                         reinterpret_cast<IMP>(&SendEventWithScope), method_getTypeEncoding(sendEvent))) {
      objc_disposeClassPair(adapted);
      return false;
    }
    g_sendEvent = reinterpret_cast<SendEvent>(method_getImplementation(sendEvent));
    objc_registerClassPair(adapted);
    g_cefApplicationClass = adapted;
  }
  if (class_getSuperclass(g_cefApplicationClass) != baseClass) return false;
  object_setClass(application, g_cefApplicationClass);
  return true;
}

void MacCefRestoreApplicationClass() {
  if (g_cefApplicationClass && object_getClass(NSApp) == g_cefApplicationClass) {
    object_setClass(NSApp, class_getSuperclass(g_cefApplicationClass));
    g_handlingSendEvent = NO;
  }
}

bool MacCefTranslateKey(cef_key_event_t &event, int key) {
  if (event.type == KEYEVENT_CHAR) {
    if (!event.character) return false;
    // Cocoa derives the event text from these characters even for layouts
    // whose typed Unicode character has no matching ANSI scan code.
    int letter = event.character >= u'a' && event.character <= u'z'
        ? event.character - u'a' + 'A' : event.character;
    const MacKey translated = TranslateVirtualKey(letter);
    event.native_key_code = translated.scanCode >= 0 ? translated.scanCode : 0;
    return true;
  }
  const MacKey translated = TranslateVirtualKey(key);
  if (translated.scanCode < 0) return false;
  event.native_key_code = translated.scanCode;
  event.character = ((event.modifiers & EVENTFLAG_SHIFT_DOWN) && translated.shifted)
      ? translated.shifted : translated.character;
  event.unmodified_character = event.character;
  if (key >= 0x60 && key <= 0x6f) event.modifiers |= EVENTFLAG_IS_KEY_PAD;
  return true;
}
