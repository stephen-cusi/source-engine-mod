#include "shaderapigl_state.h"
#include <string.h>

RenderPipelineKey::RenderPipelineKey()
{
	memset(this, 0, sizeof(*this));
	depthTest = depthWrite = colorWrite = alphaWrite = cull = true;
	depthFunc = SHADER_DEPTHFUNC_NEAREROREQUAL;
	srcBlend = srcAlphaBlend = SHADER_BLEND_ONE;
	dstBlend = dstAlphaBlend = SHADER_BLEND_ZERO;
	blendOp = alphaBlendOp = SHADER_BLEND_OP_ADD;
	alphaFunc = SHADER_ALPHAFUNC_GEQUAL;
	alphaRef = 0.5f;
	polygonMode[0] = polygonMode[1] = SHADER_POLYMODE_FILL;
	vertexFormat = VERTEX_POSITION;
	stencilFunc = SHADER_STENCILFUNC_ALWAYS;
	stencilPass = stencilFail = stencilDepthFail = SHADER_STENCILOP_KEEP;
	stencilMask = stencilWriteMask = ~0u;
	for (int i = 0; i < 16; ++i)
	{
		samplers[i].overbright = 1.0f;
		for (int ch = 0; ch < 2; ++ch)
		{
			samplers[i].operation[ch] = SHADER_TEXOP_MODULATE;
			samplers[i].argument1[ch] = SHADER_TEXARG_TEXTURE;
			samplers[i].argument2[ch] = SHADER_TEXARG_PREVIOUSSTAGE;
		}
	}
}

// No fog until the view asks for it.  The distances start out as those of the
// DX9 shader API do (-1), which with a maximum density below zero comes to no
// fog even if a mode were set without them.
void GL46FogState_t::Reset()
{
	m_Mode = MATERIAL_FOG_NONE;
	m_flStart = -1.0f;
	m_flEnd = -1.0f;
	m_flFogZ = 0.0f;
	m_flMaxDensity = -1.0f;
	m_Color[0] = m_Color[1] = m_Color[2] = 0;
}

GL46State::GL46State()
{
	matrixMode = MATERIAL_MODEL;
	for (int i = 0; i < NUM_MATRIX_MODES; ++i)
	{
		VMatrix identity;
		identity.Identity();
		matrices[i].AddToTail(identity);
	}
	viewport.Init(0, 0, 0, 0);
	viewportValid = false;
	ResetDynamic();
	UpdateMVP();
}

void GL46State::ResetDynamic()
{
	pipeline = RenderPipelineKey();
	memset(&stencilOverride, 0, sizeof(stencilOverride));
	stencilOverride.function = SHADER_STENCILFUNC_ALWAYS;
	stencilOverride.fail = stencilOverride.depthFail = stencilOverride.pass = SHADER_STENCILOP_KEEP;
	stencilOverride.testMask = stencilOverride.writeMask = ~0u;
	scissorEnabled = false;
	memset(scissorRect, 0, sizeof(scissorRect));
	boundMaterial = NULL;
	cullMode = MATERIAL_CULLMODE_CCW;
	for (int i = 0; i < 4; ++i)
		color[i] = 1.0f;
	forceDepthEquals = overrideDepth = overrideAlphaWrite = overrideColorWrite = false;
	overriddenDepthWrite = overriddenAlphaWrite = overriddenColorWrite = true;
	numBones = numBoneWeights = 0;
	for (int face = 0; face < 6; ++face)
		ambientCube[face].Init(0, 0, 0, 0);
	for (int channel = 0; channel < 3; ++channel)
		ambientLight[channel] = 0.0f;
	memset(lights, 0, sizeof(lights));
	lightCount = 0;
	staticLightVertex = false;
	for (int bone = 0; bone < 128; ++bone)
		boneMatrices[bone] = matrix3x4_t(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0);
	currentSnapshot = (StateSnapshot_t)-1;
	passActive = false;
	pass = 0;
	passCount = 1;
}

VMatrix &GL46State::CurrentMatrix() { return matrices[matrixMode].Tail(); }

void GL46State::UpdateMVP()
{
	VMatrix modelView;
	MatrixMultiply(matrices[MATERIAL_VIEW].Tail(), matrices[MATERIAL_MODEL].Tail(), modelView);
	MatrixMultiply(matrices[MATERIAL_PROJECTION].Tail(), modelView, mvp);
}

const RenderPipelineKey *GL46State::Snapshot(StateSnapshot_t id) const
{
	return id >= 0 && id < snapshots.Count() ? &snapshots[id] : NULL;
}

GL46State &GL46_GetState()
{
	static GL46State state;
	return state;
}
