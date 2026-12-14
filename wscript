#! /usr/bin/env python
# encoding: utf-8
# nillerusr

from __future__ import print_function
from waflib import Logs, Context, Configure, Options
import sys
import os
import struct

VERSION = '1.0'
APPNAME = 'source-engine'
top = '.'

FT2_CHECK='''extern "C" {
#include <ft2build.h>
#include FT_FREETYPE_H
}

int main() { return FT_Init_FreeType( NULL ); }
'''

FC_CHECK='''extern "C" {
#include <fontconfig/fontconfig.h>
}

int main() { return (int)FcInit(); }
'''

CPP_64BIT_CHECK='''
#define TEST(a) (sizeof(void*) == a ? 1 : -1) 
int g_Test[TEST(8)];

int main () { return 0; }
'''

CPP_32BIT_CHECK='''
#define TEST(a) (sizeof(void*) == a ? 1 : -1) 
int g_Test[TEST(4)];

int main () { return 0; }
'''


Context.Context.line_just = 55 # should fit for everything on 80x26

projects={
	'game': [
		'appframework',
		'bitmap',
		'choreoobjects',
		'datacache',
		'datamodel',
		'dmxloader',
		'engine',
		'engine/voice_codecs/minimp3',
		'filesystem',
		'game/client',
		'game/server',
		'gameui',
		'inputsystem',
		'ivp/havana',
		'ivp/havana/havok/hk_base',
		'ivp/havana/havok/hk_math',
		'ivp/ivp_compact_builder',
		'ivp/ivp_physics',
		'launcher',
		'launcher_main',
		'materialsystem',
#		'materialsystem/shaderapiempty',
		'materialsystem/shaderapidx9',
		'materialsystem/shaderlib',
		'materialsystem/stdshaders',
		'mathlib',
		'particles',
		'scenefilecache',
		'serverbrowser',
		'soundemittersystem',
		'studiorender',
		'stub_steam',
		'tier0',
		'tier1',
		'tier2',
		'tier3',
		'vgui2/matsys_controls',
		'vgui2/src',
		'vgui2/vgui_controls',
		'vgui2/vgui_surfacelib',
		'vguimatsurface',
		'video',
		'vphysics',
		'vpklib',
		'vstdlib',
		'vtf',
		'utils/vtex',
		'unicode',
		'video',
		'lua'
	],
	'tests': [
		'appframework',
		'tier0',
		'tier1',
		'tier2',
		'tier3',
		'unitlib',
		'mathlib',
		'vstdlib',
		'filesystem',
		'vpklib',
		'unittests/tier0test',
		'unittests/tier1test',
		'unittests/tier2test',
		'unittests/tier3test',
		'unittests/mathlibtest',
		'utils/unittest'
	],
	'dedicated': [
		'appframework',
		'bitmap',
		'choreoobjects',
		'datacache',
		'dedicated',
		'dedicated_main',
		'dmxloader',
		'engine',
		'game/server',
		'ivp/havana',
		'ivp/havana/havok/hk_base',
		'ivp/havana/havok/hk_math',
		'ivp/ivp_compact_builder',
		'ivp/ivp_physics',
		'materialsystem',
		'mathlib',
		'particles',
		'scenefilecache',
		'materialsystem/shaderapiempty',
		'materialsystem/shaderlib',
		'soundemittersystem',
		'studiorender',
		'tier0',
		'tier1',
		'tier2',
		'tier3',
		'vgui2/vgui_controls',
		'vphysics',
		'vpklib',
		'vstdlib',
		'vtf',
		'stub_steam',
		'lua'
	]
}

qt_tool_projects = {
	'hammer': ['fgdlib', 'hammer2/core', 'hammer2/app'],
	'hlmv': ['hlmv2'],
}

@Configure.conf
def check_pkg(conf, package, uselib_store, fragment, *k, **kw):
	errormsg = '{0} not available! Install {0} development package. Also you may need to set PKG_CONFIG_PATH environment variable'.format(package)
	confmsg = 'Checking for \'{0}\' sanity'.format(package)
	errormsg2 = '{0} isn\'t installed correctly. Make sure you installed proper development package for target architecture'.format(package)

	try:
		conf.check_cfg(package=package, args='--cflags --libs', uselib_store=uselib_store, *k, **kw )
	except conf.errors.ConfigurationError:
		conf.fatal(errormsg)

	try:
		conf.check_cxx(fragment=fragment, use=uselib_store, msg=confmsg, *k, **kw)
	except conf.errors.ConfigurationError:
		conf.fatal(errormsg2)

@Configure.conf
def get_taskgen_count(self):
	try: idx = self.tg_idx_count
	except: idx = 0 # don't set tg_idx_count to not increase counter
	return idx

@Configure.conf
def run_test(self, fragment, msg):
	result = self.check_cxx(fragment=fragment, msg=msg, mandatory = False)
	return False if result == None else True

def define_platform(conf):
	conf.env.DEDICATED = conf.options.DEDICATED
	conf.env.TESTS = conf.options.TESTS
	conf.env.TOGLES = conf.options.TOGLES
	if conf.options.DXVK is not None:
		want_dxvk = bool(conf.options.DXVK)
	else:
		want_dxvk = bool(conf.env.WOA or conf.options.DXVK_D3D9 or conf.options.DXVK_PREFIX)
	conf.env.DXVK = want_dxvk and not conf.options.TESTS and not conf.options.DEDICATED
	conf.env.DXVK_NATIVE = bool(conf.env.DXVK and conf.env.DEST_OS != 'win32')
	conf.env.GL = conf.options.GL and not conf.env.DXVK_NATIVE and not conf.options.TESTS and not conf.options.DEDICATED
	conf.env.OPUS = bool(conf.options.OPUS)

	arch32 = conf.run_test(CPP_32BIT_CHECK, 'Testing 32bit support')
	arch64 = conf.run_test(CPP_64BIT_CHECK, 'Testing 64bit support')

	if not (arch32 ^ arch64):
		conf.fatal('Your compiler sucks')

	if conf.options.DEDICATED:
		conf.options.SDL = False
		conf.define('DEDICATED', 1)

	if conf.options.TESTS:
		conf.define('UNITTESTS', 1)

	if conf.env.GL:
		conf.env.append_unique('DEFINES', [
			'DX_TO_GL_ABSTRACTION',
			'GL_GLEXT_PROTOTYPES',
			'BINK_VIDEO'
		])

	if conf.options.TOGLES:
		conf.env.append_unique('DEFINES', ['TOGLES'])

	if conf.env.DXVK_NATIVE:
		conf.env.append_unique('DEFINES', ['DXVK'])
	elif conf.env.DXVK and conf.env.DEST_OS == 'win32':
		conf.define('USE_DXVK', 1)
		conf.env.DXVK_D3D9 = os.path.abspath(conf.options.DXVK_D3D9 or
			os.path.join(conf.bldnode.abspath(), 'dxvk', 'src', 'd3d9', 'dxvk_d3d9.dll'))
		conf.env.INSTALL_DXVK_LICENSE = bool(conf.env.WOA and not conf.options.DXVK_D3D9)
	else:
		conf.env.DXVK_D3D9 = ''
		conf.env.INSTALL_DXVK_LICENSE = False

	if conf.options.TESTS:
		conf.define('UNITTESTS', 1)

	if conf.options.SDL and not conf.options.TESTS:
		conf.env.SDL = 1
		conf.define('USE_SDL', 1)

	if arch64:
		conf.define('PLATFORM_64BITS', 1)

	if conf.env.DEST_OS == 'linux':
		conf.define('_GLIBCXX_USE_CXX11_ABI',0)
		conf.env.append_unique('DEFINES', [
			'LINUX=1', '_LINUX=1',
			'POSIX=1', '_POSIX=1', 'PLATFORM_POSIX=1',
			'GNUC',
			'NO_HOOK_MALLOC',
			'_DLL_EXT=.so'
		])
		conf.env.append_unique('CFLAGS', '-U_FORTIFY_SOURCE')
		conf.env.append_unique('CXXFLAGS', '-U_FORTIFY_SOURCE')
	elif conf.env.DEST_OS == 'android':
		conf.env.append_unique('DEFINES', [
			'ANDROID=1', '_ANDROID=1',
			'LINUX=1', '_LINUX=1',
			'POSIX=1', '_POSIX=1',
			'GNUC',
			'NO_HOOK_MALLOC',
			'_DLL_EXT=.so'
		])
		
	elif conf.env.DEST_OS == 'win32':
		conf.env.append_unique('DEFINES', [
			'WIN32=1', '_WIN32=1',
			'_WINDOWS',
			'_DLL_EXT=.dll',
			'_CRT_SECURE_NO_DEPRECATE',
			'_CRT_NONSTDC_NO_DEPRECATE',
			'_ALLOW_RUNTIME_LIBRARY_MISMATCH',
			'_ALLOW_ITERATOR_DEBUG_LEVEL_MISMATCH',
			'_ALLOW_MSC_VER_MISMATCH',
			'NO_X360_XDK'
		])
	elif conf.env.DEST_OS == 'darwin':
		conf.env.append_unique('DEFINES', [
			'OSX=1', '_OSX=1',
			'POSIX=1', '_POSIX=1', 'PLATFORM_POSIX=1',
			'GNUC',
			'NO_HOOK_MALLOC',
			'_DLL_EXT=.dylib'
		])

	elif conf.env.DEST_OS in ['freebsd', 'openbsd', 'netbsd', 'dragonflybsd']: # Tested only in freebsd
		conf.env.append_unique('DEFINES', [
			'POSIX=1', '_POSIX=1', 'PLATFORM_POSIX=1',
			'GNUC', # but uses clang
			'PLATFORM_BSD=1',
			'_DLL_EXT=.so'
		])

	if conf.env.DEST_OS != 'win32':
		conf.define('NO_MEMOVERRIDE_NEW_DELETE', 1)
#		conf.define('NO_MALLOC_OVERRIDE', 1)

	if conf.options.DEBUG_ENGINE:
		conf.env.append_unique('DEFINES', [
			'DEBUG', '_DEBUG'
		])
	else:
		conf.env.append_unique('DEFINES', [
			'NDEBUG'
		])

	conf.define('GIT_COMMIT_HASH', conf.env.GIT_VERSION)


def options(opt):
	grp = opt.add_option_group('Common options')

	grp.add_option('-4', '--32bits', action = 'store_true', dest = 'TARGET32', default = False,
		help = 'allow targetting 32-bit engine(Linux/Windows/OSX x86 only) [default: %default]')
	grp.add_option('--woa', action='store_true', dest='WOA', default=False,
		help='build the Windows ARM64 client (use waf-woa.bat)')
	grp.add_option('--use-dxvk', action='store', dest='DXVK', type='int', default=None,
		help='build with the DXVK D3D9 backend (1=enable, 0=disable) [default: 1 for --woa, 0 otherwise]')
	grp.add_option('--dxvk-d3d9', dest='DXVK_D3D9', default='',
		help='path to the Windows DXVK D3D9 DLL to install')
	grp.add_option('--dxvk-prefix', action='store', dest='DXVK_PREFIX', type='string', default='',
		help='install prefix of Linux DXVK-native (include/dxvk, lib/libdxvk_d3d9.so) [default: dxvk-<arch>]')
	grp.add_option('--curl-root', dest='CURL_ROOT', default='',
		help='root of the target libcurl package for Windows or Android HL2SB')

	grp.add_option('-d', '--dedicated', action = 'store_true', dest = 'DEDICATED', default = False,
		help = 'build dedicated server [default: %default]')

	grp.add_option('--tests', action = 'store_true', dest = 'TESTS', default = False,
		help = 'build unit tests [default: %default]')

	grp.add_option('-D', '--debug-engine', action = 'store_true', dest = 'DEBUG_ENGINE', default = False,
		help = 'build with -DDEBUG [default: %default]')

	grp.add_option('--use-sdl', action = 'store', dest = 'SDL', type = 'int', default = sys.platform != 'win32',
		help = 'build engine with SDL [default: %default]')

	grp.add_option('--use-togl', action = 'store', dest = 'GL', type = 'int', default = sys.platform != 'win32',
		help = 'build engine with ToGL [default: %default]')

	grp.add_option('--build-games', action = 'store', dest = 'GAMES', type = 'string', default = 'garrysmod',
		help = 'build games [default: %default]')

	grp.add_option('--cef-root', action = 'store', dest = 'CEF_ROOT', default = '',
		help = 'path to the matching desktop CEF SDK (enables the CEF backend)')

	grp.add_option('--enable-cefrium', action = 'store_true', dest = 'CEFRIUM', default = False,
		help = 'build the experimental Android arm64 Cefrium frame bridge')
	grp.add_option('--enable-holi', action='store_true', dest='HOLI', default=False,
		help='require the prebuilt Holi recording module for a Windows x64 or ARM64 HL2SB client')

	grp.add_option('--use-ccache', action = 'store_true', dest = 'CCACHE', default = False,
		help = 'build using ccache [default: %default]')

	grp.add_option('--disable-warns', action = 'store_true', dest = 'DISABLE_WARNS', default = False,
		help = 'build using ccache [default: %default]')

	grp.add_option('--togles', action = 'store_true', dest = 'TOGLES', default = False,
		help = 'build engine with ToGLES [default: %default]')

	grp.add_option('--enable-opus', action = 'store_true', dest = 'OPUS', default = True,
		help = 'build engine with bundled Opus 1.6.1 voice codec [default: %default]')
	grp.add_option('--disable-opus', action = 'store_false', dest = 'OPUS',
		help = 'disable building the Opus voice codec')

	grp.add_option('--sanitize', action = 'store', dest = 'SANITIZE', default = '',
		help = 'build with sanitizers [default: %default]')

	opt.load('compiler_optimizations subproject')

	opt.load('xcompile compiler_cxx compiler_c sdl2 clang_compilation_database strip_on_install_v2 waf_unit_test subproject')
	if sys.platform == 'win32':
		opt.load('msvc msdev msvs')
	opt.load('reconfigure')
	opt.recurse('hammer2/app')

def configure_lua_http_curl(conf):
	platform, cpu = conf.env.DEST_OS, conf.env.DEST_CPU
	if platform == 'win32':
		cpu = {'aarch64': 'arm64', 'amd64': 'x64', 'x86_64': 'x64'}.get(cpu, cpu)
	root = conf.options.CURL_ROOT or os.path.join('thirdparty', 'lua-http-curl', platform + '-' + cpu)
	root = os.path.abspath(root)
	include_dir, lib_dir = os.path.join(root, 'include'), os.path.join(root, 'lib')
	if not os.path.isfile(os.path.join(include_dir, 'curl', 'curl.h')):
		conf.fatal('A TLS-enabled libcurl for %s/%s is required. Use --curl-root=PATH (looked in %s).' % (platform, cpu, root))

	uselib = 'LUA_HTTP_CURL' if platform == 'win32' else 'CURL'
	conf.env['INCLUDES_' + uselib] = [include_dir]
	conf.env.LUA_HTTP_CURL_LICENSES = [os.path.join(root, name) for name in ('curl-license.txt', 'openssl-license.txt')
		if os.path.isfile(os.path.join(root, name))]
	if platform == 'win32':
		bin_dir = os.path.join(root, 'bin')
		if os.path.isdir(bin_dir):
			conf.env.LUA_HTTP_CURL_DLLS = [os.path.join(bin_dir, name) for name in sorted(os.listdir(bin_dir))
				if name.lower().endswith('.dll') and os.path.isfile(os.path.join(bin_dir, name))]
		libraries = ('libcurl', 'curl')
		if not conf.env.LUA_HTTP_CURL_DLLS and conf.options.BUILD_TYPE == 'debug':
			libraries = ('libcurl-d', 'curl-d', 'libcurld', 'curld')
		library = next((name for name in libraries if os.path.isfile(os.path.join(lib_dir, name + '.lib'))), None)
		if library is None:
			conf.fatal('Expected %s in %s/lib.' % (' or '.join(name + '.lib' for name in libraries), root))
		conf.env.LIB_LUA_HTTP_CURL = [library]
		conf.env.LIBPATH_LUA_HTTP_CURL = [lib_dir]
		if not conf.env.LUA_HTTP_CURL_DLLS:
			conf.env.DEFINES_LUA_HTTP_CURL = ['CURL_STATICLIB']
			conf.env.LIB_LUA_HTTP_CURL += ['ws2_32', 'crypt32', 'bcrypt', 'secur32', 'advapi32', 'normaliz', 'iphlpapi', 'wldap32']
	else:
		for name in ('curl', 'ssl', 'crypto'):
			if not os.path.isfile(os.path.join(lib_dir, 'lib' + name + '.a')):
				conf.fatal('Expected lib/lib%s.a in %s.' % (name, root))
		conf.env.STLIB_CURL = ['curl', 'ssl', 'crypto']
		conf.env.STLIBPATH_CURL = [lib_dir]
		conf.env.LIB_CURL = ['z', 'dl']
		conf.env.LINKFLAGS_CURL = ['-Wl,--exclude-libs,libcurl.a:libssl.a:libcrypto.a']
		conf.define('HAVE_CURL', 1)

	conf.check_cc(use=uselib, msg='Checking Lua HTTP libcurl for ' + platform + '/' + cpu,
		fragment='''#include <curl/curl.h>
#ifdef __ANDROID__
#if LIBCURL_VERSION_NUM < 0x074d00
#error Android Lua HTTP requires libcurl 7.77 or newer for CAINFO_BLOB
#endif
#endif
int main(void) {
	CURLU *url = curl_url();
	curl_url_cleanup(url);
	return curl_version_info(CURLVERSION_NOW) == 0;
}''')

def check_deps(conf):
	if conf.env.DEST_OS != 'win32':
		conf.check_cc(lib='dl', mandatory=False)
		conf.check_cc(lib='bz2', mandatory=True)
		conf.check_cc(lib='rt', mandatory=False)

		if not conf.env.LIB_M: # HACK: already added in xcompile!
			conf.check_cc(lib='m')
	else:
		# Common Win32 libraries
		# Don't check them more than once, to save time
		# Usually, they are always available
		# but we need them in uselib
		a = [
			'user32',
			'shell32',
			'gdi32',
			'advapi32',
			'dbghelp',
			'psapi',
			'ws2_32',
			'rpcrt4',
			'winmm',
			'wininet',
			'ole32',
			'shlwapi',
			'imm32'
		]

		if conf.env.COMPILER_CC == 'msvc':
			for i in a:
				conf.check_lib_msvc(i)
		else:
			for i in a:
				conf.check_cc(lib = i)

	if conf.env.DEST_OS == "darwin":
		conf.check(lib='iconv', uselib_store='ICONV')
		conf.env.FRAMEWORK_APPKIT = "AppKit"
		conf.env.FRAMEWORK_IOKIT = "IOKit"
		conf.env.FRAMEWORK_FOUNDATION = "Foundation"
		conf.env.FRAMEWORK_COREFOUNDATION = "CoreFoundation"
		conf.env.FRAMEWORK_COREGRAPHICS = "CoreGraphics"
		conf.env.FRAMEWORK_OPENGL = "OpenGL"
		conf.env.FRAMEWORK_CARBON = "Carbon"
		conf.env.FRAMEWORK_APPLICATIONSERVICES = "ApplicationServices"
		conf.env.FRAMEWORK_CORESERVICES = "CoreServices"
		conf.env.FRAMEWORK_COREAUDIO = "CoreAudio"
		conf.env.FRAMEWORK_AUDIOTOOLBOX = "AudioToolbox"
		conf.env.FRAMEWORK_SYSTEMCONFIGURATION = "SystemConfiguration"

	if conf.options.TESTS:
		return

	if conf.env.DEST_OS != 'android':
		if conf.env.DEST_OS != 'win32':
			if conf.options.SDL:
				conf.check_cfg(package='sdl2', uselib_store='SDL2', args=['--cflags', '--libs'])
			if conf.options.DEDICATED:
				conf.check_cfg(package='libedit', uselib_store='EDIT', args=['--cflags', '--libs'])
			else:
				conf.check_pkg('freetype2', 'FT2', FT2_CHECK)
				conf.check_pkg('fontconfig', 'FC', FC_CHECK)
				if conf.env.DEST_OS == "darwin":
					conf.env.FRAMEWORK_OPENAL = "OpenAL"
				else:
					conf.check_cfg(package='openal', uselib_store='OPENAL', args=['--cflags', '--libs'])
				conf.check_cfg(package='libjpeg', uselib_store='JPEG', args=['--cflags', '--libs'])
				conf.check_cfg(package='libpng', uselib_store='PNG', args=['--cflags', '--libs'])
			if not conf.options.DEDICATED or conf.options.GAMES == 'garrysmod':
				conf.check_cfg(package='libcurl', uselib_store='CURL', args=['--cflags', '--libs'])
			conf.check_cfg(package='zlib', uselib_store='ZLIB', args=['--cflags', '--libs'])

			if conf.env.DXVK_NATIVE:
				prefix = os.path.abspath(conf.options.DXVK_PREFIX) if conf.options.DXVK_PREFIX else os.path.join(
					conf.path.abspath(), 'dxvk-' + ('x86_64' if conf.env.DEST_CPU == 'amd64' else conf.env.DEST_CPU))
				conf.env.DXVK_NATIVE_PREFIX = prefix
				conf.env.INCLUDES_DXVK = [os.path.join(prefix, 'include', 'dxvk')]
				conf.env.LIBPATH_DXVK = [os.path.join(prefix, 'lib')]
				conf.check_cxx(lib='dxvk_d3d9', uselib_store='DXVK', use='DXVK', msg='Checking for DXVK-native d3d9 in ' + prefix)
				conf.env.append_unique('INCLUDES', conf.env.INCLUDES_DXVK)
	else:
		conf.check(lib='SDL2', uselib_store='SDL2')
		conf.check(lib='freetype2', uselib_store='FT2')
		conf.check(lib='jpeg', uselib_store='JPEG', define_name='HAVE_JPEG')
		conf.check(lib='png', uselib_store='PNG', define_name='HAVE_PNG')
		if conf.options.GAMES == 'garrysmod':
			configure_lua_http_curl(conf)
		else:
			conf.check(lib='curl', uselib_store='CURL', define_name='HAVE_CURL')
			conf.env.INCLUDES_CURL = [conf.srcnode.find_dir('thirdparty/curl/include').abspath()]
		conf.check(lib='z', uselib_store='ZLIB', define_name='HAVE_ZLIB')
		if conf.env.DEST_CPU != 'aarch64':
			conf.check(lib='unwind', uselib_store='UNWIND')
			if conf.options.GAMES != 'garrysmod':
				conf.check(lib='crypto', uselib_store='CRYPTO')
				conf.check(lib='ssl', uselib_store='SSL')
		conf.check(lib='android_support', uselib_store='ANDROID_SUPPORT')

	if conf.env.DEST_OS == 'win32':
		if conf.options.GAMES == 'garrysmod':
			configure_lua_http_curl(conf)
		# conf.check(lib='nvtc', uselib_store='NVTC')
		# conf.check(lib='ati_compress_mt_vc10', uselib_store='ATI_COMPRESS_MT_VC10')
		conf.check(lib='SDL2', uselib_store='SDL2')
		if conf.env.WOA:
			for define in ('USE_ZLIB', 'HAVE_JPEG', 'HAVE_PNG'):
				conf.define(define, 1)
		else:
			conf.check(lib='libz', uselib_store='ZLIB', define_name='USE_ZLIB')
			conf.check(lib='libjpeg', uselib_store='JPEG', define_name='HAVE_JPEG')
			conf.check(lib='libpng', uselib_store='PNG', define_name='HAVE_PNG')
			conf.check(lib='d3dx9', uselib_store='D3DX9')
			conf.check(lib='d3d9', uselib_store='D3D9')
		conf.check(lib='dsound', uselib_store='DSOUND')
		conf.check(lib='dxguid', uselib_store='DXGUID')

		# conf.multicheck(*a, run_all_tests = True, mandatory = True)

def is_windows_arm64_host():
	import ctypes
	from ctypes import wintypes

	kernel = ctypes.WinDLL('kernel32')
	kernel.GetCurrentProcess.restype = wintypes.HANDLE
	get_arch = getattr(kernel, 'IsWow64Process2', None)
	if not get_arch:
		return False
	get_arch.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.USHORT), ctypes.POINTER(wintypes.USHORT)]
	get_arch.restype = wintypes.BOOL
	process = wintypes.USHORT()
	native = wintypes.USHORT()
	return get_arch(kernel.GetCurrentProcess(), ctypes.byref(process), ctypes.byref(native)) and native.value == 0xaa64

def configure(conf):
	conf.env.WOA = conf.options.WOA
	if (Options.lockfile == '.lock-waf_woa') != conf.env.WOA:
		conf.fatal('Use waf-woa.bat configure for Windows ARM64 builds')
	if conf.env.WOA:
		if sys.platform != 'win32' or not is_windows_arm64_host():
			conf.fatal('--woa requires a Windows ARM64 host to run the LuaJIT build tools')
		if conf.options.TARGET32 or conf.options.DEDICATED or conf.options.TESTS or conf.options.GL or conf.options.TOGLES:
			conf.fatal('--woa requires a 64-bit Windows client build')
		woa_out = os.path.realpath(conf.srcnode.abspath() + '/build-woa')
		if (os.path.normcase(conf.bldnode.abspath()) != os.path.normcase(woa_out)
			or os.path.normcase(os.path.realpath(conf.env.PREFIX)) != os.path.normcase(os.path.join(woa_out, 'install'))):
			conf.fatal('Use waf-woa.bat configure to keep WoA output, install, and lock files isolated')
		conf.define('WOA', 1)
	conf.load('fwgslib reconfigure compiler_optimizations')

	# Force XP compability, all build targets should add
	# subsystem=bld.env.MSVC_SUBSYSTEM
	# TODO: wrapper around bld.stlib, bld.shlib and so on?
	conf.env.MSVC_SUBSYSTEM = 'WINDOWS,5.01'
	conf.env.MSVC_TARGETS = ['x64'] # explicitly request x86 target for MSVC
	if conf.options.TARGET32:
		conf.env.MSVC_TARGETS = ['x86']
	if conf.env.WOA:
		from waflib.Tools import msvc
		if ('arm64', 'arm64') not in msvc.all_msvc_platforms:
			msvc.all_msvc_platforms.append(('arm64', 'arm64'))
		conf.env.MSVC_TARGETS = ['arm64']
		conf.env.MSVC_SUBSYSTEM = 'WINDOWS'

	if sys.platform == 'win32':
		conf.load('msvc_pdb_ext msdev msvs msvcdeps')
	conf.load('subproject xcompile compiler_c compiler_cxx gccdeps gitversion clang_compilation_database strip_on_install_v2 waf_unit_test enforce_pic')
	if conf.env.WOA:
		if conf.env.DEST_OS != 'win32' or conf.env.DEST_CPU != 'arm64' or conf.env.COMPILER_CC != 'msvc':
			conf.fatal('--woa requires an MSVC ARM64 target')
		conf.env.DEST_CPU = 'aarch64'
		# Find the redistributable in the SDK that supplies the import library.
		for libdir in conf.env.LIBPATH:
			if os.path.isfile(os.path.join(libdir, 'd3dcompiler.lib')):
				redist = os.path.normpath(os.path.join(libdir, '..', '..', '..', '..', 'Redist'))
				compiler = os.path.join(redist, 'D3D', 'arm64', 'd3dcompiler_47.dll')
				if os.path.isfile(compiler):
					conf.env.WOA_D3DCOMPILER = compiler
					break
		if not conf.env.WOA_D3DCOMPILER:
			conf.fatal('The ARM64 Windows SDK must include Redist/D3D/arm64/d3dcompiler_47.dll')
	if conf.env.DEST_OS == 'win32' and conf.env.DEST_CPU == 'amd64':
		conf.load('masm')
	elif conf.env.DEST_OS == 'darwin':
		conf.load('mm_hook')

	conf.env.BIT32_MANDATORY = conf.options.TARGET32
	if conf.env.BIT32_MANDATORY:
		Logs.info('WARNING: will build engine for 32-bit target')
		conf.load('force_32bit')

	define_platform(conf)
	if conf.options.HOLI:
		configure_holi(conf)

	conf.env.CEF_ROOT = os.path.abspath(conf.options.CEF_ROOT) if conf.options.CEF_ROOT else ''
	if conf.env.CEF_ROOT:
		windows_msvc = conf.env.DEST_OS == 'win32' and conf.env.COMPILER_CC == 'msvc'
		linux_64 = (conf.env.DEST_OS == 'linux'
			and conf.env.DEST_CPU in ('x86_64', 'amd64', 'aarch64', 'arm64')
			and not conf.env.BIT32_MANDATORY)
		if not (windows_msvc or linux_64) or conf.options.DEDICATED or conf.options.TESTS:
			conf.fatal('--cef-root requires a Windows MSVC or 64-bit Linux client build')
		projects['game'] += ['html_cef']

	conf.env.CEFRIUM = conf.options.CEFRIUM
	if conf.env.CEFRIUM:
		if conf.env.DEST_OS != 'android' or conf.env.DEST_CPU not in ('aarch64', 'arm64') or conf.options.DEDICATED or conf.options.TESTS:
			conf.fatal('--enable-cefrium requires an Android arm64 client build')
		projects['game'] += ['html_cefrium']

	if conf.env.TOGLES:
		projects['game'] += ['togles']
	elif conf.env.GL:
		projects['game'] += ['togl']

	if conf.env.DEST_OS == 'win32':
		projects['game'] += ['utils/bzip2']
		projects['dedicated'] += ['utils/bzip2']
		if conf.env.WOA:
			projects['game'] += ['utils/woa_image_libs']
	if conf.env.OPUS or conf.env.DEST_OS == 'android':
		projects['game'] += ['thirdparty/opus', 'engine/voice_codecs/opus']

	if conf.options.DISABLE_WARNS:
		compiler_optional_flags = ['-w']
	else:
		compiler_optional_flags = [
			'-Wall',
			'-fdiagnostics-color=always',
			'-Wcast-align',
			'-Wuninitialized',
			'-Winit-self',
			'-Wstrict-aliasing',
			'-Wno-reorder',
			'-Wno-unknown-pragmas',
			'-Wno-unused-function',
			'-Wno-unused-but-set-variable',
			'-Wno-unused-value',
			'-Wno-unused-variable',
			'-faligned-new',
		]

	c_compiler_optional_flags = [
		'-fnonconst-initializers' # owcc
	]

	cflags, linkflags = conf.get_optimization_flags()


	flags = []

	if conf.options.SANITIZE:
		flags += ['-fsanitize=%s'%conf.options.SANITIZE, '-fno-sanitize=vptr']

	if conf.env.DEST_OS != 'win32':
		flags += ['-pipe', '-fPIC', '-L'+os.path.abspath('.')+'/lib/'+conf.env.DEST_OS+'/'+conf.env.DEST_CPU+'/']
	if conf.env.COMPILER_CC != 'msvc':
		flags += ['-pthread']

	if conf.env.DEST_OS == 'android':
		flags += [
			'-I'+os.path.abspath('.')+'/thirdparty/SDL',
			'-I'+os.path.abspath('.')+'/thirdparty/openal-soft/include/',
			'-I'+os.path.abspath('.')+'/thirdparty/fontconfig',
			'-I'+os.path.abspath('.')+'/thirdparty/freetype/include',
			'-llog',
			'-lz'
		]

		flags += ['-funwind-tables', '-g']
	elif conf.env.COMPILER_CC != 'msvc' and conf.env.DEST_OS != 'darwin' and conf.env.DEST_CPU in ['x86', 'x86_64']:
		flags += ['-march=core2']

	if conf.env.DEST_CPU in ['x86', 'x86_64']:
		flags += ['-mfpmath=sse']
	elif conf.env.DEST_CPU in ['arm', 'aarch64']:
		flags += ['-fsigned-char']

	if conf.env.DEST_CPU == 'arm':
		flags += ['-march=armv7-a', '-mfpu=neon-vfpv4']

	if conf.env.DEST_OS == 'freebsd':
		linkflags += ['-lexecinfo']

	if conf.env.DEST_OS != 'win32':
		cflags += flags
		linkflags += flags
	else:
		cflags += ['/I'+os.path.abspath('.')+'/thirdparty/SDL']
		if conf.env.WOA:
			cflags += ['/Zc:preprocessor']
		else:
			cflags += ['/arch:SSE' if conf.env.DEST_CPU == 'x86' else '/arch:AVX']
		cflags += [
			'/GF',
			'/Gy',
			'/fp:fast',
			'/Zc:forScope',
			'/Zc:wchar_t',
			'/GR',
			'/TP',
			'/EHsc',
			# all sources are UTF-8 (legacy cp1252/mac_roman files converted);
			# also ends the ACP comment line-swallow class of errors
			'/utf-8'
		]

		if conf.options.BUILD_TYPE == 'debug':
			linkflags += [
				'/FORCE:MULTIPLE',
				'/INCREMENTAL:NO',
				'/NODEFAULTLIB:libc',
				'/NODEFAULTLIB:libcd',
				'/NODEFAULTLIB:libcmt',
				'/LARGEADDRESSAWARE'
			]
		else:
			linkflags += [
				'/INCREMENTAL',
				'/NODEFAULTLIB:libc',
				'/NODEFAULTLIB:libcd',
				'/NODEFAULTLIB:libcmtd',
				'/LARGEADDRESSAWARE'
			]

		cpu_dir = 'arm64' if conf.env.WOA else conf.env.DEST_CPU
		linkflags += ['/LIBPATH:'+os.path.abspath('.')+'/lib/win32/'+cpu_dir+'/']
		if not conf.env.WOA:
			linkflags += ['/LIBPATH:'+os.path.abspath('.')+'/dx9sdk/lib/'+cpu_dir+'/']

	# And here C++ flags starts to be treated separately
	cxxflags = list(cflags)
	if conf.env.DEST_OS != 'win32':
		cxxflags += ['-std=c++11','-fpermissive']

	if conf.env.COMPILER_CC == 'gcc':
		conf.define('COMPILER_GCC', 1)
	elif conf.env.COMPILER_CC == 'msvc':
		conf.define('COMPILER_MSVC', 1)
		conf.define('MSVC', 1)
		if conf.env.DEST_CPU == 'x86':
			conf.define('COMPILER_MSVC32', 1)
		elif conf.env.DEST_CPU in ['x86_64', 'amd64'] or conf.env.WOA:
			conf.define('COMPILER_MSVC64', 1)

	if conf.env.COMPILER_CC != 'msvc':
		conf.check_cc(cflags=cflags, linkflags=linkflags, msg='Checking for required C flags')
		conf.check_cxx(cxxflags=cxxflags, linkflags=linkflags, msg='Checking for required C++ flags')

		conf.env.append_unique('CFLAGS', cflags)
		conf.env.append_unique('CXXFLAGS', cxxflags)
		conf.env.append_unique('LINKFLAGS', linkflags)

		cxxflags += conf.filter_cxxflags(compiler_optional_flags, cflags)
		cflags += conf.filter_cflags(compiler_optional_flags + c_compiler_optional_flags, cflags)

	conf.env.append_unique('CFLAGS', cflags)
	conf.env.append_unique('CXXFLAGS', cxxflags)
	conf.env.append_unique('LINKFLAGS', linkflags)
	conf.env.append_unique('INCLUDES', [os.path.abspath('common/')])

	check_deps( conf )

	# indicate if we are packaging for Linux/BSD
	if conf.env.DEST_OS != 'android':
		conf.env.LIBDIR = conf.env.PREFIX+'/bin/'
		conf.env.TESTDIR = conf.env.PREFIX+'/tests/'
		conf.env.BINDIR = conf.env.PREFIX
	else:
		conf.env.LIBDIR = conf.env.BINDIR = conf.env.PREFIX

	if conf.options.CCACHE:
		conf.env.CC.insert(0, 'ccache')
		conf.env.CXX.insert(0, 'ccache')

	if conf.options.TESTS:
		conf.add_subproject(projects['tests'])
	elif conf.options.DEDICATED:
		conf.add_subproject(projects['dedicated'])
	else:
		conf.add_subproject(projects['game'])
		if not conf.env.WOA:
			for tool_projects in qt_tool_projects.values():
				conf.add_subproject(tool_projects)

def configure_holi(conf):
	cpu = {'aarch64': 'arm64', 'amd64': 'x64', 'x86_64': 'x64'}.get(conf.env.DEST_CPU, conf.env.DEST_CPU)
	machine = {'arm64': 0xaa64, 'x64': 0x8664}.get(cpu)
	if (conf.env.DEST_OS != 'win32' or conf.options.GAMES != 'garrysmod' or not machine
		or conf.options.DEDICATED or conf.options.TESTS or conf.options.TARGET32):
		conf.fatal('--enable-holi requires a Windows x64 or ARM64 Garry\'s Mod client build')

	package = 'thirdparty/holi/win32-%s' % cpu
	dll = conf.srcnode.find_resource(package + '/bin/holi.dll')
	if not dll or not is_windows_dll(dll.abspath(), (machine,)):
		conf.fatal('--enable-holi requires a matching %s DLL at %s/bin/holi.dll' % (cpu, package))
	conf.env.HOLI_RUNTIME_DIR = package

def is_windows_dll(path, machines):
	try:
		with open(path, 'rb') as dll:
			if dll.read(2) != b'MZ':
				return False
			dll.seek(0x3c)
			dll.seek(struct.unpack('<I', dll.read(4))[0])
			header = dll.read(24)
			machine, = struct.unpack_from('<H', header, 4)
			characteristics, = struct.unpack_from('<H', header, 22)
			return header[:4] == b'PE\x00\x00' and bool(characteristics & 0x2000) and machine in machines
	except (OSError, TypeError, struct.error):
		return False

def install_woa_dependencies(bld):
	compiler = bld.env.WOA_D3DCOMPILER
	if bld.cmd == 'install':
		# ARM64X contains a native ARM64 image alongside the ARM64EC image.
		if not is_windows_dll(compiler, (0xaa64, 0xa64e)):
			bld.fatal('Expected the native ARM64 d3dcompiler_47.dll redistributable. Run waf-woa.bat configure.')
	bld.install_as(bld.env.LIBDIR + 'd3dcompiler_47.dll', bld.root.make_node(compiler))

def install_dxvk_dependencies(bld):
	path = bld.env.DXVK_D3D9
	if bld.cmd == 'install':
		expected_machines = (0xaa64,) if bld.env.WOA else ((0x014c,) if bld.env.DEST_CPU == 'x86' else (0x8664,))
		if not is_windows_dll(path, expected_machines):
			bld.fatal('Expected a matching DXVK D3D9 DLL at %s. Build DXVK, configure with --dxvk-d3d9, or disable with --use-dxvk=0.' % path)
	bld.install_as(bld.env.LIBDIR + 'dxvk_d3d9.dll', bld.root.make_node(path))
	pdb = os.path.splitext(path)[0] + '.pdb'
	if bld.cmd == 'uninstall' or os.path.isfile(pdb):
		bld.install_as(bld.env.LIBDIR + 'dxvk_d3d9.pdb', bld.root.make_node(pdb))
	if bld.env.INSTALL_DXVK_LICENSE:
		bld.install_as(bld.env.LIBDIR + 'dxvk-license.txt', 'docs/dxvk-windows/LICENSE-arm64.txt')

def build(bld):
	os.environ["CCACHE_DIR"] = os.path.abspath('.ccache/'+bld.env.COMPILER_CC+'/'+bld.env.DEST_OS+'/'+bld.env.DEST_CPU)

	if bld.env.DEST_OS in ['win32', 'android']:
		sdl_name = 'SDL2.dll' if bld.env.DEST_OS == 'win32' else 'libSDL2.so'
		cpu_dir = 'arm64' if bld.env.WOA else bld.env.DEST_CPU
		sdl_path = os.path.join('lib', bld.env.DEST_OS, cpu_dir, sdl_name)
		bld.install_files(bld.env.LIBDIR, [sdl_path])

	if bld.env.WOA and bld.cmd in ('install', 'uninstall'):
		install_woa_dependencies(bld)
	if bld.env.DXVK and bld.env.DEST_OS == 'win32' and bld.cmd in ('install', 'uninstall'):
		install_dxvk_dependencies(bld)
	if bld.env.DXVK_NATIVE and bld.env.DXVK_NATIVE_PREFIX and bld.cmd in ('install', 'uninstall'):
		dxvk_lib_dir = os.path.join(bld.env.DXVK_NATIVE_PREFIX, 'lib')
		if os.path.isdir(dxvk_lib_dir):
			dxvk_sos = [os.path.join(dxvk_lib_dir, name) for name in sorted(os.listdir(dxvk_lib_dir))
				if name.startswith('libdxvk_d3d9.so') and os.path.isfile(os.path.join(dxvk_lib_dir, name))]
			if dxvk_sos:
				bld.install_files(bld.env.LIBDIR, [bld.root.make_node(p) for p in dxvk_sos])
	if bld.env.LUA_HTTP_CURL_DLLS:
		bld.install_files(bld.env.LIBDIR, [bld.root.make_node(path) for path in bld.env.LUA_HTTP_CURL_DLLS])
	if bld.env.LUA_HTTP_CURL_LICENSES:
		bld.install_files(bld.env.LIBDIR, [bld.root.make_node(path) for path in bld.env.LUA_HTTP_CURL_LICENSES])

	if bld.env.DEST_OS == 'win32':
		projects['game'] += ['utils/bzip2']
		projects['dedicated'] += ['utils/bzip2']
		if bld.env.WOA:
			projects['game'] += ['utils/woa_image_libs']

	if bld.env.OPUS or bld.env.DEST_OS == 'android':
		projects['game'] += ['thirdparty/opus', 'engine/voice_codecs/opus']

	if bld.env.TESTS:
		bld.add_subproject(projects['tests'])
	elif bld.env.DEDICATED:
		bld.add_subproject(projects['dedicated'])
	else:
		if bld.env.CEF_ROOT:
			projects['game'] += ['html_cef']
		if bld.env.CEFRIUM:
			projects['game'] += ['html_cefrium']
		if bld.env.TOGLES:
			projects['game'] += ['togles']
		elif bld.env.GL:
			projects['game'] += ['togl']

		bld.add_subproject(projects['game'])
		if bld.env.WOA:
			return

		# Register the optional editors only when the command names their targets.
		requested = {target.strip() for target in bld.targets.split(',')}
		if requested.intersection(('hammer_qt', 'hammer_core', 'fgdlib')) or any(
			target.startswith('hammerlang_') for target in requested
		):
			bld.add_subproject(qt_tool_projects['hammer'])
		if 'hlmv2' in requested or any(target.startswith('hlmvlang_') for target in requested):
			bld.add_subproject(qt_tool_projects['hlmv'])
