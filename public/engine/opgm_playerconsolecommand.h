#ifndef OPGM_PLAYERCONSOLECOMMAND_H
#define OPGM_PLAYERCONSOLECOMMAND_H

#include "tier1/convar.h"
#include "tier1/strtools.h"

#define OPGM_PLAYER_CONSOLE_COMMAND_MESSAGE "OPGM_PlayerConsoleCommand"

inline bool OPGM_IsPlayerCommandNameByte( unsigned char c )
{
	return ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) ||
		( c >= '0' && c <= '9' ) || c == '_' || c == '+' || c == '-' ||
		c == '!' || c == '.' || c == '^' || c == '~';
}

inline bool OPGM_IsPlayerCommandArgumentByte( unsigned char c )
{
	return c >= ' ' && c != 0x7f && c != '"';
}

// The sender and receiver accept exactly one unquoted command name followed by
// separately quoted arguments. The command buffer never receives this string.
inline bool OPGM_ParsePlayerConsoleCommand( const char *pszText, CCommand &args )
{
	if ( pszText == NULL )
		return false;

	const size_t nMaxLength = CCommand::MaxCommandLength();
	size_t nLength = 0;
	while ( nLength < nMaxLength && pszText[nLength] != '\0' )
		++nLength;
	if ( nLength >= nMaxLength )
		return false;

	const char *p = pszText;
	while ( OPGM_IsPlayerCommandNameByte( (unsigned char)*p ) )
		++p;
	if ( p - pszText < 2 )
		return false;

	int nExpectedArgs = 1;
	while ( *p != '\0' )
	{
		if ( *p != ' ' || p[1] != '"' || ++nExpectedArgs > 64 )
			return false;

		p += 2;
		while ( OPGM_IsPlayerCommandArgumentByte( (unsigned char)*p ) )
			++p;
		if ( *p != '"' )
			return false;
		++p;
	}

	return args.Tokenize( pszText ) && args.ArgC() == nExpectedArgs;
}

// Keep the Lua console denylist identical at the sending and receiving ends.
inline bool OPGM_IsLuaConsoleCommandBlocked( const CCommand &args, bool bMenuState, bool bSinglePlayer )
{
	static const char *const blocked[] = {
		"crosshair_setup",
		"hud_fastswitch",
		"hud_quickinfo",
		"cl_crosshairstyle",
		"cl_crosshairusealpha",
		"cl_crosshairgap",
		"cl_crosshairsize",
		"cl_crosshairthickness",
		"cl_crosshairdot",
		"cl_crosshair_t",
		"cl_crosshaircolor_r",
		"cl_crosshaircolor_g",
		"cl_crosshaircolor_b",
		"cl_crosshairalpha",
		"cl_crosshair_drawoutline",
		"cl_crosshair_outlinethickness",
		"sensitivity",
		"cl_enable_loadingurl",
		"cl_defaultweapon",
		"cl_autowepswitch",
		"fps_max",
		"fps_max_menu",
		"fps_max_nofocus",
		"engine_no_focus_sleep",
		"cl_downloadfilter",
		"lookspring",
		"lookstrafe",
		"m_customaccel",
		"m_customaccel_exponent",
		"m_customaccel_scale",
		"m_customaccel_max",
		"m_mousespeed",
		"m_mouseaccel1",
		"m_mouseaccel2",
		"m_yaw",
		"m_pitch",
		"m_forward",
		"m_side",
		"cl_software_cursor",
		"cl_allowdownload",
		"cl_allowupload",
		"cl_logofile",
		"mat_color_projection",
		"mat_disable_d3d9ex",
		"voice_enable",
		"voice_scale",
		"voice_avggain",
		"voice_maxgain",
		"voice_gain_rate",
		"voice_gain_downward_multiplier",
		"voice_gain_target",
		"voice_gain_max",
		"voice_fadeouttime",
		"voice_forcemicrecord",
		"voice_inputfromfile",
		"voice_loopback",
		"voice_modenable",
		"voice_overdrive",
		"voice_overdrivefadetime",
		"voice_recordtofile",
		"volume",
		"volume_sfx",
		"suitvolume",
		"snd_musicvolume",
		"snd_gain",
		"snd_gain_max",
		"snd_gain_min",
		"snd_mixahead",
		"snd_pitchquality",
		"snd_ducktovolume",
		"snd_duckerattacktime",
		"snd_duckerreleasetime",
		"snd_duckerthreshold",
		"snd_mute_losefocus",
		"snd_surround_speakers",
		"dsp_slow_cpu",
		"dsp_enhance_stereo",
		"fov_desired",
		"crosshair",
		"cl_chatfilters",
		"con_enable",
		"con_bgalpha",
		"con_border",
		"con_filter_enable",
		"con_filter_dupe",
		"con_filter_text",
		"con_filter_text_out",
		"gmod_delete_temp_files",
		"host_writeconfig",
		"host_writeconfig_lua",
		"mat_savechanges",
		"cl_mouseenable",
		"skill",
		"cl_playerspraydisable",
		"mp_flashlight",
		"lua_strict",
		"closecaption",
		"cc_lang",
		"cc_subtitles",
		"cc_linger_time",
		"cc_predisplay_time",
		"mp_decals",
		"muzzleflash_light",
		"r_ambientboost",
		"r_ambientmin",
		"r_ambientfraction",
		"r_ambientfactor",
		"r_lightcachemodel",
		"r_drawlightcache",
		"zoom_sensitivity_ratio",
		"cl_rumblescale",
		"m_filter",
		"cl_chatfilter_version",
		"net_maxroutable",
		"tv_nochat",
		"windows_speaker_config",
		"xbox_autothrottle",
		"xbox_steering_deadzone",
		"xbox_throttlespoof",
		"xbox_throttlebias",
		"func_break_max_pieces",
		"cl_savescreenshotstosteam",
		"texture_budget_background_alpha",
		"texture_budget_panel_bottom_of_history_fraction",
		"texture_budget_panel_height",
		"texture_budget_panel_width",
		"texture_budget_panel_x",
		"texture_budget_panel_y",
		"budget_averages_window",
		"budget_background_alpha",
		"budget_bargraph_background_alpha",
		"budget_bargraph_range_ms",
		"budget_history_numsamplesvisible",
		"budget_history_range_ms",
		"budget_panel_bottom_of_history_fraction",
		"budget_panel_height",
		"budget_panel_width",
		"budget_panel_x",
		"budget_panel_y",
		"budget_peaks_window",
		"budget_show_averages",
		"budget_show_history",
		"budget_show_peaks",
		"net_graph",
		"net_scale",
		"net_graphheight",
		"net_graphmsecs",
		"net_graphpos",
		"net_graphproportionalfont",
		"net_graphshowinterp",
		"net_graphshowlatency",
		"net_graphsolid",
		"net_graphtext",
		"mat_forcehardwaresync",
		"mat_forceaniso",
		"mat_picmip",
		"mat_trilinear",
		"mat_antialias",
		"mat_aaquality",
		"mat_colorcorrection",
		"mat_hdr_level",
		"mat_vsync",
		"mat_reducefillrate",
		"mat_reduceparticles",
		"r_shadowrendertotexture",
		"r_rootlod",
		"r_waterforceexpensive",
		"r_waterforcereflectentities",
		"mat_forcemanagedtextureintohardware",
		"mat_managedtextures",
		"mat_monitorgamma",
		"mat_monitorgamma_tv_enabled",
		"mat_powersavingsmode",
		"mat_requires_rt_alloc_first",
		"mat_supportflashlight",
		"r_worldlights",
		"r_teeth",
		"r_shader_srgb",
		"mat_dump_rts",
		"sv_cheats",
		"mat_setvideomode",
		"mat_viewportscale",
		"mat_viewportupscale",
		"connect",
		"gm_video",
		"cancelselect",
		"gmod_language",
		"cef_credits",
		"gmod_tos",
		"gmod_privacy",
		"gmod_modding",
		"gmod_servers",
		"whereis",
		"path",
		"fs_tellmeyoursecrets",
		"fs_warning_level",
		"fs_printopenfiles ",
		"fs_report_sync_opens",
		"fs_monitor_read_from_pack",
		"gm_demo_to_video",
		"mem_force_flush",
		"scene_flush",
		"startdemos",
		"nextdemo",
		"startmovie",
		"playdemo",
		"editdemo",
		"timedemo",
		"spike",
		"timedemoquit",
		"demo_quitafterplayback",
		"contimes",
		"con_drawnotify",
		"developer",
		"exec",
		"bind",
		"bind_mac",
		"bindtoggle",
		"unbind",
		"unbind_mac",
		"unbindall",
		"alias",
		"ent_fire",
		"ent_setname",
		"name",
		"quit",
		"quti",
		"exit",
		"killserver",
		"lua_run",
		"lua_run_cl",
		"lua_open",
		"lua_cookieclear",
		"lua_showerrors_cl",
		"lua_showerrors_sv",
		"lua_openscript",
		"lua_openscript_cl",
		"lua_redownload",
		"lua_reloadents",
		"lua_reloadents_cl",
		"lua_error_url",
		"gamemode_reload",
		"gamemode_reload_cl",
		"clear",
		"rcon_password",
		"rcon_address",
		"echo",
		"test_randomchance",
		"test_startscript",
		"toggle",
		"incrementvar",
		"multvar",
		"gameui_hide",
		"gameui_preventescapetoshow",
		"mat_texture_limit",
		"mat_crosshair_explorer",
		"mat_dxlevel",
		"toggleconsole",
		"showconsole",
		"hideconsole",
		"plugin_load",
		"sv_logsdir",
		"sv_logfilename_format",
		"sv_log_storetime",
		"logaddress_add",
		"log",
		"askconnect_accept",
		"envmap",
		"lightprobe",
		"buildcubemaps",
		"gameui_show_dialog",
		"menu_reload",
		"debug_dump",
		"servercfgfile",
		"lservercfgfile",
		"+voicerecord",
		"mat_texture_list_txlod_sync",
		"building_cubemaps",
		"setinfo",
		"cl_ignorepackets",
		"vcr_verbose",
		"tv_relay",
		"tv_retry",
		"+mat_texture_list",
		"mat_texture_list",
		"mat_texture_list_content_path",
		"mat_crosshair_edit",
		"mat_crosshair_explorer",
		"startupmenu",
		"movie_fixwave",
		"cl_cloud_settings",
		"stuffcmds",
		"mat_texture_save_fonts",
		"load",
		"physics_budget",
		"physics_highlight_active",
		"physics_report_active",
		"physics_constraints",
		"physics_debug_entity",
		"physics_select",
		"surfaceprop",
		"cl_particle_stats_start",
		"cl_particle_stats_stop",
		"cl_particle_stats_trigger_count",
		"filesystem_unbuffered_io",
		"filesystem_buffer_size",
		"filesystem_native",
		"filesystem_max_stdio_read",
		"filesystem_report_buffered_io",
		"hud_autoreloadscript",
		"hud_freezecamhide",
		"hud_reloadscheme",
		"mat_bufferprimitives",
		"sdl_displayindex",
		"snd_buildcache",
		"__screenshot_internal",
		"devshots_screenshot",
		"mem_max_heapsize",
		"datacachesize",
		"con_logfile",
		"vprof_record_start",
		"vprof_record_stop",
		"test_loop",
		"plugin_load",
		"sv_allow_wait_command",
	};
	if ( args.ArgC() == 0 )
		return false;

	int iFirstBlocked = 0;
	if ( bMenuState )
	{
		while ( iFirstBlocked < ARRAYSIZE( blocked ) && Q_stricmp( blocked[iFirstBlocked], "exec" ) )
			++iFirstBlocked;
	}
	if ( bSinglePlayer && !Q_stricmp( args[0], "retry" ) )
		return true;
	for ( int i = iFirstBlocked; i < ARRAYSIZE( blocked ); ++i )
	{
		if ( !Q_stricmp( args[0], blocked[i] ) )
			return true;
	}
	for ( int i = 1; i < args.ArgC(); ++i )
	{
		if ( !Q_stricmp( args[i], "con_logfile" ) || !Q_stricmp( args[i], "quitnoconfirm" ) )
			return true;
	}
	return false;
}

inline bool OPGM_IsPlayerConsoleCommandBlocked( const CCommand &args )
{
	return OPGM_IsLuaConsoleCommandBlocked( args, false, true ) ||
		!Q_stricmp( args[0], "redirect" ) || !Q_stricmp( args[0], "rpt_connect" ) ||
		!Q_stricmp( args[0], "cmd" );
}

#endif // OPGM_PLAYERCONSOLECOMMAND_H
