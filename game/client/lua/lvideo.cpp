#include "cbase.h"
#include "filesystem.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/ihl2sbpixelreadback.h"
#include "engine/ifinalmixaudiocapture.h"
#include "video/iholivideo.h"
#include "tier1/utlvector.h"
#include <climits>
#define STB_IMAGE_RESIZE_STATIC
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "../../../thirdparty/stb/stb_image_resize.h"
#ifdef _WIN32
#include <windows.h>
#endif

extern "C" int luaL_newmetatable_type(lua_State *L, const char *name, int type);
extern int luasrc_UTIL_TableToJSON(lua_State *L);
extern int luasrc_UTIL_JSONToTable(lua_State *L);
extern bool OPGM_IsRenderingView();

#include "tier0/memdbgon.h"

static const char *kVideoWriterType = "IVideoWriter";
static IFinalMixAudioCapture *s_FinalMixCapture = NULL;
static CSysModule *s_HoliModule = NULL;
static HL2SBHoliVideoAPI *s_HoliVideo = NULL;
static bool s_OPGMVideoDisconnecting = false;

struct LuaVideoWriter
{
    HL2SBVideoBackend *backend;
    char stagedOgg[MAX_PATH];
    int width;
    int height;
    bool recordingSound;
    bool failed;
    bool collected;
    float previousFpsLimit;
    float recordingFpsLimit;
    double framesPerSecond;
    double elapsedVideoTime;
    double pendingVideoTime;
    double submittedVideoFrames;
    CUtlVector<unsigned char> *pixels;
};

static LuaVideoWriter *s_SoundWriter = NULL;
static LuaVideoWriter *s_LockFpsWriter = NULL;
static CUtlVector<LuaVideoWriter *> s_VideoWriters;

void HL2SB_VideoConnect(CreateInterfaceFn factory)
{
    s_FinalMixCapture = factory ? static_cast<IFinalMixAudioCapture *>(
        factory(HL2SB_FINAL_MIX_CAPTURE_VERSION, NULL)) : NULL;
}

static void LuaVideoDrainAudio(LuaVideoWriter *writer)
{
    if (!s_FinalMixCapture || s_SoundWriter != writer)
        return;
    short samples[4096];
    for (;;)
    {
        const int frames = s_FinalMixCapture->Read(samples, ARRAYSIZE(samples) / 2);
        if (frames <= 0)
            break;
        if (!s_HoliVideo->AppendAudio(writer->backend, samples, frames))
        {
            writer->failed = true;
            break;
        }
    }
}

static bool OPGM_PublishOgg(const char *stagedPath)
{
    // The packaged holi module requires a final .ogg extension. Strip only
    // that suffix after closing the stream, leaving the public .ogv name.
    char destination[MAX_PATH];
    Q_StripExtension(stagedPath, destination, sizeof(destination));
#ifdef _WIN32
    wchar_t sourcePath[MAX_PATH], destinationPath[MAX_PATH];
    return V_UTF8ToUnicode(stagedPath, sourcePath, sizeof(sourcePath)) &&
        V_UTF8ToUnicode(destination, destinationPath, sizeof(destinationPath)) &&
        MoveFileExW(sourcePath, destinationPath, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    return rename(stagedPath, destination) == 0;
#endif
}

static void LuaVideoFinish(LuaVideoWriter *writer)
{
    if (!writer->backend)
        return;
    if (s_SoundWriter == writer && s_FinalMixCapture)
    {
        s_FinalMixCapture->Stop();
        LuaVideoDrainAudio(writer);
        const unsigned int dropped = s_FinalMixCapture->DroppedFrames();
        if (dropped)
            Warning("video.Record: dropped %u audio frames\n", dropped);
        s_SoundWriter = NULL;
    }
    writer->recordingSound = false;
    const bool finished = s_HoliVideo->Finish(writer->backend);
    if (!finished && !writer->failed)
        Warning("video.Record: %s\n", s_HoliVideo->Error(writer->backend));
    s_HoliVideo->Destroy(writer->backend);
    writer->backend = NULL;
    delete writer->pixels;
    writer->pixels = NULL;
    if (writer->stagedOgg[0] && finished && !OPGM_PublishOgg(writer->stagedOgg))
        Warning("video.Record: could not rename completed recording %s\n", writer->stagedOgg);

    // A synchronous fps_max callback may call Finish again or start another writer.
    if (s_LockFpsWriter == writer)
    {
        s_LockFpsWriter = NULL;
        ConVarRef fpsLimit("fps_max");
        if (fpsLimit.IsValid() && fpsLimit.GetFloat() == writer->recordingFpsLimit)
            fpsLimit.SetValue(writer->previousFpsLimit);
    }
}

void HL2SB_VideoDisconnect()
{
    if (s_OPGMVideoDisconnecting)
        return;
    s_OPGMVideoDisconnecting = true;
    // Restoring fps_max may run Lua and collect other writers in this vector.
    while (s_VideoWriters.Count())
    {
        LuaVideoWriter *writer = s_VideoWriters.Tail();
        s_VideoWriters.RemoveMultipleFromTail(1);
        LuaVideoFinish(writer);
    }
    s_FinalMixCapture = NULL;
    s_HoliVideo = NULL;
    if (s_HoliModule)
        Sys_UnloadModule(s_HoliModule);
    s_HoliModule = NULL;
    s_OPGMVideoDisconnecting = false;
}

static LuaVideoWriter *CheckVideoWriter(lua_State *L)
{
    LuaVideoWriter *writer = static_cast<LuaVideoWriter *>(luaL_checkudata(L, 1, kVideoWriterType));
    if (writer->collected)
        luaL_error(L, "Tried to use a NULL IVideoWriter!");
    return writer;
}

static int LuaVideoWriterFinish(lua_State *L)
{
    LuaVideoFinish(CheckVideoWriter(L));
    return 0;
}

static int LuaVideoWriterGC(lua_State *L)
{
    LuaVideoWriter *writer = static_cast<LuaVideoWriter *>(luaL_checkudata(L, 1, kVideoWriterType));
    if (!writer->collected)
    {
        writer->collected = true;
        s_VideoWriters.FindAndRemove(writer);
        LuaVideoFinish(writer);
    }
    return 0;
}

static int LuaVideoWriterWidth(lua_State *L)
{
    lua_pushinteger(L, CheckVideoWriter(L)->width);
    return 1;
}

static int LuaVideoWriterHeight(lua_State *L)
{
    lua_pushinteger(L, CheckVideoWriter(L)->height);
    return 1;
}

static int LuaVideoWriterSetRecordSound(lua_State *L)
{
    LuaVideoWriter *writer = CheckVideoWriter(L);
    // This method reads the second argument by truthiness and returns the
    // original top of the stack, including an extra argument or self.
    const bool enabled = lua_toboolean(L, 2) != 0;
    if (!writer->backend || enabled == writer->recordingSound)
        return 1;
    if (enabled)
    {
        if (!s_FinalMixCapture || s_SoundWriter)
            return luaL_error(L, "audio recording is unavailable");
        if (!s_HoliVideo->SyncAudio(writer->backend))
        {
            writer->failed = true;
            return luaL_error(L, "video audio synchronization failed: %s", s_HoliVideo->Error(writer->backend));
        }
        if (!s_FinalMixCapture->Start())
            return luaL_error(L, "audio recording is unavailable");
        s_SoundWriter = writer;
        writer->recordingSound = true;
    }
    else
    {
        s_FinalMixCapture->Stop();
        LuaVideoDrainAudio(writer);
        s_SoundWriter = NULL;
        writer->recordingSound = false;
    }
    return 1;
}

static bool OPGM_ReadVideoFrame(LuaVideoWriter *writer, bool downsample)
{
    CMatRenderContextPtr context(materials);
    int targetWidth = 0, targetHeight = 0;
    context->GetRenderTargetDimensions(targetWidth, targetHeight);
    if (targetWidth <= 0 || targetHeight <= 0)
        return false;
    CUtlVector<unsigned char> &pixels = *writer->pixels;
    const bool enlarge = writer->width > targetWidth || writer->height > targetHeight;
    if (!downsample || enlarge || (writer->width == targetWidth && writer->height == targetHeight))
    {
        if (enlarge && (!downsample || targetWidth > 8192 || targetHeight > 8192))
            return false;
        IHL2SBPixelReadback *readback = static_cast<IHL2SBPixelReadback *>(
            materials->QueryInterface(HL2SB_MATERIAL_PIXEL_READBACK_VERSION));
        if (!readback)
            return false;
        if (!enlarge)
            return readback->ReadPixelsWithStatus(0, 0, writer->width, writer->height,
                pixels.Base(), IMAGE_FORMAT_BGRA8888);

        // DX9 clamps a stretch readback to the size of the source target.
        // Read that target first and enlarge it with the same linear filter.
        CUtlVector<unsigned char> sourcePixels;
        sourcePixels.SetCount(targetWidth * targetHeight * 4);
        if (!readback->ReadPixelsWithStatus(0, 0, targetWidth, targetHeight,
            sourcePixels.Base(), IMAGE_FORMAT_BGRA8888))
            return false;
        return stbir_resize_uint8_generic(sourcePixels.Base(), targetWidth, targetHeight, 0,
            pixels.Base(), writer->width, writer->height, 0, 4, STBIR_ALPHA_CHANNEL_NONE, 0,
            STBIR_EDGE_CLAMP, STBIR_FILTER_TRIANGLE, STBIR_COLORSPACE_LINEAR, NULL) != 0;
    }

    Rect_t source = { 0, 0, targetWidth, targetHeight };
    Rect_t destination = { 0, 0, writer->width, writer->height };
    Q_memset(pixels.Base(), 0, pixels.Count());
    context->ReadPixelsAndStretch(&source, &destination, pixels.Base(), IMAGE_FORMAT_BGRA8888, writer->width * 4);
    return true;
}

static int LuaVideoWriterAddFrame(lua_State *L)
{
    LuaVideoWriter *writer = CheckVideoWriter(L);
    // Outside a scene draw, the client backbuffer can include console text.
    // The separate menu recorder has no such restriction.
    if (lua_toboolean(L, lua_upvalueindex(1)) && engine->Con_IsVisible() && !OPGM_IsRenderingView())
        return 0;
    const double frameTime = luaL_checknumber(L, 2);
    const bool downsample = lua_toboolean(L, 3) != 0;
    if (!writer->backend || frameTime == 0.0)
        return 0;
    if (!(frameTime > 0.0 && frameTime <= 10.0))
        return luaL_error(L, "invalid video frame time");

    LuaVideoDrainAudio(writer);
    if (writer->failed)
        return luaL_error(L, "video encoding failed: %s", s_HoliVideo->Error(writer->backend));
    const double elapsed = writer->elapsedVideoTime + frameTime;
    const double pending = writer->pendingVideoTime + frameTime;
    const double dueFrames = floor(elapsed * writer->framesPerSecond + 1e-6);
    if (dueFrames <= writer->submittedVideoFrames)
    {
        writer->elapsedVideoTime = elapsed;
        writer->pendingVideoTime = pending;
        return 0;
    }

    if (!OPGM_ReadVideoFrame(writer, downsample))
        return luaL_error(L, "could not read video frame from the current render target");
    if (!s_HoliVideo->AppendVideoFrame(writer->backend, writer->pixels->Base(), writer->width * 4, pending))
    {
        writer->failed = true;
        return luaL_error(L, "video frame encoding failed: %s", s_HoliVideo->Error(writer->backend));
    }
    writer->elapsedVideoTime = elapsed;
    writer->submittedVideoFrames = dueFrames;
    writer->pendingVideoTime = 0.0;
    return 0;
}

static int OPGM_VideoError(lua_State *L, const char *error)
{
    lua_pushboolean(L, 0);
    lua_pushstring(L, error);
    return 2;
}

static int OPGM_VideoInt(lua_State *L, const char *field, int fallback)
{
    lua_getfield(L, 1, field);
    if (lua_type(L, -1) == LUA_TNUMBER)
    {
        const double value = lua_tonumber(L, -1);
        if (value >= INT_MIN && value <= INT_MAX)
            fallback = static_cast<int>(value);
    }
    lua_pop(L, 1);
    return fallback;
}

static const char *OPGM_VideoString(lua_State *L, const char *field, size_t *length = NULL)
{
    // Keep the string on the stack even when a table's __index produced it.
    lua_getfield(L, 1, field);
    return lua_type(L, -1) == LUA_TSTRING ? lua_tolstring(L, -1, length) : "";
}

static int LuaVideoRecord(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    const int requestedWidth = OPGM_VideoInt(L, "width", 640);
    const int requestedHeight = OPGM_VideoInt(L, "height", 480);
    const int width = MAX(32, requestedWidth);
    const int height = MAX(32, requestedHeight);
    const int fps = OPGM_VideoInt(L, "fps", 25);
    const int bitrate = OPGM_VideoInt(L, "bitrate", 8192);
    // holi has no quality or raw options. Read both in VideoData order so
    // proxy tables see the same lookups and errors before the file is opened.
    lua_getfield(L, 1, "quality");
    lua_getfield(L, 1, "raw");
    lua_pop(L, 2);
    lua_getfield(L, 1, "lockfps");
    const bool lockfps = lua_isboolean(L, -1) && lua_toboolean(L, -1);
    lua_pop(L, 1);
    const char *container = OPGM_VideoString(L, "container");
    const char *video = OPGM_VideoString(L, "video");
    const char *audio = OPGM_VideoString(L, "audio");
    size_t nameLength = 0;
    const char *name = OPGM_VideoString(L, "name", &nameLength);
    static const char validChars[] = "abcdefghijklmnopqrstuvwxyz ABCDEFGHIJKLMNOPQRSTUVWXYZ1234567890-_";
    if (!nameLength || nameLength > 180 || strspn(name, validChars) != nameLength)
        return OPGM_VideoError(L, "Invalid Name");

    if (s_OPGMVideoDisconnecting)
        return OPGM_VideoError(L, "video encoder module is shutting down");
    if (!s_HoliVideo)
    {
        s_HoliModule = Sys_LoadModule("holi");
        CreateInterfaceFn factory = s_HoliModule ? Sys_GetFactory(s_HoliModule) : NULL;
        s_HoliVideo = factory ? static_cast<HL2SBHoliVideoAPI *>(
            factory(HL2SB_HOLI_VIDEO_INTERFACE, NULL)) : NULL;
        if (!s_HoliVideo || !s_HoliVideo->Create || !s_HoliVideo->AppendVideoFrame ||
            !s_HoliVideo->AppendAudio || !s_HoliVideo->SyncAudio || !s_HoliVideo->Finish ||
            !s_HoliVideo->Error || !s_HoliVideo->Destroy)
        {
            s_HoliVideo = NULL;
            if (s_HoliModule)
                Sys_UnloadModule(s_HoliModule);
            s_HoliModule = NULL;
            return OPGM_VideoError(L, "Module 'holly' is not loaded, probably missing!");
        }
    }
    const bool webm = Q_stricmp(container, "webm") == 0;
    const bool vp8 = Q_stricmp(video, "vp8") == 0;
    if (!webm && Q_stricmp(container, "ogg"))
        return OPGM_VideoError(L, "Couldn't SetContainer: ");
    if (!vp8 && Q_stricmp(video, "theora"))
        return OPGM_VideoError(L, "Couldn't SetVideo: ");
    if (Q_stricmp(audio, "vorbis"))
        return OPGM_VideoError(L, "Couldn't SetAudio: ");
    if (!vp8 && ((width | height) & 15))
        return OPGM_VideoError(L, "Couldn't start encoder: Video couldn't allocate theora encoder");
    if ((width | height) & 1)
        return OPGM_VideoError(L, "Couldn't start encoder: Video width or height aren't appropriate");
    // The holi interface selects its codec by container. Never silently
    // substitute a different encoder for a requested mixed combination.
    if (webm != vp8)
        return OPGM_VideoError(L, "unsupported video codec for this container");
    if (width > 4096 || height > 4096 || fps < 1 || fps > 120 || bitrate < 1 || bitrate > 100000)
        return OPGM_VideoError(L, "invalid video dimensions, frame rate or bitrate");

    const char *directory = engine->GetGameDirectory();
    char path[MAX_PATH];
    if (Q_strlen(directory) + Q_strlen(name) + sizeof("/videos/.webm") > sizeof(path))
        return OPGM_VideoError(L, "video path is too long");
    Q_snprintf(path, sizeof(path), "%s/videos/%s.%s", directory, name, webm ? "webm" : "ogv");
    g_pFullFileSystem->CreateDirHierarchy("videos", "DEFAULT_WRITE_PATH");
    LuaVideoWriter *writer = static_cast<LuaVideoWriter *>(lua_newuserdata(L, sizeof(LuaVideoWriter)));
    if (lockfps)
    {
        ConVarRef fpsLimit("fps_max");
        if (s_LockFpsWriter || !fpsLimit.IsValid())
            return OPGM_VideoError(L, "frame rate lock is unavailable");
    }
    const int sampleRate = s_FinalMixCapture ? s_FinalMixCapture->SampleRate() : 44100;
    const char *error = NULL;
    writer->stagedOgg[0] = '\0';
    HL2SBVideoBackend *backend = s_HoliVideo->Create(path, width, height, fps, bitrate * 1000,
        sampleRate, true, &error);
    if (!backend && !webm && error && !Q_strcmp(error, "Only WebM and Ogg are supported"))
    {
        // Older builds recognize FFmpeg's "ogg" muxer but reject "ogv".
        // Keep an unrelated <name>.ogg intact and reject concurrent staging.
        if (Q_strlen(path) + sizeof(".ogg") > sizeof(writer->stagedOgg))
            return OPGM_VideoError(L, "video path is too long");
        Q_snprintf(writer->stagedOgg, sizeof(writer->stagedOgg), "%s.ogg", path);
        if (g_pFullFileSystem->FileExists(writer->stagedOgg))
            return OPGM_VideoError(L, "video recording file is already in use");
        backend = s_HoliVideo->Create(writer->stagedOgg, width, height, fps, bitrate * 1000,
            sampleRate, true, &error);
    }
    if (!backend)
        return OPGM_VideoError(L, error ? error : "video encoder unavailable");
    writer->backend = backend;
    writer->width = width;
    writer->height = height;
    writer->recordingSound = false;
    writer->failed = false;
    writer->collected = false;
    writer->previousFpsLimit = 0;
    writer->recordingFpsLimit = static_cast<float>(fps);
    writer->framesPerSecond = fps;
    writer->elapsedVideoTime = 0.0;
    writer->pendingVideoTime = 0.0;
    writer->submittedVideoFrames = 0.0;
    writer->pixels = new CUtlVector<unsigned char>;
    writer->pixels->SetCount(width * height * 4);
    s_VideoWriters.AddToTail(writer);
    luaL_getmetatable(L, kVideoWriterType);
    lua_setmetatable(L, -2);
    if (lockfps)
    {
        ConVarRef fpsLimit("fps_max");
        writer->previousFpsLimit = fpsLimit.GetFloat();
        s_LockFpsWriter = writer;
        fpsLimit.SetValue(writer->recordingFpsLimit);
    }
    return 1;
}

static int OPGM_RecordDemoFrame(lua_State *L)
{
    lua_State *menu = LGameUI;
    if (!menu || menu == L || !lua_checkstack(menu, 8))
        return 0;
    const int top = lua_gettop(menu);
    lua_pushglobaltable(menu);
    if (luasrc_PushScriptField(menu, -1, "RecordDemoFrame"))
        luasrc_pcall(menu, 0, 0, 0);
    if (LGameUI == menu)
        lua_settop(menu, top);
    return 0;
}

static int OPGM_VideoSettings(lua_State *L)
{
    lua_State *menu = LGameUI;
    if (!menu || menu == L || !engine->IsPlayingDemo() || !lua_checkstack(menu, 8))
        return 0;

    // Copy the menu's settings as data. The two Lua states cannot share a
    // table, and demo_recording.lua is free to change its client-side copy.
    const int top = lua_gettop(menu);
    lua_pushglobaltable(menu);
    lua_pushcfunction(menu, luasrc_UTIL_TableToJSON);
    luasrc_PushScriptField(menu, -2, "VideoSettings");
    if (!lua_istable(menu, -1))
    {
        lua_settop(menu, top);
        Warning("engine.VideoSettings didn't get VideoSettings\n");
        return 0;
    }
    if (luasrc_pcall(menu, 1, 1, 0) || LGameUI != menu || !lua_isstring(menu, -1))
    {
        if (LGameUI == menu)
            lua_settop(menu, top);
        return 0;
    }
    size_t length;
    const char *settings = lua_tolstring(menu, -1, &length);
    lua_pushcfunction(L, luasrc_UTIL_JSONToTable);
    lua_pushlstring(L, settings, length);
    lua_settop(menu, top);
    if (luasrc_pcall(L, 1, 1, 0) || !lua_istable(L, -1))
        return 0;
    return 1;
}

void HL2SB_LuaOpenVideo(lua_State *L)
{
    if (luaL_newmetatable_type(L, kVideoWriterType, 33))
    {
        lua_pushnil(L); lua_setfield(L, -2, "__name");
        lua_pushvalue(L, -1); lua_setfield(L, -2, "__index");
        lua_pushcfunction(L, LuaVideoWriterGC); lua_setfield(L, -2, "__gc");
        lua_pushcfunction(L, LuaVideoWriterFinish); lua_setfield(L, -2, "Finish");
        lua_pushcfunction(L, LuaVideoWriterWidth); lua_setfield(L, -2, "Width");
        lua_pushcfunction(L, LuaVideoWriterHeight); lua_setfield(L, -2, "Height");
        // Capture the realm once, since menu coroutines have a different L.
        lua_pushboolean(L, L != LGameUI);
        lua_pushcclosure(L, LuaVideoWriterAddFrame, 1); lua_setfield(L, -2, "AddFrame");
        lua_pushcfunction(L, LuaVideoWriterSetRecordSound); lua_setfield(L, -2, "SetRecordSound");
    }
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushcfunction(L, LuaVideoRecord); lua_setfield(L, -2, "Record");
    lua_setglobal(L, "video");

    if (L != LGameUI)
    {
        lua_getglobal(L, "engine");
        if (lua_istable(L, -1))
        {
            lua_pushcfunction(L, OPGM_VideoSettings);
            lua_setfield(L, -2, "VideoSettings");
        }
        lua_pop(L, 1);
        static const luaL_Reg menuMethods[] = {
            { "RecordFrame", OPGM_RecordDemoFrame },
            { NULL, NULL }
        };
        luaL_register(L, "menu", menuMethods);
        lua_pop(L, 1);
    }
}
