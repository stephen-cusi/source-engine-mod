#ifndef SHADERAPIGL_RUNTIME_H
#define SHADERAPIGL_RUNTIME_H
#include "renderbackend/irenderdevice.h"
#include "shaderapi/ishaderapi.h"
IRenderDevice *GL46_GetDevice();
bool GL46_InitRenderer(int width, int height);
void GL46_ShutdownRenderer();
void GL46_GetBackBufferSize(int &width, int &height);
void GL46_SetBackBufferSize(int width, int height);
// Bytes of dynamic vertex buffer available to a single streamed mesh draw.
uint32 GL46_GetDynamicVertexBufferSize();
void GL46_Clear(bool color, bool depth, bool stencil);
void GL46_PresentFrame();
void GL46_SetClearColor(unsigned char r, unsigned char g, unsigned char b, unsigned char a);
void GL46_SetHDRState(bool bEnabled, float toneMappingScale);
// Flashlight state mirrored from CShaderAPIGL for the built-in projected-light
// and shadow-depth sampling in the draw path.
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

// Stand-in for an IMaterial, for shaderapigl_selftest (the DLL exports
// GL46_SelfTestSetMaterial and GL46_SelfTestCompileFamily): the shader family
// comes from the shader name, and the features, the samplers and their
// constants are given outright.
struct GL46SelfTestMaterial_t
{
	const char *m_pShaderName;
	uint32 m_nVariantBits;		// the features to build the program with (GL46VariantBits_t)
	ShaderAPITextureHandle_t m_Textures[12];	// by sampler slot, 0 for none
	float m_SelfIllum[4], m_Detail[4], m_Envmap[4], m_Phong[4], m_PhongTint[4];
};
#endif
