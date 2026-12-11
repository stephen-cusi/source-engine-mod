#ifndef SHADERAPIGL_RUNTIME_H
#define SHADERAPIGL_RUNTIME_H
#include "renderbackend/irenderdevice.h"
#include "shaderapi/ishaderapi.h"
IRenderDevice *GL46_GetDevice();
bool GL46_InitRenderer(int width, int height);
void GL46_ShutdownRenderer();
void GL46_GetBackBufferSize(int &width, int &height);
void GL46_SetBackBufferSize(int width, int height);
void GL46_Clear(bool color, bool depth, bool stencil);
void GL46_FlushDraws();
void GL46_PresentFrame();
void GL46_InvalidateBatchState();
void GL46_SetClearColor(unsigned char r, unsigned char g, unsigned char b, unsigned char a);
void GL46_SetHDRState(bool bEnabled, float toneMappingScale);
// Flashlight state mirrored from CShaderAPIGL for the built-in projected-light
// and shadow-depth sampling in the draw recorder.
struct GL46FlashlightState_t
{
	bool m_bEnable = false;
	bool m_bEnableShadows = false;
	float m_flWorldToShadow[16];
	float m_vecLightOrigin[3];
	float m_vecColor[3];
	float m_flConstantAtten = 0.0f, m_flLinearAtten = 0.0f, m_flQuadraticAtten = 0.0f;
	float m_flFarZ = 0.0f;
	float m_flFilterScale = 0.0f;	// shadowFilterSize / shadowMapResolution
	float m_flShadowAtten = 0.0f;
	float m_flNoiseU = 0.0f, m_flNoiseV = 0.0f;
	float m_flDepthBias = 0.0005f;
	ShaderAPITextureHandle_t m_hSpotTexture = 0;
	ShaderAPITextureHandle_t m_hDepthTexture = 0;
};
void GL46_SetFlashlightState(const GL46FlashlightState_t &state);
#endif
