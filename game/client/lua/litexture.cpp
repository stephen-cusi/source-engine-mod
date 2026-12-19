#include "cbase.h"
#include "materialsystem/itexture.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "litexture.h"
#include "lua/materialsystem/limaterial.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imaterialvar.h"
#include "texture_group_names.h"
#include <lColor.h>
#include "filesystem.h"
#include "tier1/utlmap.h"
#include "hl2sb_framestats_cat.h"
#include <climits>
#ifdef CLIENT_DLL
#include "rendertexture.h"
#include "view_scene.h"
#include "igamesystem.h"
#include "vtf/vtf.h"
#include "bitmap/imageformat.h"
#include <vgui/ISurface.h>
#include <vgui_controls/Controls.h>
#include "mathlib/lvector.h"
#include <renderparm.h>
#include <view.h>
#define STB_IMAGE_RESIZE_STATIC
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "../../../thirdparty/stb/stb_image_resize.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

LUA_REGISTRATION_INIT( Texture );

#ifdef CLIENT_DLL
// List of all texture ids created during the lifetime of the client Lua state
static CUtlVector< int > g_TextureIDs;

/// <summary>
/// Creates a new TextureID, keeping track of it, so it can be destroyed on shutdown
/// of the client Lua state.
/// </summary>
/// <param name="procedural"></param>
/// <returns></returns>
int CreateNewAutoDestroyTextureId( bool procedural )
{
    int textureID = vgui::surface()->CreateNewTextureID( procedural );

    if ( textureID != -1 )
    {
        g_TextureIDs.AddToTail( textureID );
    }

    return textureID;
}

/// <summary>
/// Destroys all TextureIDs created during the lifetime of the client Lua state
/// </summary>
void DestroyCreatedTextureIds()
{
    for ( int i = 0; i < g_TextureIDs.Count(); i++ )
    {
        vgui::surface()->DestroyTextureID( g_TextureIDs[i] );
    }

    g_TextureIDs.RemoveAll();
}
#endif

/*
** access functions (stack -> C)
*/
LUA_API lua_ITexture *lua_toitexture( lua_State *L, int idx )
{
    if ( lua_type( L, idx ) != LUA_TUSERDATA || lua_objlen( L, idx ) != sizeof( lua_ITexture * ) )
        return NULL;

    lua_ITexture **ppTexture = static_cast< lua_ITexture ** >( luaL_testudata( L, idx, LUA_ITEXTUREMETANAME ) );
    return ppTexture ? *ppTexture : NULL;
}

/*
** push functions (C -> stack)
*/
LUA_API void lua_pushitexture( lua_State *L, lua_ITexture *pTexture )
{
    lua_ITexture **ppTexture = ( lua_ITexture ** )lua_newuserdata( L, sizeof( pTexture ) );
    if ( pTexture )
        pTexture->AddRef();
    *ppTexture = pTexture;
    LUA_SAFE_SET_METATABLE( L, LUA_ITEXTUREMETANAME );
}

static int HL2SB_ITexture_GC( lua_State *L )
{
    lua_ITexture *pTexture = lua_toitexture( L, 1 );
    if ( pTexture )
    {
        *static_cast< lua_ITexture ** >( lua_touserdata( L, 1 ) ) = NULL;
        pTexture->Release();
    }
    return 0;
}

LUALIB_API lua_ITexture *luaL_checkitexture( lua_State *L, int narg )
{
    luaL_checkudata( L, narg, LUA_ITEXTUREMETANAME );
    lua_ITexture *pTexture = lua_toitexture( L, narg );
    if ( !pTexture )
        luaL_argerror( L, narg, "ITexture expected, got NULL" );

    return pTexture;
}

/*
** ITexture metatable
**
** Upstream declares LUA_REGISTRATION_INIT( ITexture ) here while every binding below
** is written as LUA_BINDING_BEGIN( Texture, ... ) and luaopen_ITexture() commits
** LUA_REGISTRATION_COMMIT( Texture ) -- i.e. it declares a registry nothing fills
** and fills a registry nothing declares.  The working declaration is at the top of
** this file; the stray one is dropped.
*/

LUA_BINDING_BEGIN( Texture, Download, "class", "Downloads the texture into the material system." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    pTexture->Download();
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Texture, GetName, "class", "Gets the name of the texture." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    lua_pushstring( L, pTexture->GetName() );
    return 1;
}
LUA_BINDING_END( "string", "The name of the texture." )

LUA_BINDING_BEGIN( Texture, GetActualWidth, "class", "Gets the actual width of the texture." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    lua_pushinteger( L, pTexture->GetActualWidth() );
    return 1;
}
LUA_BINDING_END( "integer", "The actual width of the texture." )

LUA_BINDING_BEGIN( Texture, GetActualHeight, "class", "Gets the actual height of the texture." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    lua_pushinteger( L, pTexture->GetActualHeight() );
    return 1;
}
LUA_BINDING_END( "integer", "The actual height of the texture." )

LUA_BINDING_BEGIN( Texture, GetMappingWidth, "class", "Gets the mapping width of the texture." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    lua_pushinteger( L, pTexture->GetMappingWidth() );
    return 1;
}
LUA_BINDING_END( "integer", "The mapping width of the texture." )

LUA_BINDING_BEGIN( Texture, GetMappingHeight, "class", "Gets the mapping height of the texture." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    lua_pushinteger( L, pTexture->GetMappingHeight() );
    return 1;
}
LUA_BINDING_END( "integer", "The mapping height of the texture." )

// HL2SB: GMod's names for the same thing.  lua/derma/derma_gwen.lua:14 calls
// tex:Width() / tex:Height() while it builds the nine-slice skin borders.
LUA_BINDING_BEGIN( Texture, Width, "class", "Gets the width of the texture." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    lua_pushinteger( L, pTexture->GetActualWidth() );
    return 1;
}
LUA_BINDING_END( "integer", "The width of the texture." )

LUA_BINDING_BEGIN( Texture, Height, "class", "Gets the height of the texture." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    lua_pushinteger( L, pTexture->GetActualHeight() );
    return 1;
}
LUA_BINDING_END( "integer", "The height of the texture." )

LUA_BINDING_BEGIN( Texture, GetNumAnimationFrames, "class", "Gets the number of animation frames of the texture." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    lua_pushinteger( L, pTexture->GetNumAnimationFrames() );
    return 1;
}
LUA_BINDING_END( "integer", "The number of animation frames of the texture." )

LUA_BINDING_BEGIN( Texture, IsTranslucent, "class", "Checks if the texture is translucent." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    lua_pushboolean( L, pTexture->IsTranslucent() );
    return 1;
}
LUA_BINDING_END( "boolean", "true if the texture is translucent, false otherwise." )

LUA_BINDING_BEGIN( Texture, IsMipmapped, "class", "Checks if the texture is mipmapped." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    lua_pushboolean( L, pTexture->IsMipmapped() );
    return 1;
}
LUA_BINDING_END( "boolean", "true if the texture is mipmapped, false otherwise." )

static bool OPGM_IsTextureErrorAsset( ITexture *pTexture )
{
    return pTexture && materials && !Q_stricmp( pTexture->GetName(), "error" ) &&
        pTexture == materials->FindTexture( "error", TEXTURE_GROUP_OTHER, true );
}

LUA_BINDING_BEGIN( Texture, IsError, "class", "Checks if the texture is in an error state." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    lua_pushboolean( L, pTexture->IsError() && !OPGM_IsTextureErrorAsset( pTexture ) );
    return 1;
}
LUA_BINDING_END( "boolean", "true if the texture is in an error state, false otherwise." )

LUA_BINDING_BEGIN( Texture, IsErrorTexture, "class", "Checks if the texture is an error texture." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    lua_pushboolean( L, OPGM_IsTextureErrorAsset( pTexture ) );
    return 1;
}
LUA_BINDING_END( "boolean", "true if the texture is an error texture, false otherwise." )

LUA_BINDING_BEGIN( Texture, Release, "class", "Release the texture." )
{
    luaL_checkudata( L, 1, LUA_ITEXTUREMETANAME );
    return HL2SB_ITexture_GC( L );
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Texture, __tostring, "class", "Returns a string representation of the texture." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( lua_toitexture, 1, "texture" );
    if ( pTexture )
    {
        char szName[256];
        V_snprintf( szName, sizeof( szName ), "Texture [%s]", pTexture->GetName() );
        lua_pushstring( L, szName );
    }
    else
        lua_pushliteral( L, "Texture [NULL]" );
    return 1;
}
LUA_BINDING_END()

Color OPGM_GetTextureColor( ITexture *pTexture, int x, int y );

LUA_BINDING_BEGIN( Texture, GetColor, "class", "Gets an image texture pixel." )
{
    lua_ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    const double x = luaL_checknumber( L, 2 );
    const double y = luaL_checknumber( L, 3 );
    const int nX = x > static_cast<double>( INT_MIN ) - 1 && x < static_cast<double>( INT_MAX ) + 1
        ? static_cast<int>( x ) : INT_MIN;
    const int nY = y > static_cast<double>( INT_MIN ) - 1 && y < static_cast<double>( INT_MAX ) + 1
        ? static_cast<int>( y ) : INT_MIN;
    lua_pushcolor( L, OPGM_GetTextureColor( pTexture, nX, nY ) );
    return 1;
}
LUA_BINDING_END( "Color", "The image texture pixel." )

#ifdef CLIENT_DLL
static ITexture *HL2SB_MaterialTexture( IMaterial *pMaterial, const char *pTextureVarName, bool &bFound )
{
    bFound = false;

    if ( !pMaterial )
        return NULL;

    IMaterialVar *pVar = pMaterial->FindVar( pTextureVarName, &bFound, false );
    if ( !pVar || !bFound )
        return NULL;

    // FindVar only loads shader parameters. Shader initialization can set
    // the texture later, so let it finish before rejecting a non-texture type.
    if ( !pVar->IsTexture() && !pMaterial->IsPrecached() )
    {
        pMaterial->GetMappingWidth();
        pVar = pMaterial->FindVar( pTextureVarName, &bFound, false );
        if ( !pVar || !bFound )
            return NULL;
    }

    if ( pVar->IsTexture() )
        return pVar->GetTextureValue();

    // A queued write can still hold a texture in the variable's render mirror.
    CMatRenderContextPtr pRenderContext( materials );
    return pRenderContext->GetCallQueue() ? pVar->GetTextureValue() : NULL;
}

static ITexture *HL2SB_MaterialBaseTexture( IMaterial *pMaterial )
{
    bool bFound = false;
    ITexture *pTexture = HL2SB_MaterialTexture( pMaterial, "$basetexture", bFound );
    // Like GMod's dimension lookup, a present non-texture slot uses the
    // built-in error texture's dimensions without reporting a type error.
    return !pTexture && bFound ? materials->FindTexture( "error", TEXTURE_GROUP_OTHER, true ) : pTexture;
}

/*
** IMaterial:GetColor( x, y )
**
** GMod's Derma skin samples its own atlas for every UI colour it uses
** (lua/skins/default.lua -> GWEN.TextureColor -> mat:GetColor(x, y)), and that
** atlas is a PNG.  The engine's IMaterial::GetLowResColorSample() only knows how
** to read a VTF's embedded low-res image, so a .png material would sample as
** black.  Decode the image here (stb_image, cached) and read the exact pixel;
** anything that is not an image texture still goes through the engine.
*/
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_FAILURE_STRINGS
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_GIF
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "../thirdparty/stb/stb_image.h"

// The thumbnail atlas only accepts native 64x64 PNGs. Other images use the
// regular material path, including its normal scaling and format handling.
bool OPGM_ReadThumbnail( const char *path, unsigned char *pixels )
{
    char name[MAX_PATH];
    if ( Q_strlen( path ) + sizeof( "materials/" ) > sizeof( name ) )
        return false;
    Q_snprintf( name, sizeof( name ), "materials/%s", path );
    FileHandle_t file = g_pFullFileSystem->Open( name, "rb", "GAME" );
    if ( !file )
        return false;

    const unsigned size = g_pFullFileSystem->Size( file );
    CUtlVector<unsigned char> encoded;
    if ( size >= 33 && size <= 128 * 1024 )
        encoded.SetCount( size );
    const int bytes = encoded.Count() ? g_pFullFileSystem->Read( encoded.Base(), encoded.Count(), file ) : 0;
    g_pFullFileSystem->Close( file );
    if ( bytes < 33 || static_cast<unsigned>( bytes ) != size ||
         memcmp( encoded.Base(), "\x89PNG\r\n\x1a\n", 8 ) )
        return false;

    int w, h, channels;
    if ( !stbi_info_from_memory( encoded.Base(), bytes, &w, &h, &channels ) || w != 64 || h != 64 )
        return false;
    unsigned char *rgba = stbi_load_from_memory( encoded.Base(), bytes, &w, &h, &channels, 4 );
    if ( !rgba )
        return false;
    const bool valid = w == 64 && h == 64;
    if ( valid )
        Q_memcpy( pixels, rgba, 64 * 64 * 4 );
    stbi_image_free( rgba );
    return valid;
}

bool OPGM_UploadTGAToTexture(int texture, const char *path)
{
    constexpr unsigned maxFileSize = 32 * 1024 * 1024;
    const unsigned size = g_pFullFileSystem->Size(path, "GAME");
    if (size < 18 || size > maxFileSize)
        return false;

    CUtlBuffer encoded;
    if (!g_pFullFileSystem->ReadFile(path, "GAME", encoded, size) ||
        static_cast<unsigned>(encoded.TellPut()) != size)
        return false;

    const stbi_uc *bytes = static_cast<const stbi_uc *>(encoded.Base());
    stbi__context context;
    stbi__start_mem(&context, bytes, encoded.TellPut());
    int wide, tall, channels;
    if (!stbi__tga_info(&context, &wide, &tall, &channels) ||
        wide <= 0 || tall <= 0 || wide > IMAGE_MAX_DIM || tall > IMAGE_MAX_DIM)
        return false;

    unsigned char *rgba = stbi_load_from_memory(bytes, encoded.TellPut(), &wide, &tall, &channels, 4);
    if (!rgba)
        return false;

    vgui::surface()->DrawSetTextureRGBA(texture, rgba, wide, tall, false, true);
    stbi_image_free(rgba);
    return true;
}

bool HL2SB_UploadSteamBrowserAvatar( int texture, const char *path )
{
    constexpr int kMaxAvatarBytes = 128 * 1024;
    FileHandle_t file = g_pFullFileSystem->Open( path, "rb" );
    if ( !file )
        return false;

    const unsigned size = g_pFullFileSystem->Size( file );
    CUtlVector< unsigned char > encoded;
    if ( size >= 3 && size <= kMaxAvatarBytes )
        encoded.SetCount( size );
    const int bytes = encoded.Count() ? g_pFullFileSystem->Read( encoded.Base(), encoded.Count(), file ) : 0;
    g_pFullFileSystem->Close( file );
    if ( bytes < 3 || static_cast<unsigned>( bytes ) != size || encoded[0] != 0xff || encoded[1] != 0xd8 || encoded[2] != 0xff )
        return false;

    int wide, tall, channels;
    if ( !stbi_info_from_memory( encoded.Base(), bytes, &wide, &tall, &channels ) ||
        wide <= 0 || tall <= 0 || wide > 256 || tall > 256 )
        return false;

    unsigned char *rgba = stbi_load_from_memory( encoded.Base(), bytes, &wide, &tall, &channels, 4 );
    if ( !rgba )
        return false;

    vgui::surface()->DrawSetTextureRGBA( texture, rgba, wide, tall, true, true );
    stbi_image_free( rgba );
    return true;
}

//-----------------------------------------------------------------------------
// HL2SB: immediate PNG -> RGBA -> vgui texture upload for the main-menu UI.
// File-backed vgui textures (DrawSetTextureFile) are owned by the texture
// manager and are invalidated on level transitions; after one map load every
// menu thumbnail drew as nothing while the manager kept retrying the load
// (the "images gone and laggy" report against the Lua start-game dialog).
// This mirrors gameui's PNGImagePanel: filesystem read, stbi decode, one
// immediate DrawSetTextureRGBA.  No manager entry, nothing to flush.
//-----------------------------------------------------------------------------
bool HL2SB_UploadPNGToTexture( int nTextureID, const char *pszPath )
{
	CUtlBuffer bufFile;
	if ( !g_pFullFileSystem->ReadFile( pszPath, "GAME", bufFile ) || bufFile.TellPut() <= 0 )
		return false;

	int nWidth = 0, nHeight = 0, nChannels = 0;
	unsigned char *pRGBA = stbi_load_from_memory( (const stbi_uc *)bufFile.Base(), bufFile.TellPut(), &nWidth, &nHeight, &nChannels, 4 );
	if ( pRGBA == NULL )
		return false;

	vgui::surface()->DrawSetTextureRGBA( nTextureID, pRGBA, nWidth, nHeight, false, true );
	stbi_image_free( pRGBA );
	return true;
}

struct HL2SB_ImageColorCache_t
{
    char m_szTextureName[MAX_PATH];
    int m_nWidth;
    int m_nHeight;
    CUtlVector< unsigned char > m_RGBA;
};

static CUtlVector< HL2SB_ImageColorCache_t * > s_ImageColorCache;

// s_ImageColorCache is a bare CUtlVector and stb_image keeps its failure state
// in a file-scope global, so the miss path (append + decode) has to be
// serialised - a second thread would otherwise push a duplicate entry and the
// two decodes would scribble over each other (issue #41, 7.4).
static CThreadFastMutex s_ImageColorCacheMutex;

static const char *s_pImageTextureExtensions[] = { ".png", ".jpg", ".jpeg", ".tga", ".cache", ".bmp" };

// HL2SB: case-insensitive "does pName end with pExt".
static bool HL2SB_NameEndsWith( const char *pName, const char *pExt )
{
    if ( !pName || !pExt )
        return false;

    const int nNameLen = Q_strlen( pName );
    const int nExtLen = Q_strlen( pExt );
    return ( nNameLen > nExtLen ) && ( !Q_stricmp( pName + nNameLen - nExtLen, pExt ) );
}

// HL2SB (2026-10-09): GMod's Material path validation (client Material.PathValidate):
// reject drive separators and relative escapes; everything else passes.
static bool HL2SB_ImagePathValid( const char *pName )
{
    if ( !pName || !pName[0] )
        return false;
    if ( Q_strstr( pName, ":" ) || Q_strstr( pName, "../" ) || Q_strstr( pName, "..\\" ) )
        return false;
    return true;
}

static bool HL2SB_DynamicImagePath( const char *input, char *output, size_t size )
{
    if ( !input || !input[0] || !output || size == 0 )
        return false;
    // The stock menu addresses the game-root backgrounds through materials/../backgrounds/.
    if ( !Q_strnicmp( input, "../backgrounds/", 15 ) || !Q_strnicmp( input, "..\\backgrounds\\", 15 ) )
        input += 3;
    if ( !HL2SB_ImagePathValid( input ) || input[0] == '/' || input[0] == '\\' || Q_strlen( input ) >= size )
        return false;
    Q_strncpy( output, input, static_cast<int>( size ) );
    Q_FixSlashes( output, '/' );
    return true;
}

static bool HL2SB_ReadDynamicImage( const char *name, CUtlVector<unsigned char> &pixels, int &width, int &height )
{
    char path[MAX_PATH];
    if ( !HL2SB_DynamicImagePath( name, path, sizeof(path) ) )
        return false;
    char materialPath[MAX_PATH];
    Q_snprintf( materialPath, sizeof(materialPath), "materials/%s", path );
    const bool spawnicon = !Q_strnicmp( path, "spawnicons/", 11 );
    const char *paths[] = { materialPath, materialPath, path, path };
    const char *ids[] = { spawnicon ? "MOD" : "GAME", spawnicon ? "GAME" : "MOD",
                          spawnicon ? "MOD" : "GAME", spawnicon ? "GAME" : "MOD" };
    for ( int i = 0; i < ARRAYSIZE(paths); ++i ) {
        CUtlBuffer file;
        if ( !g_pFullFileSystem->ReadFile( paths[i], ids[i], file ) || file.TellPut() <= 0 )
            continue;
        int channels = 0, w = 0, h = 0;
        AUTO_LOCK( s_ImageColorCacheMutex );
        if ( !stbi_info_from_memory( static_cast<const stbi_uc *>(file.Base()), file.TellPut(), &w, &h, &channels ) ||
             w <= 0 || h <= 0 || static_cast<int64>(w) * h * 4 > 0x7fffffff )
            continue;
        unsigned char *rgba = stbi_load_from_memory( static_cast<const stbi_uc *>(file.Base()), file.TellPut(), &w, &h, &channels, 4 );
        if ( !rgba ) continue;
        pixels.SetCount( w * h * 4 );
        Q_memcpy( pixels.Base(), rgba, static_cast<size_t>(w) * h * 4 );
        stbi_image_free( rgba );
        width = w;
        height = h;
        return true;
    }
    return false;
}

class CHL2SBDynamicImage : public ITextureRegenerator
{
public:
    explicit CHL2SBDynamicImage( const char *path ) { Q_strncpy( m_Path, path, sizeof(m_Path) ); }

    bool SetPath( const char *path )
    {
        char normalized[MAX_PATH];
        if ( !HL2SB_DynamicImagePath( path, normalized, sizeof(normalized) ) ) return false;
        AUTO_LOCK( m_Mutex );
        Q_strncpy( m_Path, normalized, sizeof(m_Path) );
        return true;
    }

    virtual void RegenerateTextureBits( ITexture *, IVTFTexture *texture, Rect_t * )
    {
        if ( !texture ) return;
        char path[MAX_PATH];
        {
            AUTO_LOCK( m_Mutex );
            Q_strncpy( path, m_Path, sizeof(path) );
        }
        CUtlVector<unsigned char> pixels;
        int sourceWidth = 0, sourceHeight = 0;
        const bool loaded = HL2SB_ReadDynamicImage( path, pixels, sourceWidth, sourceHeight );
        for ( int frame = 0; frame < texture->FrameCount(); ++frame ) {
            for ( int face = 0; face < texture->FaceCount(); ++face ) {
                for ( int mip = 0; mip < texture->MipCount(); ++mip ) {
                    int width = 0, height = 0, depth = 0;
                    texture->ComputeMipLevelDimensions( mip, &width, &height, &depth );
                    if ( width <= 0 || height <= 0 || depth != 1 || static_cast<int64>(width) * height * 4 > 0x7fffffff )
                        continue;
                    unsigned char *dest = texture->ImageData( frame, face, mip );
                    if ( !dest ) continue;
                    CUtlVector<unsigned char> scaled;
                    scaled.SetCount( width * height * 4 );
                    if ( loaded && width == sourceWidth && height == sourceHeight ) {
                        Q_memcpy( scaled.Base(), pixels.Base(), scaled.Count() );
                    } else if ( loaded ) {
                        ImageLoader::ResampleInfo_t info;
                        info.m_pSrc = pixels.Base();
                        info.m_pDest = scaled.Base();
                        info.m_nSrcWidth = sourceWidth;
                        info.m_nSrcHeight = sourceHeight;
                        info.m_nDestWidth = width;
                        info.m_nDestHeight = height;
                        info.m_flSrcGamma = 1.0f;
                        info.m_flDestGamma = 1.0f;
                        info.m_nFlags = ImageLoader::RESAMPLE_NICE_FILTER | ImageLoader::RESAMPLE_CLAMPS | ImageLoader::RESAMPLE_CLAMPT;
                        // The Source resampler only downsamples power-of-two images.
                        // Menu JPEGs can be NPOT or larger/smaller than a reused texture.
                        if ( !ImageLoader::ResampleRGBA8888( info ) &&
                             !stbir_resize_uint8( pixels.Base(), sourceWidth, sourceHeight, 0,
                                                 scaled.Base(), width, height, 0, 4 ) )
                            Q_memset( scaled.Base(), 0xff, scaled.Count() );
                    } else {
                        Q_memset( scaled.Base(), 0xff, scaled.Count() );
                    }
                    ImageLoader::ConvertImageFormat( scaled.Base(), IMAGE_FORMAT_RGBA8888,
                        dest, texture->Format(), width, height );
                }
            }
        }
    }

    virtual void Release() { delete this; }

private:
    char m_Path[MAX_PATH];
    CThreadFastMutex m_Mutex;
};

struct HL2SBDynamicMaterialRecord
{
    IMaterial *material;
    ITexture *texture;
    CHL2SBDynamicImage *image;
};

static CUtlVector<HL2SBDynamicMaterialRecord> s_DynamicMaterials;

class CHL2SBDynamicImageSystem : public CAutoGameSystem
{
public:
    CHL2SBDynamicImageSystem() : CAutoGameSystem( "HL2SBDynamicImage" ) {}
    virtual void Shutdown()
    {
        if ( !materials ) return;
        MaterialLock_t lock = materials->Lock();
        for ( int i = 0; i < s_DynamicMaterials.Count(); ++i ) {
            HL2SBDynamicMaterialRecord &entry = s_DynamicMaterials[i];
            entry.texture->SetTextureRegenerator( NULL );
        }
        materials->Unlock( lock );
        // Queued draws may still hold these materials and textures while the
        // client DLL is unloading. The material system owns them until teardown.
        s_DynamicMaterials.Purge();
    }
};
static CHL2SBDynamicImageSystem s_DynamicImageSystem;

static int HL2SB_DynamicMaterial( lua_State *L )
{
    const char *path = luaL_checkstring( L, 1 );
    const char *digits = luaL_optstring( L, 2, "0000000" );
    if ( Q_strlen( digits ) < 7 ) digits = "0000000";
    char normalized[MAX_PATH];
    CUtlVector<unsigned char> pixels;
    int width = 0, height = 0;
    if ( !HL2SB_DynamicImagePath( path, normalized, sizeof(normalized) ) ||
         !HL2SB_ReadDynamicImage( normalized, pixels, width, height ) )
        return 0;

    static unsigned int serial = 0;
    char name[80];
    Q_snprintf( name, sizeof(name), "__hl2sb_dynamic_%u", ++serial );
    int flags = TEXTUREFLAGS_SINGLECOPY | TEXTUREFLAGS_PROCEDURAL;
    if ( digits[3] == '0' ) flags |= TEXTUREFLAGS_NOMIP | TEXTUREFLAGS_NOLOD;
    if ( digits[4] == '0' ) flags |= TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT;
    if ( digits[5] == '0' ) flags |= TEXTUREFLAGS_POINTSAMPLE | TEXTUREFLAGS_NOLOD;
    ITexture *texture = materials->CreateProceduralTexture( name, TEXTURE_GROUP_VGUI, width, height, IMAGE_FORMAT_RGBA8888, flags );
    if ( !texture || IsErrorTexture(texture) ) return 0;
    texture->IncrementReferenceCount();
    CHL2SBDynamicImage *image = new CHL2SBDynamicImage( normalized );
    texture->SetTextureRegenerator( image );
    texture->Download();

    KeyValues *params = new KeyValues( digits[0] == '1' ? "VertexLitGeneric" : "UnlitGeneric" );
    params->SetString( "$basetexture", name );
    params->SetInt( "$vertexcolor", 1 );
    params->SetInt( "$realwidth", width );
    params->SetInt( "$realheight", height );
    if ( digits[1] == '1' ) params->SetInt( "$nocull", 1 );
    if ( digits[2] == '1' ) params->SetInt( "$alphatest", 1 );
    else if ( digits[2] == '0' && digits[0] != '1' ) params->SetInt( "$vertexalpha", 1 );
    if ( digits[6] == '1' ) params->SetInt( "$ignorez", 1 );
    IMaterial *material = materials->CreateMaterial( name, params );
    if ( !material || material->IsErrorMaterial() ) {
        texture->SetTextureRegenerator( NULL );
        texture->DecrementReferenceCount();
        if ( material ) material->DecrementReferenceCount();
        return 0;
    }
    bool found = false;
    IMaterialVar *base = material->FindVar( "$basetexture", &found, false );
    if ( found && base ) base->SetTextureValue( texture );
    HL2SBDynamicMaterialRecord entry = { material, texture, image };
    s_DynamicMaterials.AddToTail( entry );
    lua_pushmaterial( L, material );
    return 1;
}

static int HL2SB_IMaterial_SetDynamicImage( lua_State *L )
{
    IMaterial *material = luaL_checkmaterial( L, 1 );
    const char *path = luaL_checkstring( L, 2 );
    ITexture *texture = HL2SB_MaterialBaseTexture( material );
    if ( !texture || IsErrorTexture(texture) ) return 0;
    for ( int i = 0; i < s_DynamicMaterials.Count(); ++i ) {
        if ( s_DynamicMaterials[i].texture == texture ) {
            if ( !s_DynamicMaterials[i].image->SetPath( path ) ) return 0;
            texture->Download();
            return 0;
        }
    }
    return 0;
}

// Strips GMod's "!<7 digits>" image-parameter prefix so GetColor's cache can
// find the file behind a parameterised image texture.
static void HL2SB_StripImageParamPrefix( const char *pIn, char *pOut, int nOutLen )
{
    if ( pIn && pIn[0] == '!' )
    {
        int i = 1;
        while ( pIn[i] >= '0' && pIn[i] <= '9' && i < 8 )
            ++i;
        if ( i > 1 )
        {
            Q_strncpy( pOut, pIn + i, nOutLen );
            return;
        }
    }
    Q_strncpy( pOut, pIn ? pIn : "", nOutLen );
}

static HL2SB_ImageColorCache_t *HL2SB_FindCachedImage( const char *pTextureName )
{
    for ( int i = 0; i < s_ImageColorCache.Count(); ++i )
    {
        if ( !Q_stricmp( s_ImageColorCache[i]->m_szTextureName, pTextureName ) )
            return s_ImageColorCache[i];
    }

    return NULL;
}

// Returns NULL when the texture is not backed by an image file.
static HL2SB_ImageColorCache_t *HL2SB_GetImageColorCache( const char *pTextureName )
{
    if ( !pTextureName || !pTextureName[0] )
        return NULL;

    // Parameterised image textures name their texture "!<digits><path>"; the
    // file on disk is named by the path alone.
    char szBareName[MAX_PATH];
    HL2SB_StripImageParamPrefix( pTextureName, szBareName, sizeof( szBareName ) );
    pTextureName = szBareName;

    AUTO_LOCK( s_ImageColorCacheMutex );

    HL2SB_ImageColorCache_t *pCached = HL2SB_FindCachedImage( pTextureName );
    if ( pCached )
        return pCached->m_nWidth > 0 ? pCached : NULL;

    // Record the miss so a non-image texture is only probed for once.
    pCached = new HL2SB_ImageColorCache_t;
    Q_strncpy( pCached->m_szTextureName, pTextureName, sizeof( pCached->m_szTextureName ) );
    pCached->m_nWidth = 0;
    pCached->m_nHeight = 0;
    s_ImageColorCache.AddToTail( pCached );

    for ( int i = 0; i < ARRAYSIZE( s_pImageTextureExtensions ); ++i )
    {
        char szPath[MAX_PATH];
        // HL2SB: a name that already carries this image extension probes the
        // literal file -- image materials name their procedural texture after
        // the file (extension included), so IMaterial:GetColor hands us
        // "x/y.png" here and must find materials/x/y.png.
        if ( HL2SB_NameEndsWith( pTextureName, s_pImageTextureExtensions[i] ) )
            Q_snprintf( szPath, sizeof( szPath ), "materials/%s", pTextureName );
        else
            Q_snprintf( szPath, sizeof( szPath ), "materials/%s%s", pTextureName, s_pImageTextureExtensions[i] );

        CUtlBuffer bufFile;
        // The image material loader also accepts paths from GAME root.
        const char *pPath = g_pFullFileSystem->FileExists( szPath, "GAME" )
            ? szPath : szPath + sizeof( "materials/" ) - 1;
        const unsigned int nFileSize = g_pFullFileSystem->Size( pPath, "GAME" );
        if ( nFileSize == 0 || nFileSize > INT_MAX ||
             !g_pFullFileSystem->ReadFile( pPath, "GAME", bufFile, nFileSize ) ||
             static_cast<unsigned int>( bufFile.TellPut() ) != nFileSize )
            continue;

        int nWidth = 0, nHeight = 0, nChannels = 0;
        const stbi_uc *pData = static_cast<const stbi_uc *>( bufFile.Base() );
        if ( !stbi_info_from_memory( pData, bufFile.TellPut(), &nWidth, &nHeight, &nChannels ) ||
             nWidth <= 0 || nHeight <= 0 || static_cast<int64>( nWidth ) * nHeight * 4 > INT_MAX )
            continue;
        unsigned char *pRGBA = stbi_load_from_memory( pData, bufFile.TellPut(), &nWidth, &nHeight, &nChannels, 4 );

        if ( !pRGBA || nWidth <= 0 || nHeight <= 0 )
        {
            if ( pRGBA )
                stbi_image_free( pRGBA );
            continue;
        }

        pCached->m_nWidth = nWidth;
        pCached->m_nHeight = nHeight;
        pCached->m_RGBA.SetSize( nWidth * nHeight * 4 );
        Q_memcpy( pCached->m_RGBA.Base(), pRGBA, (size_t)nWidth * nHeight * 4 );
        stbi_image_free( pRGBA );
        return pCached;
    }

    return NULL;
}

Color OPGM_GetTextureColor( ITexture *pTexture, int x, int y )
{
    if ( pTexture && !pTexture->IsError() && !pTexture->IsRenderTarget() )
    {
        const char *pName = pTexture->GetName();
        if ( pName && pName[0] == '!' && strspn( pName + 1, "0123456789" ) >= 7 &&
             !V_IsAbsolutePath( pName + 8 ) && HL2SB_ImagePathValid( pName + 8 ) )
        {
            const HL2SB_ImageColorCache_t *pImage = HL2SB_GetImageColorCache( pName );
            if ( !pImage )
                return Color( 255, 0, 255, 255 );
            if ( x >= 0 && y >= 0 && x < pImage->m_nWidth && y < pImage->m_nHeight )
            {
                const unsigned char *pPixel = &pImage->m_RGBA[( y * pImage->m_nWidth + x ) * 4];
                return Color( pPixel[0], pPixel[1], pPixel[2], pPixel[3] );
            }
        }
    }

    return Color( 0, 0, 0, 255 );
}

/*
** HL2SB GMod compat: real IMaterials for image files (Material( "x.png" )).
**
** GMod decodes .png/.jpg/... at runtime and hands out a working material; this
** engine's FindMaterial only loads .vmt, so image paths came back as the error
** material and everything drawn with them was invisible (the Nyan Gun's bomb
** draws itself purely with Material("nyan/cat.png") quads).
**
** No image decoding happens here: CTextureManager::LoadTexture already carries
** the GMod-style image fallback (materialsystem/texturemanager.cpp, logs
** "[HL2SB] image texture ..."), so a material whose $basetexture points at the
** file path picks the decoded texture up on first bind.  This function only
** builds that wrapper material and caches it per path.  A path with no image
** file is remembered too, so Material() falls through to FindMaterial (error
** material, same as GMod) without re-probing.
*/
// HL2SB (2026-10-03): the cache was a CUtlVector scanned with one Q_stricmp
// per entry, so every Material() hit was O(entries) and an addon painting
// ~40 image textures ~300x per frame walked thousands of string compares per
// frame.  A name-ordered map turns the hit path into O(log entries) - one
// binary-search compare against the name - with no behaviour change.
static bool HL2SB_ImageMaterialLess( const char * const &pszLhs, const char * const &pszRhs )
{
    return Q_stricmp( pszLhs, pszRhs ) < 0;
}

// Key strings are heap-owned by the map (strdup at insert) and live for the
// process lifetime, matching the old per-entry MAX_PATH copies.
static CUtlMap< const char *, IMaterial * > s_ImageMaterials( HL2SB_ImageMaterialLess );

// s_ImageMaterials is shared state; two Material("x.png") calls from
// different threads would race the insert against the Find above.
static CThreadFastMutex s_ImageMaterialsMutex;

// Returns NULL when pMaterialName is not a loadable image file.  pMaterialName
// must carry the extension ("nyan/cat.png"), which is GMod's documented form.
// pDigits is GMod's pngParameters digit string ("0000000" for the default);
// the material is created under GMod's "!"-prefixed combined name so two
// parameter sets never share a texture.
//
// 2026-10-09 GMod alignment: shader / flags / translucency now follow the
// digits exactly like CResources::CreateMaterialFromTextureFile
//   [0] '1' -> VertexLitGeneric, else UnlitGeneric
//   [1] '1' -> $nocull 1
//   [2] '1' -> $alphatest 1; '0' -> $vertexalpha 1 (Unlit only); >=2 -> neither
//   [6] '1' -> $ignorez 1
// and the unconditional $translucent/$nocull the old synthesis applied are
// gone (GMod has neither by default).  A path with no image file is no longer
// cached either -- GMod re-probes every call and hands out the error material.
IMaterial *HL2SB_FindImageMaterial( const char *pMaterialName, const char *pDigits )
{
    char szKey[MAX_PATH];
    Q_snprintf( szKey, sizeof( szKey ), "!%s%s", pDigits, pMaterialName );

    AUTO_LOCK( s_ImageMaterialsMutex );

    int iFound = s_ImageMaterials.Find( szKey );
    if ( iFound != s_ImageMaterials.InvalidIndex() )
    {
        // GMod reuses a cached FreeImage material only while it (and its
        // basetexture) is not the error material.
        IMaterial *pCached = s_ImageMaterials[iFound];
        ITexture *pTexture = pCached && !pCached->IsErrorMaterial()
            ? HL2SB_MaterialBaseTexture( pCached ) : NULL;
        if ( pTexture && !IsErrorTexture( pTexture ) )
            return pCached;
    }

    IMaterial *pMaterial = NULL;

    char szImageFile[MAX_PATH];
    Q_snprintf( szImageFile, sizeof( szImageFile ), "materials/%s", pMaterialName );

    if ( g_pFullFileSystem->FileExists( szImageFile, "GAME" ) ||
         g_pFullFileSystem->FileExists( pMaterialName, "GAME" ) )
    {
        // Resolve the raw image before publishing the wrapper material.  A
        // VGUI consumer may bind it immediately, and deferring this work lets
        // the normal material path try to load entities/jeep as a VMT.
        materials->FindTexture( szKey, TEXTURE_GROUP_VGUI );

        KeyValues *pKV = new KeyValues( ( pDigits[0] == '1' ) ? "VertexLitGeneric" : "UnlitGeneric" );
        pKV->SetString( "$basetexture", szKey );
        pKV->SetInt( "$vertexcolor", 1 );
        if ( pDigits[1] == '1' )
            pKV->SetInt( "$nocull", 1 );
        if ( pDigits[2] == '1' )
        {
            pKV->SetInt( "$alphatest", 1 );
        }
        else if ( pDigits[2] == '0' && pDigits[0] != '1' )
        {
            pKV->SetInt( "$vertexalpha", 1 );
        }
        if ( pDigits[6] == '1' )
            pKV->SetInt( "$ignorez", 1 );
        if ( iFound != s_ImageMaterials.InvalidIndex() && s_ImageMaterials[iFound] )
        {
            // Keep existing Lua and VGUI references on the same material.
            pMaterial = s_ImageMaterials[iFound];
            pMaterial->SetShaderAndParams( pKV );
            pKV->deleteThis();
        }
        else
        {
            // CreateMaterial takes ownership of pKV.
            pMaterial = materials->CreateMaterial( szKey, pKV );
        }

        if ( pMaterial && pMaterial->IsErrorMaterial() )
        {
            if ( iFound == s_ImageMaterials.InvalidIndex() )
                pMaterial->DecrementReferenceCount();
            pMaterial = NULL;
        }
    }

    // CreateMaterial already owns the process-lifetime reference for this entry.
    if ( pMaterial && iFound == s_ImageMaterials.InvalidIndex() )
        s_ImageMaterials.Insert( strdup( szKey ), pMaterial );

    return pMaterial;
}

static int HL2SB_AddonMaterial( lua_State *L )
{
    size_t length;
    const char *name = luaL_checklstring( L, 1, &length );
    char path[MAX_PATH];
    if ( length != strlen( name ) || !HL2SB_NameEndsWith( name, ".cache" ) ||
         !HL2SB_ImagePathValid( name ) || !HL2SB_DynamicImagePath( name, path, sizeof( path ) ) )
        return 0;

    IMaterial *material = HL2SB_FindImageMaterial( path, "0101010" );
    ITexture *texture = material ? HL2SB_MaterialBaseTexture( material ) : NULL;
    if ( !texture || IsErrorTexture( texture ) )
        return 0;

    lua_pushmaterial( L, material );
    return 1;
}

/*
** GMod's global Material( path [, pngParameters] ).  It has to be installed
** before lua/includes/extensions/gmod_surface.lua runs, because that file
** defines the words->digits Lua wrapper over C_Material.  Missing materials
** come back as the error material (mat:IsError() == true), which is what GMod
** hands out too.
**
** 2026-10-09 GMod alignment: the second argument is GMod's 7-digit
** pngParameters string (the Lua wrapper in gmod_surface.lua converts the
** words table exactly like GMod's util.lua).  The C binding is registered as
** both "C_Material" (GMod's name) and "Material" (fallback if the extension
** never loads); the image path returns ( IMaterial, creationSeconds ) like
** GMod's C_Material.
*/
static int HL2SB_Material( lua_State *L )
{
    const char *pMaterialName = luaL_checkstring( L, 1 );
    const char *pDigits = luaL_optstring( L, 2, "0000000" );
    if ( Q_strlen( pDigits ) < 7 )
        pDigits = "0000000";

    const float flStart = Plat_FloatTime();

    // HL2SB GMod compat: image paths.  GMod hands out a decoded runtime
    // material for "x.png"/"x.jpg"/..., which the Nyan Gun's bomb sprite and
    // plenty of other addons rely on.  Only names carrying an image extension
    // take this path; everything else keeps the VMT lookup below.  (The gate
    // also keeps VMT names out of the image-material cache.)
    bool bImageName = false;
    for ( int i = 0; i < ARRAYSIZE( s_pImageTextureExtensions ); ++i )
    {
        if ( HL2SB_NameEndsWith( pMaterialName, s_pImageTextureExtensions[i] ) )
        {
            bImageName = true;
            break;
        }
    }

    if ( bImageName && HL2SB_ImagePathValid( pMaterialName ) )
    {
        HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_MATERIAL_IMG );
        IMaterial *pImageMaterial = HL2SB_FindImageMaterial( pMaterialName, pDigits );
        if ( pImageMaterial )
        {
            lua_pushmaterial( L, pImageMaterial );
            lua_pushnumber( L, (lua_Number)( Plat_FloatTime() - flStart ) );
            return 2;
        }
        // Preserve the normal lookup's error result so ContentIcon can try
        // the legacy VGUI/entities material when the PNG does not exist.
    }

    HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_MATERIAL_VMT );
    IMaterial *pMaterial = materials->FindMaterial( pMaterialName, TEXTURE_GROUP_VGUI, false );

    if ( !pMaterial )
    {
        lua_pushnil( L );
        lua_pushnumber( L, (lua_Number)( Plat_FloatTime() - flStart ) );
        return 2;
    }

    /*
    ** NOTE: do NOT "self-heal" this material with Refresh().  Tried and reverted:
    ** the image material has no .vmt on disk, so Refresh() goes to the file
    ** system, fails, and turns the material into an error material with
    **
    **   CMaterial::PrecacheVars: error loading vmt file for gwenskin/gmoddefault
    **
    ** on every frame.  The duplicate/procedural-material problem has to be
    ** fixed in the materialsystem (see the queue in cmaterialsystem.cpp).
    */
    lua_pushmaterial( L, pMaterial );
    lua_pushnumber( L, (lua_Number)( Plat_FloatTime() - flStart ) );
    return 2;
}

static bool OPGM_CopyMaterialParameters( lua_State *L, int iTable, KeyValues *pOutput,
    int nDepth, bool bSkipLegacyShader )
{
    if ( nDepth >= 64 || !lua_checkstack( L, 3 ) )
        return false;

    const int iTop = lua_gettop( L );
    iTable = lua_absindex( L, iTable );
    lua_pushnil( L );
    while ( lua_next( L, iTable ) )
    {
        const int nType = lua_type( L, -1 );
        if ( nType == LUA_TSTRING || nType == LUA_TNUMBER ||
             nType == LUA_TBOOLEAN || nType == LUA_TTABLE )
        {
            lua_pushvalue( L, -2 );
            const char *pszKey = lua_tostring( L, -1 );
            if ( pszKey && pszKey[0] && !( bSkipLegacyShader && !Q_stricmp( pszKey, "shader" ) ) )
            {
                KeyValues *pValue = new KeyValues( pszKey );
                pOutput->AddSubKey( pValue );
                if ( nType == LUA_TTABLE )
                {
                    if ( !OPGM_CopyMaterialParameters( L, -2, pValue, nDepth + 1, false ) )
                    {
                        lua_settop( L, iTop );
                        return false;
                    }
                }
                else if ( nType == LUA_TBOOLEAN )
                    pValue->SetInt( NULL, lua_toboolean( L, -2 ) ? 1 : 0 );
                else
                    pValue->SetString( NULL, lua_tostring( L, -2 ) );
            }
            lua_pop( L, 1 );
        }
        lua_pop( L, 1 );
    }
    return true;
}

static int OPGM_CopyMaterialParametersProtected( lua_State *L )
{
    KeyValues *pOutput = static_cast<KeyValues *>( lua_touserdata( L, lua_upvalueindex( 1 ) ) );
    if ( !OPGM_CopyMaterialParameters( L, 1, pOutput, 0, lua_toboolean( L, 2 ) != 0 ) )
        return luaL_error( L, "CreateMaterial: parameters are too deeply nested" );
    return 0;
}

static int HL2SB_CreateMaterial( lua_State *L )
{
    // HL2SB GMod compat: GMod's signature is
    //     CreateMaterial( name, shaderName, paramsTable )
    // (wiki: Global.CreateMaterial).  This host originally shipped a 2-arg form
    //     CreateMaterial( name, paramsTable )        -- "shader" key in the table
    // and the Nuke Pack's detpack/missile cl_init called the GMod form, which
    // failed here with "bad argument #2 (table expected, got string)" and left
    // the whole entity unregistered.  Dispatch on the runtime types: a string in
    // slot 2 means the GMod form.
    size_t nNameLength;
    const char *pName = luaL_checklstring( L, 1, &nNameLength );
    bool bGModForm = ( lua_type( L, 2 ) == LUA_TSTRING );
    int iParams = bGModForm ? 3 : 2;
    if ( !lua_istable( L, iParams ) )
    {
        luaL_error( L, "CreateMaterial: params table expected (got %s)", lua_typename( L, lua_type( L, iParams ) ) );
    }

    char szLookup[MAX_PATH];
    if ( nNameLength >= sizeof(szLookup) - 1 || nNameLength != Q_strlen( pName ) || !pName[0] )
        return luaL_argerror( L, 1, "invalid material name" );
    Q_snprintf( szLookup, sizeof(szLookup), "!%s", pName );
    IMaterial *pExisting = materials->FindMaterial( szLookup, TEXTURE_GROUP_OTHER, false );
    if ( pExisting && !pExisting->IsErrorMaterial() )
    {
        lua_pushmaterial( L, pExisting );
        return 1;
    }

    const char *pszShader = "UnlitGeneric";
    if ( bGModForm )
    {
        pszShader = luaL_checkstring( L, 2 );
    }
    else
    {
        lua_getfield( L, 2, "shader" );
        if ( lua_type( L, -1 ) == LUA_TSTRING )
            pszShader = lua_tostring( L, -1 );
    }

    KeyValues *pKV = new KeyValues( pszShader );
    lua_pushlightuserdata( L, pKV );
    lua_pushcclosure( L, OPGM_CopyMaterialParametersProtected, 1 );
    lua_pushvalue( L, iParams );
    lua_pushboolean( L, !bGModForm );
    if ( lua_pcall( L, 2, 0, 0 ) != LUA_OK )
    {
        pKV->deleteThis();
        return lua_error( L );
    }

    IMaterial *pMaterial = materials->CreateMaterial( pName, pKV );
    // CreateMaterial takes ownership of pKV; do not deleteThis().

    if ( !pMaterial || pMaterial->IsErrorMaterial() )
    {
        if ( pMaterial ) pMaterial->DecrementReferenceCount();
        lua_pushnil( L );
        return 1;
    }

    lua_pushmaterial( L, pMaterial );
    return 1;
}

#else
Color OPGM_GetTextureColor( ITexture *, int, int )
{
    return Color( 0, 0, 0, 255 );
}
#endif

LUALIB_API int luaopen_ITexture( lua_State *L )
{
    LUA_PUSH_NEW_METATABLE( L, LUA_ITEXTUREMETANAME );

    lua_pushcfunction( L, HL2SB_ITexture_GC );
    lua_setfield( L, -2, "__gc" );

    LUA_REGISTRATION_COMMIT( Texture );

    lua_pushvalue( L, -1 );           /* push metatable */
    lua_setfield( L, -2, "__index" ); /* metatable.__index = metatable */
    lua_pushstring( L, LUA_ITEXTUREMETANAME );
    lua_setfield( L, -2, "__type" ); /* metatable.__type = "Texture" */

#ifdef CLIENT_DLL
    if ( L == LGameUI )
    {
        luaL_getmetatable( L, LUA_MATERIALLIBNAME );
        lua_pushcfunction( L, HL2SB_IMaterial_SetDynamicImage );
        lua_setfield( L, -2, "SetDynamicImage" );
        lua_pop( L, 1 );
    }

    /* HL2SB: GMod's Material( path ) constructor.  Registered under GMod's
    ** real C name "C_Material" (gmod_surface.lua's Lua Material wrapper calls
    ** it) AND as "Material" so a broken extension load can never leave the
    ** global missing -- the Lua wrapper overwrites "Material" when it loads. */
    lua_pushcfunction( L, HL2SB_Material );
    lua_setglobal( L, "C_Material" );
    lua_pushcfunction( L, HL2SB_Material );
    lua_setglobal( L, "Material" );
    lua_pushcfunction( L, HL2SB_AddonMaterial );
    lua_setglobal( L, "AddonMaterial" );

    if ( L == LGameUI ) {
        lua_pushcfunction( L, HL2SB_DynamicMaterial );
        lua_setglobal( L, "DynamicMaterial" );
    } else {
        lua_pushcfunction( L, HL2SB_CreateMaterial );
        lua_setglobal( L, "CreateMaterial" );
    }
#endif

    return 1;
}
