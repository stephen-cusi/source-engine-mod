#ifndef SHADERAPIGL_STATE_H
#define SHADERAPIGL_STATE_H

#include "mathlib/lightdesc.h"
#include "mathlib/vector4d.h"
#include "mathlib/vmatrix.h"
#include "shaderapi/ishaderapi.h"
#include "shaderapi/ishadershadow.h"
#include "tier1/utlvector.h"

// Native GL state. Shader names identify variants, never HLSL programs.
struct GL46TextureStage
{
	bool enabled, srgbRead, texGen, textureAlpha, shadowDepthFiltering;
	float overbright;
	ShaderTexGenParam_t texGenParam;
	ShaderTexOp_t operation[2];
	ShaderTexArg_t argument1[2], argument2[2];
};

struct RenderPipelineKey
{
	bool depthTest, depthWrite, colorWrite, alphaWrite;
	ShaderDepthFunc_t depthFunc;
	PolygonOffsetMode_t polygonOffset;
	bool blend, separateAlphaBlend;
	ShaderBlendFactor_t srcBlend, dstBlend, srcAlphaBlend, dstAlphaBlend;
	ShaderBlendOp_t blendOp, alphaBlendOp;
	bool alphaTest;
	ShaderAlphaFunc_t alphaFunc;
	float alphaRef;
	bool cull, alphaToCoverage, srgbWrite;
	ShaderPolyMode_t polygonMode[2];
	bool constantColor, alphaPipe, constantAlpha, vertexAlpha;
	bool lighting, specular, vertexBlend, customPixelPipe;
	int customTextureStages;
	unsigned int drawFlags;
	VertexFormat_t vertexFormat;
	MorphFormat_t morphFormat;
	ShaderFogMode_t fogMode;
	bool disableFogGammaCorrection;
	ShaderMaterialSource_t diffuseMaterialSource;
	bool stencil;
	ShaderStencilFunc_t stencilFunc;
	ShaderStencilOp_t stencilPass, stencilFail, stencilDepthFail;
	int stencilReference;
	unsigned int stencilMask, stencilWriteMask;
	GL46TextureStage samplers[16];
	char vertexShader[128], pixelShader[128];
	int vertexShaderIndex, pixelShaderIndex;
	RenderPipelineKey();
};

// Dynamic context stencil settings survive material snapshot transitions.
struct GL46StencilOverride
{
	enum Fields
	{
		ENABLE = 1 << 0,
		FAIL = 1 << 1,
		DEPTH_FAIL = 1 << 2,
		PASS = 1 << 3,
		FUNCTION = 1 << 4,
		REFERENCE = 1 << 5,
		TEST_MASK = 1 << 6,
		WRITE_MASK = 1 << 7
	};
	unsigned int fields;
	bool enabled;
	ShaderStencilFunc_t function;
	ShaderStencilOp_t fail, depthFail, pass;
	int reference;
	unsigned int testMask, writeMask;
};

// Scene fog as the view set it up (FogMode, FogStart, FogEnd, SetFogZ,
// FogMaxDensity and the fog colour).  It belongs to the scene, not to a
// material pass, so it survives the dynamic state reset in between; a material
// says how it fades into it through the fog mode of its state snapshot.
struct GL46FogState_t
{
	MaterialFogMode_t m_Mode;
	float m_flStart, m_flEnd, m_flFogZ, m_flMaxDensity;
	unsigned char m_Color[3];		// gamma space, as the view gave it

	GL46FogState_t() { Reset(); }
	void Reset();
};

struct GL46State
{
	RenderPipelineKey shadowPipeline, pipeline;
	GL46StencilOverride stencilOverride;
	CUtlVector<RenderPipelineKey> snapshots;
	CUtlVector<VMatrix> matrices[NUM_MATRIX_MODES];
	MaterialMatrixMode_t matrixMode;
	// Row-major matrices acting on column vectors. mvp = projection*view*model.
	// The GL context uses glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE).
	// Upload with transpose=GL_TRUE.
	VMatrix mvp;
	matrix3x4_t boneMatrices[128];
	int numBones, numBoneWeights;
	Vector4D ambientCube[6];
	LightDesc_t lights[4];
	// Highest enabled local-light slot plus one; disabled holes are preserved.
	int lightCount;
	bool staticLightVertex;
	GL46FogState_t fog;
	IMaterial *boundMaterial;
	ShaderViewport_t viewport;
	bool viewportValid;
	bool scissorEnabled;
	// Source screen coordinates: left, top, right, bottom (exclusive).
	int scissorRect[4];
	MaterialCullMode_t cullMode;
	float color[4];
	bool forceDepthEquals, overrideDepth, overriddenDepthWrite;
	bool overrideAlphaWrite, overriddenAlphaWrite;
	bool overrideColorWrite, overriddenColorWrite;
	StateSnapshot_t currentSnapshot;
	bool passActive;
	int pass, passCount;
	// The fixed-function ambient of DX9 (D3DRS_AMBIENT).  It is a separate thing
	// from the vertex-lit ambient cube, exactly as in the DX9 backend.  It lives
	// at the end of the state on purpose: a member inserted in the middle shifts
	// every later offset, and a translation unit that the build did not recompile
	// then reads the wrong fields.
	float ambientLight[3];

	GL46State();
	VMatrix &CurrentMatrix();
	void UpdateMVP();
	void ResetDynamic();
	const RenderPipelineKey *Snapshot(StateSnapshot_t id) const;
};

GL46State &GL46_GetState();

#endif
