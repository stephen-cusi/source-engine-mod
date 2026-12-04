#include "shaderapigl_runtime.h"
#include "../../renderbackend/glad/glad.h"
#include "tier1/convar.h"
#include "itextureinternal.h"
#include "materialsystem/imaterialvar.h"
#include "shaderapi/ishaderutil.h"
#include "shaderapigl_backend.h"
#include "shaderapigl_state.h"
#include "shaderapigl_textures.h"
#include "tier1/convar.h"
#include "tier1/strtools.h"
#include <stddef.h>
#include <math.h>
#include <vector>

extern IShaderUtil *g_pShaderUtil;
static IRenderDevice *s_device;
static int s_width = 1024, s_height = 768;
static RenderHandle_t s_vs, s_ps, s_layout, s_vb, s_ib, s_white;
static float s_clear[4] = {0, 0, 0, 1};
static const unsigned s_maxVertices = 65536, s_maxIndices = 262144;
struct NativeVertex
{
	float position[3], normal[3], uv[2], lightUV[2], color[4];
};
struct DrawConstants
{
	float mvp[16], color[4], parameters[4], uvS[4], uvT[4], lighting[4];
};
// Draws retain their own vertex/index/constant slices until an ordering boundary.
static std::vector<NativeVertex> s_batchVertices;
static std::vector<unsigned short> s_batchIndices;
static std::vector<RenderDrawItem_t> s_batchDraws;
static std::vector<RenderPassDesc_t> s_batchPasses;
static std::vector<RenderBinding_t> s_batchBindings;
static std::vector<uint8> s_batchConstants;
static uint32 s_batchState[16] = {};
static bool s_batchStateValid = false;
static unsigned s_constantAlignment = 256;
static uint64 s_frameDraws = 0, s_frameSubmissions = 0, s_frameUploadBytes = 0;
static uint64 s_totalFrames = 0;
static double s_lastReport = 0;

void GL46_InvalidateBatchState() { s_batchStateValid = false; }
void GL46_FlushDraws()
{
	if (!s_device || s_batchDraws.empty())
		return;
	RenderFrame_t frame = {};
	RenderVertexStream_t stream = {};
	stream.m_Handle = s_vb;
	stream.m_nStride = sizeof(NativeVertex);
	RenderUpload_t uploads[2] = {};
	uploads[0].m_Target = s_vb;
	uploads[0].m_pData = s_batchVertices.data();
	uploads[0].m_nDataSize = s_batchVertices.size() * sizeof(NativeVertex);
	uploads[1].m_Target = s_ib;
	uploads[1].m_pData = s_batchIndices.data();
	uploads[1].m_nDataSize = s_batchIndices.size() * sizeof(unsigned short);
	frame.m_pPasses = s_batchPasses.data();
	frame.m_nPassCount = frame.m_nPassCapacity = s_batchPasses.size();
	frame.m_pDraws = s_batchDraws.data();
	frame.m_nDrawCount = frame.m_nDrawCapacity = s_batchDraws.size();
	frame.m_pBindings = s_batchBindings.data();
	frame.m_nBindingCount = frame.m_nBindingCapacity = s_batchBindings.size();
	frame.m_pVertexStreams = &stream;
	frame.m_nVertexStreamCount = frame.m_nVertexStreamCapacity = 1;
	frame.m_pUploads = uploads;
	frame.m_nUploadCount = frame.m_nUploadCapacity = 2;
	frame.m_pPushConstants = s_batchConstants.data();
	frame.m_nPushConstantBytes = frame.m_nPushConstantCapacity = s_batchConstants.size();
	s_device->BeginFrame(frame);
	s_device->RenderFrame(frame);
	s_device->EndFrame(frame);
	++s_frameSubmissions;
	s_frameUploadBytes += uploads[0].m_nDataSize + uploads[1].m_nDataSize + frame.m_nPushConstantBytes;
	s_batchVertices.clear();
	s_batchIndices.clear();
	s_batchDraws.clear();
	s_batchPasses.clear();
	s_batchBindings.clear();
	s_batchConstants.clear();
}
void GL46_PresentFrame()
{
	GL46_FlushDraws();
	++s_totalFrames;
	const double now = Plat_FloatTime();
	if (now - s_lastReport > 5.0)
	{
		Msg("[shaderapigl] frame: draws=%llu submissions=%llu upload=%.2f MiB\n", (unsigned long long)s_frameDraws,
			(unsigned long long)s_frameSubmissions, s_frameUploadBytes / (1024.0 * 1024.0));
		s_lastReport = now;
	}
	s_frameDraws = s_frameSubmissions = s_frameUploadBytes = 0;
}

IRenderDevice *GL46_GetDevice() { return s_device; }
void GL46_GetBackBufferSize(int &w, int &h)
{
	w = s_width;
	h = s_height;
}
void GL46_SetBackBufferSize(int w, int h)
{
	s_width = MAX(1, w);
	s_height = MAX(1, h);
	if (s_device)
		s_device->ResizeBackBuffer(s_width, s_height);
}
void GL46_SetClearColor(unsigned char r, unsigned char g, unsigned char b, unsigned char a)
{
	s_clear[0] = r / 255.f;
	s_clear[1] = g / 255.f;
	s_clear[2] = b / 255.f;
	s_clear[3] = a / 255.f;
}
static RenderHandle_t MakeShader(const char *code, RenderShaderStage_t stage)
{
	RenderShaderDesc_t d = {};
	d.m_pDebugName = "native material";
	d.m_pCode = code;
	d.m_nCodeSize = (uint32)strlen(code);
	d.m_Language = RENDER_SHADER_LANG_GLSL_SOURCE;
	d.m_Stage = stage;
	return s_device->CreateShader(d);
}
bool GL46_InitRenderer(int w, int h)
{
	if (!GL46_RunMeshSelfTest())
	{
		Warning("[shaderapigl] CPU mesh self-test failed\n");
		return false;
	}
	Msg("[shaderapigl] CPU mesh self-test passed\n");
	s_device = RenderDevice_CreateGL("gl");
	RenderDeviceInit_t init = {};
	init.m_nWidth = w;
	init.m_nHeight = h;
	init.m_nMSAASamples = 1;
	if (!s_device || !s_device->Init(init))
		return false;
	GL46_InvalidateBatchState();
	GL46_SetBackBufferSize(w, h);
	GLint alignment = 256;
	glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &alignment);
	s_constantAlignment = MAX(1, alignment);
	s_batchVertices.reserve(s_maxVertices);
	s_batchIndices.reserve(s_maxIndices);
	s_batchDraws.reserve(2048);
	s_batchPasses.reserve(2048);
	s_batchBindings.reserve(4096);
	s_batchConstants.reserve(1024 * 1024);
	const char *vs = R"GLSL(#version 460 core
layout(location=0) in vec3 position; layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv; layout(location=3) in vec2 lightUV; layout(location=4) in vec4 color;
layout(std140,binding=15) uniform DrawData { mat4 mvp; vec4 modulation; vec4 parameters; vec4 uvS; vec4 uvT; vec4 lighting; };
out vec2 texUV; out vec2 lmUV; out vec4 vertexColor;
void main(){ gl_Position=mvp*vec4(position,1); texUV=vec2(dot(vec4(uv,0,1),uvS),dot(vec4(uv,0,1),uvT)); lmUV=lightUV; vertexColor=color; }
)GLSL";
	const char *ps = R"GLSL(#version 460 core
layout(binding=0) uniform sampler2D baseTexture; layout(binding=1) uniform sampler2D lightmapTexture;
layout(std140,binding=15) uniform DrawData { mat4 mvp; vec4 modulation; vec4 parameters; vec4 uvS; vec4 uvT; vec4 lighting; };
in vec2 texUV; in vec2 lmUV; in vec4 vertexColor; layout(location=0) out vec4 fragment;
vec3 encodeSRGB(vec3 linearColor){ vec3 x=max(linearColor,vec3(0)); return mix(12.92*x,1.055*pow(x,vec3(1.0/2.4))-0.055,step(vec3(0.0031308),x)); }
void main(){ vec4 c=texture(baseTexture,texUV)*modulation; c.rgb*=mix(vec3(1),vertexColor.rgb,parameters.y); c.a*=mix(1.0,vertexColor.a,parameters.w); if(parameters.z>0.5)c.rgb*=texture(lightmapTexture,lmUV).rgb*lighting.x; if(parameters.x>=0 && c.a<parameters.x)discard; if(lighting.y>0.5)c.rgb=encodeSRGB(c.rgb); fragment=c; }
)GLSL";
	s_vs = MakeShader(vs, RENDER_SHADER_STAGE_VERTEX);
	s_ps = MakeShader(ps, RENDER_SHADER_STAGE_PIXEL);
	RenderVertexElement_t e[5] = {};
	unsigned offsets[5] = {0, 12, 24, 32, 40};
	unsigned counts[5] = {3, 3, 2, 2, 4};
	for (int i = 0; i < 5; ++i)
	{
		e[i].m_nOffset = offsets[i];
		e[i].m_nSlot = i;
		e[i].m_nComponentCount = counts[i];
		e[i].m_Format = counts[i] == 2 ? RENDER_FORMAT_RG32_FLOAT
									   : (counts[i] == 3 ? RENDER_FORMAT_RGB32_FLOAT : RENDER_FORMAT_RGBA32_FLOAT);
	}
	s_layout = s_device->CreateVertexLayout(e, 5);
	RenderBufferDesc_t b = {};
	b.m_nSize = s_maxVertices * sizeof(NativeVertex);
	b.m_bVertexBuffer = true;
	b.m_Usage = RENDER_BUFFER_USAGE_STREAM;
	s_vb = s_device->CreateBuffer(b);
	b.m_nSize = s_maxIndices * sizeof(unsigned short);
	b.m_bVertexBuffer = false;
	b.m_bIndexBuffer = true;
	b.m_nStructureStride = 2;
	s_ib = s_device->CreateBuffer(b);
	unsigned char white[4] = {255, 255, 255, 255};
	RenderTextureDesc_t t = {};
	t.m_Format = RENDER_FORMAT_RGBA8_UNORM;
	t.m_nWidth = t.m_nHeight = t.m_nDepth = t.m_nMipLevels = t.m_nArraySize = t.m_nSampleCount = 1;
	t.m_pInitialData = white;
	t.m_nInitialDataSize = 4;
	s_white = s_device->CreateTexture(t);
	return RenderHandle_IsValid(s_vs) && RenderHandle_IsValid(s_ps) && RenderHandle_IsValid(s_layout) &&
		   RenderHandle_IsValid(s_vb) && RenderHandle_IsValid(s_ib) && RenderHandle_IsValid(s_white);
}
void GL46_ShutdownRenderer()
{
	if (s_device)
	{
		GL46_FlushDraws();
		GL46_ShutdownTextures();
		s_device->Shutdown();
		s_device = NULL;
		GL46_InvalidateBatchState();
	}
}
static void SetPassViewport(RenderPassDesc_t &pass)
{
	GL46_FillRenderTargets(pass);
	GL46State &s = GL46_GetState();
	if (s.viewportValid)
	{
		int targetHeight = pass.m_nHeight;
		pass.m_nX = s.viewport.m_nTopLeftX;
		pass.m_nY = targetHeight - s.viewport.m_nTopLeftY - s.viewport.m_nHeight;
		pass.m_nWidth = s.viewport.m_nWidth;
		pass.m_nHeight = s.viewport.m_nHeight;
	}
}
void GL46_Clear(bool color, bool depth, bool stencil)
{
	GL46_FlushDraws();
	if (!s_device)
		return;
	RenderFrame_t f = {};
	RenderDrawItem_t emptyDraw = {};
	RenderBinding_t emptyBinding = {};
	f.m_pDraws = &emptyDraw;
	f.m_pBindings = &emptyBinding;
	RenderPassDesc_t pass = {};
	SetPassViewport(pass);
	pass.m_bNoDraw = true;
	pass.m_bClearColor = color;
	pass.m_bClearDepth = depth;
	pass.m_bClearStencil = stencil;
	pass.m_flClearDepth = 1;
	memcpy(pass.m_ClearColor, s_clear, sizeof(s_clear));
	f.m_pPasses = &pass;
	f.m_nPassCount = f.m_nPassCapacity = 1;
	s_device->BeginFrame(f);
	s_device->RenderFrame(f);
	s_device->EndFrame(f);
}
static RenderBinding_t WhiteBinding(int slot)
{
	RenderBinding_t b = {};
	b.m_Handle = s_white;
	b.m_Type = RENDER_BIND_TEXTURE;
	b.m_StageMask = 2;
	b.m_nSlot = slot;
	b.m_nFilter = RENDER_TEXFILTER_LINEAR;
	return b;
}
static RenderBinding_t MaterialTexture(IMaterial *material, const char *name, int slot, bool *srgb = NULL)
{
	if (srgb)
		*srgb = false;
	if (material)
	{
		bool found = false;
		IMaterialVar *var = material->FindVar(name, &found, false);
		if (found && var && var->IsTexture())
		{
			ITexture *tex = var->GetTextureValue();
			if (tex)
			{
				bool hasFrame = false;
				IMaterialVar *frame = material->FindVar("$frame", &hasFrame, false);
				int count = MAX(1, tex->GetNumAnimationFrames()), value = hasFrame ? frame->GetIntValue() : 0;
				ShaderAPITextureHandle_t handle =
					static_cast<ITextureInternal *>(tex)->GetTextureHandle(((value % count) + count) % count);
				if (srgb)
					*srgb = GL46_TextureIsSRGB(handle);
				RenderBinding_t b = GL46_TextureBinding(handle, slot);
				if (RenderHandle_IsValid(b.m_Handle))
					return b;
			}
		}
	}
	if (!material)
	{
		RenderBinding_t bound = GL46_GetTextureBinding(slot);
		if (srgb)
			*srgb = GL46_BoundTextureIsSRGB(slot);
		if (RenderHandle_IsValid(bound.m_Handle))
			return bound;
	}
	return WhiteBinding(slot);
}
static const float *Attribute(const void *data, int stride, int vertex)
{
	return (const float *)((const unsigned char *)data + stride * vertex);
}
static void LightVertex(NativeVertex &v, const GL46State &state, bool worldSpace, bool staticColor)
{
	float position[3], normal[3];
	if (worldSpace)
	{
		memcpy(position, v.position, sizeof(position));
		memcpy(normal, v.normal, sizeof(normal));
	}
	else
	{
		const VMatrix &m = state.matrices[MATERIAL_MODEL].Tail();
		for (int r = 0; r < 3; ++r)
		{
			position[r] = m[r][0] * v.position[0] + m[r][1] * v.position[1] + m[r][2] * v.position[2] + m[r][3];
			normal[r] = m[r][0] * v.normal[0] + m[r][1] * v.normal[1] + m[r][2] * v.normal[2];
		}
	}
	float length = sqrtf(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
	if (length > 0)
		for (int c = 0; c < 3; ++c)
			normal[c] /= length;
	float lighting[3] = {};
	for (int axis = 0; axis < 3; ++axis)
	{
		int face = axis * 2 + (normal[axis] < 0 ? 1 : 0);
		for (int c = 0; c < 3; ++c)
			lighting[c] += state.ambientCube[face][c] * normal[axis] * normal[axis];
	}
	if (staticColor)
		for (int c = 0; c < 3; ++c)
			lighting[c] = powf(MAX(0.0f, v.color[c] * 2.0f), 2.2f);
	for (int i = 0; i < state.lightCount; ++i)
	{
		const LightDesc_t &light = state.lights[i];
		if (light.m_Type == MATERIAL_LIGHT_DISABLE)
			continue;
		float direction[3], distance = 0, attenuation = 1;
		for (int c = 0; c < 3; ++c)
			direction[c] =
				light.m_Type == MATERIAL_LIGHT_DIRECTIONAL ? -light.m_Direction[c] : light.m_Position[c] - position[c];
		distance = sqrtf(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
		if (distance > 0)
			for (int c = 0; c < 3; ++c)
				direction[c] /= distance;
		if (light.m_Type != MATERIAL_LIGHT_DIRECTIONAL)
		{
			if (light.m_Range > 0 && distance > light.m_Range)
				continue;
			float divisor =
				light.m_Attenuation0 + light.m_Attenuation1 * distance + light.m_Attenuation2 * distance * distance;
			attenuation = divisor > 0 ? 1 / divisor : 1;
		}
		if (light.m_Type == MATERIAL_LIGHT_SPOT)
		{
			float cone = 0;
			for (int c = 0; c < 3; ++c)
				cone -= direction[c] * light.m_Direction[c];
			if (cone <= light.m_PhiDot)
				continue;
			float scale = MAX(0.0001f, light.m_ThetaDot - light.m_PhiDot);
			attenuation *= powf(clamp((cone - light.m_PhiDot) / scale, 0.f, 1.f), MAX(0.f, light.m_Falloff));
		}
		float diffuse = MAX(0.f, direction[0] * normal[0] + direction[1] * normal[1] + direction[2] * normal[2]);
		for (int c = 0; c < 3; ++c)
			lighting[c] += light.m_Color[c] * diffuse * attenuation;
	}
	for (int c = 0; c < 3; ++c)
		v.color[c] = MAX(0.f, lighting[c]);
}
static RenderCompareFunc_t DepthFunction(ShaderDepthFunc_t value)
{
	switch (value)
	{
	case SHADER_DEPTHFUNC_NEVER:
		return RENDER_CMP_NEVER;
	case SHADER_DEPTHFUNC_NEARER:
		return RENDER_CMP_LESS;
	case SHADER_DEPTHFUNC_EQUAL:
		return RENDER_CMP_EQUAL;
	case SHADER_DEPTHFUNC_NEAREROREQUAL:
		return RENDER_CMP_LEQUAL;
	case SHADER_DEPTHFUNC_FARTHER:
		return RENDER_CMP_GREATER;
	case SHADER_DEPTHFUNC_NOTEQUAL:
		return RENDER_CMP_NOTEQUAL;
	case SHADER_DEPTHFUNC_FARTHEROREQUAL:
		return RENDER_CMP_GEQUAL;
	default:
		return RENDER_CMP_ALWAYS;
	}
}
static RenderBlendFactor_t BlendFactor(ShaderBlendFactor_t value)
{
	switch (value)
	{
	case SHADER_BLEND_ZERO:
		return RENDER_BLEND_ZERO;
	case SHADER_BLEND_ONE:
		return RENDER_BLEND_ONE;
	case SHADER_BLEND_DST_COLOR:
		return RENDER_BLEND_DST_COLOR;
	case SHADER_BLEND_ONE_MINUS_DST_COLOR:
		return RENDER_BLEND_ONE_MINUS_DST_COLOR;
	case SHADER_BLEND_SRC_ALPHA:
		return RENDER_BLEND_SRC_ALPHA;
	case SHADER_BLEND_ONE_MINUS_SRC_ALPHA:
		return RENDER_BLEND_ONE_MINUS_SRC_ALPHA;
	case SHADER_BLEND_DST_ALPHA:
		return RENDER_BLEND_DST_ALPHA;
	case SHADER_BLEND_ONE_MINUS_DST_ALPHA:
		return RENDER_BLEND_ONE_MINUS_DST_ALPHA;
	case SHADER_BLEND_SRC_COLOR:
		return RENDER_BLEND_SRC_COLOR;
	case SHADER_BLEND_ONE_MINUS_SRC_COLOR:
		return RENDER_BLEND_ONE_MINUS_SRC_COLOR;
	default:
		return RENDER_BLEND_SRC_ALPHA_SATURATE;
	}
}
void GL46_DrawMesh(const GL46MeshData &mesh)
{
	if (!s_device || mesh.m_nVertexCount <= 0 || mesh.m_nDrawIndexCount <= 0)
		return;
	if ((unsigned)mesh.m_nVertexCount > s_maxVertices || (unsigned)mesh.m_nDrawIndexCount > s_maxIndices)
	{
		Warning("[shaderapigl] mesh exceeds streaming capacity\n");
		return;
	}
	GL46State &s = GL46_GetState();
	IMaterial *mat = s.boundMaterial ? s.boundMaterial : mesh.m_pMaterial;
	if (mat && mat->GetMaterialVarFlag(MATERIAL_VAR_NO_DRAW))
		return;
	int firstVertex = mesh.m_nVertexCount, lastVertex = -1;
	for (int index = 0; index < mesh.m_nDrawIndexCount; ++index)
	{
		int vertex = mesh.m_pIndices[mesh.m_nFirstIndex + index];
		firstVertex = MIN(firstVertex, vertex);
		lastVertex = MAX(lastVertex, vertex);
	}
	const int vertexCount = lastVertex - firstVertex + 1;
	if (firstVertex < 0 || lastVertex >= mesh.m_nVertexCount || vertexCount <= 0)
		return;
	if (s_batchVertices.size() + vertexCount > s_maxVertices ||
		s_batchIndices.size() + mesh.m_nDrawIndexCount > s_maxIndices ||
		s_batchConstants.size() + s_constantAlignment + sizeof(DrawConstants) > 4 * 1024 * 1024)
		GL46_FlushDraws();
	static std::vector<NativeVertex> vertices;
	vertices.resize(vertexCount);
	const VertexDesc_t &d = mesh.m_VertexDesc;
	bool hasColor = (mesh.m_VertexFormat & VERTEX_COLOR) != 0;
	bool vertexLit = mat && mat->GetShaderName() &&
					 (V_stristr(mat->GetShaderName(), "VertexLit") || V_stristr(mat->GetShaderName(), "Skin"));
	for (int i = firstVertex; i <= lastVertex; ++i)
	{
		NativeVertex &v = vertices[i - firstVertex];
		memcpy(v.position, Attribute(d.m_pPosition, d.m_VertexSize_Position, i), 12);
		v.normal[0] = v.normal[1] = 0;
		v.normal[2] = 1;
		if (mesh.m_VertexFormat & VERTEX_NORMAL)
		{
			const float *normal = Attribute(d.m_pNormal, d.m_VertexSize_Normal, i);
			if (CompressionType(mesh.m_VertexFormat) == VERTEX_COMPRESSION_NONE)
				memcpy(v.normal, normal, 12);
			else
			{
#if COMPRESSED_NORMALS_TYPE == COMPRESSED_NORMALS_SEPARATETANGENTS_SHORT2
				UnpackNormal_SHORT2((const unsigned int *)normal, v.normal);
#else
				UnpackNormal_UBYTE4((const unsigned int *)normal, v.normal);
#endif
			}
		}
		if (mesh.m_pFlexVertices && mesh.m_FlexDesc.m_VertexSize_Position > 0 &&
			i + mesh.m_nFlexOffsetInBytes / mesh.m_FlexDesc.m_VertexSize_Position < mesh.m_nFlexVertexCount)
		{
			const float *delta =
				Attribute((const unsigned char *)mesh.m_FlexDesc.m_pPosition + mesh.m_nFlexOffsetInBytes,
						  mesh.m_FlexDesc.m_VertexSize_Position, i);
			for (int c = 0; c < 3; ++c)
				v.position[c] += delta[c];
		}
		if (s.numBoneWeights > 0 && (mesh.m_VertexFormat & VERTEX_BONE_INDEX) && s.numBones > 0)
		{
			const unsigned char *indices = d.m_pBoneMatrixIndex + i * d.m_VertexSize_BoneMatrixIndex;
			float weights[4] = {1, 0, 0, 0};
			int stored = MIN(3, d.m_NumBoneWeights);
			float sum = 0;
			if (stored > 0)
			{
				const float *source = Attribute(d.m_pBoneWeight, d.m_VertexSize_BoneWeight, i);
				for (int j = 0; j < stored; ++j)
				{
					weights[j] = CompressionType(mesh.m_VertexFormat) == VERTEX_COMPRESSION_ON
									 ? (((const short *)source)[j] + 1) / 32768.f
									 : source[j];
					sum += weights[j];
				}
				weights[stored] = MAX(0.f, 1.f - sum);
			}
			float skinned[3] = {}, skinnedNormal[3] = {};
			for (int j = 0; j <= stored; ++j)
			{
				int bone = indices[j];
				if (bone >= s.numBones || bone >= 128)
					continue;
				const matrix3x4_t &m = s.boneMatrices[bone];
				for (int c = 0; c < 3; ++c)
				{
					skinned[c] += weights[j] * (m[c][0] * v.position[0] + m[c][1] * v.position[1] +
												m[c][2] * v.position[2] + m[c][3]);
					skinnedNormal[c] +=
						weights[j] * (m[c][0] * v.normal[0] + m[c][1] * v.normal[1] + m[c][2] * v.normal[2]);
				}
			}
			memcpy(v.position, skinned, sizeof(skinned));
			memcpy(v.normal, skinnedNormal, sizeof(skinnedNormal));
		}
		v.uv[0] = v.uv[1] = v.lightUV[0] = v.lightUV[1] = 0;
		if (TexCoordSize(0, mesh.m_VertexFormat) >= 2)
			memcpy(v.uv, Attribute(d.m_pTexCoord[0], d.m_VertexSize_TexCoord[0], i), 8);
		if (TexCoordSize(1, mesh.m_VertexFormat) >= 2)
			memcpy(v.lightUV, Attribute(d.m_pTexCoord[1], d.m_VertexSize_TexCoord[1], i), 8);
		for (int c = 0; c < 4; ++c)
			v.color[c] = 1;
		const unsigned char *col = NULL;
		if (hasColor)
			col = d.m_pColor + i * d.m_VertexSize_Color;
		if (mesh.m_pColorVertices && i + mesh.m_nColorVertexOffset < mesh.m_nColorVertexCount)
			col = mesh.m_ColorDesc.m_pColor + (i + mesh.m_nColorVertexOffset) * mesh.m_ColorDesc.m_VertexSize_Color;
		if (col)
		{
			v.color[0] = col[2] / 255.f;
			v.color[1] = col[1] / 255.f;
			v.color[2] = col[0] / 255.f;
			v.color[3] = col[3] / 255.f;
		}
		if (vertexLit)
			LightVertex(v, s, s.numBoneWeights > 0 && (mesh.m_VertexFormat & VERTEX_BONE_INDEX) && s.numBones > 0,
						mesh.m_pColorVertices != NULL);
	}
	DrawConstants constants = {};
	s.UpdateMVP();
	VMatrix drawMatrix = s.mvp;
	if (s.numBoneWeights > 0 && (mesh.m_VertexFormat & VERTEX_BONE_INDEX) && s.numBones > 0)
		drawMatrix = s.matrices[MATERIAL_PROJECTION].Tail() * s.matrices[MATERIAL_VIEW].Tail();
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c)
			constants.mvp[c * 4 + r] = drawMatrix[r][c];
	for (int c = 0; c < 4; ++c)
		constants.color[c] = s.color[c];
	constants.parameters[0] = -1;
	constants.parameters[1] = hasColor ? 1.f : 0.f;
	constants.uvS[0] = constants.uvT[1] = 1;
	bool baseSRGB = false;
	RenderBinding_t bindings[2] = {MaterialTexture(mat, "$basetexture", 0, &baseSRGB), WhiteBinding(1)};
	constants.lighting[0] = 1.0f;
	constants.lighting[1] = (baseSRGB || vertexLit) ? 1.0f : 0.0f;
	bool lightmapped = mat && mat->GetShaderName() && V_stristr(mat->GetShaderName(), "Lightmapped") &&
					   TexCoordSize(1, mesh.m_VertexFormat) >= 2;
	if (lightmapped && g_pShaderUtil)
	{
		g_pShaderUtil->BindStandardTexture((Sampler_t)1, TEXTURE_LIGHTMAP);
		RenderBinding_t lm = GL46_GetTextureBinding(1);
		if (RenderHandle_IsValid(lm.m_Handle))
		{
			bindings[1] = lm;
			constants.parameters[2] = 1;
			constants.lighting[0] = GL46_LightmapScaleForSlot(1);
			constants.lighting[1] = 1.0f;
		}
	}
	// Scissor and stencil parameters are outside the v1 packet; preserve ordering
	// by submitting pending draws before changing either native state.
	int targetW, targetH;
	GL46_GetRenderTargetSize(targetW, targetH);
	uint32 stateKey[16] = {(uint32)s.scissorEnabled,
						   (uint32)s.scissorRect[0],
						   (uint32)(targetH - s.scissorRect[3]),
						   (uint32)(s.scissorRect[2] - s.scissorRect[0]),
						   (uint32)(s.scissorRect[3] - s.scissorRect[1]),
						   (uint32)s.pipeline.stencil,
						   (uint32)s.pipeline.stencilFunc,
						   (uint32)s.pipeline.stencilReference,
						   s.pipeline.stencilMask,
						   s.pipeline.stencilWriteMask,
						   (uint32)s.pipeline.stencilFail,
						   (uint32)s.pipeline.stencilDepthFail,
						   (uint32)s.pipeline.stencilPass};
	float minZ = s.viewportValid ? s.viewport.m_flMinZ : 0.0f, maxZ = s.viewportValid ? s.viewport.m_flMaxZ : 1.0f;
	memcpy(&stateKey[13], &minZ, sizeof(float));
	memcpy(&stateKey[14], &maxZ, sizeof(float));
	const bool stateChanged = !s_batchStateValid || memcmp(stateKey, s_batchState, sizeof(stateKey));
	if (stateChanged)
	{
		GL46_FlushDraws();
		memcpy(s_batchState, stateKey, sizeof(stateKey));
		s_batchStateValid = true;
	}
	if (stateChanged)
	{
		glDepthRange(minZ, maxZ);
		if (s.scissorEnabled)
		{
			int targetW, targetH;
			GL46_GetRenderTargetSize(targetW, targetH);
			glScissor(s.scissorRect[0], targetH - s.scissorRect[3], MAX(0, s.scissorRect[2] - s.scissorRect[0]),
					  MAX(0, s.scissorRect[3] - s.scissorRect[1]));
		}
		if (s.pipeline.stencil)
		{
			static const GLenum funcs[] = {GL_NEVER,   GL_LESS,		GL_EQUAL,  GL_LEQUAL,
										   GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
			static const GLenum ops[] = {GL_KEEP, GL_ZERO,	 GL_REPLACE,   GL_INCR,
										 GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP};
			glEnable(GL_STENCIL_TEST);
			glStencilFunc(funcs[clamp((int)s.pipeline.stencilFunc, 0, 7)], s.pipeline.stencilReference,
						  s.pipeline.stencilMask);
			glStencilOp(ops[clamp((int)s.pipeline.stencilFail, 0, 7)],
						ops[clamp((int)s.pipeline.stencilDepthFail, 0, 7)],
						ops[clamp((int)s.pipeline.stencilPass, 0, 7)]);
			glStencilMask(s.pipeline.stencilWriteMask);
		}
		else
			glDisable(GL_STENCIL_TEST);
	}
	RenderPassDesc_t pass = {};
	RenderDrawItem_t draw = {};
	SetPassViewport(pass);
	pass.m_nDrawCount = 1;
	draw.m_Pipeline.m_VertexShader = s_vs;
	draw.m_Pipeline.m_PixelShader = s_ps;
	draw.m_Pipeline.m_VertexLayout = s_layout;
	RenderPipelineKey_t &p = draw.m_Pipeline;
	p.m_bDepthTest = s.pipeline.depthTest;
	p.m_bDepthWrite = s.pipeline.depthWrite;
	p.m_DepthFunc = RENDER_CMP_LEQUAL;
	p.m_bColorWrite = s.pipeline.colorWrite;
	p.m_bAlphaWrite = s.pipeline.alphaWrite;
	p.m_bCullEnable = false;
	p.m_CullMode = RENDER_CULL_BACK;
	p.m_FillMode = RENDER_FILL_SOLID;
	p.m_bScissorEnable = s.scissorEnabled;
	p.m_bStencilEnable = s.pipeline.stencil;
	p.m_SrcBlend = RENDER_BLEND_SRC_ALPHA;
	p.m_DstBlend = RENDER_BLEND_ONE_MINUS_SRC_ALPHA;
	p.m_SrcBlendAlpha = RENDER_BLEND_ONE;
	p.m_DstBlendAlpha = RENDER_BLEND_ONE_MINUS_SRC_ALPHA;
	if (mat)
	{
		p.m_bBlendEnable = mat->IsTranslucent();
		p.m_bDepthWrite = !p.m_bBlendEnable && !mat->GetMaterialVarFlag(MATERIAL_VAR_IGNOREZ);
		p.m_bDepthTest = !mat->GetMaterialVarFlag(MATERIAL_VAR_IGNOREZ);
		if (mat->GetMaterialVarFlag(MATERIAL_VAR_ADDITIVE))
		{
			p.m_bBlendEnable = true;
			p.m_SrcBlend = RENDER_BLEND_SRC_ALPHA;
			p.m_DstBlend = RENDER_BLEND_ONE;
			p.m_bDepthWrite = false;
		}
		constants.parameters[1] =
			(vertexLit || mesh.m_pColorVertices || mat->GetMaterialVarFlag(MATERIAL_VAR_VERTEXCOLOR)) ? 1.f : 0.f;
		constants.parameters[3] = mat->GetMaterialVarFlag(MATERIAL_VAR_VERTEXALPHA) ? 1.f : 0.f;
		if (mat->IsAlphaTested())
		{
			bool found = false;
			IMaterialVar *ref = mat->FindVar("$alphatestreference", &found, false);
			constants.parameters[0] = found ? ref->GetFloatValue() : 0.5f;
		}
		float modulation[3];
		mat->GetColorModulation(&modulation[0], &modulation[1], &modulation[2]);
		for (int c = 0; c < 3; ++c)
			constants.color[c] *= modulation[c];
		constants.color[3] *= mat->GetAlphaModulation();
		bool found = false;
		IMaterialVar *transform = mat->FindVar("$basetexturetransform", &found, false);
		if (found && transform->GetType() == MATERIAL_VAR_TYPE_MATRIX)
		{
			const VMatrix &m = transform->GetMatrixValue();
			for (int c = 0; c < 4; ++c)
			{
				constants.uvS[c] = m[0][c];
				constants.uvT[c] = m[1][c];
			}
		}
	}
	if (s.passActive && s.Snapshot(s.currentSnapshot))
	{
		p.m_bDepthTest = s.pipeline.depthTest;
		p.m_bDepthWrite = s.pipeline.depthWrite;
		p.m_DepthFunc = DepthFunction(s.pipeline.depthFunc);
		p.m_bBlendEnable = s.pipeline.blend;
		p.m_bSeparateAlphaBlend = s.pipeline.separateAlphaBlend;
		p.m_SrcBlend = BlendFactor(s.pipeline.srcBlend);
		p.m_DstBlend = BlendFactor(s.pipeline.dstBlend);
		p.m_SrcBlendAlpha = BlendFactor(s.pipeline.srcAlphaBlend);
		p.m_DstBlendAlpha = BlendFactor(s.pipeline.dstAlphaBlend);
		p.m_BlendOp = (RenderBlendOp_t)s.pipeline.blendOp;
		p.m_BlendOpAlpha = (RenderBlendOp_t)s.pipeline.alphaBlendOp;
		p.m_bCullEnable = s.pipeline.cull;
		p.m_bDepthBias = s.pipeline.polygonOffset != SHADER_POLYOFFSET_DISABLE;
		p.m_bSRGBWrite = s.pipeline.srgbWrite;
		p.m_bAlphaToCoverage = s.pipeline.alphaToCoverage;
	}
	// Scene output is encoded by the native shader; UI atlas bytes pass through.
	p.m_bSRGBWrite = false;
	p.m_CullMode = s.cullMode == MATERIAL_CULLMODE_CW ? RENDER_CULL_FRONT : RENDER_CULL_BACK;
	if (mat && mat->GetMaterialVarFlag(MATERIAL_VAR_NOCULL))
		p.m_bCullEnable = false;
	p.m_FillMode =
		(s.pipeline.polygonMode[0] == SHADER_POLYMODE_LINE || (mat && mat->GetMaterialVarFlag(MATERIAL_VAR_WIREFRAME)))
			? RENDER_FILL_WIREFRAME
			: RENDER_FILL_SOLID;
	if (mat && mat->GetMaterialVarFlag(MATERIAL_VAR_DECAL))
		p.m_bDepthBias = true;
	if (s.overrideDepth)
		p.m_bDepthWrite = s.overriddenDepthWrite;
	if (s.overrideAlphaWrite)
		p.m_bAlphaWrite = s.overriddenAlphaWrite;
	if (s.overrideColorWrite)
		p.m_bColorWrite = s.overriddenColorWrite;
	if (s.forceDepthEquals)
		p.m_DepthFunc = RENDER_CMP_EQUAL;
	draw.m_PrimitiveType = mesh.m_PrimitiveType == MATERIAL_TRIANGLE_STRIP ? RENDER_PRIM_TRIANGLE_STRIP
						   : mesh.m_PrimitiveType == MATERIAL_LINES		   ? RENDER_PRIM_LINES
						   : mesh.m_PrimitiveType == MATERIAL_LINE_STRIP   ? RENDER_PRIM_LINE_STRIP
						   : mesh.m_PrimitiveType == MATERIAL_POINTS	   ? RENDER_PRIM_POINTS
																		   : RENDER_PRIM_TRIANGLES;
	draw.m_IndexBuffer = s_ib;
	draw.m_nIndexCount = mesh.m_nDrawIndexCount;
	draw.m_nFirstIndex = s_batchIndices.size();
	draw.m_nBaseVertex = s_batchVertices.size();
	draw.m_nVertexStreamCount = 1;
	draw.m_nFirstBinding = s_batchBindings.size();
	draw.m_nBindingCount = 2;
	const size_t constantOffset =
		(s_batchConstants.size() + s_constantAlignment - 1) / s_constantAlignment * s_constantAlignment;
	s_batchConstants.resize(constantOffset + sizeof(constants));
	memcpy(s_batchConstants.data() + constantOffset, &constants, sizeof(constants));
	draw.m_nFirstPushConstant = constantOffset;
	draw.m_nPushConstantBytes = sizeof(constants);
	pass.m_nFirstDraw = s_batchDraws.size();
	pass.m_nDrawCount = 1;
	s_batchVertices.insert(s_batchVertices.end(), vertices.begin(), vertices.end());
	for (int index = 0; index < mesh.m_nDrawIndexCount; ++index)
		s_batchIndices.push_back(mesh.m_pIndices[mesh.m_nFirstIndex + index] - firstVertex);
	s_batchBindings.insert(s_batchBindings.end(), bindings, bindings + 2);
	s_batchPasses.push_back(pass);
	s_batchDraws.push_back(draw);
	++s_frameDraws;
}
