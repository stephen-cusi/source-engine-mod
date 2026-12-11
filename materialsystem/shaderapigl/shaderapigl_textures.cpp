//========= Copyright Valve Corporation, All rights reserved. ============//
#include "shaderapigl_textures.h"
#include "shaderapigl_runtime.h"
#include "../../renderbackend/glad/glad.h"
#include "pixelwriter.h"
#include "shaderapi/ishaderutil.h"
#include "tier0/dbg.h"
#include "vtf/vtf.h"
#include <limits.h>
#include <string.h>
#include <vector>

extern IShaderUtil *g_pShaderUtil;

namespace
{
struct Texture
{
	RenderHandle_t handle;
	int width, height, depth, levels, flags, finest;
	ImageFormat sourceFormat;
	ShaderTexFilterMode_t minFilter, magFilter;
	ShaderTexWrapMode_t wrap[3];
	float lodBias;
	Texture()
		: width(0), height(0), depth(1), levels(1), flags(0), finest(0), sourceFormat(IMAGE_FORMAT_RGBA8888),
		  minFilter(SHADER_TEXFILTERMODE_LINEAR), magFilter(SHADER_TEXFILTERMODE_LINEAR), lodBias(0)
	{
		handle = RenderHandle_Invalid();
		wrap[0] = wrap[1] = wrap[2] = SHADER_TEXWRAPMODE_REPEAT;
	}
};
std::vector<Texture *> s_textures;
std::vector<ShaderAPITextureHandle_t> s_defaultDepths;
ShaderAPITextureHandle_t s_bound[RD_MAX_TEXTURE_BINDINGS] = {};
ShaderAPITextureHandle_t s_standard[TEXTURE_MAX_STD_TEXTURES] = {};
ShaderAPITextureHandle_t s_modified = 0;
// Load-time texture accounting: the engine creates textures synchronously while
// precaching a map, so this is where a large map can spend its time.
static uint64 s_nTextureCreated = 0;
static uint64 s_nTextureBytes = 0;
static double s_flTextureDecode = 0, s_flTextureUpload = 0;
ShaderAPITextureHandle_t s_colors[RD_MAX_COLOR_TARGETS] = {SHADER_RENDERTARGET_BACKBUFFER, SHADER_RENDERTARGET_NONE,
														   SHADER_RENDERTARGET_NONE, SHADER_RENDERTARGET_NONE};
ShaderAPITextureHandle_t s_depth = SHADER_RENDERTARGET_DEPTHBUFFER;
struct TextureLock
{
	ShaderAPITextureHandle_t texture;
	int level, face, x, y, width, height, stride;
	ImageFormat format;
	bool write;
	std::vector<unsigned char> bytes;
	TextureLock()
		: texture(0), level(0), face(0), x(0), y(0), width(0), height(0), stride(0), format(IMAGE_FORMAT_RGBA8888),
		  write(false)
	{
	}
} s_lock;
Texture *Find(ShaderAPITextureHandle_t id)
{
	return id > 0 && (uintp)id <= s_textures.size() ? s_textures[(size_t)id - 1] : NULL;
}
GLuint Name(Texture *texture)
{
	return texture && GL46_GetDevice() ? RenderDeviceGL_GetNativeTexture(GL46_GetDevice(), texture->handle) : 0;
}
int MipSize(int size, int level) { return size >> level ? size >> level : 1; }
bool PixelBytes(int width, int height, int bytes, size_t &size)
{
	if (width <= 0 || height <= 0 || bytes <= 0 || (size_t)width > INT_MAX / (size_t)bytes / (size_t)height)
		return false;
	size = (size_t)width * height * bytes;
	return true;
}
// DSA does not alter the device's texture/sampler/FBO cache. Pixel transfer
// bindings are restored too, including PBOs owned by an outside caller.
struct PixelStore
{
	GLint alignment, rowLength, imageHeight, skipPixels, skipRows, skipImages, buffer;
	bool pack;
	PixelStore(bool read) : pack(read)
	{
		glGetIntegerv(pack ? GL_PACK_ALIGNMENT : GL_UNPACK_ALIGNMENT, &alignment);
		glGetIntegerv(pack ? GL_PACK_ROW_LENGTH : GL_UNPACK_ROW_LENGTH, &rowLength);
		glGetIntegerv(pack ? GL_PACK_IMAGE_HEIGHT : GL_UNPACK_IMAGE_HEIGHT, &imageHeight);
		glGetIntegerv(pack ? GL_PACK_SKIP_PIXELS : GL_UNPACK_SKIP_PIXELS, &skipPixels);
		glGetIntegerv(pack ? GL_PACK_SKIP_ROWS : GL_UNPACK_SKIP_ROWS, &skipRows);
		glGetIntegerv(pack ? GL_PACK_SKIP_IMAGES : GL_UNPACK_SKIP_IMAGES, &skipImages);
		glGetIntegerv(pack ? GL_PIXEL_PACK_BUFFER_BINDING : GL_PIXEL_UNPACK_BUFFER_BINDING, &buffer);
		glBindBuffer(pack ? GL_PIXEL_PACK_BUFFER : GL_PIXEL_UNPACK_BUFFER, 0);
		Set(1, 0, 0, 0, 0, 0);
	}
	void Set(GLint a, GLint r, GLint h, GLint p, GLint y, GLint z)
	{
		glPixelStorei(pack ? GL_PACK_ALIGNMENT : GL_UNPACK_ALIGNMENT, a);
		glPixelStorei(pack ? GL_PACK_ROW_LENGTH : GL_UNPACK_ROW_LENGTH, r);
		glPixelStorei(pack ? GL_PACK_IMAGE_HEIGHT : GL_UNPACK_IMAGE_HEIGHT, h);
		glPixelStorei(pack ? GL_PACK_SKIP_PIXELS : GL_UNPACK_SKIP_PIXELS, p);
		glPixelStorei(pack ? GL_PACK_SKIP_ROWS : GL_UNPACK_SKIP_ROWS, y);
		glPixelStorei(pack ? GL_PACK_SKIP_IMAGES : GL_UNPACK_SKIP_IMAGES, z);
	}
	~PixelStore()
	{
		Set(alignment, rowLength, imageHeight, skipPixels, skipRows, skipImages);
		glBindBuffer(pack ? GL_PIXEL_PACK_BUFFER : GL_PIXEL_UNPACK_BUFFER, buffer);
	}
};
GLuint MakeFBO(Texture *texture)
{
	GLuint name = Name(texture), fbo = 0;
	if (!name || texture->depth > 1 || (texture->flags & TEXTURE_CREATE_CUBEMAP))
		return 0;
	glCreateFramebuffers(1, &fbo);
	bool depth = (texture->flags & TEXTURE_CREATE_DEPTHBUFFER) != 0;
	glNamedFramebufferTexture(fbo, depth ? GL_DEPTH_STENCIL_ATTACHMENT : GL_COLOR_ATTACHMENT0, name, 0);
	glNamedFramebufferReadBuffer(fbo, depth ? GL_NONE : GL_COLOR_ATTACHMENT0);
	glNamedFramebufferDrawBuffer(fbo, depth ? GL_NONE : GL_COLOR_ATTACHMENT0);
	if (glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
	{
		glDeleteFramebuffers(1, &fbo);
		return 0;
	}
	return fbo;
}
struct SavedBlitState
{
	GLboolean scissor, srgb;
	SavedBlitState() : scissor(glIsEnabled(GL_SCISSOR_TEST)), srgb(glIsEnabled(GL_FRAMEBUFFER_SRGB))
	{
		glDisable(GL_SCISSOR_TEST);
		glDisable(GL_FRAMEBUFFER_SRGB);
	}
	~SavedBlitState()
	{
		if (scissor)
			glEnable(GL_SCISSOR_TEST);
		if (srgb)
			glEnable(GL_FRAMEBUFFER_SRGB);
	}
};
struct SavedFBO
{
	GLint read, draw;
	SavedFBO()
	{
		glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
		glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
	}
	~SavedFBO()
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);
	}
};
Rect_t RectOrFull(Rect_t *rect, int width, int height)
{
	Rect_t r;
	r.x = r.y = 0;
	r.width = width;
	r.height = height;
	return rect ? *rect : r;
}
// These formats already contain linear numeric data. Never quantize them via
// RGBA8888: half-float lightmaps may exceed 1, and integer HDR lightmaps encode
// L/16 in UNORM16 (the shader supplies the matching factor of 16).
bool WidePixelFormat(ImageFormat format, GLenum &components, GLenum &type, int &bytes)
{
	components = GL_RGBA;
	switch (format)
	{
	case IMAGE_FORMAT_RGBA16161616F:
		type = GL_HALF_FLOAT;
		bytes = 8;
		return true;
	case IMAGE_FORMAT_RGBA16161616:
		type = GL_UNSIGNED_SHORT;
		bytes = 8;
		return true;
	case IMAGE_FORMAT_RGBA32323232F:
		type = GL_FLOAT;
		bytes = 16;
		return true;
	case IMAGE_FORMAT_RGB323232F:
		components = GL_RGB;
		type = GL_FLOAT;
		bytes = 12;
		return true;
	case IMAGE_FORMAT_R32F:
		components = GL_RED;
		type = GL_FLOAT;
		bytes = 4;
		return true;
	default:
		return false;
	}
}
// Shadow-depth formats are depth resources regardless of the RT depth flag:
// the engine creates _rt_ShadowDepthTexture_* with MATERIAL_RT_DEPTH_NONE, so
// the format alone must carry the "this stores depth" semantics (as on DX9).
bool ShadowDepthPixelFormat(ImageFormat format)
{
	switch (format)
	{
	case IMAGE_FORMAT_NV_DST16:
	case IMAGE_FORMAT_NV_DST24:
	case IMAGE_FORMAT_ATI_DST16:
	case IMAGE_FORMAT_ATI_DST24:
		return true;
	default:
		return false;
	}
}
RenderFormat_t StorageFormat(ImageFormat format, int flags)
{
	if (flags & TEXTURE_CREATE_DEPTHBUFFER)
		return RENDER_FORMAT_D24S8;
	if (ShadowDepthPixelFormat(format))
	{
		// A shadow-depth format without an explicit depth-buffer flag is an
		// engine shadow RT: pure depth, so it can be sampled with a plain
		// float sampler for the manual depth compare.
		return RENDER_FORMAT_D32F;
	}
	GLenum components, type;
	int bytes;
	if (WidePixelFormat(format, components, type, bytes))
		return format == IMAGE_FORMAT_R32F		   ? RENDER_FORMAT_R32_FLOAT
			   : format == IMAGE_FORMAT_RGB323232F ? RENDER_FORMAT_RGB32_FLOAT
												   : RENDER_FORMAT_RGBA32_FLOAT;
	return (flags & TEXTURE_CREATE_SRGB) ? RENDER_FORMAT_RGBA8_SRGB : RENDER_FORMAT_RGBA8_UNORM;
}
uint8 Wrap(ShaderTexWrapMode_t value)
{
	return value == SHADER_TEXWRAPMODE_CLAMP	? RENDER_TEXWRAP_CLAMP
		   : value == SHADER_TEXWRAPMODE_BORDER ? RENDER_TEXWRAP_CLAMP_BORDER
												: RENDER_TEXWRAP_REPEAT;
}
} // namespace
void GL46_GetTextureLoadStats(uint64 &created, uint64 &bytes, double &decodeMs, double &uploadMs)
{
	created = s_nTextureCreated;
	bytes = s_nTextureBytes;
	decodeMs = s_flTextureDecode * 1000.0;
	uploadMs = s_flTextureUpload * 1000.0;
}

ShaderAPITextureHandle_t GL46_CreateTexture(int width, int height, int depth, ImageFormat format, int levels, int flags,
											const char *name)
{
	IRenderDevice *device = GL46_GetDevice();
	if (!device || width <= 0 || height <= 0 || depth <= 0)
		return INVALID_SHADERAPI_TEXTURE_HANDLE;
	Texture *texture = new Texture;
	texture->width = width;
	texture->height = height;
	texture->depth = depth;
	texture->flags = flags;
	texture->sourceFormat = format;
	int extent = width > height ? width : height;
	if (depth > extent)
		extent = depth;
	int maxLevels = 1;
	for (; extent > 1; extent >>= 1)
		++maxLevels;
	texture->levels = levels <= 0 ? maxLevels : (levels < maxLevels ? levels : maxLevels);
	if (texture->levels > 1)
		texture->minFilter = SHADER_TEXFILTERMODE_LINEAR_MIPMAP_LINEAR;
	RenderTextureDesc_t desc;
	memset(&desc, 0, sizeof(desc));
	desc.m_pDebugName = name;
	desc.m_Format = StorageFormat(format, flags);
	desc.m_nWidth = width;
	desc.m_nHeight = height;
	desc.m_nDepth = depth;
	desc.m_nMipLevels = texture->levels;
	desc.m_nArraySize = 1;
	desc.m_nSampleCount = 1;
	desc.m_Usage =
		(flags & (TEXTURE_CREATE_RENDERTARGET | TEXTURE_CREATE_DEPTHBUFFER))
			? RENDER_TEXTURE_USAGE_RENDERTARGET
			: ((flags & TEXTURE_CREATE_DYNAMIC) ? RENDER_TEXTURE_USAGE_DYNAMIC : RENDER_TEXTURE_USAGE_STATIC);
	desc.m_bCubeMap = (flags & TEXTURE_CREATE_CUBEMAP) != 0;
	desc.m_bSRGB = desc.m_Format == RENDER_FORMAT_RGBA8_SRGB;
	if (!(flags & TEXTURE_CREATE_DEPTHBUFFER) && ShadowDepthPixelFormat(format))
	{
		// Promote to a real depth resource so the flashlight shadow RTs can be
		// rendered into and sampled afterwards (flag consumers such as the
		// render-target V-flip exclusion key off TEXTURE_CREATE_DEPTHBUFFER).
		flags |= TEXTURE_CREATE_DEPTHBUFFER;
		texture->flags = flags;
		// Manual depth compares want point samples clamped to the map edges.
		texture->minFilter = SHADER_TEXFILTERMODE_NEAREST;
		texture->wrap[0] = texture->wrap[1] = texture->wrap[2] = SHADER_TEXWRAPMODE_CLAMP;
	}
	desc.m_bDepthStencil = (flags & TEXTURE_CREATE_DEPTHBUFFER) != 0;
	desc.m_bRenderTarget = (flags & TEXTURE_CREATE_RENDERTARGET) != 0;
	// Generate only after level zero has actually been uploaded.
	texture->handle = device->CreateTexture(desc);
	if (!RenderHandle_IsValid(texture->handle))
	{
		delete texture;
		return INVALID_SHADERAPI_TEXTURE_HANDLE;
	}
	++s_nTextureCreated;
	s_textures.push_back(texture);
	return (ShaderAPITextureHandle_t)s_textures.size();
}
void GL46_DeleteTexture(ShaderAPITextureHandle_t id)
{
	GL46_FlushDraws();
	Texture *texture = Find(id);
	if (!texture)
		return;
	if (GL46_GetDevice())
		GL46_GetDevice()->Destroy(texture->handle);
	for (int i = 0; i < RD_MAX_TEXTURE_BINDINGS; ++i)
		if (s_bound[i] == id)
			s_bound[i] = 0;
	for (int i = 0; i < TEXTURE_MAX_STD_TEXTURES; ++i)
		if (s_standard[i] == id)
			s_standard[i] = 0;
	for (int i = 0; i < RD_MAX_COLOR_TARGETS; ++i)
		if (s_colors[i] == id)
			s_colors[i] = SHADER_RENDERTARGET_NONE;
	if (s_depth == id)
		s_depth = SHADER_RENDERTARGET_NONE;
	if (s_modified == id)
		s_modified = 0;
	if (s_lock.texture == id)
	{
		s_lock.texture = 0;
		s_lock.bytes.clear();
	}
	delete texture;
	s_textures[(size_t)id - 1] = NULL;
}
bool GL46_IsTexture(ShaderAPITextureHandle_t id) { return Find(id) != NULL; }
// A colour target rendered by GL holds row 0 at the bottom, while every engine
// texture (and D3D9) treats row 0 as the top.  Copies between the two
// orientations have to flip, and sampling a target flips V.
static bool IsRenderTargetTexture(Texture *texture)
{
	return texture && (texture->flags & TEXTURE_CREATE_RENDERTARGET) && texture->depth == 1 &&
		   !(texture->flags & TEXTURE_CREATE_CUBEMAP) && !(texture->flags & TEXTURE_CREATE_DEPTHBUFFER);
}
bool GL46_TextureIsRenderTarget(ShaderAPITextureHandle_t id) { return IsRenderTargetTexture(Find(id)); }
bool GL46_TextureIsSRGB(ShaderAPITextureHandle_t id)
{
	Texture *texture = Find(id);
	return texture && StorageFormat(texture->sourceFormat, texture->flags) == RENDER_FORMAT_RGBA8_SRGB;
}
bool GL46_BoundTextureIsSRGB(int slot)
{
	return slot >= 0 && slot < RD_MAX_TEXTURE_BINDINGS && GL46_TextureIsSRGB(s_bound[slot]);
}
float GL46_LightmapScale(ShaderAPITextureHandle_t id)
{
	Texture *texture = Find(id);
	if (!texture)
		return 1.0f;
	if (texture->sourceFormat == IMAGE_FORMAT_RGBA16161616)
		return 16.0f;
	GLenum components, type;
	int bytes;
	if (WidePixelFormat(texture->sourceFormat, components, type, bytes))
		return 1.0f;
	return GammaToLinearFullRange(2.0f);
}
float GL46_LightmapScaleForSlot(int slot)
{
	return slot >= 0 && slot < RD_MAX_TEXTURE_BINDINGS ? GL46_LightmapScale(s_bound[slot]) : 1.0f;
}
void GL46_ShutdownTextures()
{
	for (size_t i = 0; i < s_textures.size(); ++i)
		GL46_DeleteTexture((ShaderAPITextureHandle_t)i + 1);
	// Keep tombstones: a stale ShaderAPI handle must never alias a new texture.
	memset(s_bound, 0, sizeof(s_bound));
	memset(s_standard, 0, sizeof(s_standard));
	s_modified = 0;
	s_colors[0] = SHADER_RENDERTARGET_BACKBUFFER;
	for (int i = 1; i < RD_MAX_COLOR_TARGETS; ++i)
		s_colors[i] = SHADER_RENDERTARGET_NONE;
	s_depth = SHADER_RENDERTARGET_DEPTHBUFFER;
}
void GL46_BindTexture(int slot, ShaderAPITextureHandle_t texture)
{
	if (slot >= 0 && slot < RD_MAX_TEXTURE_BINDINGS)
		s_bound[slot] = texture;
}
void GL46_ModifyTexture(ShaderAPITextureHandle_t texture) { s_modified = GL46_IsTexture(texture) ? texture : 0; }
RenderBinding_t GL46_TextureBinding(ShaderAPITextureHandle_t id, int slot)
{
	RenderBinding_t binding;
	memset(&binding, 0, sizeof(binding));
	binding.m_Handle = RenderHandle_Invalid();
	binding.m_nSlot = (uint8)slot;
	binding.m_Type = RENDER_BIND_TEXTURE;
	binding.m_StageMask = (1 << RENDER_SHADER_STAGE_PIXEL) | (1 << RENDER_SHADER_STAGE_VERTEX);
	Texture *texture = Find(id);
	if (!texture)
		return binding;
	binding.m_Handle = texture->handle;
	switch (texture->minFilter)
	{
	case SHADER_TEXFILTERMODE_NEAREST:
		binding.m_nFilter = RENDER_TEXFILTER_NEAREST;
		break;
	case SHADER_TEXFILTERMODE_NEAREST_MIPMAP_NEAREST:
	case SHADER_TEXFILTERMODE_NEAREST_MIPMAP_LINEAR:
		binding.m_nFilter = RENDER_TEXFILTER_NEAREST_MIPMAP;
		break;
	case SHADER_TEXFILTERMODE_LINEAR_MIPMAP_NEAREST:
	case SHADER_TEXFILTERMODE_LINEAR_MIPMAP_LINEAR:
		binding.m_nFilter = RENDER_TEXFILTER_LINEAR_MIPMAP;
		break;
	case SHADER_TEXFILTERMODE_ANISOTROPIC:
		binding.m_nFilter = RENDER_TEXFILTER_ANISO_MIPMAP;
		binding.m_nAniso = 16;
		break;
	default:
		binding.m_nFilter = RENDER_TEXFILTER_LINEAR;
		break;
	}
	binding.m_nWrapU = Wrap(texture->wrap[0]);
	binding.m_nWrapV = Wrap(texture->wrap[1]);
	binding.m_nWrapW = Wrap(texture->wrap[2]);
	binding.m_flLodBias = texture->lodBias;
	return binding;
}
RenderBinding_t GL46_GetTextureBinding(int slot)
{
	return GL46_TextureBinding(slot >= 0 && slot < RD_MAX_TEXTURE_BINDINGS ? s_bound[slot] : 0, slot);
}
ShaderAPITextureHandle_t GL46_GetBoundTexture(int slot)
{
	return slot >= 0 && slot < RD_MAX_TEXTURE_BINDINGS ? s_bound[slot] : 0;
}
void GL46_TexImage(int level, int face, int x, int y, int z, int width, int height, ImageFormat format, int stride,
				   const void *data)
{
	Texture *texture = Find(s_modified);
	GLuint name = Name(texture);
	if (!name || !data || level < 0 || level >= texture->levels || x < 0 || y < 0 || z < 0 || face < 0 ||
		face >= ((texture->flags & TEXTURE_CREATE_CUBEMAP) ? 6 : 1) || width <= 0 || height <= 0 ||
		width > MipSize(texture->width, level) - x || height > MipSize(texture->height, level) - y ||
		z >= MipSize(texture->depth, level))
		return;
	if (texture->flags & TEXTURE_CREATE_DEPTHBUFFER)
	{
		Warning("[shaderapigl] CPU upload to depth texture is unsupported\n");
		return;
	}
	GLenum uploadFormat = GL_RGBA, uploadType = GL_UNSIGNED_BYTE;
	int pixelBytes = 4;
	bool wide = WidePixelFormat(format, uploadFormat, uploadType, pixelBytes);
	size_t size;
	if (!PixelBytes(width, height, pixelBytes, size))
		return;
	std::vector<unsigned char> pixels(size);
	const double flDecodeStart = Plat_FloatTime();
	if (wide)
	{
		int rowBytes = width * pixelBytes;
		if (stride <= 0)
			stride = rowBytes;
		if (stride < rowBytes)
			return;
		for (int row = 0; row < height; ++row)
			memcpy(&pixels[(size_t)row * rowBytes], (const unsigned char *)data + (size_t)row * stride, rowBytes);
	}
	else if (!ImageLoader::ConvertImageFormat((const unsigned char *)data, format, &pixels[0], IMAGE_FORMAT_RGBA8888,
											  width, height, stride, width * 4))
	{
		Warning("[shaderapigl] texture format conversion failed (%d)\n", (int)format);
		return;
	}
	s_flTextureDecode += Plat_FloatTime() - flDecodeStart;
	s_nTextureBytes += (uint64)size;
	const double flUploadStart = Plat_FloatTime();
	GL46_FlushDraws();
	PixelStore unpack(false);
	if ((texture->flags & TEXTURE_CREATE_CUBEMAP) || texture->depth > 1)
		glTextureSubImage3D(name, level, x, y, (texture->flags & TEXTURE_CREATE_CUBEMAP) ? face : z, width, height, 1,
							uploadFormat, uploadType, &pixels[0]);
	else
		glTextureSubImage2D(name, level, x, y, width, height, uploadFormat, uploadType, &pixels[0]);
	if (level == 0 && (texture->flags & TEXTURE_CREATE_AUTOMIPMAP) && texture->levels > 1)
		glGenerateTextureMipmap(name);
	s_flTextureUpload += Plat_FloatTime() - flUploadStart;
}
void GL46_TexImageFromVTF(IVTFTexture *vtf, int frame)
{
	Texture *texture = Find(s_modified);
	if (!texture || !vtf || frame < 0 || frame >= vtf->FrameCount())
		return;
	for (int level = 0; level < texture->levels && level < vtf->MipCount(); ++level)
	{
		int width, height, depth;
		vtf->ComputeMipLevelDimensions(level, &width, &height, &depth);
		int faces = (texture->flags & TEXTURE_CREATE_CUBEMAP) ? 6 : 1;
		if (faces > vtf->FaceCount())
			faces = vtf->FaceCount();
		for (int face = 0; face < faces; ++face)
			for (int z = 0; z < depth; ++z)
				GL46_TexImage(level, face, 0, 0, z, width, height, vtf->Format(), 0,
							  vtf->ImageData(frame, face, level, 0, 0, z));
	}
}
void GL46_LockRect(void **bits, int *pitch, ShaderAPITextureHandle_t id, int level, int x, int y, int width, int height,
				   bool write, bool read)
{
	if (bits)
		*bits = NULL;
	if (pitch)
		*pitch = 0;
	Texture *texture = Find(id);
	if (!texture || s_lock.texture || !bits || !pitch || level < 0 || level >= texture->levels || x < 0 || y < 0 ||
		width > MipSize(texture->width, level) - x || height > MipSize(texture->height, level) - y ||
		(texture->flags & TEXTURE_CREATE_DEPTHBUFFER))
		return;
	int bytes = ImageLoader::ImageFormatInfo(texture->sourceFormat).m_NumBytes;
	size_t size;
	if (!PixelBytes(width, height, bytes, size))
		return;
	s_lock.texture = id;
	s_lock.level = level;
	s_lock.face = 0;
	s_lock.x = x;
	s_lock.y = y;
	s_lock.width = width;
	s_lock.height = height;
	s_lock.format = texture->sourceFormat;
	s_lock.stride = width * bytes;
	s_lock.write = write;
	s_lock.bytes.assign(size, 0);
	if (read)
	{
		GL46_FlushDraws();
		GLenum components, type;
		int wideBytes;
		if (WidePixelFormat(s_lock.format, components, type, wideBytes))
		{
			PixelStore pack(true);
			glGetTextureSubImage(Name(texture), level, x, y, 0, width, height, 1, components, type, (GLsizei)size,
								 &s_lock.bytes[0]);
		}
		else
		{
			size_t rgbaSize;
			if (PixelBytes(width, height, 4, rgbaSize))
			{
				std::vector<unsigned char> rgba(rgbaSize);
				PixelStore pack(true);
				glGetTextureSubImage(Name(texture), level, x, y, 0, width, height, 1, GL_RGBA, GL_UNSIGNED_BYTE,
									 (GLsizei)rgbaSize, &rgba[0]);
				ImageLoader::ConvertImageFormat(&rgba[0], IMAGE_FORMAT_RGBA8888, &s_lock.bytes[0], s_lock.format, width,
												height, width * 4, s_lock.stride);
			}
		}
	}
	*bits = &s_lock.bytes[0];
	*pitch = s_lock.stride;
}
bool GL46_TexLock(int level, int face, int x, int y, int width, int height, CPixelWriter &writer)
{
	Texture *texture = Find(s_modified);
	if (!texture || face < 0 || face >= ((texture->flags & TEXTURE_CREATE_CUBEMAP) ? 6 : 1))
		return false;
	void *bits = NULL;
	int pitch = 0;
	GL46_LockRect(&bits, &pitch, s_modified, level, x, y, width, height, true, false);
	if (!bits)
		return false;
	s_lock.face = face;
	writer.SetPixelMemory(s_lock.format, bits, pitch);
	return true;
}
void GL46_TexUnlock()
{
	if (!s_lock.texture)
		return;
	ShaderAPITextureHandle_t previous = s_modified;
	s_modified = s_lock.texture;
	if (s_lock.write)
		GL46_TexImage(s_lock.level, s_lock.face, s_lock.x, s_lock.y, 0, s_lock.width, s_lock.height, s_lock.format,
					  s_lock.stride, &s_lock.bytes[0]);
	s_modified = previous;
	s_lock.texture = 0;
	s_lock.bytes.clear();
}
void GL46_SetFilter(ShaderTexFilterMode_t filter, bool minification)
{
	GL46_FlushDraws();
	Texture *texture = Find(s_modified);
	if (!texture)
		return;
	if (minification)
		texture->minFilter = filter;
	else
		texture->magFilter = filter;
	// RenderBinding_t has one combined filter; preserve the exact min/mag request
	// on the texture as well, for consumers without a sampler object.
	static const GLint filters[] = {GL_NEAREST,
									GL_LINEAR,
									GL_NEAREST_MIPMAP_NEAREST,
									GL_LINEAR_MIPMAP_NEAREST,
									GL_NEAREST_MIPMAP_LINEAR,
									GL_LINEAR_MIPMAP_LINEAR,
									GL_LINEAR_MIPMAP_LINEAR};
	if ((int)filter >= 0 && (int)filter < 7)
		glTextureParameteri(Name(texture), minification ? GL_TEXTURE_MIN_FILTER : GL_TEXTURE_MAG_FILTER,
							minification ? filters[(int)filter]
										 : (filter == SHADER_TEXFILTERMODE_NEAREST ? GL_NEAREST : GL_LINEAR));
}
void GL46_SetWrap(ShaderTexCoordComponent_t coord, ShaderTexWrapMode_t wrap)
{
	GL46_FlushDraws();
	Texture *texture = Find(s_modified);
	if (!texture || (int)coord < 0 || (int)coord > 2)
		return;
	texture->wrap[(int)coord] = wrap;
	static const GLenum coordinates[] = {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R};
	glTextureParameteri(Name(texture), coordinates[(int)coord],
						wrap == SHADER_TEXWRAPMODE_CLAMP	? GL_CLAMP_TO_EDGE
						: wrap == SHADER_TEXWRAPMODE_BORDER ? GL_CLAMP_TO_BORDER
															: GL_REPEAT);
}
void GL46_SetLod(int finest, float bias, bool setBias)
{
	GL46_FlushDraws();
	Texture *texture = Find(s_modified);
	if (!texture)
		return;
	if (setBias)
		texture->lodBias = bias;
	else
	{
		texture->finest = finest < 0 ? 0 : finest >= texture->levels ? texture->levels - 1 : finest;
		glTextureParameteri(Name(texture), GL_TEXTURE_BASE_LEVEL, texture->finest);
	}
}
void GL46_SetStandardTexture(StandardTextureId_t id, ShaderAPITextureHandle_t texture)
{
	if ((int)id >= 0 && id < TEXTURE_MAX_STD_TEXTURES)
		s_standard[(int)id] = texture;
}
ShaderAPITextureHandle_t GL46_GetStandardTexture(StandardTextureId_t id)
{
	return (int)id >= 0 && id < TEXTURE_MAX_STD_TEXTURES ? s_standard[(int)id] : 0;
}
void GL46_GetTextureSize(ShaderAPITextureHandle_t id, int *width, int *height)
{
	Texture *texture = Find(id);
	if (width)
		*width = texture ? texture->width : 0;
	if (height)
		*height = texture ? texture->height : 0;
}
void GL46_SetRenderTarget(int index, ShaderAPITextureHandle_t color, ShaderAPITextureHandle_t depth)
{
	if (index < 0 || index >= RD_MAX_COLOR_TARGETS)
		return;
	Texture *colorTexture = Find(color), *depthTexture = Find(depth);
	if (color > 0 && (!colorTexture || !(colorTexture->flags & TEXTURE_CREATE_RENDERTARGET)))
		return;
	if (depth > 0 && (!depthTexture || !(depthTexture->flags & TEXTURE_CREATE_DEPTHBUFFER)))
		return;
	s_colors[index] = color;
	if (index == 0)
		s_depth = depth;
}
void GL46_GetRenderTargetSize(int &width, int &height)
{
	Texture *texture = Find(s_colors[0]);
	if (!texture)
		texture = Find(s_depth);
	if (texture)
	{
		width = texture->width;
		height = texture->height;
	}
	else
		GL46_GetBackBufferSize(width, height);
}
void GL46_FillRenderTargets(RenderPassDesc_t &pass)
{
	pass.m_nColorTargetCount = 0;
	for (int i = 0; i < RD_MAX_COLOR_TARGETS; ++i)
	{
		Texture *texture = Find(s_colors[i]);
		pass.m_ColorTargets[i] = texture ? texture->handle : RenderHandle_Invalid();
		if (texture)
			pass.m_nColorTargetCount = (uint8)(i + 1);
	}
	Texture *depth = Find(s_depth);
	// An offscreen target cannot share the window's implicit depth surface.
	// Keep one managed D24S8 resource per size for the engine's default-depth request.
	Texture *color = Find(s_colors[0]);
	if (!depth && color && s_depth == SHADER_RENDERTARGET_DEPTHBUFFER)
	{
		for (size_t i = 0; i < s_defaultDepths.size(); ++i)
		{
			Texture *candidate = Find(s_defaultDepths[i]);
			if (candidate && candidate->width == color->width && candidate->height == color->height)
			{
				depth = candidate;
				break;
			}
		}
		if (!depth)
		{
			ShaderAPITextureHandle_t id =
				GL46_CreateTexture(color->width, color->height, 1, IMAGE_FORMAT_NV_DST24, 1,
								   TEXTURE_CREATE_DEPTHBUFFER | TEXTURE_CREATE_RENDERTARGET, "GL46 shared RT depth");
			if (id)
			{
				s_defaultDepths.push_back(id);
				depth = Find(id);
			}
		}
	}
	pass.m_DepthTarget = depth ? depth->handle : RenderHandle_Invalid();
	if (s_colors[0] == SHADER_RENDERTARGET_NONE && depth)
		pass.m_nPassFlags |= RENDER_PASS_FLAG_DEPTH_ONLY;
	GL46_GetRenderTargetSize(pass.m_nWidth, pass.m_nHeight);
}
void GL46_ReadPixels(Rect_t *source, Rect_t *dest, unsigned char *data, ImageFormat format, int stride)
{
	GL46_FlushDraws();
	if (!data || !GL46_GetDevice())
		return;
	int width, height;
	GL46_GetRenderTargetSize(width, height);
	Rect_t src = RectOrFull(source, width, height), dst = RectOrFull(dest, src.width, src.height);
	GLenum components = GL_RGBA, type = GL_UNSIGNED_BYTE;
	int pixelBytes = 4;
	bool wide = WidePixelFormat(format, components, type, pixelBytes);
	size_t size;
	if (!PixelBytes(src.width, src.height, pixelBytes, size) || dst.width <= 0 || dst.height <= 0 || dst.x < 0 ||
		dst.y < 0 || src.x < 0 || src.y < 0 || src.width > width - src.x || src.height > height - src.y)
		return;
	SavedFBO saved;
	GLuint fbo = 0;
	Texture *texture = Find(s_colors[0]);
	if (texture)
	{
		fbo = MakeFBO(texture);
		if (!fbo)
			return;
	}
	glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
	std::vector<unsigned char> pixels(size);
	{
		PixelStore pack(true);
		glReadPixels(src.x, height - src.y - src.height, src.width, src.height, components, type, &pixels[0]);
	}
	if (fbo)
		glDeleteFramebuffers(1, &fbo);
	size_t outputSize;
	if (!PixelBytes(dst.width, dst.height, pixelBytes, outputSize))
		return;
	std::vector<unsigned char> scaled(outputSize);
	for (int y = 0; y < dst.height; ++y)
		for (int x = 0; x < dst.width; ++x)
			memcpy(&scaled[((size_t)y * dst.width + x) * pixelBytes],
				   &pixels[((size_t)(src.height - 1 - (int)((int64)y * src.height / dst.height)) * src.width +
							(int)((int64)x * src.width / dst.width)) *
						   pixelBytes],
				   pixelBytes);
	int bpp = wide ? pixelBytes : ImageLoader::ImageFormatInfo(format).m_NumBytes;
	if (bpp <= 0 || dst.x > INT_MAX / bpp - dst.width)
		return;
	if (stride <= 0)
		stride = (dst.x + dst.width) * bpp;
	if (stride < (dst.x + dst.width) * bpp)
		return;
	unsigned char *output = data + (size_t)dst.y * stride + (size_t)dst.x * bpp;
	if (wide)
	{
		for (int y = 0; y < dst.height; ++y)
			memcpy(output + (size_t)y * stride, &scaled[(size_t)y * dst.width * bpp], (size_t)dst.width * bpp);
	}
	else
		ImageLoader::ConvertImageFormat(&scaled[0], IMAGE_FORMAT_RGBA8888, output, format, dst.width, dst.height,
										dst.width * 4, stride);
}
void GL46_CopyTexture(ShaderAPITextureHandle_t srcID, ShaderAPITextureHandle_t dstID, Rect_t *source, Rect_t *dest)
{
	GL46_FlushDraws();
	Texture *src = Find(srcID), *dst = Find(dstID);
	if (!src || !dst || srcID == dstID)
		return;
	Rect_t s = RectOrFull(source, src->width, src->height), d = RectOrFull(dest, dst->width, dst->height);
	if (s.width <= 0 || s.height <= 0 || d.width <= 0 || d.height <= 0)
		return;
	GLuint read = MakeFBO(src), draw = MakeFBO(dst);
	if (!read || !draw)
	{
		if (read)
			glDeleteFramebuffers(1, &read);
		if (draw)
			glDeleteFramebuffers(1, &draw);
		return;
	}
	SavedBlitState blitState;
	bool depth = (src->flags & TEXTURE_CREATE_DEPTHBUFFER) != 0;
	if (depth == ((dst->flags & TEXTURE_CREATE_DEPTHBUFFER) != 0))
	{
		// Only one side being a colour target means the two sides disagree about
		// where row 0 is; swap the destination Y range to flip.
		const bool flip = IsRenderTargetTexture(src) != IsRenderTargetTexture(dst);
		int sy0 = src->height - s.y - s.height, sy1 = src->height - s.y;
		int dy0 = dst->height - d.y - d.height, dy1 = dst->height - d.y;
		if (flip)
		{
			const int temp = dy0;
			dy0 = dy1;
			dy1 = temp;
		}
		glBlitNamedFramebuffer(read, draw, s.x, sy0, s.x + s.width, sy1, d.x, dy0, d.x + d.width, dy1,
							   depth ? (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT) : GL_COLOR_BUFFER_BIT,
							   GL_NEAREST);
	}
	glDeleteFramebuffers(1, &read);
	glDeleteFramebuffers(1, &draw);
}
void GL46_ClearStencilRectangle(int left, int top, int right, int bottom, int value)
{
	GL46_FlushDraws();
	if (!GL46_GetDevice())
		return;
	int width, height;
	GL46_GetRenderTargetSize(width, height);
	left = left < 0 ? 0 : left;
	top = top < 0 ? 0 : top;
	right = right > width ? width : right;
	bottom = bottom > height ? height : bottom;
	if (right <= left || bottom <= top)
		return;
	// Resolve the same managed depth attachment used by draws, including the
	// per-size default depth texture for an offscreen color target.
	RenderPassDesc_t pass = {};
	GL46_FillRenderTargets(pass);
	GLuint fbo = 0;
	if (RenderHandle_IsValid(pass.m_DepthTarget))
	{
		GLuint texture = RenderDeviceGL_GetNativeTexture(GL46_GetDevice(), pass.m_DepthTarget);
		if (!texture)
			return;
		glCreateFramebuffers(1, &fbo);
		glNamedFramebufferTexture(fbo, GL_DEPTH_STENCIL_ATTACHMENT, texture, 0);
		glNamedFramebufferReadBuffer(fbo, GL_NONE);
		glNamedFramebufferDrawBuffer(fbo, GL_NONE);
		if (glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		{
			glDeleteFramebuffers(1, &fbo);
			return;
		}
	}
	else if (s_colors[0] != SHADER_RENDERTARGET_BACKBUFFER || s_depth == SHADER_RENDERTARGET_NONE)
		return;
	SavedFBO saved;
	GLint box[4], frontMask, backMask;
	GLboolean enabled = glIsEnabled(GL_SCISSOR_TEST);
	glGetIntegerv(GL_SCISSOR_BOX, box);
	glGetIntegerv(GL_STENCIL_WRITEMASK, &frontMask);
	glGetIntegerv(GL_STENCIL_BACK_WRITEMASK, &backMask);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
	glEnable(GL_SCISSOR_TEST);
	glScissor(left, height - bottom, right - left, bottom - top);
	glStencilMaskSeparate(GL_FRONT, ~0u);
	glStencilMaskSeparate(GL_BACK, ~0u);
	GLint clearValue = value;
	glClearBufferiv(GL_STENCIL, 0, &clearValue);
	glStencilMaskSeparate(GL_FRONT, (GLuint)frontMask);
	glStencilMaskSeparate(GL_BACK, (GLuint)backMask);
	glScissor(box[0], box[1], box[2], box[3]);
	if (!enabled)
		glDisable(GL_SCISSOR_TEST);
	if (fbo)
		glDeleteFramebuffers(1, &fbo);
}

void GL46_CopyRenderTarget(int index, ShaderAPITextureHandle_t textureID, Rect_t *source, Rect_t *dest, bool toTexture)
{
	GL46_FlushDraws();
	if (index < 0 || index >= RD_MAX_COLOR_TARGETS)
		return;
	Texture *texture = Find(textureID);
	if (!texture)
		return;
	Texture *target = Find(s_colors[index]);
	if (target)
	{
		GL46_CopyTexture(toTexture ? s_colors[index] : textureID, toTexture ? textureID : s_colors[index], source,
						 dest);
		return;
	}
	if (s_colors[index] != SHADER_RENDERTARGET_BACKBUFFER)
		return;
	int width, height;
	GL46_GetBackBufferSize(width, height);
	Rect_t s = RectOrFull(source, toTexture ? width : texture->width, toTexture ? height : texture->height);
	Rect_t d = RectOrFull(dest, toTexture ? texture->width : width, toTexture ? texture->height : height);
	GLuint fbo = MakeFBO(texture);
	if (!fbo)
		return;
	SavedFBO saved;
	SavedBlitState blitState;
	// Default framebuffer cannot be used with glBlitNamedFramebuffer on all
	// drivers; bind temporarily and put the exact original bindings back.
	glBindFramebuffer(GL_READ_FRAMEBUFFER, toTexture ? 0 : fbo);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, toTexture ? fbo : 0);
	// The default framebuffer is bottom-up like any other GL draw surface; a
	// plain (non-render-target) engine texture is top-down.
	const bool flip = !IsRenderTargetTexture(texture);
	const int readHeight = toTexture ? height : texture->height;
	const int drawHeight = toTexture ? texture->height : height;
	int sy0 = readHeight - s.y - s.height, sy1 = readHeight - s.y;
	int dy0 = drawHeight - d.y - d.height, dy1 = drawHeight - d.y;
	if (flip)
	{
		const int temp = dy0;
		dy0 = dy1;
		dy1 = temp;
	}
	glBlitFramebuffer(s.x, sy0, s.x + s.width, sy1, d.x, dy0, d.x + d.width, dy1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
	glDeleteFramebuffers(1, &fbo);
}
