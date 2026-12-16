//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Implements all the functions exported by the GameUI dll
//
// $NoKeywords: $
//===========================================================================//

#ifdef WIN32
#if !defined( _X360 )
#include <windows.h>
#endif
#include <io.h>
#include <direct.h>
#elif defined( POSIX )
#include <sys/time.h>
#else
#error
#endif
#include <sys/types.h>
#include <sys/stat.h>
#include <stdio.h>
#include <tier0/dbg.h>

#ifdef SendMessage
#undef SendMessage
#endif
																
#include "filesystem.h"
#include "GameUI_Interface.h"
#include "Sys_Utils.h"
#include "language.h"
#include "string.h"
#include "tier0/icommandline.h"

// interface to engine
#include "EngineInterface.h"

#include "replay/ienginereplay.h"
#include "replay/ireplaysystem.h"

#include "VGuiSystemModuleLoader.h"
#include "bitmap/tgaloader.h"

#include "GameConsole.h"
#include "LoadingDialog.h"
#include "CDKeyEntryDialog.h"
#include "ModInfo.h"
#include "game/client/IGameClientExports.h"
#include "materialsystem/imaterialsystem.h"
#include "engine/imatchmaking.h"
#include "ixboxsystem.h"
#include "iachievementmgr.h"
#include "IGameUIFuncs.h"
#include <ienginevgui.h>
#include "steam/steam_api.h"
#include "BonusMapsDatabase.h"
#include "BonusMapsDialog.h"
#include "sourcevr/isourcevirtualreality.h"

// vgui2 interface
// note that GameUI project uses ..\vgui2\include, not ..\utils\vgui\include
#include "BasePanel.h"

#include <vgui/Cursor.h>
#include <KeyValues.h>
#include <vgui/IInput.h>
#include <vgui/ILocalize.h>
#include <vgui/IPanel.h>
#include <vgui/IScheme.h>
#include <vgui/IVGui.h>
#include <vgui/ISystem.h>
#include <vgui/ISurface.h>
#include <vgui_controls/Menu.h>
#include <vgui_controls/PHandle.h>
#include "tier3/tier3.h"
#include "tier0/vcrmode.h"
#include "matsys_controls/matsyscontrols.h"
#include "steam/steam_api.h"

#if defined( _X360 )
#include "xbox/xbox_win32stubs.h"
#endif

#include "tier0/dbg.h"
#include "engine/IEngineSound.h"

// memdbgon must be the last include file in a .cpp file!!!
#include <tier0/memdbgon.h>

IGameUIFuncs *gameuifuncs = NULL;
IEngineVGui *enginevguifuncs = NULL;
IMatchmaking *matchmaking = NULL;
IXboxSystem *xboxsystem = NULL;		// 360 only
vgui::ISurface *enginesurfacefuncs = NULL;
IVEngineClient *engine = NULL;
IEngineSound *enginesound = NULL;
IAchievementMgr *achievementmgr = NULL;
IEngineClientReplay *g_pEngineClientReplay = NULL;
ISourceVirtualReality *g_pSourceVR = NULL;

static CSteamAPIContext g_SteamAPIContext;
CSteamAPIContext *steamapicontext = &g_SteamAPIContext;

static CBasePanel *staticPanel = NULL;

class CGameUI;
CGameUI *g_pGameUI = NULL;

class CLoadingDialog;
vgui::DHANDLE<CLoadingDialog> g_hLoadingDialog;
vgui::VPANEL g_hLoadingBackgroundDialog = NULL;

static CGameUI g_GameUI;
static WHANDLE g_hMutex = NULL;
static WHANDLE g_hWaitMutex = NULL;

static IGameClientExports *g_pGameClientExports = NULL;
IGameClientExports *GameClientExports()
{
	return g_pGameClientExports;
}

//-----------------------------------------------------------------------------
// Purpose: singleton accessor
//-----------------------------------------------------------------------------
CGameUI &GameUI()
{
	return g_GameUI;
}

EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CGameUI, IGameUI, GAMEUI_INTERFACE_VERSION, g_GameUI);

//-----------------------------------------------------------------------------
// Purpose: Constructor
//-----------------------------------------------------------------------------
CGameUI::CGameUI()
{
	g_pGameUI = this;
	m_bTryingToLoadFriends = false;
	m_iFriendsLoadPauseFrames = 0;
	m_iGameIP = 0;
	m_iGameConnectionPort = 0;
	m_iGameQueryPort = 0;
	m_bActivatedUI = false;
	m_szPreviousStatusText[0] = 0;
	m_bIsConsoleUI = false;
	m_bHasSavedThisMenuSession = false;
	m_bOpenProgressOnStart = false;
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
CGameUI::~CGameUI()
{
	g_pGameUI = NULL;
}


//-----------------------------------------------------------------------------
// Purpose: Initialization
//-----------------------------------------------------------------------------
void CGameUI::Initialize( CreateInterfaceFn factory )
{
	ConnectTier1Libraries( &factory, 1 );
	ConnectTier2Libraries( &factory, 1 );
	ConVar_Register( FCVAR_CLIENTDLL );
	ConnectTier3Libraries( &factory, 1 );

	enginesound = (IEngineSound *)factory(IENGINESOUND_CLIENT_INTERFACE_VERSION, NULL);
	engine = (IVEngineClient *)factory( VENGINE_CLIENT_INTERFACE_VERSION, NULL );

	steamapicontext->Init();

	ConVarRef var( "gameui_xbox" );
	m_bIsConsoleUI = var.IsValid() && var.GetBool();

	vgui::VGui_InitInterfacesList( "GameUI", &factory, 1 );
	vgui::VGui_InitMatSysInterfacesList( "GameUI", &factory, 1 );

	// load localization file
	g_pVGuiLocalize->AddFile( "Resource/gameui_%language%.txt", "GAME", true );

	// The original game packages do not include the fork's native menu labels.
	char szLanguage[64] = {};
	engine->GetUILanguage( szLanguage, sizeof( szLanguage ) );
	const bool bSimplifiedChinese = !Q_stricmp( szLanguage, "schinese" );
	struct
	{
		const char *pszToken;
		wchar_t wszEnglish[64];
		wchar_t wszSimplifiedChinese[64];
	} nativeMenuLabels[] = {
		{ "HL2SB_MainMenu_LuaErrors", L"Lua Errors", L"Lua \u9519\u8bef" },
		{ "HL2SB_LAN", L"LAN Server", L"\u672c\u5730\u670d\u52a1\u5668" },
		{ "HL2SB_SinglePlayer", L"Single Player", L"\u5355\u4eba\u6e38\u620f" },
	};
	for ( auto &label : nativeMenuLabels )
	{
		if ( !g_pVGuiLocalize->Find( label.pszToken ) )
			g_pVGuiLocalize->AddString( label.pszToken, bSimplifiedChinese ? label.wszSimplifiedChinese : label.wszEnglish, "" );
	}

	static const ELanguage addonLanguages[] = {
		k_Lang_English, k_Lang_Simplified_Chinese, k_Lang_Traditional_Chinese, k_Lang_Japanese,
		k_Lang_Russian, k_Lang_Spanish, k_Lang_French, k_Lang_German
	};
	ELanguage uiLanguage = PchLanguageToELanguage( szLanguage, k_Lang_None );
	if ( uiLanguage == k_Lang_None )
	{
		const bool chineseLocale = !Q_strnicmp( szLanguage, "zh", 2 ) &&
			( szLanguage[2] == '-' || szLanguage[2] == '_' );
		if ( !Q_stricmp( szLanguage, "latam" ) || !Q_stricmp( szLanguage, "es-419" ) )
			uiLanguage = k_Lang_Spanish;
		else if ( chineseLocale )
		{
			const char *variant = szLanguage + 3;
			const size_t variantLength = strcspn( variant, "-_.@" );
			const bool traditional = ( variantLength == 4 && !Q_strnicmp( variant, "Hant", 4 ) ) ||
				( variantLength == 2 && ( !Q_strnicmp( variant, "TW", 2 ) ||
					!Q_strnicmp( variant, "HK", 2 ) || !Q_strnicmp( variant, "MO", 2 ) ) );
			uiLanguage = traditional ? k_Lang_Traditional_Chinese : k_Lang_Simplified_Chinese;
		}
		else
		{
			uiLanguage = PchLanguageICUCodeToELanguage( szLanguage, k_Lang_None );
			if ( uiLanguage == k_Lang_None && strcspn( szLanguage, "-_.@" ) == 2 )
			{
				const char family[] = { szLanguage[0], szLanguage[1], '\0' };
				uiLanguage = PchLanguageICUCodeToELanguage( family, k_Lang_None );
			}
		}
	}
	int addonLanguage = 0;
	for ( int i = 1; i < ARRAYSIZE( addonLanguages ); ++i )
	{
		if ( uiLanguage == addonLanguages[i] )
		{
			addonLanguage = i;
			break;
		}
	}
	static struct
	{
		const char *pszToken;
		const wchar_t *wszText[ARRAYSIZE( addonLanguages )];
	} addonLabels[] = {
		{ "HL2SB_MainMenu_Addons", {
			L"Addons",
			L"\u63d2\u4ef6",
			L"\u63d2\u4ef6",
			L"\u30a2\u30c9\u30aa\u30f3",
			L"\u0414\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u044f",
			L"Complementos",
			L"Extensions",
			L"Add-ons"
		} },
		{ "HL2SB_NativeAddons_Name", {
			L"Addon",
			L"\u63d2\u4ef6",
			L"\u63d2\u4ef6",
			L"\u30a2\u30c9\u30aa\u30f3",
			L"\u0414\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u0435",
			L"Complemento",
			L"Extension",
			L"Add-on"
		} },
		{ "HL2SB_NativeAddons_State", {
			L"Status",
			L"\u72b6\u6001",
			L"\u72c0\u614b",
			L"\u72b6\u614b",
			L"\u0421\u0442\u0430\u0442\u0443\u0441",
			L"Estado",
			L"\u00c9tat",
			L"Status"
		} },
		{ "HL2SB_NativeAddons_Enabled", {
			L"Enabled",
			L"\u5df2\u542f\u7528",
			L"\u5df2\u555f\u7528",
			L"\u6709\u52b9",
			L"\u0412\u043a\u043b\u044e\u0447\u0435\u043d\u043e",
			L"Activado",
			L"Activ\u00e9e",
			L"Aktiviert"
		} },
		{ "HL2SB_NativeAddons_Disabled", {
			L"Disabled",
			L"\u5df2\u7981\u7528",
			L"\u5df2\u505c\u7528",
			L"\u7121\u52b9",
			L"\u041e\u0442\u043a\u043b\u044e\u0447\u0435\u043d\u043e",
			L"Desactivado",
			L"D\u00e9sactiv\u00e9e",
			L"Deaktiviert"
		} },
		{ "HL2SB_NativeAddons_Enable", {
			L"Enable",
			L"\u542f\u7528",
			L"\u555f\u7528",
			L"\u6709\u52b9\u306b\u3059\u308b",
			L"\u0412\u043a\u043b\u044e\u0447\u0438\u0442\u044c",
			L"Activar",
			L"Activer",
			L"Aktivieren"
		} },
		{ "HL2SB_NativeAddons_Disable", {
			L"Disable",
			L"\u7981\u7528",
			L"\u505c\u7528",
			L"\u7121\u52b9\u306b\u3059\u308b",
			L"\u041e\u0442\u043a\u043b\u044e\u0447\u0438\u0442\u044c",
			L"Desactivar",
			L"D\u00e9sactiver",
			L"Deaktivieren"
		} },
		{ "HL2SB_NativeAddons_Empty", {
			L"No local addons found",
			L"\u6ca1\u6709\u627e\u5230\u672c\u5730\u63d2\u4ef6",
			L"\u627e\u4e0d\u5230\u672c\u6a5f\u63d2\u4ef6",
			L"\u30ed\u30fc\u30ab\u30eb\u306e\u30a2\u30c9\u30aa\u30f3\u304c\u898b\u3064\u304b\u308a\u307e\u305b\u3093",
			L"\u041b\u043e\u043a\u0430\u043b\u044c\u043d\u044b\u0435 \u0434\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u044f \u043d\u0435 \u043d\u0430\u0439\u0434\u0435\u043d\u044b",
			L"No se encontraron complementos locales",
			L"Aucune extension locale trouv\u00e9e",
			L"Keine lokalen Add-ons gefunden"
		} },
		{ "HL2SB_NativeAddons_Deferred", {
			L"Changes made in-game apply after restarting.",
			L"\u6e38\u620f\u4e2d\u7684\u66f4\u6539\u4f1a\u5728\u91cd\u542f\u540e\u751f\u6548\u3002",
			L"\u904a\u6232\u4e2d\u7684\u8b8a\u66f4\u6703\u5728\u91cd\u65b0\u555f\u52d5\u5f8c\u751f\u6548\u3002",
			L"\u30b2\u30fc\u30e0\u4e2d\u306e\u5909\u66f4\u306f\u518d\u8d77\u52d5\u5f8c\u306b\u53cd\u6620\u3055\u308c\u307e\u3059\u3002",
			L"\u0418\u0437\u043c\u0435\u043d\u0435\u043d\u0438\u044f \u0432 \u0438\u0433\u0440\u0435 \u0432\u0441\u0442\u0443\u043f\u044f\u0442 \u0432 \u0441\u0438\u043b\u0443 \u043f\u043e\u0441\u043b\u0435 \u043f\u0435\u0440\u0435\u0437\u0430\u043f\u0443\u0441\u043a\u0430.",
			L"Los cambios durante la partida se aplican al reiniciar.",
			L"Les changements en jeu s\u2019appliquent apr\u00e8s red\u00e9marrage.",
			L"\u00c4nderungen im Spiel gelten nach einem Neustart."
		} },
		{ "HL2SB_NativeAddons_DisabledAtLaunch", {
			L"Addon mounting was disabled at startup.",
			L"\u542f\u52a8\u65f6\u5df2\u7981\u7528\u63d2\u4ef6\u6302\u8f7d\u3002",
			L"\u555f\u52d5\u6642\u5df2\u505c\u7528\u63d2\u4ef6\u639b\u8f09\u3002",
			L"\u8d77\u52d5\u6642\u306b\u30a2\u30c9\u30aa\u30f3\u306e\u30de\u30a6\u30f3\u30c8\u304c\u7121\u52b9\u5316\u3055\u308c\u307e\u3057\u305f\u3002",
			L"\u041f\u043e\u0434\u043a\u043b\u044e\u0447\u0435\u043d\u0438\u0435 \u0434\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u0439 \u043e\u0442\u043a\u043b\u044e\u0447\u0435\u043d\u043e \u043f\u0440\u0438 \u0437\u0430\u043f\u0443\u0441\u043a\u0435.",
			L"La carga de complementos se desactiv\u00f3 al iniciar.",
			L"Le chargement des extensions a \u00e9t\u00e9 d\u00e9sactiv\u00e9 au d\u00e9marrage.",
			L"Das Laden von Add-ons wurde beim Start deaktiviert."
		} },
		{ "HL2SB_NativeAddons_Search", {
			L"Search",
			L"\u641c\u7d22",
			L"\u641c\u5c0b",
			L"\u691c\u7d22",
			L"\u041f\u043e\u0438\u0441\u043a",
			L"Buscar",
			L"Rechercher",
			L"Suchen"
		} },
		{ "HL2SB_NativeAddons_WorkshopId", {
			L"Workshop ID",
			L"\u521b\u610f\u5de5\u574a ID",
			L"\u5de5\u4f5c\u574a ID",
			L"\u30ef\u30fc\u30af\u30b7\u30e7\u30c3\u30d7 ID",
			L"ID \u043c\u0430\u0441\u0442\u0435\u0440\u0441\u043a\u043e\u0439",
			L"ID de Workshop",
			L"ID du Workshop",
			L"Workshop-ID"
		} },
		{ "HL2SB_NativeAddons_SelectVisible", {
			L"Select all",
			L"\u5168\u9009",
			L"\u5168\u9078",
			L"\u3059\u3079\u3066\u9078\u629e",
			L"\u0412\u044b\u0431\u0440\u0430\u0442\u044c \u0432\u0441\u0435",
			L"Seleccionar todo",
			L"Tout s\u00e9lectionner",
			L"Alle ausw\u00e4hlen"
		} },
		{ "HL2SB_NativeAddons_ClearSelection", {
			L"Deselect all",
			L"\u53d6\u6d88\u5168\u9009",
			L"\u53d6\u6d88\u5168\u9078",
			L"\u9078\u629e\u3092\u5168\u89e3\u9664",
			L"\u0421\u043d\u044f\u0442\u044c \u0432\u044b\u0434\u0435\u043b\u0435\u043d\u0438\u0435",
			L"Deseleccionar todo",
			L"Tout d\u00e9s\u00e9lectionner",
			L"Auswahl aufheben"
		} },
		{ "HL2SB_NativeAddons_MultiSelect", {
			L"Multi-select",
			L"\u591a\u9009",
			L"\u591a\u9078",
			L"\u8907\u6570\u9078\u629e",
			L"\u041c\u043d\u043e\u0436\u0435\u0441\u0442\u0432\u0435\u043d\u043d\u044b\u0439 \u0432\u044b\u0431\u043e\u0440",
			L"Selecci\u00f3n m\u00faltiple",
			L"S\u00e9lection multiple",
			L"Mehrfachauswahl"
		} },
		{ "HL2SB_NativeAddons_NoMatches", {
			L"No addons match your search.",
			L"\u6ca1\u6709\u7b26\u5408\u641c\u7d22\u6761\u4ef6\u7684\u63d2\u4ef6\u3002",
			L"\u6c92\u6709\u7b26\u5408\u641c\u5c0b\u689d\u4ef6\u7684\u63d2\u4ef6\u3002",
			L"\u691c\u7d22\u6761\u4ef6\u306b\u4e00\u81f4\u3059\u308b\u30a2\u30c9\u30aa\u30f3\u306f\u3042\u308a\u307e\u305b\u3093\u3002",
			L"\u0414\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u044f \u043f\u043e \u0437\u0430\u043f\u0440\u043e\u0441\u0443 \u043d\u0435 \u043d\u0430\u0439\u0434\u0435\u043d\u044b.",
			L"Ning\u00fan complemento coincide con la b\u00fasqueda.",
			L"Aucune extension ne correspond \u00e0 la recherche.",
			L"Keine Add-ons entsprechen der Suche."
		} },
		{ "HL2SB_NativeAddons_Type", {
			L"Type",
			L"\u7c7b\u578b",
			L"\u985e\u578b",
			L"\u7a2e\u985e",
			L"\u0422\u0438\u043f",
			L"Tipo",
			L"Type",
			L"Typ"
		} },
		{ "HL2SB_NativeAddons_Tags", {
			L"Tags",
			L"\u6807\u7b7e",
			L"\u6a19\u7c64",
			L"\u30bf\u30b0",
			L"\u041c\u0435\u0442\u043a\u0438",
			L"Etiquetas",
			L"\u00c9tiquettes",
			L"Tags"
		} },
		{ "HL2SB_NativeAddons_Author", {
			L"Author",
			L"\u4f5c\u8005",
			L"\u4f5c\u8005",
			L"\u4f5c\u8005",
			L"\u0410\u0432\u0442\u043e\u0440",
			L"Autor",
			L"Auteur",
			L"Autor"
		} },
		{ "HL2SB_NativeAddons_ApplyFailed", {
			L"Some changes could not be saved.",
			L"\u90e8\u5206\u66f4\u6539\u672a\u80fd\u4fdd\u5b58\u3002",
			L"\u90e8\u5206\u8b8a\u66f4\u7121\u6cd5\u5132\u5b58\u3002",
			L"\u4e00\u90e8\u306e\u5909\u66f4\u3092\u4fdd\u5b58\u3067\u304d\u307e\u305b\u3093\u3067\u3057\u305f\u3002",
			L"\u041d\u0435 \u0443\u0434\u0430\u043b\u043e\u0441\u044c \u0441\u043e\u0445\u0440\u0430\u043d\u0438\u0442\u044c \u0447\u0430\u0441\u0442\u044c \u0438\u0437\u043c\u0435\u043d\u0435\u043d\u0438\u0439.",
			L"No se pudieron guardar algunos cambios.",
			L"Impossible d\u2019enregistrer certains changements.",
			L"Einige \u00c4nderungen konnten nicht gespeichert werden."
		} },
		{ "HL2SB_NativeAddons_Import", {
			L"Import Addons",
			L"\u63d2\u4ef6\u5bfc\u5165",
			L"\u532f\u5165\u63d2\u4ef6",
			L"\u30a2\u30c9\u30aa\u30f3\u3092\u53d6\u308a\u8fbc\u3080",
			L"\u0418\u043c\u043f\u043e\u0440\u0442 \u0434\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u0439",
			L"Importar complementos",
			L"Importer des extensions",
			L"Add-ons importieren"
		} },
		{ "HL2SB_NativeAddons_ImportWorkshop", {
			L"Import from Steam Workshop...",
			L"\u5bfc\u5165 Steam \u521b\u610f\u5de5\u574a\u63d2\u4ef6...",
			L"\u532f\u5165 Steam \u5de5\u4f5c\u574a\u63d2\u4ef6...",
			L"Steam \u30ef\u30fc\u30af\u30b7\u30e7\u30c3\u30d7\u304b\u3089\u53d6\u308a\u8fbc\u3080...",
			L"\u0418\u043c\u043f\u043e\u0440\u0442 \u0438\u0437 \u043c\u0430\u0441\u0442\u0435\u0440\u0441\u043a\u043e\u0439 Steam...",
			L"Importar de Steam Workshop...",
			L"Importer depuis Steam Workshop...",
			L"Aus Steam Workshop importieren..."
		} },
		{ "HL2SB_NativeAddons_ImportLocalDir", {
			L"Import unpacked addon folder (to addons)...",
			L"\u624b\u52a8\u9009\u62e9\u89e3\u5305\u63d2\u4ef6\u76ee\u5f55\uff08\u5bfc\u5165\u5230 addons\uff09...",
			L"\u624b\u52d5\u9078\u64c7\u89e3\u5305\u63d2\u4ef6\u76ee\u9304\uff08\u532f\u5165\u5230 addons\uff09...",
			L"\u5c55\u958b\u6e08\u307f\u30d5\u30a9\u30eb\u30c0\u3092\u53d6\u308a\u8fbc\u3080 (addons)...",
			L"\u0418\u043c\u043f\u043e\u0440\u0442 \u043f\u0430\u043f\u043a\u0438 \u0434\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u044f (addons)...",
			L"Importar carpeta de complemento (a addons)...",
			L"Importer un dossier d\u2019extension (vers addons)...",
			L"Entpackten Add-on-Ordner importieren (addons)..."
		} },
		{ "HL2SB_NativeAddons_ImportLocalGma", {
			L"Import .gma file(s) (to addons)...",
			L"\u624b\u52a8\u9009\u62e9 .gma \u6587\u4ef6\uff08\u5bfc\u5165\u5230 addons\uff09...",
			L"\u624b\u52d5\u9078\u64c7 .gma \u6a94\u6848\uff08\u532f\u5165\u5230 addons\uff09...",
			L".gma \u30d5\u30a1\u30a4\u30eb\u3092\u53d6\u308a\u8fbc\u3080 (addons)...",
			L"\u0418\u043c\u043f\u043e\u0440\u0442 \u0444\u0430\u0439\u043b\u043e\u0432 .gma (addons)...",
			L"Importar archivos .gma (a addons)...",
			L"Importer des fichiers .gma (vers addons)...",
			L".gma-Dateien importieren (addons)..."
		} },
		{ "HL2SB_NativeAddons_WorkshopTitle", {
			L"Import Steam Workshop Addons",
			L"\u5bfc\u5165 Steam \u521b\u610f\u5de5\u574a\u63d2\u4ef6",
			L"\u532f\u5165 Steam \u5de5\u4f5c\u574a\u63d2\u4ef6",
			L"Steam \u30ef\u30fc\u30af\u30b7\u30e7\u30c3\u30d7\u30a2\u30c9\u30aa\u30f3\u306e\u53d6\u308a\u8fbc\u307f",
			L"\u0418\u043c\u043f\u043e\u0440\u0442 \u0438\u0437 \u043c\u0430\u0441\u0442\u0435\u0440\u0441\u043a\u043e\u0439 Steam",
			L"Importar de Steam Workshop",
			L"Importer depuis Steam Workshop",
			L"Steam Workshop-Add-ons importieren"
		} },
		{ "HL2SB_NativeAddons_BrowseFolder", {
			L"Browse...",
			L"\u6d4f\u89c8\u76ee\u5f55...",
			L"\u700f\u89bd\u76ee\u9304...",
			L"\u53c2\u7167...",
			L"\u041e\u0431\u0437\u043e\u0440...",
			L"Examinar...",
			L"Parcourir...",
			L"Durchsuchen..."
		} },
		{ "HL2SB_NativeAddons_ImportSymlink", {
			L"Create Symlink (Save Space)",
			L"\u521b\u5efa\u8f6f\u94fe\u63a5\uff08\u7701\u7a7a\u95f4\uff09",
			L"\u5efa\u7acb\u8edf\u9023\u7d50\uff08\u7701\u7a7a\u9593\uff09",
			L"\u30b7\u30f3\u30dc\u30ea\u30c3\u30af\u30ea\u30f3\u30af\u4f5c\u6210",
			L"\u0421\u043e\u0437\u0434\u0430\u0442\u044c \u0441\u0441\u044b\u043b\u043a\u0443",
			L"Crear enlace simb\u00f3lico",
			L"Cr\u00e9er un lien symbolique",
			L"Symlink erstellen"
		} },
		{ "HL2SB_NativeAddons_ImportCopy", {
			L"Copy to content/garrysmod",
			L"\u590d\u5236\u5230 content/garrysmod",
			L"\u8907\u88fd\u5230 content/garrysmod",
			L"content/garrysmod \u306b\u30b3\u30d4\u30fc",
			L"\u041a\u043e\u043f\u0438\u0440\u043e\u0432\u0430\u0442\u044c \u0432 content/garrysmod",
			L"Copiar a content/garrysmod",
			L"Copier vers content/garrysmod",
			L"Nach content/garrysmod kopieren"
		} },
		{ "HL2SB_NativeAddons_Available", {
			L"Available",
			L"\u53ef\u5bfc\u5165",
			L"\u53ef\u532f\u5165",
			L"\u53d6\u308a\u8fbc\u307f\u53ef\u80fd",
			L"\u0414\u043e\u0441\u0442\u0443\u043f\u043d\u043e",
			L"Disponible",
			L"Disponible",
			L"Verf\u00fcgbar"
		} },
		{ "HL2SB_NativeAddons_AvailableLegacy", {
			L"Available (Legacy Compressed)",
			L"\u53ef\u5bfc\u5165\uff08\u65e7\u7248\u538b\u7f29\u5305\uff09",
			L"\u53ef\u532f\u5165\uff08\u820a\u7248\u58d3\u7e2e\u5305\uff09",
			L"\u53d6\u308a\u8fbc\u307f\u53ef (\u65e7\u5727\u7e2e)",
			L"\u0414\u043e\u0441\u0442\u0443\u043f\u043d\u043e (\u0441\u0436\u0430\u0442\u044b\u0439)",
			L"Disponible (Comprimido)",
			L"Disponible (Compress\u00e9)",
			L"Verf\u00fcgbar (Komprimiert)"
		} },
		{ "HL2SB_NativeAddons_ExtractLegacy", {
			L"Decompress legacy.bin to .gma",
			L"\u5bfc\u5165\u65f6\u89e3\u538b legacy.bin \u4e3a\u5e38\u89c4 .gma",
			L"\u532f\u5165\u6642\u89e3\u58d3 legacy.bin \u70ba\u5e38\u898f .gma",
			L"legacy.bin \u3092 .gma \u306b\u5c55\u958b",
			L"\u0420\u0430\u0441\u043f\u0430\u043a\u043e\u0432\u0430\u0442\u044c legacy.bin \u0432 .gma",
			L"Descomprimir legacy.bin a .gma",
			L"D\u00e9compresser legacy.bin en .gma",
			L"legacy.bin in .gma entpacken"
		} },
		{ "HL2SB_NativeAddons_Imported", {
			L"Imported",
			L"\u5df2\u5bfc\u5165",
			L"\u5df2\u532f\u5165",
			L"\u53d6\u308a\u8fbc\u307f\u6e08\u307f",
			L"\u0418\u043c\u043f\u043e\u0440\u0442\u0438\u0440\u043e\u0432\u0430\u043d\u043e",
			L"Importado",
			L"Import\u00e9",
			L"Importiert"
		} },
		{ "HL2SB_NativeAddons_ImportedLink", {
			L"Imported (Link)",
			L"\u5df2\u5bfc\u5165\uff08\u8f6f\u94fe\u63a5\uff09",
			L"\u5df2\u532f\u5165\uff08\u8edf\u9023\u7d50\uff09",
			L"\u53d6\u308a\u8fbc\u307f\u6e08\u307f (\u30ea\u30f3\u30af)",
			L"\u0418\u043c\u043f\u043e\u0440\u0442\u0438\u0440\u043e\u0432\u0430\u043d\u043e (\u0441\u0441\u044b\u043b\u043a\u0430)",
			L"Importado (Enlace)",
			L"Import\u00e9 (Lien)",
			L"Importiert (Link)"
		} },
		{ "HL2SB_NativeAddons_NotDownloaded", {
			L"Incomplete",
			L"\u672a\u4e0b\u8f7d\u5b8c\u6574",
			L"\u672a\u4e0b\u8f09\u5b8c\u6574",
			L"\u672a\u30c0\u30a6\u30f3\u30ed\u30fc\u30c9",
			L"\u041d\u0435 \u0437\u0430\u0433\u0440\u0443\u0436\u0435\u043d\u043e",
			L"Incompleto",
			L"Incomplet",
			L"Unvollst\u00e4ndig"
		} },
		{ "HL2SB_NativeAddons_SteamNotFound", {
			L"Steam / Garry's Mod Workshop not found. Click Browse... or use local folder/.gma import.",
			L"\u672a\u68c0\u6d4b\u5230 Steam \u6216\u6b63\u7248 GMod \u521b\u610f\u5de5\u574a\u3002\u8bf7\u70b9\u51fb\u201c\u6d4f\u89c8\u76ee\u5f55...\u201d\u624b\u52a8\u6307\u5b9a\uff0c\u6216\u6539\u7528\u672c\u5730\u76ee\u5f55/.gma \u5bfc\u5165\u3002",
			L"\u672a\u5075\u6e2c\u5230 Steam \u6216\u6b63\u7248 GMod \u5de5\u4f5c\u574a\u3002\u8acb\u9ede\u64ca\u300c\u700f\u89bd\u76ee\u9304...\u300d\u624b\u52d5\u6307\u5b9a\uff0c\u6216\u6539\u7528\u672c\u6a5f\u76ee\u9304/.gma \u532f\u5165\u3002",
			L"Steam / Garry's Mod \u30ef\u30fc\u30af\u30b7\u30e7\u30c3\u30d7\u304c\u898b\u3064\u304b\u308a\u307e\u305b\u3093\u3002",
			L"Steam / \u043c\u0430\u0441\u0442\u0435\u0440\u0441\u043a\u0430\u044f GMod \u043d\u0435 \u043d\u0430\u0439\u0434\u0435\u043d\u044b.",
			L"No se encontr\u00f3 Steam / Garry's Mod Workshop.",
			L"Steam / Atelier Garry's Mod introuvable.",
			L"Steam / Garry's Mod Workshop nicht gefunden."
		} },
		{ "HL2SB_NativeAddons_WorkshopNotFound", {
			L"Workshop directory is empty or missing. Click Browse... to select steamapps/workshop/content/4000.",
			L"\u521b\u610f\u5de5\u574a\u76ee\u5f55\u4e3a\u7a7a\u6216\u4e0d\u5b58\u5728\uff0c\u8bf7\u70b9\u51fb\u201c\u6d4f\u89c8\u76ee\u5f55...\u201d\u9009\u62e9 steamapps/workshop/content/4000\u3002",
			L"\u5de5\u4f5c\u574a\u76ee\u9304\u70ba\u7a7a\u6216\u4e0d\u5b58\u5728\uff0c\u8acb\u9ede\u64ca\u300c\u700f\u89bd\u76ee\u9304...\u300d\u9078\u64c7 steamapps/workshop/content/4000\u3002",
			L"\u30ef\u30fc\u30af\u30b7\u30e7\u30c3\u30d7\u30d5\u30a9\u30eb\u30c0\u304c\u7a7a\u304b\u898b\u3064\u304b\u308a\u307e\u305b\u3093\u3002",
			L"\u041f\u0430\u043f\u043a\u0430 \u043c\u0430\u0441\u0442\u0435\u0440\u0441\u043a\u043e\u0439 \u043f\u0443\u0441\u0442\u0430 \u0438\u043b\u0438 \u043d\u0435 \u043d\u0430\u0439\u0434\u0435\u043d\u0430.",
			L"La carpeta de Workshop est\u00e1 vac\u00eda o falta.",
			L"Le dossier Workshop est vide ou manquant.",
			L"Der Workshop-Ordner ist leer oder fehlt."
		} },
		{ "HL2SB_NativeAddons_ConfirmOverwriteTitle", {
			L"Overwrite Existing Addons?",
			L"\u662f\u5426\u8986\u76d6\u5df2\u5bfc\u5165\u63d2\u4ef6\uff1f",
			L"\u662f\u5426\u8986\u84cb\u5df2\u532f\u5165\u63d2\u4ef6\uff1f",
			L"\u65e2\u5b58\u30a2\u30c9\u30aa\u30f3\u3092\u4e0a\u66f8\u304d\u3057\u307e\u3059\u304b\uff1f",
			L"\u041f\u0435\u0440\u0435\u0437\u0430\u043f\u0438\u0441\u0430\u0442\u044c \u0441\u0443\u0449\u0435\u0441\u0442\u0432\u0443\u044e\u0449\u0438\u0435 \u0434\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u044f?",
			L"\u00bfSobrescribir complementos existentes?",
			L"\u00c9craser les extensions existantes ?",
			L"Vorhandene Add-ons \u00fcberschreiben?"
		} },
		{ "HL2SB_NativeAddons_OverwriteBtn", {
			L"Overwrite",
			L"\u8986\u76d6",
			L"\u8986\u84cb",
			L"\u4e0a\u66f8\u304d",
			L"\u041f\u0435\u0440\u0435\u0437\u0430\u043f\u0438\u0441\u0430\u0442\u044c",
			L"Sobrescribir",
			L"\u00c9craser",
			L"\u00dcberschreiben"
		} },
		{ "HL2SB_NativeAddons_SkipBtn", {
			L"Skip existing",
			L"\u8df3\u8fc7\u5df2\u6709",
			L"\u8df3\u904e\u5df2\u6709",
			L"\u65e2\u5b58\u3092\u30b9\u30ad\u30c3\u30d7",
			L"\u041f\u0440\u043e\u043f\u0443\u0441\u0442\u0438\u0442\u044c",
			L"Omitir existentes",
			L"Ignorer",
			L"\u00dcberspringen"
		} },
		{ "HL2SB_NativeAddons_ConfirmLocalFolderTitle", {
			L"Unrecognized Addon Folder",
			L"\u76ee\u5f55\u7ed3\u6784\u786e\u8ba4",
			L"\u76ee\u9304\u7d50\u69cb\u78ba\u8a8d",
			L"\u30d5\u30a9\u30eb\u30c0\u69cb\u9020\u306e\u78ba\u8a8d",
			L"\u041f\u043e\u0434\u0442\u0432\u0435\u0440\u0436\u0434\u0435\u043d\u0438\u0435 \u043f\u0430\u043f\u043a\u0438",
			L"Carpeta no reconocida",
			L"Dossier non reconnu",
			L"Unbekannter Ordner"
		} },
		{ "HL2SB_NativeAddons_Fullscreen", {
			L"Fullscreen",
			L"\u5168\u5c4f",
			L"\u5168\u87a2\u5e55",
			L"\u5168\u753b\u9762",
			L"\u041d\u0430 \u0432\u0435\u0441\u044c \u044d\u043a\u0440\u0430\u043d",
			L"Pantalla completa",
			L"Plein \u00e9cran",
			L"Vollbild"
		} },
		{ "HL2SB_NativeAddons_Restore", {
			L"Restore",
			L"\u8fd8\u539f",
			L"\u9084\u539f",
			L"\u5143\u306b\u623b\u3059",
			L"\u0412\u043e\u0441\u0441\u0442\u0430\u043d\u043e\u0432\u0438\u0442\u044c",
			L"Restaurar",
			L"Restaurer",
			L"Wiederherstellen"
		} },
		{ "HL2SB_NativeAddons_PromptOverwriteMixed", {
			L"Selected addons include %d already imported item(s) and %d new item(s).\nOverwrite existing addons?",
			L"\u6240\u9009\u63d2\u4ef6\u4e2d\u5305\u542b %d \u4e2a\u5df2\u5bfc\u5165\u63d2\u4ef6\u548c %d \u4e2a\u65b0\u63d2\u4ef6\u3002\n\u662f\u5426\u8986\u76d6\u5df2\u6709\u63d2\u4ef6\uff1f",
			L"\u6240\u9078\u63d2\u4ef6\u4e2d\u5305\u542b %d \u500b\u5df2\u532f\u5165\u63d2\u4ef6\u548c %d \u500b\u65b0\u63d2\u4ef6\u3002\n\u662f\u5426\u8986\u84cb\u5df2\u6709\u63d2\u4ef6\uff1f",
			L"\u9078\u629e\u3057\u305f\u30a2\u30c9\u30aa\u30f3\u306b %d \u500b\u306e\u53d6\u308a\u8fbc\u307f\u6e08\u307f\u3068 %d \u500b\u306e\u65b0\u898f\u304c\u542b\u307e\u308c\u3066\u3044\u307e\u3059\u3002\n\u4e0a\u66f8\u304d\u3057\u307e\u3059\u304b\uff1f",
			L"\u0412\u044b\u0431\u0440\u0430\u043d\u043e %d \u0443\u0436\u0435 \u0438\u043c\u043f\u043e\u0440\u0442\u0438\u0440\u043e\u0432\u0430\u043d\u043d\u044b\u0445 \u0438 %d \u043d\u043e\u0432\u044b\u0445.\n\u041f\u0435\u0440\u0435\u0437\u0430\u043f\u0438\u0441\u0430\u0442\u044c?",
			L"La selecci\u00f3n incluye %d ya importado(s) y %d nuevo(s).\n\u00bfSobrescribir?",
			L"La s\u00e9lection inclut %d d\u00e9j\u00e0 import\u00e9(s) et %d nouveau(x).\n\u00c9craser ?",
			L"Auswahl enth\u00e4lt %d vorhandene und %d neue.\n\u00dcberschreiben?"
		} },
		{ "HL2SB_NativeAddons_PromptOverwriteAll", {
			L"All %d selected addon(s) are already imported.\nOverwrite existing files?",
			L"\u6240\u9009\u7684 %d \u4e2a\u63d2\u4ef6\u5747\u5df2\u5bfc\u5165\u3002\n\u662f\u5426\u8986\u76d6\u5df2\u6709\u6587\u4ef6\uff1f",
			L"\u6240\u9078\u7684 %d \u500b\u63d2\u4ef6\u5747\u5df2\u532f\u5165\u3002\n\u662f\u5426\u8986\u84cb\u5df2\u6709\u6a94\u6848\uff1f",
			L"\u9078\u629e\u3057\u305f %d \u500b\u306f\u3059\u3079\u3066\u53d6\u308a\u8fbc\u307f\u6e08\u307f\u3067\u3059\u3002\n\u4e0a\u66f8\u304d\u3057\u307e\u3059\u304b\uff1f",
			L"\u0412\u0441\u0435 %d \u0432\u044b\u0431\u0440\u0430\u043d\u043d\u044b\u0445 \u0443\u0436\u0435 \u0438\u043c\u043f\u043e\u0440\u0442\u0438\u0440\u043e\u0432\u0430\u043d\u044b.\n\u041f\u0435\u0440\u0435\u0437\u0430\u043f\u0438\u0441\u0430\u0442\u044c?",
			L"Los %d seleccionado(s) ya existen.\n\u00bfSobrescribir?",
			L"Les %d s\u00e9lectionn\u00e9(s) sont d\u00e9j\u00e0 import\u00e9s.\n\u00c9craser ?",
			L"Alle %d ausgew\u00e4hlten sind bereits importiert.\n\u00dcberschreiben?"
		} },
		{ "HL2SB_NativeAddons_PromptLocalUnrecognized", {
			L"This folder does not contain addon.json or standard addon directories (lua, materials, models, sound, maps).\nImport it into addons anyway?",
			L"\u8be5\u76ee\u5f55\u4e0d\u5305\u542b addon.json \u6216\u5e38\u89c1\u63d2\u4ef6\u5b50\u76ee\u5f55\uff08lua\u3001materials\u3001models\u3001sound\u3001maps\uff09\u3002\n\u4ecd\u8981\u5c06\u5176\u5bfc\u5165\u5230 addons \u5417\uff1f",
			L"\u6b64\u76ee\u9304\u4e0d\u5305\u542b addon.json \u6216\u5e38\u898b\u63d2\u4ef6\u5b50\u76ee\u9304\uff08lua\u3001materials\u3001models\u3001sound\u3001maps\uff09\u3002\n\u4ecd\u8981\u532f\u5165\u5230 addons \u55ce\uff1f",
			L"\u3053\u306e\u30d5\u30a9\u30eb\u30c0\u306b\u306f addon.json \u3084\u6a19\u6e96\u30b5\u30d6\u30d5\u30a9\u30eb\u30c0\u304c\u3042\u308a\u307e\u305b\u3093\u3002\naddons \u306b\u53d6\u308a\u8fbc\u307f\u307e\u3059\u304b\uff1f",
			L"\u041f\u0430\u043f\u043a\u0430 \u043d\u0435 \u0441\u043e\u0434\u0435\u0440\u0436\u0438\u0442 addon.json \u0438\u043b\u0438 \u0441\u0442\u0430\u043d\u0434\u0430\u0440\u0442\u043d\u044b\u0445 \u043f\u0430\u043f\u043e\u043a.\n\u0412\u0441\u0435 \u0440\u0430\u0432\u043d\u043e \u0438\u043c\u043f\u043e\u0440\u0442\u0438\u0440\u043e\u0432\u0430\u0442\u044c?",
			L"Esta carpeta no contiene addon.json ni carpetas est\u00e1ndar.\n\u00bfImportar igualmente?",
			L"Ce dossier ne contient pas addon.json.\nImporter quand m\u00eame ?",
			L"Ordner enth\u00e4lt kein addon.json.\nTrotzdem importieren?"
		} },
		{ "HL2SB_NativeAddons_PromptLocalOverwrite", {
			L"Addon folder '%ls' already exists in addons.\nOverwrite existing files?",
			L"\u63d2\u4ef6\u76ee\u5f55\u201c%ls\u201d\u5df2\u5b58\u5728\u4e8e addons \u4e2d\u3002\n\u662f\u5426\u8986\u76d6\u5df2\u6709\u6587\u4ef6\uff1f",
			L"\u63d2\u4ef6\u76ee\u9304\u300c%ls\u300d\u5df2\u5b58\u5728\u65bc addons \u4e2d\u3002\n\u662f\u5426\u8986\u84cb\u5df2\u6709\u6a94\u6848\uff1f",
			L"\u30d5\u30a9\u30eb\u30c0 '%ls' \u306f\u65e2\u306b addons \u306b\u5b58\u5728\u3057\u307e\u3059\u3002\n\u4e0a\u66f8\u304d\u3057\u307e\u3059\u304b\uff1f",
			L"\u041f\u0430\u043f\u043a\u0430 '%ls' \u0443\u0436\u0435 \u0435\u0441\u0442\u044c \u0432 addons.\n\u041f\u0435\u0440\u0435\u0437\u0430\u043f\u0438\u0441\u0430\u0442\u044c?",
			L"La carpeta '%ls' ya existe en addons.\n\u00bfSobrescribir?",
			L"Le dossier '%ls' existe d\u00e9j\u00e0 dans addons.\n\u00c9craser ?",
			L"Ordner '%ls' existiert bereits in addons.\n\u00dcberschreiben?"
		} },
		{ "HL2SB_NativeAddons_ImportSummary", {
			L"Import: +%d new, %d overwritten, %d skipped, %d failed",
			L"\u5bfc\u5165\u5b8c\u6210\uff1a\u65b0\u589e %d \u4e2a\uff0c\u8986\u76d6 %d \u4e2a\uff0c\u8df3\u8fc7 %d \u4e2a\uff0c\u5931\u8d25 %d \u4e2a",
			L"\u532f\u5165\u5b8c\u6210\uff1a\u65b0\u589e %d \u500b\uff0c\u8986\u84cb %d \u500b\uff0c\u8df3\u904e %d \u500b\uff0c\u5931\u6557 %d \u500b",
			L"\u53d6\u308a\u8fbc\u307f: \u65b0\u898f %d, \u4e0a\u66f8\u304d %d, \u30b9\u30ad\u30c3\u30d7 %d, \u5931\u6557 %d",
			L"\u0418\u043c\u043f\u043e\u0440\u0442: +%d \u043d\u043e\u0432., %d \u043f\u0435\u0440\u0435\u0437\u0430\u043f., %d \u043f\u0440\u043e\u043f., %d \u043e\u0448\u0438\u0431.",
			L"Importaci\u00f3n: +%d nuevo(s), %d sobrescrito(s), %d omitido(s), %d fallido(s)",
			L"Import: +%d nouveau(x), %d \u00e9cras\u00e9(s), %d ignor\u00e9(s), %d \u00e9chou\u00e9(s)",
			L"Import: +%d neu, %d \u00fcberschrieben, %d \u00fcbersprungen, %d fehlgeschlagen"
		} },
		{ "HL2SB_NativeAddons_ImportSummaryRestart", {
			L"Import: +%d new, %d overwritten, %d skipped, %d failed (restart to mount)",
			L"\u5bfc\u5165\u5b8c\u6210\uff1a\u65b0\u589e %d \u4e2a\uff0c\u8986\u76d6 %d \u4e2a\uff0c\u8df3\u8fc7 %d \u4e2a\uff0c\u5931\u8d25 %d \u4e2a\uff08\u91cd\u542f\u6216\u9000\u56de\u4e3b\u83dc\u5355\u540e\u6302\u8f7d\uff09",
			L"\u532f\u5165\u5b8c\u6210\uff1a\u65b0\u589e %d \u500b\uff0c\u8986\u84cb %d \u500b\uff0c\u8df3\u904e %d \u500b\uff0c\u5931\u6557 %d \u500b\uff08\u91cd\u555f\u5f8c\u639b\u8f09\uff09",
			L"\u53d6\u308a\u8fbc\u307f: \u65b0\u898f %d, \u4e0a\u66f8\u304d %d, \u30b9\u30ad\u30c3\u30d7 %d, \u5931\u6557 %d (\u518d\u8d77\u52d5\u5f8c\u306b\u30de\u30a6\u30f3\u30c8)",
			L"\u0418\u043c\u043f\u043e\u0440\u0442: +%d \u043d\u043e\u0432., %d \u043f\u0435\u0440\u0435\u0437\u0430\u043f., %d \u043f\u0440\u043e\u043f., %d \u043e\u0448\u0438\u0431. (\u043f\u0435\u0440\u0435\u0437\u0430\u043f\u0443\u0441\u043a)",
			L"Importaci\u00f3n: +%d nuevo(s), %d sobrescrito(s), %d omitido(s), %d fallido(s) (reiniciar)",
			L"Import: +%d nouveau(x), %d \u00e9cras\u00e9(s), %d ignor\u00e9(s), %d \u00e9chou\u00e9(s) (red\u00e9marrer)",
			L"Import: +%d neu, %d \u00fcberschrieben, %d \u00fcbersprungen, %d fehlgeschlagen (Neustart)"
		} },
		{ "HL2SB_NativeAddons_ImportSuccess", {
			L"Import completed.",
			L"\u63d2\u4ef6\u5bfc\u5165\u5b8c\u6210\u3002",
			L"\u63d2\u4ef6\u532f\u5165\u5b8c\u6210\u3002",
			L"\u53d6\u308a\u8fbc\u307f\u304c\u5b8c\u4e86\u3057\u307e\u3057\u305f\u3002",
			L"\u0418\u043c\u043f\u043e\u0440\u0442 \u0437\u0430\u0432\u0435\u0440\u0448\u0435\u043d.",
			L"Importaci\u00f3n completada.",
			L"Importation termin\u00e9e.",
			L"Import abgeschlossen."
		} },
		{ "HL2SB_NativeAddons_ImportFailed", {
			L"Some addons could not be imported.",
			L"\u90e8\u5206\u63d2\u4ef6\u5bfc\u5165\u5931\u8d25\u3002",
			L"\u90e8\u5206\u63d2\u4ef6\u532f\u5165\u5931\u6557\u3002",
			L"\u4e00\u90e8\u306e\u30a2\u30c9\u30aa\u30f3\u3092\u53d6\u308a\u8fbc\u3081\u307e\u305b\u3093\u3067\u3057\u305f\u3002",
			L"\u041d\u0435 \u0443\u0434\u0430\u043b\u043e\u0441\u044c \u0438\u043c\u043f\u043e\u0440\u0442\u0438\u0440\u043e\u0432\u0430\u0442\u044c \u0447\u0430\u0441\u0442\u044c \u0434\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u0439.",
			L"No se pudieron importar algunos complementos.",
			L"Certaines extensions n\u2019ont pas pu \u00eatre import\u00e9es.",
			L"Einige Add-ons konnten nicht importiert werden."
		} },
		{ "HL2SB_NativeAddons_BrokenLink", {
			L"Broken Link",
			L"\u5931\u6548\u8f6f\u94fe\u63a5",
			L"\u5931\u6548\u8edf\u9023\u7d50",
			L"\u30ea\u30f3\u30af\u5207\u308c",
			L"\u0411\u0438\u0442\u0430\u044f \u0441\u0441\u044b\u043b\u043a\u0430",
			L"Enlace roto",
			L"Lien cass\u00e9",
			L"Defekter Link"
		} },
		{ "HL2SB_NativeAddons_UpdateAvailable", {
			L"Update Available",
			L"\u53ef\u66f4\u65b0\uff08\u5de5\u574a\u6709\u65b0\u7248\uff09",
			L"\u53ef\u66f4\u65b0\uff08\u5de5\u4f5c\u574a\u6709\u65b0\u7248\uff09",
			L"\u66f4\u65b0\u53ef\u80fd",
			L"\u0414\u043e\u0441\u0442\u0443\u043f\u043d\u043e \u043e\u0431\u043d\u043e\u0432\u043b\u0435\u043d\u0438\u0435",
			L"Actualizaci\u00f3n disponible",
			L"Mise \u00e0 jour disponible",
			L"Update verf\u00fcgbar"
		} },
		{ "HL2SB_NativeAddons_Remove", {
			L"Remove",
			L"\u79fb\u9664",
			L"\u79fb\u9664",
			L"\u524a\u9664",
			L"\u0423\u0434\u0430\u043b\u0438\u0442\u044c",
			L"Eliminar",
			L"Supprimer",
			L"Entfernen"
		} },
		{ "HL2SB_NativeAddons_CleanBroken", {
			L"Clean Broken",
			L"\u6e05\u7406\u5931\u6548",
			L"\u6e05\u7406\u5931\u6548",
			L"\u5931\u52b9\u3092\u6574\u7406",
			L"\u041e\u0447\u0438\u0441\u0442\u0438\u0442\u044c \u0431\u0438\u0442\u044b\u0435",
			L"Limpiar rotos",
			L"Nettoyer cass\u00e9s",
			L"Defekte bereinigen"
		} },
		{ "HL2SB_NativeAddons_ConfirmRemoveTitle", {
			L"Remove Selected Addons?",
			L"\u786e\u8ba4\u79fb\u9664\u9009\u4e2d\u7684\u63d2\u4ef6\uff1f",
			L"\u78ba\u8a8d\u79fb\u9664\u9078\u4e2d\u7684\u63d2\u4ef6\uff1f",
			L"\u9078\u629e\u3057\u305f\u30a2\u30c9\u30aa\u30f3\u3092\u524a\u9664\u3057\u307e\u3059\u304b\uff1f",
			L"\u0423\u0434\u0430\u043b\u0438\u0442\u044c \u0432\u044b\u0431\u0440\u0430\u043d\u043d\u044b\u0435 \u0434\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u044f?",
			L"\u00bfEliminar complementos seleccionados?",
			L"Supprimer les extensions s\u00e9lectionn\u00e9es ?",
			L"Ausgew\u00e4hlte Add-ons entfernen?"
		} },
		{ "HL2SB_NativeAddons_RemoveBtn", {
			L"Remove",
			L"\u79fb\u9664",
			L"\u79fb\u9664",
			L"\u524a\u9664",
			L"\u0423\u0434\u0430\u043b\u0438\u0442\u044c",
			L"Eliminar",
			L"Supprimer",
			L"Entfernen"
		} },
		{ "HL2SB_NativeAddons_PromptRemove", {
			L"Remove %d selected addon(s)?\nSymlinks only remove the link itself and never delete Steam files.\nCopied or local addons will be deleted from the game folder.",
			L"\u786e\u5b9a\u8981\u79fb\u9664\u9009\u4e2d\u7684 %d \u4e2a\u63d2\u4ef6\u5417\uff1f\n\u8f6f\u94fe\u63a5\u4ec5\u5220\u9664\u94fe\u63a5\u672c\u8eab\uff0c\u4e0d\u4f1a\u5220\u9664 Steam \u521b\u610f\u5de5\u574a\u6e90\u6587\u4ef6\uff1b\n\u590d\u5236\u6216\u672c\u5730\u5bfc\u5165\u7684\u63d2\u4ef6\u5c06\u4ece\u6e38\u620f\u76ee\u5f55\u5220\u9664\u3002",
			L"\u78ba\u5b9a\u8981\u79fb\u9664\u9078\u4e2d\u7684 %d \u500b\u63d2\u4ef6\u55ce\uff1f\n\u8edf\u9023\u7d50\u50c5\u522a\u9664\u9023\u7d50\u672c\u8eab\uff0c\u4e0d\u6703\u522a\u9664 Steam \u5de5\u4f5c\u574a\u6e90\u6a94\u6848\uff1b\n\u8907\u88fd\u6216\u672c\u6a5f\u532f\u5165\u7684\u63d2\u4ef6\u5c07\u5f9e\u904a\u6232\u76ee\u9304\u522a\u9664\u3002",
			L"%d \u500b\u306e\u30a2\u30c9\u30aa\u30f3\u3092\u524a\u9664\u3057\u307e\u3059\u304b\uff1f\n\u30b7\u30f3\u30dc\u30ea\u30c3\u30af\u30ea\u30f3\u30af\u306e\u5834\u5408\u306f\u30ea\u30f3\u30af\u306e\u307f\u524a\u9664\u3055\u308c\u307e\u3059\u3002",
			L"\u0423\u0434\u0430\u043b\u0438\u0442\u044c %d \u0432\u044b\u0431\u0440\u0430\u043d\u043d\u044b\u0445 \u0434\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u0439?\n\u0421\u0441\u044b\u043b\u043a\u0438 \u0443\u0434\u0430\u043b\u044f\u044e\u0442\u0441\u044f \u0431\u0435\u0437 \u0443\u0434\u0430\u043b\u0435\u043d\u0438\u044f \u0444\u0430\u0439\u043b\u043e\u0432 Steam.",
			L"\u00bfEliminar %d complemento(s) seleccionado(s)?\nLos enlaces simb\u00f3licos no borran archivos de Steam.",
			L"Supprimer %d extension(s) s\u00e9lectionn\u00e9e(s) ?\nLes liens symboliques ne suppriment pas les fichiers Steam.",
			L"%d ausgew\u00e4hlte(s) Add-on(s) entfernen?\nSymlinks entfernen nur die Verkn\u00fcpfung."
		} },
		{ "HL2SB_NativeAddons_ConfirmCleanTitle", {
			L"Clean Broken Symlinks?",
			L"\u6e05\u7406\u5931\u6548\u7684\u8f6f\u94fe\u63a5\uff1f",
			L"\u6e05\u7406\u5931\u6548\u7684\u8edf\u9023\u7d50\uff1f",
			L"\u5931\u52b9\u30ea\u30f3\u30af\u3092\u6574\u7406\u3057\u307e\u3059\u304b\uff1f",
			L"\u041e\u0447\u0438\u0441\u0442\u0438\u0442\u044c \u0431\u0438\u0442\u044b\u0435 \u0441\u0441\u044b\u043b\u043a\u0438?",
			L"\u00bfLimpiar enlaces rotos?",
			L"Nettoyer les liens cass\u00e9s ?",
			L"Defekte Symlinks bereinigen?"
		} },
		{ "HL2SB_NativeAddons_CleanBtn", {
			L"Clean",
			L"\u6e05\u7406",
			L"\u6e05\u7406",
			L"\u6574\u7406",
			L"\u041e\u0447\u0438\u0441\u0442\u0438\u0442\u044c",
			L"Limpiar",
			L"Nettoyer",
			L"Bereinigen"
		} },
		{ "HL2SB_NativeAddons_PromptCleanBroken", {
			L"Clean %d broken symlink(s) whose Steam target folder is missing?\nOnly the broken links and stale cache files will be removed.",
			L"\u68c0\u6d4b\u5230 %d \u4e2a\u76ee\u6807\u5df2\u4e22\u5931\u7684\u5931\u6548\u8f6f\u94fe\u63a5\uff08\u53ef\u80fd\u5df2\u5728 Steam \u53d6\u6d88\u8ba2\u9605\uff09\u3002\n\u662f\u5426\u6e05\u7406\u8fd9\u4e9b\u5931\u6548\u94fe\u63a5\u53ca\u5176\u6b8b\u7559\u7f13\u5b58\uff1f",
			L"\u5075\u6e2c\u5230 %d \u500b\u76ee\u6a19\u5df2\u907a\u5931\u7684\u5931\u6548\u8edf\u9023\u7d50\uff08\u53ef\u80fd\u5df2\u5728 Steam \u53d6\u6d88\u8a02\u95b1\uff09\u3002\n\u662f\u5426\u6e05\u7406\u9019\u4e9b\u5931\u6548\u9023\u7d50\u53ca\u5176\u6b98\u7559\u5feb\u53d6\uff1f",
			L"\u30ea\u30f3\u30af\u5148\u304c\u898b\u3064\u304b\u3089\u306a\u3044 %d \u500b\u306e\u30b7\u30f3\u30dc\u30ea\u30c3\u30af\u30ea\u30f3\u30af\u3068\u30ad\u30e3\u30c3\u30b7\u30e5\u3092\u6574\u7406\u3057\u307e\u3059\u304b\uff1f",
			L"\u041e\u0447\u0438\u0441\u0442\u0438\u0442\u044c %d \u0431\u0438\u0442\u044b\u0445 \u0441\u0441\u044b\u043b\u043e\u043a \u0438 \u0443\u0441\u0442\u0430\u0440\u0435\u0432\u0448\u0438\u0439 \u043a\u044d\u0448?",
			L"\u00bfLimpiar %d enlace(s) roto(s) y su cach\u00e9 obsoleta?",
			L"Nettoyer %d lien(s) cass\u00e9(s) et leur cache obsol\u00e8te ?",
			L"%d defekte(n) Symlink(s) und veralteten Cache bereinigen?"
		} },
		{ "HL2SB_NativeAddons_RemoveSummary", {
			L"Removed %d addon(s).",
			L"\u5df2\u79fb\u9664 %d \u4e2a\u63d2\u4ef6\u3002",
			L"\u5df2\u79fb\u9664 %d \u500b\u63d2\u4ef6\u3002",
			L"%d \u500b\u306e\u30a2\u30c9\u30aa\u30f3\u3092\u524a\u9664\u3057\u307e\u3057\u305f\u3002",
			L"\u0423\u0434\u0430\u043b\u0435\u043d\u043e \u0434\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u0439: %d.",
			L"Se eliminaron %d complemento(s).",
			L"%d extension(s) supprim\u00e9e(s).",
			L"%d Add-on(s) entfernt."
		} },
		{ "HL2SB_NativeAddons_CleanSummary", {
			L"Cleaned %d broken link(s).",
			L"\u5df2\u6e05\u7406 %d \u4e2a\u5931\u6548\u8f6f\u94fe\u63a5\u3002",
			L"\u5df2\u6e05\u7406 %d \u500b\u5931\u6548\u8edf\u9023\u7d50\u3002",
			L"%d \u500b\u306e\u5931\u52b9\u30ea\u30f3\u30af\u3092\u6574\u7406\u3057\u307e\u3057\u305f\u3002",
			L"\u041e\u0447\u0438\u0449\u0435\u043d\u043e \u0431\u0438\u0442\u044b\u0445 \u0441\u0441\u044b\u043b\u043e\u043a: %d.",
			L"Se limpiaron %d enlace(s) roto(s).",
			L"%d lien(s) cass\u00e9(s) nettoy\u00e9(s).",
			L"%d defekte(r) Link(s) bereinigt."
		} },
		{ "HL2SB_NativeAddons_BrokenDetected", {
			L"Found %d broken Workshop symlink(s) (target missing).",
			L"\u68c0\u6d4b\u5230 %d \u4e2a\u5931\u6548\u8f6f\u94fe\u63a5\uff08\u76ee\u6807\u5df2\u4e22\u5931\uff0c\u53ef\u70b9\u51fb\u201c\u6e05\u7406\u5931\u6548\u201d\uff09\u3002",
			L"\u5075\u6e2c\u5230 %d \u500b\u5931\u6548\u8edf\u9023\u7d50\uff08\u76ee\u6a19\u5df2\u907a\u5931\uff0c\u53ef\u9ede\u64ca\u300c\u6e05\u7406\u5931\u6548\u300d\uff09\u3002",
			L"%d \u500b\u306e\u30ea\u30f3\u30af\u5207\u308c\u30a2\u30c9\u30aa\u30f3\u304c\u898b\u3064\u304b\u308a\u307e\u3057\u305f\u3002",
			L"\u041d\u0430\u0439\u0434\u0435\u043d\u043e %d \u0431\u0438\u0442\u044b\u0445 \u0441\u0441\u044b\u043b\u043e\u043a.",
			L"Se encontraron %d enlace(s) roto(s).",
			L"%d lien(s) cass\u00e9(s) d\u00e9tect\u00e9(s).",
			L"%d defekte(r) Symlink(s) gefunden."
		} },
		{ "HL2SB_NativeAddons_CannotModifyInMap", {
			L"Cannot overwrite or remove mounted addons while in a map. Disconnect first.",
			L"\u5f53\u524d\u6b63\u5728\u5730\u56fe\u4e2d\uff0c\u65e0\u6cd5\u8986\u76d6\u6216\u79fb\u9664\u5df2\u6302\u8f7d\u7684\u63d2\u4ef6\u3002\u8bf7\u5148\u9000\u56de\u4e3b\u83dc\u5355\u3002",
			L"\u76ee\u524d\u6b63\u5728\u5730\u5716\u4e2d\uff0c\u7121\u6cd5\u8986\u84cb\u6216\u79fb\u9664\u5df2\u639b\u8f09\u7684\u63d2\u4ef6\u3002\u8acb\u5148\u9000\u56de\u4e3b\u9078\u55ae\u3002",
			L"\u30de\u30c3\u30d7\u5185\u3067\u306f\u30de\u30a6\u30f3\u30c8\u6e08\u307f\u30a2\u30c9\u30aa\u30f3\u3092\u4e0a\u66f8\u304d\u30fb\u524a\u9664\u3067\u304d\u307e\u305b\u3093\u3002",
			L"\u041d\u0435\u043b\u044c\u0437\u044f \u043f\u0435\u0440\u0435\u0437\u0430\u043f\u0438\u0441\u0430\u0442\u044c \u0438\u043b\u0438 \u0443\u0434\u0430\u043b\u0438\u0442\u044c \u0434\u043e\u043f\u043e\u043b\u043d\u0435\u043d\u0438\u044f \u0432\u043e \u0432\u0440\u0435\u043c\u044f \u0438\u0433\u0440\u044b.",
			L"No se pueden modificar complementos montados en una partida.",
			L"Impossible de modifier les extensions mont\u00e9es en cours de partie.",
			L"Gemountete Add-ons k\u00f6nnen im Spiel nicht ge\u00e4ndert werden."
		} },
		{ "HL2SB_NativeAddons_SymlinkUnsupported", {
			L"Cannot create symlink/junction here (unsupported drive or permission denied). Use Copy instead.",
			L"\u65e0\u6cd5\u521b\u5efa\u8f6f\u94fe\u63a5\uff1a\u5f53\u524d\u78c1\u76d8\u4e0d\u652f\u6301\u6216\u6743\u9650\u4e0d\u8db3\uff0c\u8bf7\u6539\u7528\u201c\u590d\u5236\u5230 content/garrysmod\u201d\u3002",
			L"\u7121\u6cd5\u5efa\u7acb\u8edf\u9023\u7d50\uff1a\u76ee\u524d\u78c1\u789f\u4e0d\u652f\u63f4\u6216\u6b0a\u9650\u4e0d\u8db3\uff0c\u8acb\u6539\u7528\u300c\u8907\u88fd\u5230 content/garrysmod\u300d\u3002",
			L"\u30b7\u30f3\u30dc\u30ea\u30c3\u30af\u30ea\u30f3\u30af\u3092\u4f5c\u6210\u3067\u304d\u307e\u305b\u3093\u3002\u30b3\u30d4\u30fc\u3092\u4f7f\u7528\u3057\u3066\u304f\u3060\u3055\u3044\u3002",
			L"\u041d\u0435 \u0443\u0434\u0430\u043b\u043e\u0441\u044c \u0441\u043e\u0437\u0434\u0430\u0442\u044c \u0441\u0441\u044b\u043b\u043a\u0443. \u0418\u0441\u043f\u043e\u043b\u044c\u0437\u0443\u0439\u0442\u0435 \u043a\u043e\u043f\u0438\u0440\u043e\u0432\u0430\u043d\u0438\u0435.",
			L"No se pudo crear el enlace simb\u00f3lico. Use Copiar.",
			L"Impossible de cr\u00e9er le lien symbolique. Utilisez Copier.",
			L"Symlink konnte nicht erstellt werden. Bitte kopieren."
		} },
		{ "HL2SB_NativeAddons_BrokenDetailsMissing", {
			L"Target missing (unsubscribed in Steam or library drive disconnected).",
			L"\u76ee\u6807\u76ee\u5f55\u5df2\u4e22\u5931\uff08\u53ef\u80fd\u5df2\u5728 Steam \u53d6\u6d88\u8ba2\u9605\uff0c\u6216\u5e93\u6240\u5728\u78c1\u76d8\u672a\u8fde\u63a5\uff09\u3002",
			L"\u76ee\u6a19\u76ee\u9304\u5df2\u907a\u5931\uff08\u53ef\u80fd\u5df2\u5728 Steam \u53d6\u6d88\u8a02\u95b1\uff0c\u6216\u5eab\u6240\u5728\u78c1\u789f\u672a\u9023\u63a5\uff09\u3002",
			L"\u30ea\u30f3\u30af\u5148\u304c\u898b\u3064\u304b\u308a\u307e\u305b\u3093\u3002",
			L"\u0426\u0435\u043b\u0435\u0432\u0430\u044f \u043f\u0430\u043f\u043a\u0430 \u043e\u0442\u0441\u0443\u0442\u0441\u0442\u0432\u0443\u0435\u0442.",
			L"Falta la carpeta de destino.",
			L"Dossier cible manquant.",
			L"Zielordner fehlt."
		} },
		{ "HL2SB_NativeAddons_LinkTarget", {
			L"Link Target",
			L"\u94fe\u63a5\u76ee\u6807",
			L"\u9023\u7d50\u76ee\u6a19",
			L"\u30ea\u30f3\u30af\u5148",
			L"\u0426\u0435\u043b\u044c \u0441\u0441\u044b\u043b\u043a\u0438",
			L"Destino del enlace",
			L"Cible du lien",
			L"Link-Ziel"
		} },
		{ "HL2SB_NativeAddons_SourcePath", {
			L"Location",
			L"\u672c\u5730\u8def\u5f84",
			L"\u672c\u6a5f\u8def\u5f91",
			L"\u4fdd\u5b58\u5148",
			L"\u041f\u0443\u0442\u044c",
			L"Ubicaci\u00f3n",
			L"Emplacement",
			L"Speicherort"
		} },
		{ "HL2SB_NativeAddons_ColSize", {
			L"Size",
			L"\u5927\u5c0f",
			L"\u5927\u5c0f",
			L"\u30b5\u30a4\u30ba",
			L"\u0420\u0430\u0437\u043c\u0435\u0440",
			L"Tama\u00f1o",
			L"Taille",
			L"Gr\u00f6\u00dfe"
		} },
		{ "HL2SB_NativeAddons_ColDate", {
			L"Date",
			L"\u65e5\u671f",
			L"\u65e5\u671f",
			L"\u65e5\u4ed8",
			L"\u0414\u0430\u0442\u0430",
			L"Fecha",
			L"Date",
			L"Datum"
		} },
		{ "HL2SB_NativeAddons_FilterAll", {
			L"Filter: All",
			L"\u7b5b\u9009\uff1a\u5168\u90e8",
			L"\u7be9\u9078\uff1a\u5168\u90e8",
			L"\u7d5e\u8fbc\uff1a\u3059\u3079\u3066",
			L"\u0424\u0438\u043b\u044c\u0442\u0440: \u0412\u0441\u0435",
			L"Filtro: Todos",
			L"Filtre : Tout",
			L"Filter: Alle"
		} },
		{ "HL2SB_NativeAddons_FilterEnabled", {
			L"Filter: Enabled",
			L"\u7b5b\u9009\uff1a\u5df2\u542f\u7528",
			L"\u7be9\u9078\uff1a\u5df2\u555f\u7528",
			L"\u7d5e\u8fbc\uff1a\u6709\u52b9",
			L"\u0424\u0438\u043b\u044c\u0442\u0440: \u0412\u043a\u043b.",
			L"Filtro: Activos",
			L"Filtre : Activ\u00e9s",
			L"Filter: Aktiv"
		} },
		{ "HL2SB_NativeAddons_FilterDisabled", {
			L"Filter: Disabled",
			L"\u7b5b\u9009\uff1a\u5df2\u7981\u7528",
			L"\u7be9\u9078\uff1a\u5df2\u505c\u7528",
			L"\u7d5e\u8fbc\uff1a\u7121\u52b9",
			L"\u0424\u0438\u043b\u044c\u0442\u0440: \u0412\u044b\u043a\u043b.",
			L"Filtro: Inactivos",
			L"Filtre : D\u00e9sactiv\u00e9s",
			L"Filter: Inaktiv"
		} },
		{ "HL2SB_NativeAddons_FilterWorkshop", {
			L"Filter: Workshop",
			L"\u7b5b\u9009\uff1a\u521b\u610f\u5de5\u574a",
			L"\u7be9\u9078\uff1a\u5de5\u4f5c\u574a",
			L"\u7d5e\u8fbc\uff1a\u30ef\u30fc\u30af\u30b7\u30e7\u30c3\u30d7",
			L"\u0424\u0438\u043b\u044c\u0442\u0440: Workshop",
			L"Filtro: Workshop",
			L"Filtre : Workshop",
			L"Filter: Workshop"
		} },
		{ "HL2SB_NativeAddons_FilterLocal", {
			L"Filter: Local",
			L"\u7b5b\u9009\uff1a\u672c\u5730\u63d2\u4ef6",
			L"\u7be9\u9078\uff1a\u672c\u6a5f\u63d2\u4ef6",
			L"\u7d5e\u8fbc\uff1a\u30ed\u30fc\u30ab\u30eb",
			L"\u0424\u0438\u043b\u044c\u0442\u0440: \u041b\u043e\u043a\u0430\u043b\u044c\u043d\u044b\u0435",
			L"Filtro: Locales",
			L"Filtre : Locaux",
			L"Filter: Lokal"
		} },
		{ "HL2SB_NativeAddons_FilterBroken", {
			L"Filter: Broken",
			L"\u7b5b\u9009\uff1a\u5931\u6548\u94fe\u63a5",
			L"\u7be9\u9078\uff1a\u5931\u6548\u9023\u7d50",
			L"\u7d5e\u8fbc\uff1a\u30ea\u30f3\u30af\u5207\u308c",
			L"\u0424\u0438\u043b\u044c\u0442\u0440: \u0411\u0438\u0442\u044b\u0435",
			L"Filtro: Rotos",
			L"Filtre : Cass\u00e9s",
			L"Filter: Defekt"
		} },
		{ "HL2SB_NativeAddons_FilterAvailable", {
			L"Filter: Available",
			L"\u7b5b\u9009\uff1a\u53ef\u5bfc\u5165",
			L"\u7be9\u9078\uff1a\u53ef\u532f\u5165",
			L"\u7d5e\u8fbc\uff1a\u53d6\u8fbc\u53ef",
			L"\u0424\u0438\u043b\u044c\u0442\u0440: \u0414\u043e\u0441\u0442\u0443\u043f\u043d\u043e",
			L"Filtro: Disponibles",
			L"Filtre : Disponibles",
			L"Filter: Verf\u00fcgbar"
		} },
		{ "HL2SB_NativeAddons_FilterImported", {
			L"Filter: Imported",
			L"\u7b5b\u9009\uff1a\u5df2\u5bfc\u5165",
			L"\u7be9\u9078\uff1a\u5df2\u532f\u5165",
			L"\u7d5e\u8fbc\uff1a\u53d6\u8fbc\u6e08",
			L"\u0424\u0438\u043b\u044c\u0442\u0440: \u0418\u043c\u043f\u043e\u0440\u0442.",
			L"Filtro: Importados",
			L"Filtre : Import\u00e9s",
			L"Filter: Importiert"
		} },
		{ "HL2SB_NativeAddons_FilterOutdated", {
			L"Filter: Updates",
			L"\u7b5b\u9009\uff1a\u53ef\u66f4\u65b0",
			L"\u7be9\u9078\uff1a\u53ef\u66f4\u65b0",
			L"\u7d5e\u8fbc\uff1a\u66f4\u65b0\u6709",
			L"\u0424\u0438\u043b\u044c\u0442\u0440: \u041e\u0431\u043d\u043e\u0432\u043b\u0435\u043d\u0438\u044f",
			L"Filtro: Actualiz.",
			L"Filtre : Mises \u00e0 jour",
			L"Filter: Updates"
		} },
		{ "HL2SB_NativeAddons_FilterIncomplete", {
			L"Filter: Incomplete",
			L"\u7b5b\u9009\uff1a\u672a\u4e0b\u8f7d\u5b8c\u6574",
			L"\u7be9\u9078\uff1a\u672a\u4e0b\u8f09\u5b8c\u6574",
			L"\u7d5e\u8fbc\uff1a\u672a\u5b8c\u4e86",
			L"\u0424\u0438\u043b\u044c\u0442\u0440: \u041d\u0435\u043f\u043e\u043b\u043d.",
			L"Filtro: Incompletos",
			L"Filtre : Incomplets",
			L"Filter: Unvollst."
		} },
		{ "HL2SB_NativeAddons_SortNameAsc", {
			L"Sort: Name (A-Z)",
			L"\u6392\u5e8f\uff1a\u540d\u79f0 (A-Z)",
			L"\u6392\u5e8f\uff1a\u540d\u7a31 (A-Z)",
			L"\u4e26\u66ff\uff1a\u540d\u524d (A-Z)",
			L"\u0421\u043e\u0440\u0442: \u0418\u043c\u044f (A-Z)",
			L"Orden: Nombre (A-Z)",
			L"Tri : Nom (A-Z)",
			L"Sortierung: Name"
		} },
		{ "HL2SB_NativeAddons_SortSizeDesc", {
			L"Sort: Size (Largest)",
			L"\u6392\u5e8f\uff1a\u5927\u5c0f (\u4ece\u5927\u5230\u5c0f)",
			L"\u6392\u5e8f\uff1a\u5927\u5c0f (\u5f9e\u5927\u5230\u5c0f)",
			L"\u4e26\u66ff\uff1a\u30b5\u30a4\u30ba (\u964d\u9806)",
			L"\u0421\u043e\u0440\u0442: \u0420\u0430\u0437\u043c\u0435\u0440 (\u0443\u0431\u044b\u0432.)",
			L"Orden: Tama\u00f1o (Mayor)",
			L"Tri : Taille (D\u00e9croiss.)",
			L"Sort.: Gr\u00f6\u00dfe (Abst.)"
		} },
		{ "HL2SB_NativeAddons_SortSizeAsc", {
			L"Sort: Size (Smallest)",
			L"\u6392\u5e8f\uff1a\u5927\u5c0f (\u4ece\u5c0f\u5230\u5927)",
			L"\u6392\u5e8f\uff1a\u5927\u5c0f (\u5f9e\u5c0f\u5230\u5927)",
			L"\u4e26\u66ff\uff1a\u30b5\u30a4\u30ba (\u6607\u9806)",
			L"\u0421\u043e\u0440\u0442: \u0420\u0430\u0437\u043c\u0435\u0440 (\u0432\u043e\u0437\u0440.)",
			L"Orden: Tama\u00f1o (Menor)",
			L"Tri : Taille (Croiss.)",
			L"Sort.: Gr\u00f6\u00dfe (Aufst.)"
		} },
		{ "HL2SB_NativeAddons_SortDateDesc", {
			L"Sort: Date (Newest)",
			L"\u6392\u5e8f\uff1a\u65e5\u671f (\u6700\u65b0\u4f18\u5148)",
			L"\u6392\u5e8f\uff1a\u65e5\u671f (\u6700\u65b0\u512a\u5148)",
			L"\u4e26\u66ff\uff1a\u65e5\u4ed8 (\u65b0\u3057\u3044\u9806)",
			L"\u0421\u043e\u0440\u0442: \u0414\u0430\u0442\u0430 (\u043d\u043e\u0432\u044b\u0435)",
			L"Orden: Fecha (Recientes)",
			L"Tri : Date (R\u00e9cents)",
			L"Sort.: Datum (Neueste)"
		} },
		{ "HL2SB_NativeAddons_SortDateAsc", {
			L"Sort: Date (Oldest)",
			L"\u6392\u5e8f\uff1a\u65e5\u671f (\u6700\u65e9\u4f18\u5148)",
			L"\u6392\u5e8f\uff1a\u65e5\u671f (\u6700\u65e9\u512a\u5148)",
			L"\u4e26\u66ff\uff1a\u65e5\u4ed8 (\u53e4\u3044\u9806)",
			L"\u0421\u043e\u0440\u0442: \u0414\u0430\u0442\u0430 (\u0441\u0442\u0430\u0440\u044b\u0435)",
			L"Orden: Fecha (Antiguos)",
			L"Tri : Date (Anciens)",
			L"Sort.: Datum (\u00c4lteste)"
		} },
		{ "HL2SB_NativeAddons_SortState", {
			L"Sort: State",
			L"\u6392\u5e8f\uff1a\u72b6\u6001",
			L"\u6392\u5e8f\uff1a\u72c0\u614b",
			L"\u4e26\u66ff\uff1a\u72b6\u614b",
			L"\u0421\u043e\u0440\u0442: \u0421\u0442\u0430\u0442\u0443\u0441",
			L"Orden: Estado",
			L"Tri : \u00c9tat",
			L"Sortierung: Status"
		} },
	};
	for ( auto &label : addonLabels )
	{
		if ( !g_pVGuiLocalize->Find( label.pszToken ) )
			g_pVGuiLocalize->AddString( label.pszToken, const_cast<wchar_t *>( label.wszText[addonLanguage] ), "" );
	}

	// load mod info
	ModInfo().LoadCurrentGameInfo();

	// load localization file for kb_act.lst
	g_pVGuiLocalize->AddFile( "Resource/valve_%language%.txt", "GAME", true );

	enginevguifuncs = (IEngineVGui *)factory( VENGINE_VGUI_VERSION, NULL );
	enginesurfacefuncs = (vgui::ISurface *)factory(VGUI_SURFACE_INTERFACE_VERSION, NULL);
	gameuifuncs = (IGameUIFuncs *)factory( VENGINE_GAMEUIFUNCS_VERSION, NULL );
	matchmaking = (IMatchmaking *)factory( VENGINE_MATCHMAKING_VERSION, NULL );
	xboxsystem = (IXboxSystem *)factory( XBOXSYSTEM_INTERFACE_VERSION, NULL );
	g_pEngineClientReplay = (IEngineClientReplay *)factory( ENGINE_REPLAY_CLIENT_INTERFACE_VERSION, NULL );

	if ( ModInfo().SupportsVR() && CommandLine()->CheckParm( "-vr" ) )
	{
		g_pSourceVR = (ISourceVirtualReality *)factory( SOURCE_VIRTUAL_REALITY_INTERFACE_VERSION, NULL );
	}

	// NOTE: g_pEngineReplay intentionally not checked here
	if ( !enginesurfacefuncs || !gameuifuncs || !enginevguifuncs || !xboxsystem || (IsX360() && !matchmaking) )
	{
		Error( "CGameUI::Initialize() failed to get necessary interfaces\n" );
	}

	vgui::VPANEL rootpanel = enginevguifuncs->GetPanel( PANEL_GAMEUIDLL );

	// setup base panel
	staticPanel = new CBasePanel();
	staticPanel->SetBounds(0, 0, 400, 300 );
	staticPanel->SetPaintBorderEnabled( false );
	staticPanel->SetPaintBackgroundEnabled( true );
	staticPanel->SetPaintEnabled( false );
	staticPanel->SetVisible( true );
	staticPanel->SetMouseInputEnabled( false );
	staticPanel->SetKeyBoardInputEnabled( false );
	staticPanel->SetParent(rootpanel);
}

void CGameUI::PostInit()
{
	if ( IsX360() )
	{
		enginesound->PrecacheSound( "UI/buttonrollover.wav", true, true );
		enginesound->PrecacheSound( "UI/buttonclick.wav", true, true );
		enginesound->PrecacheSound( "UI/buttonclickrelease.wav", true, true );
		enginesound->PrecacheSound( "player/suit_denydevice.wav", true, true );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Sets the specified panel as the background panel for the loading
//		dialog.  If NULL, default background is used.  If you set a panel,
//		it should be full-screen with an opaque background, and must be a VGUI popup.
//-----------------------------------------------------------------------------
void CGameUI::SetLoadingBackgroundDialog( vgui::VPANEL panel )
{
	if ( g_hLoadingBackgroundDialog && g_hLoadingBackgroundDialog != panel )
	{
		HideLoadingBackgroundDialog();
		if ( g_hLoadingDialog.Get() && vgui::input()->GetAppModalSurface() == g_hLoadingDialog->GetVPanel() )
			vgui::input()->SetAppModalSurface( NULL );
	}
	g_hLoadingBackgroundDialog = panel;
}

void CGameUI::BonusMapUnlock( const char *pchFileName, const char *pchMapName )
{
	if ( !pchFileName || pchFileName[ 0 ] == '\0' || 
		 !pchMapName || pchMapName[ 0 ] == '\0' )
	{
		if ( !g_pBonusMapsDialog )
			return;

		g_pBonusMapsDialog->SetSelectedBooleanStatus( "lock", false );
		return;
	}

	if ( BonusMapsDatabase()->SetBooleanStatus( "lock", pchFileName, pchMapName, false ) )
	{
		BonusMapsDatabase()->RefreshMapData();

		if ( !g_pBonusMapsDialog )
		{
			// It unlocked without the bonus maps menu open, so flash the menu item
			CBasePanel *pBasePanel = BasePanel();
			if ( pBasePanel )
			{
				if ( GameUI().IsConsoleUI() )
				{
					if ( Q_stricmp( pchFileName, "scripts/advanced_chambers" ) == 0 )
					{
						pBasePanel->SetMenuItemBlinkingState( "OpenNewGameDialog", true );
					}
				}
				else
				{
					pBasePanel->SetMenuItemBlinkingState( "OpenBonusMapsDialog", true );
				}
			}

			BonusMapsDatabase()->SetBlink( true );
		}
		else
			g_pBonusMapsDialog->RefreshData();	// Update the open dialog
	}
}

void CGameUI::BonusMapComplete( const char *pchFileName, const char *pchMapName )
{
	if ( !pchFileName || pchFileName[ 0 ] == '\0' || 
		 !pchMapName || pchMapName[ 0 ] == '\0' )
	{
		if ( !g_pBonusMapsDialog )
			return;

		g_pBonusMapsDialog->SetSelectedBooleanStatus( "complete", true );
		BonusMapsDatabase()->RefreshMapData();
		g_pBonusMapsDialog->RefreshData();
		return;
	}

	if ( BonusMapsDatabase()->SetBooleanStatus( "complete", pchFileName, pchMapName, true ) )
	{
		BonusMapsDatabase()->RefreshMapData();

		// Update the open dialog
		if ( g_pBonusMapsDialog )
			g_pBonusMapsDialog->RefreshData();
	}
}

void CGameUI::BonusMapChallengeUpdate( const char *pchFileName, const char *pchMapName, const char *pchChallengeName, int iBest )
{
	if ( !pchFileName || pchFileName[ 0 ] == '\0' || 
		 !pchMapName || pchMapName[ 0 ] == '\0' || 
		 !pchChallengeName || pchChallengeName[ 0 ] == '\0' )
	{
		return;
	}
	else
	{
		if ( BonusMapsDatabase()->UpdateChallengeBest( pchFileName, pchMapName, pchChallengeName, iBest ) )
		{
			// The challenge best changed, so write it to the file
			BonusMapsDatabase()->WriteSaveData();
			BonusMapsDatabase()->RefreshMapData();

			// Update the open dialog
			if ( g_pBonusMapsDialog )
				g_pBonusMapsDialog->RefreshData();
		}
	}
}

void CGameUI::BonusMapChallengeNames( char *pchFileName, char *pchMapName, char *pchChallengeName )
{
	if ( !pchFileName || !pchMapName || !pchChallengeName )
		return;

	BonusMapsDatabase()->GetCurrentChallengeNames( pchFileName, pchMapName, pchChallengeName );
}

void CGameUI::BonusMapChallengeObjectives( int &iBronze, int &iSilver, int &iGold )
{
	BonusMapsDatabase()->GetCurrentChallengeObjectives( iBronze, iSilver, iGold );
}

void CGameUI::BonusMapDatabaseSave( void )
{
	BonusMapsDatabase()->WriteSaveData();
}

int CGameUI::BonusMapNumAdvancedCompleted( void )
{
	return BonusMapsDatabase()->NumAdvancedComplete();
}

void CGameUI::BonusMapNumMedals( int piNumMedals[ 3 ] )
{
	BonusMapsDatabase()->NumMedals( piNumMedals );
}

//-----------------------------------------------------------------------------
// Purpose: connects to client interfaces
//-----------------------------------------------------------------------------
void CGameUI::Connect( CreateInterfaceFn gameFactory )
{
	g_pGameClientExports = (IGameClientExports *)gameFactory(GAMECLIENTEXPORTS_INTERFACE_VERSION, NULL);

	achievementmgr = engine->GetAchievementMgr();

	if (!g_pGameClientExports)
	{
		Error("CGameUI::Initialize() failed to get necessary interfaces\n");
	}

	m_GameFactory = gameFactory;
}

//-----------------------------------------------------------------------------
// Purpose: Callback function; sends platform Shutdown message to specified window
//-----------------------------------------------------------------------------
int __stdcall SendShutdownMsgFunc(WHANDLE hwnd, int lparam)
{
	Sys_PostMessage(hwnd, Sys_RegisterWindowMessage("ShutdownValvePlatform"), 0, 1);
	return 1;
}

//-----------------------------------------------------------------------------
// Purpose: Searches for GameStartup*.mp3 files in the sound/ui folder and plays one
//-----------------------------------------------------------------------------
void CGameUI::PlayGameStartupSound()
{
	if ( IsX360() )
		return;

	if ( CommandLine()->FindParm( "-nostartupsound" ) )
		return;

	FileFindHandle_t fh;

	CUtlVector<char *> fileNames;
	char path[ 512 ];

	bool bHolidayFound = false;

	// only want to run the holiday check for TF2
	const char *pGameName = CommandLine()->ParmValue( "-game", "hl2" );
	if ( ( Q_stricmp( pGameName, "tf" ) == 0 ) || ( Q_stricmp( pGameName, "tf_beta" ) == 0 ) )
	{
		// check for a holiday sound file
		const char *pszHoliday = NULL;
	
		if ( GameClientExports() )
		{
			pszHoliday = GameClientExports()->GetHolidayString();
			if ( pszHoliday && pszHoliday[0] )
			{
				Q_snprintf( path, sizeof( path ), "sound/ui/holiday/gamestartup_%s*.mp3", pszHoliday );
				Q_FixSlashes( path );

				char const *fn = g_pFullFileSystem->FindFirstEx( path, "MOD", &fh );
				{
					if ( fn )
					{
						bHolidayFound = true;
					}
				}
			}
		}
	}

	// only want to do this if we haven't found a holiday file
	if ( !bHolidayFound )
	{
		Q_snprintf( path, sizeof( path ), "sound/ui/gamestartup*.mp3" );
		Q_FixSlashes( path );
	}

	char const *fn = g_pFullFileSystem->FindFirstEx( path, "MOD", &fh );
	if ( fn )
	{
		do
		{
			char ext[ 10 ];
			Q_ExtractFileExtension( fn, ext, sizeof( ext ) );

			if ( !Q_stricmp( ext, "mp3" ) )
			{
				char temp[ 512 ];
				if ( bHolidayFound )
				{
					Q_snprintf( temp, sizeof( temp ), "ui/holiday/%s", fn );
				}
				else
				{
					Q_snprintf( temp, sizeof( temp ), "ui/%s", fn );
				}

				char *found = new char[ strlen( temp ) + 1 ];
				Q_strncpy( found, temp, strlen( temp ) + 1 );

				Q_FixSlashes( found );
				fileNames.AddToTail( found );
			}
	
			fn = g_pFullFileSystem->FindNext( fh );

		} while ( fn );

		g_pFullFileSystem->FindClose( fh );
	}

	// did we find any?
	if ( fileNames.Count() > 0 )
	{
#ifdef WIN32
		SYSTEMTIME SystemTime;
		GetSystemTime( &SystemTime );
		int index = SystemTime.wMilliseconds % fileNames.Count();
#else
		struct timeval tm;
		gettimeofday( &tm, NULL );
		int index = tm.tv_usec/1000 % fileNames.Count();
#endif

		if ( fileNames.IsValidIndex( index ) && fileNames[index] )
		{
			// Play the Saxxy music if we're in saxxy mode.
#if defined( SAXXYMAINMENU_ENABLED )
			bool bIsTF = false;
			const char *pGameDir = engine->GetGameDirectory();
			if ( pGameDir )
			{
				// Is the game TF?
				const int nStrLen = V_strlen( pGameDir );
				bIsTF = nStrLen
					&& nStrLen >= 2 &&
					pGameDir[nStrLen-2] == 't' &&
					pGameDir[nStrLen-1] == 'f';
			}

			// escape chars "*#" make it stream, and be affected by snd_musicvolume
			const char *pSoundFile = bIsTF ? "ui/holiday/gamestartup_saxxy.mp3" : fileNames[index];
#else
			const char *pSoundFile = fileNames[index];
#endif

			char found[ 512 ];
			Q_snprintf( found, sizeof( found ), "play *#%s", pSoundFile );

			engine->ClientCmd_Unrestricted( found );
		}

		fileNames.PurgeAndDeleteElements();
	}
}

//-----------------------------------------------------------------------------
// Purpose: Called to setup the game UI
//-----------------------------------------------------------------------------
void CGameUI::Start()
{
	// determine Steam location for configuration
	if ( !FindPlatformDirectory( m_szPlatformDir, sizeof( m_szPlatformDir ) ) )
		return;

	if ( IsPC() )
	{
		// setup config file directory
		char szConfigDir[512];
		Q_strncpy( szConfigDir, m_szPlatformDir, sizeof( szConfigDir ) );
		Q_strncat( szConfigDir, "config", sizeof( szConfigDir ), COPY_ALL_CHARACTERS );

		Msg( "Steam config directory: %s\n", szConfigDir );

		g_pFullFileSystem->AddSearchPath(szConfigDir, "CONFIG");
		g_pFullFileSystem->CreateDirHierarchy("", "CONFIG");

		// user dialog configuration
		vgui::system()->SetUserConfigFile("InGameDialogConfig.vdf", "CONFIG");

		g_pFullFileSystem->AddSearchPath( "platform", "PLATFORM" );
	}

	// localization
	g_pVGuiLocalize->AddFile( "Resource/platform_%language%.txt");
	g_pVGuiLocalize->AddFile( "Resource/vgui_%language%.txt");

	Sys_SetLastError( SYS_NO_ERROR );

	if ( IsPC() )
	{
		if ( !IsPosix() )
		{
			// Alfred says this is really, really old code that does some wacky crap that only
			//  happened in the first version of HL and it's the only game that does this and
			//  it was a steam testing type thing and we don't need to do it on Posix, etc.

			g_hMutex = Sys_CreateMutex( "ValvePlatformUIMutex" );
			g_hWaitMutex = Sys_CreateMutex( "ValvePlatformWaitMutex" );
			if ( g_hMutex == 0 || g_hWaitMutex == 0 || Sys_GetLastError() == SYS_ERROR_INVALID_HANDLE )
			{
				// error, can't get handle to mutex
				if (g_hMutex)
				{
					Sys_ReleaseMutex(g_hMutex);
				}
				if (g_hWaitMutex)
				{
					Sys_ReleaseMutex(g_hWaitMutex);
				}
				g_hMutex = NULL;
				g_hWaitMutex = NULL;
				Error("Steam Error: Could not access Steam, bad mutex\n");
				return;
			}
			unsigned int waitResult = Sys_WaitForSingleObject(g_hMutex, 0);
			if (!(waitResult == SYS_WAIT_OBJECT_0 || waitResult == SYS_WAIT_ABANDONED))
			{
				// mutex locked, need to deactivate Steam (so we have the Friends/ServerBrowser data files)
				// get the wait mutex, so that Steam.exe knows that we're trying to acquire ValveTrackerMutex
				waitResult = Sys_WaitForSingleObject(g_hWaitMutex, 0);
#ifdef WIN32
				if (waitResult == SYS_WAIT_OBJECT_0 || waitResult == SYS_WAIT_ABANDONED)
				{
					Sys_EnumWindows(SendShutdownMsgFunc, 1);
				}
#endif
			}
		}
			
		// Delay playing the startup music until the first frame
		m_bPlayGameStartupSound = true;

		// now we are set up to check every frame to see if we can friends/server browser
		m_bTryingToLoadFriends = true;
		m_iFriendsLoadPauseFrames = 1;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Validates the user has a cdkey in the registry
//-----------------------------------------------------------------------------
void CGameUI::ValidateCDKey()
{
	// this check is disabled, since we have no plans for an offline version of hl2
#if 0
	//!! hack, write out a regkey for now so developers don't have to type it in
	//!! undo this before release
	vgui::system()->SetRegistryString("HKEY_CURRENT_USER\\Software\\Valve\\Source\\Settings\\EncryptedCDKey", "QOgi:JXrJj<Eb8abkESf4Pg;OfofJwDzRsyH>AdjtyPnV[FB");

	// see what's in the registry
	if (!CCDKeyEntryDialog::IsValidWeakCDKeyInRegistry())
	{
		m_hCDKeyEntryDialog = new CCDKeyEntryDialog(NULL, false);
		m_hCDKeyEntryDialog->Activate();
	}
#endif
}

//-----------------------------------------------------------------------------
// Purpose: Finds which directory the platform resides in
// Output : Returns true on success, false on failure.
//-----------------------------------------------------------------------------
bool CGameUI::FindPlatformDirectory(char *platformDir, int bufferSize)
{
	platformDir[0] = '\0';

	if ( platformDir[0] == '\0' )
	{
		// we're not under steam, so setup using path relative to game
		if ( IsPC() )
		{
#ifdef WIN32
			if ( ::GetModuleFileName( ( HINSTANCE )GetModuleHandle( NULL ), platformDir, bufferSize ) )
			{
				char *lastslash = strrchr(platformDir, '\\'); // this should be just before the filename
				if ( lastslash )
				{
					*lastslash = 0;
					Q_strncat(platformDir, "\\platform\\", bufferSize, COPY_ALL_CHARACTERS );
					return true;
				}
			}
#else
			if ( getcwd( platformDir, bufferSize ) )
			{
				V_AppendSlash( platformDir, bufferSize );
				Q_strncat(platformDir, "platform", bufferSize, COPY_ALL_CHARACTERS );
				V_AppendSlash( platformDir, bufferSize );
				return true;
			}
#endif			
		}
		else
		{
			// xbox fetches the platform path from exisiting platform search path
			// path to executeable is not correct for xbox remote configuration
			if ( g_pFullFileSystem->GetSearchPath( "PLATFORM", false, platformDir, bufferSize ) )
			{
				char *pSeperator = strchr( platformDir, ';' );
				if ( pSeperator )
					*pSeperator = '\0';
				return true;
			}
		}

		Error( "Unable to determine platform directory\n" );
		return false;
	}

	return (platformDir[0] != 0);
}

//-----------------------------------------------------------------------------
// Purpose: Called to Shutdown the game UI system
//-----------------------------------------------------------------------------
void CGameUI::Shutdown()
{
	// notify all the modules of Shutdown
	g_VModuleLoader.ShutdownPlatformModules();

	// unload the modules them from memory
	g_VModuleLoader.UnloadPlatformModules();

	ModInfo().FreeModInfo();
	
	// release platform mutex
	// close the mutex
	if (g_hMutex)
	{
		Sys_ReleaseMutex(g_hMutex);
	}
	if (g_hWaitMutex)
	{
		Sys_ReleaseMutex(g_hWaitMutex);
	}
	
	BonusMapsDatabase()->WriteSaveData();

	steamapicontext->Clear();
	

	ConVar_Unregister();
	DisconnectTier3Libraries();
	DisconnectTier2Libraries();
	DisconnectTier1Libraries();
}

//-----------------------------------------------------------------------------
// Purpose: just wraps an engine call to activate the gameUI
//-----------------------------------------------------------------------------
void CGameUI::ActivateGameUI()
{
	engine->ExecuteClientCmd("gameui_activate");
}

//-----------------------------------------------------------------------------
// Purpose: just wraps an engine call to hide the gameUI
//-----------------------------------------------------------------------------
void CGameUI::HideGameUI()
{
	engine->ExecuteClientCmd("gameui_hide");
}

//-----------------------------------------------------------------------------
// Purpose: Toggle allowing the engine to hide the game UI with the escape key
//-----------------------------------------------------------------------------
void CGameUI::PreventEngineHideGameUI()
{
	engine->ExecuteClientCmd("gameui_preventescape");
}

//-----------------------------------------------------------------------------
// Purpose: Toggle allowing the engine to hide the game UI with the escape key
//-----------------------------------------------------------------------------
void CGameUI::AllowEngineHideGameUI()
{
	engine->ExecuteClientCmd("gameui_allowescape");
}

//-----------------------------------------------------------------------------
// Purpose: Activate the game UI
//-----------------------------------------------------------------------------
void CGameUI::OnGameUIActivated()
{
	m_bActivatedUI = true;

	// hide/show the main panel to Activate all game ui
	staticPanel->SetVisible( true );

	// pause the server in single player
	if ( engine->GetMaxClients() <= 1 )
	{
		engine->ClientCmd_Unrestricted( "setpause" );
	}

	SetSavedThisMenuSession( false );

	// notify taskbar
	BasePanel()->OnGameUIActivated();

	if ( GameClientExports() )
		GameClientExports()->OnGameUIActivated();
}

//-----------------------------------------------------------------------------
// Purpose: Hides the game ui, in whatever state it's in
//-----------------------------------------------------------------------------
void CGameUI::OnGameUIHidden()
{
	if ( GameClientExports() )
		GameClientExports()->OnGameUIHidden();

	// unpause the game when leaving the UI
	if ( engine->GetMaxClients() <= 1 )
	{
		engine->ClientCmd_Unrestricted("unpause");
	}

	BasePanel()->OnGameUIHidden();
}

//-----------------------------------------------------------------------------
// Purpose: paints all the vgui elements
//-----------------------------------------------------------------------------
void CGameUI::RunFrame()
{
	if ( IsX360() && m_bOpenProgressOnStart )
	{
		StartProgressBar();
		m_bOpenProgressOnStart = false;
	}

	// resize the background panel to the screen size
	int wide, tall;
	vgui::surface()->GetScreenSize(wide, tall);
	staticPanel->SetSize(wide,tall);

	// Run frames
	g_VModuleLoader.RunFrame();
	BasePanel()->RunFrame();

	// Play the start-up music the first time we run frame
	if ( IsPC() && m_bPlayGameStartupSound )
	{
		PlayGameStartupSound();
		m_bPlayGameStartupSound = false;
	}

	if ( IsPC() && ( ( IsPosix() && m_bTryingToLoadFriends ) || 
					( m_bTryingToLoadFriends && m_iFriendsLoadPauseFrames-- < 1 && g_hMutex && g_hWaitMutex ) ) )
	{
		// try and load Steam platform files
		unsigned int waitResult = Sys_WaitForSingleObject(g_hMutex, 0);
		if ( IsPosix() || ( waitResult == SYS_WAIT_OBJECT_0 || waitResult == SYS_WAIT_ABANDONED ))
		{
			// we got the mutex, so load Friends/Serverbrowser
			// clear the loading flag
			m_bTryingToLoadFriends = false;
			g_VModuleLoader.LoadPlatformModules(&m_GameFactory, 1, false);

			// release the wait mutex
			if ( !IsPosix() )
				Sys_ReleaseMutex(g_hWaitMutex);

			// notify the game of our game name
			const char *fullGamePath = engine->GetGameDirectory();
			const char *pathSep = strrchr( fullGamePath, '/' );
			if ( !pathSep )
			{
				pathSep = strrchr( fullGamePath, '\\' );
			}
			if ( pathSep )
			{
				KeyValues *pKV = new KeyValues("ActiveGameName" );
				pKV->SetString( "name", pathSep + 1 );
				pKV->SetInt( "appid", engine->GetAppID() );
				KeyValues *modinfo = new KeyValues("ModInfo");
				if ( modinfo->LoadFromFile( g_pFullFileSystem, "gameinfo.txt" ) )
				{
					pKV->SetString( "game", modinfo->GetString( "game", "" ) );
				}
				modinfo->deleteThis();
				
				g_VModuleLoader.PostMessageToAllModules( pKV );
			}

			// notify the ui of a game connect if we're already in a game
			if (m_iGameIP)
			{
				SendConnectedToGameMessage();
			}
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: Called when the game connects to a server
//-----------------------------------------------------------------------------
void CGameUI::OLD_OnConnectToServer(const char *game, int IP, int port)
{
	// Nobody should use this anymore because the query port and the connection port can be different.
	// Use OnConnectToServer2 instead.
	Assert( false );
	OnConnectToServer2( game, IP, port, port );
}

//-----------------------------------------------------------------------------
// Purpose: Called when the game connects to a server
//-----------------------------------------------------------------------------
void CGameUI::OnConnectToServer2(const char *game, int IP, int connectionPort, int queryPort)
{
	m_iGameIP = IP;
	m_iGameConnectionPort = connectionPort;
	m_iGameQueryPort = queryPort;

	SendConnectedToGameMessage();
}


void CGameUI::SendConnectedToGameMessage()
{
	KeyValues *kv = new KeyValues( "ConnectedToGame" );
	kv->SetInt( "ip", m_iGameIP );
	kv->SetInt( "connectionport", m_iGameConnectionPort );
	kv->SetInt( "queryport", m_iGameQueryPort );

	g_VModuleLoader.PostMessageToAllModules( kv );
}

//-----------------------------------------------------------------------------
// Purpose: Called when the game disconnects from a server
//-----------------------------------------------------------------------------
void CGameUI::OnDisconnectFromServer( uint8 eSteamLoginFailure )
{
	m_iGameIP = 0;
	m_iGameConnectionPort = 0;
	m_iGameQueryPort = 0;

	g_VModuleLoader.PostMessageToAllModules(new KeyValues("DisconnectedFromGame"));

	if ( eSteamLoginFailure == STEAMLOGINFAILURE_NOSTEAMLOGIN )
	{
		if ( g_hLoadingDialog )
		{
			g_hLoadingDialog->DisplayNoSteamConnectionError();
		}
	}
	else if ( eSteamLoginFailure == STEAMLOGINFAILURE_VACBANNED )
	{
		if ( g_hLoadingDialog )
		{
			g_hLoadingDialog->DisplayVACBannedError();
		}
	}
	else if ( eSteamLoginFailure == STEAMLOGINFAILURE_LOGGED_IN_ELSEWHERE )
	{
		if ( g_hLoadingDialog )
		{
			g_hLoadingDialog->DisplayLoggedInElsewhereError();
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: activates the loading dialog on level load start
//-----------------------------------------------------------------------------
void CGameUI::OnLevelLoadingStarted( bool bShowProgressDialog )
{
	g_VModuleLoader.PostMessageToAllModules( new KeyValues( "LoadingStarted" ) );

	// notify
	BasePanel()->OnLevelLoadingStarted();

	if ( bShowProgressDialog )
	{
		StartProgressBar();
	}

	// Don't play the start game sound if this happens before we get to the first frame
	m_bPlayGameStartupSound = false;
}

//-----------------------------------------------------------------------------
// Purpose: closes any level load dialog
//-----------------------------------------------------------------------------
void CGameUI::OnLevelLoadingFinished(bool bError, const char *failureReason, const char *extendedReason)
{
	StopProgressBar( bError, failureReason, extendedReason );

	// notify all the modules
	g_VModuleLoader.PostMessageToAllModules( new KeyValues( "LoadingFinished" ) );

	// hide the UI
	HideGameUI();

	// notify
	BasePanel()->OnLevelLoadingFinished();
}

//-----------------------------------------------------------------------------
// Purpose: Updates progress bar
// Output : Returns true if screen should be redrawn
//-----------------------------------------------------------------------------
bool CGameUI::UpdateProgressBar(float progress, const char *statusText)
{
	// if either the progress bar or the status text changes, redraw the screen
	bool bRedraw = false;

	if ( ContinueProgressBar( progress ) )
	{
		bRedraw = true;
	}
		
	if ( SetProgressBarStatusText( statusText ) )
	{
		bRedraw = true;
	}

	return bRedraw;
}


//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CGameUI::StartProgressBar()
{
	if ( !g_hLoadingDialog.Get() )
	{
		g_hLoadingDialog = new CLoadingDialog(staticPanel);
	}

	// open a loading dialog
	m_szPreviousStatusText[0] = 0;
	g_hLoadingDialog->SetProgressPoint(0.0f);
	g_hLoadingDialog->Open();
}

//-----------------------------------------------------------------------------
// Purpose: returns true if the screen should be updated
//-----------------------------------------------------------------------------
bool CGameUI::ContinueProgressBar( float progressFraction )
{
	if (!g_hLoadingDialog.Get())
		return false;

	g_hLoadingDialog->Activate();
	return g_hLoadingDialog->SetProgressPoint(progressFraction);
}

//-----------------------------------------------------------------------------
// Purpose: stops progress bar, displays error if necessary
//-----------------------------------------------------------------------------
void CGameUI::StopProgressBar(bool bError, const char *failureReason, const char *extendedReason)
{
	if (!g_hLoadingDialog.Get() && bError)
	{
		g_hLoadingDialog = new CLoadingDialog(staticPanel);
	}

	if (!g_hLoadingDialog.Get())
		return;

	if ( !IsX360() && bError )
	{
		// turn the dialog to error display mode
		g_hLoadingDialog->DisplayGenericError(failureReason, extendedReason);
	}
	else
	{
		// close loading dialog
		g_hLoadingDialog->Close();
		g_hLoadingDialog = NULL;
	}
	// should update the background to be in a transition here
}

//-----------------------------------------------------------------------------
// Purpose: sets loading info text
//-----------------------------------------------------------------------------
bool CGameUI::SetProgressBarStatusText(const char *statusText)
{
	if (!g_hLoadingDialog.Get())
		return false;

	if (!statusText)
		return false;

	if (!stricmp(statusText, m_szPreviousStatusText))
		return false;

	g_hLoadingDialog->SetStatusText(statusText);
	Q_strncpy(m_szPreviousStatusText, statusText, sizeof(m_szPreviousStatusText));
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CGameUI::SetSecondaryProgressBar(float progress /* range [0..1] */)
{
	if (!g_hLoadingDialog.Get())
		return;

	g_hLoadingDialog->SetSecondaryProgress(progress);
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CGameUI::SetSecondaryProgressBarText(const char *statusText)
{
	if (!g_hLoadingDialog.Get())
		return;

	g_hLoadingDialog->SetSecondaryProgressText(statusText);
}

//-----------------------------------------------------------------------------
// Purpose: Returns prev settings
//-----------------------------------------------------------------------------
bool CGameUI::SetShowProgressText( bool show )
{
	if (!g_hLoadingDialog.Get())
		return false;

	return g_hLoadingDialog->SetShowProgressText( show );
}


//-----------------------------------------------------------------------------
// Purpose: returns true if we're currently playing the game
//-----------------------------------------------------------------------------
bool CGameUI::IsInLevel()
{
	const char *levelName = engine->GetLevelName();
	if (levelName && levelName[0] && !engine->IsLevelMainMenuBackground())
	{
		return true;
	}
	return false;
}

//-----------------------------------------------------------------------------
// Purpose: returns true if we're at the main menu and a background level is loaded
//-----------------------------------------------------------------------------
bool CGameUI::IsInBackgroundLevel()
{
	const char *levelName = engine->GetLevelName();
	if (levelName && levelName[0] && engine->IsLevelMainMenuBackground())
	{
		return true;
	}
	return false;
}

//-----------------------------------------------------------------------------
// Purpose: returns true if we're in a multiplayer game
//-----------------------------------------------------------------------------
bool CGameUI::IsInMultiplayer()
{
	return (IsInLevel() && engine->GetMaxClients() > 1);
}

//-----------------------------------------------------------------------------
// Purpose: returns true if we're playing back a replay
//-----------------------------------------------------------------------------
bool CGameUI::IsInReplay()
{
	return g_pEngineClientReplay && g_pEngineClientReplay->IsPlayingReplayDemo();
}

//-----------------------------------------------------------------------------
// Purpose: returns true if we're console ui
//-----------------------------------------------------------------------------
bool CGameUI::IsConsoleUI()
{
	return m_bIsConsoleUI;
}

//-----------------------------------------------------------------------------
// Purpose: returns true if we've saved without closing the menu
//-----------------------------------------------------------------------------
bool CGameUI::HasSavedThisMenuSession()
{
	return m_bHasSavedThisMenuSession;
}

void CGameUI::SetSavedThisMenuSession( bool bState )
{
	m_bHasSavedThisMenuSession = bState;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CGameUI::ShowNewGameDialog( int chapter )
{
	char val[32];
	Q_snprintf( val, sizeof(val), "%d", chapter);
	staticPanel->OnOpenNewGameDialog(val);
}

//-----------------------------------------------------------------------------
// Purpose: Makes the loading background dialog visible, if one has been set
//-----------------------------------------------------------------------------
void CGameUI::ShowLoadingBackgroundDialog()
{
	if ( g_hLoadingBackgroundDialog )
	{
		vgui::ipanel()->SetParent( g_hLoadingBackgroundDialog, staticPanel->GetVPanel() );
		vgui::ipanel()->PerformApplySchemeSettings( g_hLoadingBackgroundDialog );
		vgui::ipanel()->SetVisible( g_hLoadingBackgroundDialog, true );		
		vgui::ipanel()->MoveToFront( g_hLoadingBackgroundDialog );
		vgui::surface()->MovePopupToFront( g_hLoadingBackgroundDialog );
		vgui::ipanel()->SendMessage( g_hLoadingBackgroundDialog, new KeyValues( "activate" ), staticPanel->GetVPanel() );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Hides the loading background dialog, if one has been set
//-----------------------------------------------------------------------------
void CGameUI::HideLoadingBackgroundDialog()
{
	if ( g_hLoadingBackgroundDialog )
	{
		vgui::ipanel()->SetVisible( g_hLoadingBackgroundDialog, false );		
		vgui::ipanel()->SetParent( g_hLoadingBackgroundDialog, NULL );
		vgui::ipanel()->MoveToBack( g_hLoadingBackgroundDialog );
		vgui::ipanel()->SendMessage( g_hLoadingBackgroundDialog, new KeyValues( "deactivate" ), staticPanel->GetVPanel() );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Returns whether a loading background dialog has been set
//-----------------------------------------------------------------------------
bool CGameUI::HasLoadingBackgroundDialog()
{
	return ( 0 != g_hLoadingBackgroundDialog );
}

//-----------------------------------------------------------------------------
// Purpose: Xbox 360 calls from engine to GameUI 
//-----------------------------------------------------------------------------
void CGameUI::SessionNotification( const int notification, const int param )
{
	BasePanel()->SessionNotification( notification, param );
}
void CGameUI::SystemNotification( const int notification )
{
	BasePanel()->SystemNotification( notification );
}
void CGameUI::ShowMessageDialog( const uint nType, vgui::Panel *pOwner )
{
	BasePanel()->ShowMessageDialog( nType, pOwner );
}
void CGameUI::CloseMessageDialog( const uint nType )
{
	BasePanel()->CloseMessageDialog( nType );
}
void CGameUI::UpdatePlayerInfo( uint64 nPlayerId, const char *pName, int nTeam, byte cVoiceState, int nPlayersNeeded, bool bHost )
{
	BasePanel()->UpdatePlayerInfo( nPlayerId, pName, nTeam, cVoiceState, nPlayersNeeded, bHost );
}
void CGameUI::SessionSearchResult( int searchIdx, void *pHostData, XSESSION_SEARCHRESULT *pResult, int ping )
{
	BasePanel()->SessionSearchResult( searchIdx, pHostData, pResult, ping );
}
void CGameUI::OnCreditsFinished( void )
{
	BasePanel()->OnCreditsFinished();
}
bool CGameUI::ValidateStorageDevice( int *pStorageDeviceValidated )
{
	return BasePanel()->ValidateStorageDevice( pStorageDeviceValidated );
}

void CGameUI::SetProgressOnStart()
{
	m_bOpenProgressOnStart = true;
}

void CGameUI::OnConfirmQuit( void )
{
	BasePanel()->OnOpenQuitConfirmationDialog();
}

bool CGameUI::IsMainMenuVisible( void )
{
	CBasePanel *pBasePanel = BasePanel();
	if ( pBasePanel )
		return (pBasePanel->IsVisible() && pBasePanel->GetMenuAlpha() > 0 );
	return false;
}

// Client DLL is providing us with a panel that it wants to replace the main menu with
void CGameUI::SetMainMenuOverride( vgui::VPANEL panel )
{
	CBasePanel *pBasePanel = BasePanel();
	if ( pBasePanel )
	{
		pBasePanel->SetMainMenuOverride( panel );
	}
}

// Client DLL is telling us that a main menu command was issued, probably from its custom main menu panel
void CGameUI::SendMainMenuCommand( const char *pszCommand )
{
	CBasePanel *pBasePanel = BasePanel();
	if ( pBasePanel )
	{
		pBasePanel->RunMenuCommand( pszCommand );
	}
}
