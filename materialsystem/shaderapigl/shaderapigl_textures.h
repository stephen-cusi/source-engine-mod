// Native OpenGL 4.6 texture resources shared by shader API and the draw path.
#ifndef SHADERAPIGL_TEXTURES_H
#define SHADERAPIGL_TEXTURES_H
#pragma once
#include "renderbackend/irenderdevice.h"
#include "shaderapi/ishaderapi.h"

IRenderDevice *GL46_GetDevice();
void GL46_GetBackBufferSize(int &width, int &height);
RenderBinding_t GL46_GetTextureBinding(int slot);
ShaderAPITextureHandle_t GL46_GetBoundTexture(int slot);
RenderBinding_t GL46_TextureBinding(ShaderAPITextureHandle_t texture, int slot);
void GL46_FillRenderTargets(RenderPassDesc_t &pass);
void GL46_GetRenderTargetSize(int &width, int &height);
void GL46_ShutdownTextures();
void GL46_GetTextureLoadStats(uint64 &created, uint64 &bytes, double &decodeMs, double &uploadMs);
void GL46_ClearStencilRectangle(int left, int top, int right, int bottom, int value);

ShaderAPITextureHandle_t GL46_CreateTexture(int width, int height, int depth, ImageFormat format, int levels, int flags,
											const char *name);
void GL46_DeleteTexture(ShaderAPITextureHandle_t texture);
bool GL46_IsTexture(ShaderAPITextureHandle_t texture);
bool GL46_TextureIsSRGB(ShaderAPITextureHandle_t texture);
// True for a 2D colour render target.  GL renders into such a texture bottom-up,
// so its sampler needs the engine's top-left convention flipped back.
bool GL46_TextureIsRenderTarget(ShaderAPITextureHandle_t texture);
bool GL46_BoundTextureIsSRGB(int slot);
float GL46_LightmapScale(ShaderAPITextureHandle_t texture);
float GL46_LightmapScaleForSlot(int slot);
void GL46_BindTexture(int slot, ShaderAPITextureHandle_t texture);
void GL46_ModifyTexture(ShaderAPITextureHandle_t texture);
void GL46_TexImage(int level, int face, int x, int y, int z, int width, int height, ImageFormat format, int stride,
				   const void *data);
void GL46_TexImageFromVTF(IVTFTexture *vtf, int frame);
bool GL46_TexLock(int level, int face, int x, int y, int width, int height, CPixelWriter &writer);
void GL46_TexUnlock();
void GL46_LockRect(void **bits, int *pitch, ShaderAPITextureHandle_t texture, int level, int x, int y, int width,
				   int height, bool write, bool read);
void GL46_SetFilter(ShaderTexFilterMode_t filter, bool minification);
void GL46_SetWrap(ShaderTexCoordComponent_t coord, ShaderTexWrapMode_t wrap);
void GL46_SetLod(int finest, float bias, bool setBias);
void GL46_SetRenderTarget(int index, ShaderAPITextureHandle_t color, ShaderAPITextureHandle_t depth);
void GL46_ReadPixels(Rect_t *src, Rect_t *dst, unsigned char *data, ImageFormat format, int stride);
void GL46_CopyTexture(ShaderAPITextureHandle_t src, ShaderAPITextureHandle_t dst, Rect_t *srcRect, Rect_t *dstRect);
void GL46_CopyRenderTarget(int index, ShaderAPITextureHandle_t texture, Rect_t *src, Rect_t *dst, bool toTexture);
void GL46_SetStandardTexture(StandardTextureId_t id, ShaderAPITextureHandle_t texture);
ShaderAPITextureHandle_t GL46_GetStandardTexture(StandardTextureId_t id);
void GL46_GetTextureSize(ShaderAPITextureHandle_t texture, int *width, int *height);
#endif
