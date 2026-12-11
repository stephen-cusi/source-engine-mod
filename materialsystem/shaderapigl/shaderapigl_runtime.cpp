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
#include "shaderapigl_shaderpack.h"

extern IShaderUtil *g_pShaderUtil;
static IRenderDevice *s_device;
static int s_width = 1024, s_height = 768;
static RenderHandle_t s_vs, s_ps, s_layout, s_vb, s_ib, s_white;
// Shader packs: <game>/addons/<pack>/ may replace the material program.  These
// handles stay invalid when no pack is active or a pack stage failed to build,
// and GL46_SelectShaderProgram falls back to the built-in pair per stage.
static RenderHandle_t s_packVs, s_packPs;
static bool s_bShaderPackActive = false;
// Per-material-shader programs, keyed by IMaterial::GetShaderName().  A failed
// entry is cached too, so a broken pack does not retry a compile every draw.
struct ShaderPackProgram_t
{
	char m_Name[128];
	RenderHandle_t m_Vertex;
	RenderHandle_t m_Fragment;
	bool m_bResolved;
};
static std::vector<ShaderPackProgram_t> s_packMaterialPrograms;
// Every stage actually compiled from a pack, de-duplicated by source text.  A
// pack typically ships one identical pair per material shader as a template, so
// without this the renderer would link one GL program per shader name and lose
// the draw batching that identical pipelines would otherwise allow.
struct ShaderPackSource_t
{
	RenderShaderStage_t m_Stage;
	const char *m_pSource;
	RenderHandle_t m_Handle;
};
static std::vector<ShaderPackSource_t> s_packSourceShaders;

static ConVar mat_shaderpack(
	"mat_shaderpack", "", FCVAR_ARCHIVE,
	"Shader pack folder under <game>/addons to use. Empty picks the first installed pack; \"off\" disables packs.");
static ConVar mat_shaderpack_autoreload(
	"mat_shaderpack_autoreload", "1", 0,
	"Reload the addon shader pack automatically when its GLSL files change on disk.");
static void GL46_ReloadShaderPack_f();
static void GL46_PollShaderPackHotReload();
static ConCommand mat_shaderpack_reload(
	"mat_shaderpack_reload", GL46_ReloadShaderPack_f, "Reload the addons shader pack from disk.");
// Pack name applied by the last load, so an edit to mat_shaderpack triggers one
// reload instead of one per poll.  A pack that fails to load is still recorded,
// which keeps a bad name from retrying forever.
static char s_lastRequestedPack[128] = {};
static double s_lastShaderPackPoll = 0;
static float s_clear[4] = {0, 0, 0, 1};
static const unsigned s_maxVertices = 131072, s_maxIndices = 524288;
struct NativeVertex
{
	float position[3], normal[3], uv[2], lightUV[2], color[4];
};
struct DrawConstants
{
	float mvp[16], model[16], color[4], parameters[4], uvS[4], uvT[4], lighting[4], extra[4];
	// Integer-HDR output state: x = linear tone-map scale, y = HDR active flag.
	float toneMapping[4];
	// Flashlight: shadow-map projection matrix plus spot/atten constants.
	float worldToShadow[16];
	float flashlightPos[4], flashlightColor[4], flashlightAtten[4], flashlightFlags[4], flashlightNoise[4];
	// Vertex lighting state for the vertex shader: six ambient-cube faces and
	// four local lights, five vec4 per light.
	float ambient[6][4];
	float lights[20][4];
};
// Mirrored from CShaderAPIGL (SetHDREnabled / SetToneMappingScaleLinear) so
// draw recording never reaches back into the shader API object.
static bool s_bHDREnabled = false;
static float s_flToneMappingScale = 1.0f;
void GL46_SetHDRState(bool bEnabled, float toneMappingScale)
{
	s_bHDREnabled = bEnabled;
	s_flToneMappingScale = toneMappingScale > 0.0f ? toneMappingScale : 1.0f;
}
static GL46FlashlightState_t s_flashlight;
void GL46_SetFlashlightState(const GL46FlashlightState_t &state) { s_flashlight = state; }
// Draws retain their own vertex/index/constant slices until an ordering boundary.
static std::vector<NativeVertex> s_batchVertices;
static std::vector<unsigned short> s_batchIndices;
// The pools are allocated once and filled by index: resizing per draw would
// zero-fill every vertex again (tens of megabytes per frame here).
static size_t s_batchVertexCount = 0;
static size_t s_batchIndexCount = 0;
static std::vector<RenderDrawItem_t> s_batchDraws;
static std::vector<RenderPassDesc_t> s_batchPasses;
static std::vector<RenderBinding_t> s_batchBindings;
static std::vector<uint8> s_batchConstants;
static uint32 s_batchState[16] = {};
static bool s_batchStateValid = false;
static unsigned s_constantAlignment = 256;
static double s_lastReport = 0;
// Per-frame cost accounting. The counters are reset in Present, so the report
// below always describes one frame, not a window.
static double s_drawCpu = 0, s_flushCpu = 0, s_convertCpu = 0, s_bindCpu = 0;
static uint64 s_reportFrames = 0;
// Window totals for the one-line average report.
static uint64 s_windowDraws = 0, s_windowVerts = 0, s_windowSubmits = 0, s_windowBytes = 0;
static uint64 s_windowFastVerts = 0, s_windowGenericVerts = 0;

void GL46_InvalidateBatchState() { s_batchStateValid = false; }
void GL46_FlushDraws()
{
	if (!s_device || s_batchDraws.empty())
		return;
	if (s_batchVertexCount == 0 || s_batchIndexCount == 0)
	{
		// A batch is only ever published complete.  Never hand the device an
		// upload-less frame: it would reject the whole submission.
		static double s_lastIncomplete = 0;
		const double now = Plat_FloatTime();
		if (now - s_lastIncomplete > 2.0)
		{
			Warning("[shaderapigl] incomplete batch dropped (draws=%u verts=%u indices=%u)\n",
					(unsigned)s_batchDraws.size(), (unsigned)s_batchVertexCount, (unsigned)s_batchIndexCount);
			s_lastIncomplete = now;
		}
		s_batchDraws.clear();
		s_batchPasses.clear();
		s_batchBindings.clear();
		s_batchConstants.clear();
		return;
	}
	RenderFrame_t frame = {};
	RenderVertexStream_t stream = {};
	stream.m_Handle = s_vb;
	stream.m_nStride = sizeof(NativeVertex);
	RenderUpload_t uploads[2] = {};
	uploads[0].m_Target = s_vb;
	uploads[0].m_pData = s_batchVertices.data();
	uploads[0].m_nDataSize = (uint32)(s_batchVertexCount * sizeof(NativeVertex));
	uploads[1].m_Target = s_ib;
	uploads[1].m_pData = s_batchIndices.data();
	uploads[1].m_nDataSize = (uint32)(s_batchIndexCount * sizeof(unsigned short));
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
	const double flFlushStart = Plat_FloatTime();
	s_device->BeginFrame(frame);
	s_device->RenderFrame(frame);
	s_device->EndFrame(frame);
	s_flushCpu += Plat_FloatTime() - flFlushStart;
	++s_windowSubmits;
	s_windowBytes += uploads[0].m_nDataSize + uploads[1].m_nDataSize + frame.m_nPushConstantBytes;
	s_batchVertexCount = s_batchIndexCount = 0;
	s_batchDraws.clear();
	s_batchPasses.clear();
	s_batchBindings.clear();
	s_batchConstants.clear();
}
void GL46_PresentFrame()
{
	const double flPresent = Plat_FloatTime();
	GL46_FlushDraws();
	if (glFlush)
		glFlush();
	GL46_PollShaderPackHotReload();
	++s_reportFrames;
	const double now = flPresent;
	if (now - s_lastReport > 5.0)
	{
		const double flElapsed = now - s_lastReport;
		const double fps = s_reportFrames > 0 ? s_reportFrames / flElapsed : 0.0;
		if (s_reportFrames > 0)
		{
			Msg("[shaderapigl] fps=%.1f perframe: draws=%.0f verts=%.0f subs=%.1f upload=%.2fMiB | "
				"cpu draw=%.2fms conv=%.2fms bind=%.2fms flush=%.2fms | fast verts=%.0f%%\n",
				fps, (double)s_windowDraws / s_reportFrames, (double)s_windowVerts / s_reportFrames,
				(double)s_windowSubmits / s_reportFrames,
				(double)s_windowBytes / s_reportFrames / (1024.0 * 1024.0), s_drawCpu * 1000.0 / s_reportFrames,
				s_convertCpu * 1000.0 / s_reportFrames, s_bindCpu * 1000.0 / s_reportFrames,
				s_flushCpu * 1000.0 / s_reportFrames,
				s_windowVerts ? 100.0 * s_windowFastVerts / s_windowVerts : 0.0);
			uint64 created = 0, textureBytes = 0;
			double decodeMs = 0, uploadMs = 0;
			GL46_GetTextureLoadStats(created, textureBytes, decodeMs, uploadMs);
			static uint64 s_lastReportCreated = 0;
			// Only while textures are actually being streamed in: this is the
			// load-time measurement, and silence during play is deliberate.
			if (created != s_lastReportCreated)
			{
				s_lastReportCreated = created;
				Msg("[shaderapigl] textures total: created=%llu %.1f MiB decode=%.0fms upload=%.0fms\n",
					(unsigned long long)created, textureBytes / (1024.0 * 1024.0), decodeMs, uploadMs);
			}
		}
		s_lastReport = now;
		s_drawCpu = s_flushCpu = s_convertCpu = s_bindCpu = 0;
		s_reportFrames = 0;
		s_windowDraws = s_windowVerts = s_windowSubmits = s_windowBytes = 0;
		s_windowFastVerts = s_windowGenericVerts = 0;
	}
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

//-----------------------------------------------------------------------------
// Shader packs
//-----------------------------------------------------------------------------
static RenderHandle_t MakeShaderNamed(const char *code, RenderShaderStage_t stage, const char *pDebugName)
{
	RenderShaderDesc_t d = {};
	d.m_pDebugName = pDebugName;
	d.m_pCode = code;
	d.m_nCodeSize = (uint32)strlen(code);
	d.m_Language = RENDER_SHADER_LANG_GLSL_SOURCE;
	d.m_Stage = stage;
	return s_device->CreateShader(d);
}

static void GL46_DestroyShaderPackPrograms()
{
	if (s_device)
	{
		// Handles are de-duplicated by source text, so each one is released once
		// here rather than once per material entry that points at it.
		for (size_t i = 0; i < s_packSourceShaders.size(); ++i)
			if (RenderHandle_IsValid(s_packSourceShaders[i].m_Handle))
				s_device->Destroy(s_packSourceShaders[i].m_Handle);
	}
	s_packVs = s_packPs = RenderHandle_Invalid();
	s_packSourceShaders.clear();
	s_packMaterialPrograms.clear();
}

// Compiles a pack stage once per distinct source text.  Identical files (the
// usual case for an example pack that mirrors the built-in program under every
// material name) therefore share one shader handle, one GL program and one
// pipeline, which keeps batching intact.
static RenderHandle_t GL46_GetOrCreatePackShader(RenderShaderStage_t stage, const char *pSource,
												 const char *pDebugName)
{
	for (size_t i = 0; i < s_packSourceShaders.size(); ++i)
	{
		if (s_packSourceShaders[i].m_Stage == stage && !strcmp(s_packSourceShaders[i].m_pSource, pSource))
			return s_packSourceShaders[i].m_Handle;
	}
	ShaderPackSource_t entry = {};
	entry.m_Stage = stage;
	entry.m_pSource = pSource;
	entry.m_Handle = MakeShaderNamed(pSource, stage, pDebugName);
	s_packSourceShaders.push_back(entry);
	return entry.m_Handle;
}

static int GL46_FindShaderPackProgram(const char *pShaderName);

// Loads the pack from disk and builds whatever programs it provides.  A stage
// that fails to compile is simply left invalid, which keeps the built-in stage.
static void GL46_BuildShaderPackPrograms()
{
	GL46_DestroyShaderPackPrograms();
	s_bShaderPackActive = false;
	if (!s_device)
		return;
	if (!GL46_ShaderPack_Load(mat_shaderpack.GetString()))
		return;
	s_bShaderPackActive = true;
	GL46ShaderPackProgram_t program;
	if (GL46_ShaderPack_GetGlobalProgram(program))
	{
		if (program.m_pVertex)
			s_packVs = GL46_GetOrCreatePackShader(RENDER_SHADER_STAGE_VERTEX, program.m_pVertex,
												 "addon shader pack vs");
		if (program.m_pFragment)
			s_packPs = GL46_GetOrCreatePackShader(RENDER_SHADER_STAGE_PIXEL, program.m_pFragment,
												 "addon shader pack ps");
		if (RenderHandle_IsValid(s_packVs) || RenderHandle_IsValid(s_packPs))
		{
			Msg("[shaderapigl] shader pack '%s': material.vert %s, material.frag %s\n", GL46_ShaderPack_GetName(),
				RenderHandle_IsValid(s_packVs) ? "ok" : "built-in", RenderHandle_IsValid(s_packPs) ? "ok" : "built-in");
		}
		else
			Warning("[shaderapigl] shader pack '%s' failed to compile; using built-in shaders\n",
					GL46_ShaderPack_GetName());
	}
	// Resolve every per-material entry now.  An example pack mirrors the built-in
	// program under each shader name, so this is where identical sources collapse
	// onto a single program before any draw depends on it.
	const int materialCount = GL46_ShaderPack_GetMaterialCount();
	for (int i = 0; i < materialCount; ++i)
	{
		const char *pName = GL46_ShaderPack_GetMaterialName(i);
		if (pName)
			GL46_FindShaderPackProgram(pName);
	}
	if (materialCount > 0)
		Msg("[shaderapigl] shader pack '%s': %d material override(s) resolved into %u distinct stage source(s)\n",
			GL46_ShaderPack_GetName(), materialCount, (unsigned)s_packSourceShaders.size());
}

static int GL46_FindShaderPackProgram(const char *pShaderName)
{
	if (!s_bShaderPackActive || !pShaderName || !pShaderName[0])
		return -1;
	for (size_t i = 0; i < s_packMaterialPrograms.size(); ++i)
		if (!V_stricmp(s_packMaterialPrograms[i].m_Name, pShaderName))
			return (int)i;

	GL46ShaderPackProgram_t program;
	if (!GL46_ShaderPack_GetMaterialProgram(pShaderName, program))
		return -1;

	ShaderPackProgram_t entry = {};
	V_strncpy(entry.m_Name, pShaderName, sizeof(entry.m_Name));
	entry.m_bResolved = true;
	if (program.m_pVertex)
		entry.m_Vertex = GL46_GetOrCreatePackShader(RENDER_SHADER_STAGE_VERTEX, program.m_pVertex, "addon material vs");
	if (program.m_pFragment)
		entry.m_Fragment = GL46_GetOrCreatePackShader(RENDER_SHADER_STAGE_PIXEL, program.m_pFragment,
													  "addon material ps");
	s_packMaterialPrograms.push_back(entry);
	return (int)s_packMaterialPrograms.size() - 1;
}

static void GL46_SelectShaderProgram(IMaterial *pMaterial, RenderHandle_t &vertexShader, RenderHandle_t &pixelShader)
{
	if (!s_bShaderPackActive)
		return;
	const int index = GL46_FindShaderPackProgram(pMaterial ? pMaterial->GetShaderName() : NULL);
	if (index >= 0)
	{
		if (RenderHandle_IsValid(s_packMaterialPrograms[index].m_Vertex))
			vertexShader = s_packMaterialPrograms[index].m_Vertex;
		if (RenderHandle_IsValid(s_packMaterialPrograms[index].m_Fragment))
			pixelShader = s_packMaterialPrograms[index].m_Fragment;
		return;
	}
	// No per-material entry: fall back to the pack's whole-program override.
	if (RenderHandle_IsValid(s_packVs))
		vertexShader = s_packVs;
	if (RenderHandle_IsValid(s_packPs))
		pixelShader = s_packPs;
}

static void GL46_ReloadShaderPack_f()
{
	if (!s_device)
		return;
	// Programs are part of the pipeline key, so nothing may be in flight.
	GL46_FlushDraws();
	GL46_BuildShaderPackPrograms();
	if (!s_bShaderPackActive)
		Msg("[shaderapigl] no shader pack active; built-in shaders in use\n");
}

// Called once per presented frame: notices edits to the pack's GLSL files (or a
// change to mat_shaderpack) and rebuilds at this frame boundary, where no batch
// is in flight.  Content is hashed at ~2 Hz, which is far cheaper than the
// frame itself and immune to same-second saves of identical size.
static void GL46_PollShaderPackHotReload()
{
	if (!s_device)
		return;
	const double now = Plat_FloatTime();
	if (now - s_lastShaderPackPoll < 0.5)
		return;
	s_lastShaderPackPoll = now;

	const char *requested = mat_shaderpack.GetString();
	bool changed = V_stricmp(requested, s_lastRequestedPack) != 0;
	if (!changed && mat_shaderpack_autoreload.GetInt() && GL46_ShaderPack_PollChanged())
		changed = true;
	if (!changed)
		return;

	V_strncpy(s_lastRequestedPack, requested, sizeof(s_lastRequestedPack));
	GL46_ReloadShaderPack_f();
	if (s_bShaderPackActive)
		Msg("[shaderapigl] shader pack '%s' hot-reloaded from disk\n", GL46_ShaderPack_GetName());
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
	s_batchVertices.resize(s_maxVertices);
	s_batchIndices.resize(s_maxIndices);
	s_batchDraws.reserve(2048);
	s_batchPasses.reserve(2048);
	s_batchBindings.reserve(4096);
	s_batchConstants.reserve(1024 * 1024);
	const char *vs = R"GLSL(#version 460 core
layout(location=0) in vec3 position; layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv; layout(location=3) in vec2 lightUV; layout(location=4) in vec4 color;
layout(std140,binding=15) uniform DrawData { mat4 mvp; mat4 model; vec4 modulation; vec4 parameters; vec4 uvS; vec4 uvT; vec4 lighting; vec4 extra; vec4 toneMapping; mat4 worldToShadow; vec4 flashlightPos; vec4 flashlightColor; vec4 flashlightAtten; vec4 flashlightFlags; vec4 flashlightNoise; vec4 ambient[6]; vec4 lights[20]; };
out vec2 texUV; out vec2 lmUV; out vec4 vertexColor; out vec3 worldPosW; out vec3 worldNormalW;
vec3 ComputeLighting(vec3 normalIn, vec3 vertexRGB)
{
	vec3 n = mat3(model) * normalIn;
	float len = length(n);
	if (len > 0.0) n /= len;
	vec3 result = vec3(0.0);
	for (int axis = 0; axis < 3; ++axis)
	{
		int face = axis * 2 + (n[axis] < 0.0 ? 1 : 0);
		result += ambient[face].rgb * n[axis] * n[axis];
	}
	if (extra.y > 0.5)
		result = pow(max(vertexRGB * 2.0, vec3(0.0)), vec3(2.2));
	vec3 worldPos = (model * vec4(position, 1.0)).xyz;
	for (int i = 0; i < 4; ++i)
	{
		vec4 a = lights[i * 5 + 0];
		if (a.x < 0.5) continue;
		vec4 b = lights[i * 5 + 1];
		vec4 c = lights[i * 5 + 2];
		vec4 d = lights[i * 5 + 3];
		vec4 e = lights[i * 5 + 4];
		bool directional = (a.x > 1.5 && a.x < 2.5);
		vec3 direction = directional ? -c.xyz : (b.xyz - worldPos);
		float dist = length(direction);
		if (dist > 0.0) direction /= dist;
		float atten = 1.0;
		if (!directional)
		{
			if (a.y > 0.0 && dist > a.y) continue;
			float divisor = c.w + d.w * dist + e.w * dist * dist;
			atten = divisor > 0.0 ? 1.0 / divisor : 1.0;
		}
		if (a.x > 2.5)
		{
			float cone = -dot(direction, c.xyz);
			if (cone <= a.w) continue;
			float scale = max(0.0001, a.z - a.w);
			atten *= pow(clamp((cone - a.w) / scale, 0.0, 1.0), max(0.0, b.w));
		}
		float diffuse = max(0.0, dot(direction, n));
		result += d.rgb * diffuse * atten;
	}
	return result;
}
void main(){ gl_Position=mvp*vec4(position,1); texUV=vec2(dot(vec4(uv,0,1),uvS),dot(vec4(uv,0,1),uvT)); lmUV=lightUV; vec4 c=color; if(extra.x>0.5)c.rgb=ComputeLighting(normal,color.rgb); vertexColor=c; worldPosW=(model*vec4(position,1)).xyz; worldNormalW=mat3(model)*normal; }
)GLSL";
	const char *ps = R"GLSL(#version 460 core
layout(binding=0) uniform sampler2D baseTexture; layout(binding=1) uniform sampler2D lightmapTexture;
layout(binding=2) uniform sampler2D flashlightTexture; layout(binding=3) uniform sampler2D shadowDepthTexture; layout(binding=4) uniform sampler2D shadowNoiseTexture;
layout(std140,binding=15) uniform DrawData { mat4 mvp; mat4 model; vec4 modulation; vec4 parameters; vec4 uvS; vec4 uvT; vec4 lighting; vec4 extra; vec4 toneMapping; mat4 worldToShadow; vec4 flashlightPos; vec4 flashlightColor; vec4 flashlightAtten; vec4 flashlightFlags; vec4 flashlightNoise; vec4 ambient[6]; vec4 lights[20]; };
in vec2 texUV; in vec2 lmUV; in vec4 vertexColor; in vec3 worldPosW; in vec3 worldNormalW; layout(location=0) out vec4 fragment;
vec3 encodeSRGB(vec3 linearColor){ vec3 x=max(linearColor,vec3(0)); return mix(12.92*x,1.055*pow(x,vec3(1.0/2.4))-0.055,step(vec3(0.0031308),x)); }
// Poisson disc from common_flashlight_fxc.h; the noise texture supplies a per
// screen-cell rotation so the 8-tap kernel does not band, mirroring the DX9
// ATI-vanilla (manual compare) path.
const vec2 poisson[8] = vec2[8](vec2(0.3475,0.0042),vec2(0.8806,0.3430),vec2(-0.0041,-0.6197),vec2(0.0472,0.4964),vec2(-0.3730,0.0874),vec2(-0.9217,-0.3177),vec2(-0.6289,0.7388),vec2(0.5744,-0.7741));
float FlashlightShadow(vec3 projCoords)
{
	float objDepth = min(projCoords.z, 0.99999) - flashlightNoise.z;
	vec2 noise = texture(shadowNoiseTexture, gl_FragCoord.xy*(1.0/32.0)+flashlightNoise.xy).xy*2.0-vec2(1.0);
	float scale = flashlightFlags.z;
	vec2 top = noise*scale;
	vec2 bottom = vec2(-noise.y,noise.x)*scale;
	float accum = 0.0;
	for (int i = 0; i < 8; ++i)
	{
		vec2 tap = vec2(dot(top,poisson[i]),dot(bottom,poisson[i])) + projCoords.xy;
		accum += texture(shadowDepthTexture,tap).r > objDepth ? 1.0 : 0.0;
	}
	return accum/8.0;
}
vec3 FlashlightLighting(vec3 worldPos, vec3 worldNormal, vec3 albedo)
{
	if (flashlightFlags.x < 0.5) return vec3(0.0);
	vec4 proj = worldToShadow*vec4(worldPos,1.0);
	vec3 p = proj.xyz/proj.w;
	if (p.x<0.0||p.x>1.0||p.y<0.0||p.y>1.0||p.z<0.0||p.z>1.0) return vec3(0.0);
	vec3 spot = texture(flashlightTexture,p.xy).rgb;
	vec3 delta = flashlightPos.xyz-worldPos;
	float dist = length(delta);
	vec3 L = delta/max(dist,1e-5);
	// RemapValClamped(dist, farZ, 0.6*farZ, 0, 1): fade the light out near the far plane.
	float endFalloff = clamp((flashlightAtten.w-dist)/(0.4*flashlightAtten.w+1e-6),0.0,1.0);
	float inv = 1.0/max(dist,1e-5);
	float atten = clamp(flashlightAtten.x+flashlightAtten.y*inv+flashlightAtten.z*inv*inv,0.0,1.0);
	float lambert = clamp(dot(L,normalize(worldNormal)),0.0,1.0);
	float shadow = 1.0;
	if (flashlightFlags.y > 0.5)
	{
		float filtered = FlashlightShadow(p);
		float blended = mix(filtered,1.0,flashlightFlags.w);
		shadow = clamp(mix(blended,filtered,atten),0.0,1.0);
	}
	return albedo*spot*flashlightColor.rgb*(atten*lambert*endFalloff*shadow);
}
void main(){ vec2 baseUV=texUV; if(lighting.z>0.5)baseUV.y=1.0-baseUV.y; vec4 c=texture(baseTexture,baseUV)*modulation; vec3 albedo=c.rgb; c.rgb*=mix(vec3(1),vertexColor.rgb,parameters.y); c.a*=mix(1.0,vertexColor.a,parameters.w); if(parameters.z>0.5)c.rgb*=texture(lightmapTexture,lmUV).rgb*lighting.x; if(parameters.x>=0 && c.a<parameters.x)discard; if(flashlightFlags.x>0.5 && (parameters.z>0.5 || extra.x>0.5)) c.rgb+=FlashlightLighting(worldPosW,worldNormalW,albedo); if(toneMapping.y>0.5)c.rgb*=toneMapping.x; if(lighting.y>0.5)c.rgb=encodeSRGB(c.rgb); fragment=c; }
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
	// Optional addon shader pack: replaces the material program when present.
	GL46_BuildShaderPackPrograms();
	V_strncpy(s_lastRequestedPack, mat_shaderpack.GetString(), sizeof(s_lastRequestedPack));
	return RenderHandle_IsValid(s_vs) && RenderHandle_IsValid(s_ps) && RenderHandle_IsValid(s_layout) &&
		   RenderHandle_IsValid(s_vb) && RenderHandle_IsValid(s_ib) && RenderHandle_IsValid(s_white);
}
void GL46_ShutdownRenderer()
{
	if (s_device)
	{
		GL46_FlushDraws();
		GL46_DestroyShaderPackPrograms();
		GL46_ShaderPack_Shutdown();
		s_bShaderPackActive = false;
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
static RenderBinding_t MaterialTexture(IMaterial *material, const char *name, int slot, bool *srgb = NULL,
									   ShaderAPITextureHandle_t *handleOut = NULL)
{
	if (srgb)
		*srgb = false;
	if (handleOut)
		*handleOut = 0;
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
				if (handleOut)
					*handleOut = handle;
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
		ShaderAPITextureHandle_t bound = GL46_GetBoundTexture(slot);
		RenderBinding_t b = GL46_GetTextureBinding(slot);
		if (srgb)
			*srgb = GL46_BoundTextureIsSRGB(slot);
		if (handleOut)
			*handleOut = bound;
		if (RenderHandle_IsValid(b.m_Handle))
			return b;
	}
	return WhiteBinding(slot);
}
static const float *Attribute(const void *data, int stride, int vertex)
{
	return (const float *)((const unsigned char *)data + stride * vertex);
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
// Scissor, stencil and depth range live outside the v1 packet, so a change must
// be preceded by a submission: the draws already batched were recorded with the
// old values.  This must only run before a draw is appended; a mid-record flush
// would clear the batch and leave the draw's offsets dangling.
static void ApplyPendingStateChanges()
{
	GL46State &s = GL46_GetState();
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
	if (s_batchStateValid && !memcmp(stateKey, s_batchState, sizeof(stateKey)))
		return;
	GL46_FlushDraws();
	memcpy(s_batchState, stateKey, sizeof(stateKey));
	s_batchStateValid = true;
	glDepthRange(minZ, maxZ);
	if (s.scissorEnabled)
		glScissor(s.scissorRect[0], targetH - s.scissorRect[3], MAX(0, s.scissorRect[2] - s.scissorRect[0]),
				  MAX(0, s.scissorRect[3] - s.scissorRect[1]));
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
static bool SameRenderBinding(const RenderBinding_t &a, const RenderBinding_t &b)
{
	return RenderHandle_Equals(a.m_Handle, b.m_Handle) && a.m_nOffset == b.m_nOffset && a.m_nSize == b.m_nSize &&
		a.m_nSlot == b.m_nSlot && a.m_StageMask == b.m_StageMask && a.m_Type == b.m_Type &&
		a.m_nFilter == b.m_nFilter && a.m_nWrapU == b.m_nWrapU && a.m_nWrapV == b.m_nWrapV &&
		a.m_nWrapW == b.m_nWrapW && a.m_nAniso == b.m_nAniso && a.m_flLodBias == b.m_flLodBias &&
		memcmp(a.m_flBorderColor, b.m_flBorderColor, sizeof(a.m_flBorderColor)) == 0;
}
static bool SamePassTarget(const RenderPassDesc_t &a, const RenderPassDesc_t &b)
{
	if (a.m_nColorTargetCount != b.m_nColorTargetCount || a.m_nPassFlags != b.m_nPassFlags ||
		a.m_nX != b.m_nX || a.m_nY != b.m_nY || a.m_nWidth != b.m_nWidth || a.m_nHeight != b.m_nHeight ||
		!RenderHandle_Equals(a.m_DepthTarget, b.m_DepthTarget))
		return false;
	for (int i = 0; i < RD_MAX_COLOR_TARGETS; ++i)
		if (!RenderHandle_Equals(a.m_ColorTargets[i], b.m_ColorTargets[i]))
			return false;
	return true;
}
void GL46_DrawMesh(const GL46MeshData &mesh)
{
	if (!s_device || mesh.m_nVertexCount <= 0 || mesh.m_nDrawIndexCount <= 0)
		return;
	const double flDrawStart = Plat_FloatTime();
	const double flFlushBefore = s_flushCpu;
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
	// Native state belongs to the submission boundary, so settle it before this
	// draw publishes any vertices or indices into the batch.
	ApplyPendingStateChanges();
	if (s_batchVertexCount + (size_t)vertexCount > s_maxVertices ||
		s_batchIndexCount + (size_t)mesh.m_nDrawIndexCount > s_maxIndices ||
		s_batchConstants.size() + s_constantAlignment + sizeof(DrawConstants) > 4 * 1024 * 1024)
		GL46_FlushDraws();
	const VertexDesc_t &d = mesh.m_VertexDesc;
	const bool hasNormal = (mesh.m_VertexFormat & VERTEX_NORMAL) != 0;
	const bool hasColor = (mesh.m_VertexFormat & VERTEX_COLOR) != 0;
	const bool compressed = CompressionType(mesh.m_VertexFormat) != VERTEX_COMPRESSION_NONE;
	const bool hasUV = TexCoordSize(0, mesh.m_VertexFormat) >= 2;
	const bool hasLightUV = TexCoordSize(1, mesh.m_VertexFormat) >= 2;
	const bool hasBones = s.numBoneWeights > 0 && (mesh.m_VertexFormat & VERTEX_BONE_INDEX) && s.numBones > 0;
	const bool hasFlex = mesh.m_pFlexVertices != NULL && mesh.m_FlexDesc.m_VertexSize_Position > 0;
	const bool hasColorMesh = mesh.m_pColorVertices != NULL;
	bool vertexLit = mat && mat->GetShaderName() &&
					 (V_stristr(mat->GetShaderName(), "VertexLit") || V_stristr(mat->GetShaderName(), "Skin"));
	// Convert straight into the batch: a temporary copy would touch the same
	// vertex bytes twice for no benefit.  The pools never shrink, so only the
	// used range is published.
	const size_t vertexBase = s_batchVertexCount;
	const size_t indexBase = s_batchIndexCount;
	s_batchVertexCount += (size_t)vertexCount;
	// The fragment shader never reads the normal; only CPU vertex lighting and
	// skinning need it, so ordinary world surfaces skip reading (and unpacking)
	// it entirely.
	const bool needNormal = hasNormal && (vertexLit || hasBones);
	const double flConvertStart = Plat_FloatTime();
	// Nothing in this path needs the normal (no CPU lighting, no skinning), so
	// compressed normals cost nothing here either.
	if (!hasBones && !hasFlex && !hasColor && !hasColorMesh && !vertexLit)
	{
		s_windowFastVerts += (uint64)vertexCount;
		// The common world-surface case: a plain attribute copy with no
		// per-vertex branching.
		NativeVertex *dst = &s_batchVertices[vertexBase];
		const unsigned char *position =
			(const unsigned char *)d.m_pPosition + (size_t)firstVertex * d.m_VertexSize_Position;
		const unsigned char *normal =
			needNormal ? (const unsigned char *)d.m_pNormal + (size_t)firstVertex * d.m_VertexSize_Normal : NULL;
		const unsigned char *uv = hasUV ? (const unsigned char *)d.m_pTexCoord[0] +
											  (size_t)firstVertex * d.m_VertexSize_TexCoord[0]
										: NULL;
		const unsigned char *lightUV = hasLightUV ? (const unsigned char *)d.m_pTexCoord[1] +
														(size_t)firstVertex * d.m_VertexSize_TexCoord[1]
												  : NULL;
		for (int i = 0; i < vertexCount; ++i, ++dst)
		{
			memcpy(dst->position, position, 12);
			position += d.m_VertexSize_Position;
			if (normal)
			{
				memcpy(dst->normal, normal, 12);
				normal += d.m_VertexSize_Normal;
			}
			else
			{
				dst->normal[0] = dst->normal[1] = 0;
				dst->normal[2] = 1;
			}
			if (uv)
			{
				memcpy(dst->uv, uv, 8);
				uv += d.m_VertexSize_TexCoord[0];
			}
			else
				dst->uv[0] = dst->uv[1] = 0;
			if (lightUV)
			{
				memcpy(dst->lightUV, lightUV, 8);
				lightUV += d.m_VertexSize_TexCoord[1];
			}
			else
				dst->lightUV[0] = dst->lightUV[1] = 0;
			dst->color[0] = dst->color[1] = dst->color[2] = dst->color[3] = 1;
		}
	}
	else
	{
		s_windowGenericVerts += (uint64)vertexCount;
		const int flexStride = mesh.m_FlexDesc.m_VertexSize_Position;
		const int flexOffset = flexStride > 0 ? mesh.m_nFlexOffsetInBytes / flexStride : 0;
		const int storedWeights = MIN(3, d.m_NumBoneWeights);
		for (int i = firstVertex; i <= lastVertex; ++i)
		{
			NativeVertex &v = s_batchVertices[vertexBase + (size_t)(i - firstVertex)];
			memcpy(v.position, Attribute(d.m_pPosition, d.m_VertexSize_Position, i), 12);
			v.normal[0] = v.normal[1] = 0;
			v.normal[2] = 1;
			if (needNormal)
			{
				const float *normal = Attribute(d.m_pNormal, d.m_VertexSize_Normal, i);
				if (!compressed)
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
			if (hasFlex && i + flexOffset < mesh.m_nFlexVertexCount)
			{
				const float *delta = Attribute((const unsigned char *)mesh.m_FlexDesc.m_pPosition + mesh.m_nFlexOffsetInBytes,
											   flexStride, i);
				for (int c = 0; c < 3; ++c)
					v.position[c] += delta[c];
			}
			if (hasBones)
			{
				const unsigned char *indices = d.m_pBoneMatrixIndex + (size_t)i * d.m_VertexSize_BoneMatrixIndex;
				float weights[4] = {1, 0, 0, 0};
				float sum = 0;
				if (storedWeights > 0)
				{
					const float *source = Attribute(d.m_pBoneWeight, d.m_VertexSize_BoneWeight, i);
					for (int j = 0; j < storedWeights; ++j)
					{
						weights[j] = compressed ? (((const short *)source)[j] + 1) / 32768.f : source[j];
						sum += weights[j];
					}
					weights[storedWeights] = MAX(0.f, 1.f - sum);
				}
				float skinned[3] = {}, skinnedNormal[3] = {};
				for (int j = 0; j <= storedWeights; ++j)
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
			if (hasUV)
				memcpy(v.uv, Attribute(d.m_pTexCoord[0], d.m_VertexSize_TexCoord[0], i), 8);
			else
				v.uv[0] = v.uv[1] = 0;
			if (hasLightUV)
				memcpy(v.lightUV, Attribute(d.m_pTexCoord[1], d.m_VertexSize_TexCoord[1], i), 8);
			else
				v.lightUV[0] = v.lightUV[1] = 0;
			const unsigned char *col = NULL;
			if (hasColor)
				col = d.m_pColor + (size_t)i * d.m_VertexSize_Color;
			if (hasColorMesh && i + mesh.m_nColorVertexOffset < mesh.m_nColorVertexCount)
				col = mesh.m_ColorDesc.m_pColor +
					  (size_t)(i + mesh.m_nColorVertexOffset) * mesh.m_ColorDesc.m_VertexSize_Color;
			if (col)
			{
				v.color[0] = col[2] / 255.f;
				v.color[1] = col[1] / 255.f;
				v.color[2] = col[0] / 255.f;
				v.color[3] = col[3] / 255.f;
			}
			else
				v.color[0] = v.color[1] = v.color[2] = v.color[3] = 1;
		}
	}
	s_convertCpu += Plat_FloatTime() - flConvertStart;
	const double flBindStart = Plat_FloatTime();
	DrawConstants constants = {};
	s.UpdateMVP();
	VMatrix drawMatrix = s.mvp;
	if (s.numBoneWeights > 0 && (mesh.m_VertexFormat & VERTEX_BONE_INDEX) && s.numBones > 0)
		drawMatrix = s.matrices[MATERIAL_PROJECTION].Tail() * s.matrices[MATERIAL_VIEW].Tail();
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c)
			constants.mvp[c * 4 + r] = drawMatrix[r][c];
	// Skinned vertices are already in world space, so the lighting model matrix
	// is identity for them and the model matrix for everything else.
	VMatrix lightingMatrix;
	lightingMatrix.Identity();
	if (!hasBones)
		lightingMatrix = s.matrices[MATERIAL_MODEL].Tail();
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c)
			constants.model[c * 4 + r] = lightingMatrix[r][c];
	if (vertexLit)
	{
		// Vertex lighting runs in the vertex shader; the CPU only forwards the
		// ambient cube and the four local light slots.
		constants.extra[0] = 1.0f;
		constants.extra[1] = hasColorMesh ? 1.0f : 0.0f;
		for (int face = 0; face < 6; ++face)
			for (int c = 0; c < 3; ++c)
				constants.ambient[face][c] = s.ambientCube[face][c];
		for (int i = 0; i < 4; ++i)
		{
			const LightDesc_t &light = s.lights[i];
			float *a = constants.lights[i * 5 + 0];
			a[0] = (float)light.m_Type;
			a[1] = light.m_Range;
			a[2] = light.m_ThetaDot;
			a[3] = light.m_PhiDot;
			float *b = constants.lights[i * 5 + 1];
			b[0] = light.m_Position[0];
			b[1] = light.m_Position[1];
			b[2] = light.m_Position[2];
			b[3] = light.m_Falloff;
			float *d = constants.lights[i * 5 + 2];
			d[0] = light.m_Direction[0];
			d[1] = light.m_Direction[1];
			d[2] = light.m_Direction[2];
			d[3] = light.m_Attenuation0;
			float *e = constants.lights[i * 5 + 3];
			e[0] = light.m_Color[0];
			e[1] = light.m_Color[1];
			e[2] = light.m_Color[2];
			e[3] = light.m_Attenuation1;
			constants.lights[i * 5 + 4][3] = light.m_Attenuation2;
		}
	}
	for (int c = 0; c < 4; ++c)
		constants.color[c] = s.color[c];
	constants.parameters[0] = -1;
	constants.parameters[1] = hasColor ? 1.f : 0.f;
	constants.uvS[0] = constants.uvT[1] = 1;
	constants.toneMapping[0] = s_flToneMappingScale;
	constants.toneMapping[1] = s_bHDREnabled ? 1.0f : 0.0f;
	bool baseSRGB = false;
	ShaderAPITextureHandle_t baseTexture = 0;
	RenderBinding_t bindings[5] = {MaterialTexture(mat, "$basetexture", 0, &baseSRGB, &baseTexture), WhiteBinding(1),
								   WhiteBinding(2), WhiteBinding(3), WhiteBinding(4)};
	// GL renders targets bottom-up; flip V when sampling one so the engine's
	// top-left texture convention still holds for sub-views and mirror cameras.
	constants.lighting[2] = GL46_TextureIsRenderTarget(baseTexture) ? 1.0f : 0.0f;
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
	// Projected flashlight onto lit surfaces (lightmapped world, vertex-lit
	// models), with optional depth-compare shadowing.
	bool flashlightLit = s_flashlight.m_bEnable && (lightmapped || vertexLit);
	if (flashlightLit)
	{
		for (int i = 0; i < 16; ++i)
			constants.worldToShadow[i] = s_flashlight.m_flWorldToShadow[i];
		constants.flashlightPos[0] = s_flashlight.m_vecLightOrigin[0];
		constants.flashlightPos[1] = s_flashlight.m_vecLightOrigin[1];
		constants.flashlightPos[2] = s_flashlight.m_vecLightOrigin[2];
		constants.flashlightColor[0] = s_flashlight.m_vecColor[0];
		constants.flashlightColor[1] = s_flashlight.m_vecColor[1];
		constants.flashlightColor[2] = s_flashlight.m_vecColor[2];
		constants.flashlightAtten[0] = s_flashlight.m_flConstantAtten;
		constants.flashlightAtten[1] = s_flashlight.m_flLinearAtten;
		constants.flashlightAtten[2] = s_flashlight.m_flQuadraticAtten;
		constants.flashlightAtten[3] = s_flashlight.m_flFarZ;
		constants.flashlightFlags[0] = 1.0f;
		constants.flashlightFlags[1] = (s_flashlight.m_bEnableShadows && s_flashlight.m_hDepthTexture) ? 1.0f : 0.0f;
		constants.flashlightFlags[2] = s_flashlight.m_flFilterScale * 2.0f;
		constants.flashlightFlags[3] = s_flashlight.m_flShadowAtten;
		constants.flashlightNoise[0] = s_flashlight.m_flNoiseU;
		constants.flashlightNoise[1] = s_flashlight.m_flNoiseV;
		constants.flashlightNoise[2] = s_flashlight.m_flDepthBias;
		if (s_flashlight.m_hSpotTexture)
			bindings[2] = GL46_TextureBinding(s_flashlight.m_hSpotTexture, 2);
		if (s_flashlight.m_bEnableShadows && s_flashlight.m_hDepthTexture)
			bindings[3] = GL46_TextureBinding(s_flashlight.m_hDepthTexture, 3);
		if (g_pShaderUtil)
		{
			g_pShaderUtil->BindStandardTexture((Sampler_t)4, TEXTURE_SHADOW_NOISE_2D);
			RenderBinding_t noise = GL46_GetTextureBinding(4);
			if (RenderHandle_IsValid(noise.m_Handle))
				bindings[4] = noise;
		}
	}
	s_bindCpu += Plat_FloatTime() - flBindStart;
	RenderPassDesc_t pass = {};
	RenderDrawItem_t draw = {};
	SetPassViewport(pass);
	pass.m_nDrawCount = 1;
	draw.m_Pipeline.m_VertexShader = s_vs;
	draw.m_Pipeline.m_PixelShader = s_ps;
	GL46_SelectShaderProgram(mat, draw.m_Pipeline.m_VertexShader, draw.m_Pipeline.m_PixelShader);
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
	bool materialTranslucent = false;
	if (mat)
	{
		materialTranslucent = mat->IsTranslucent();
		p.m_bBlendEnable = materialTranslucent;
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
		// The shader DLL owns the authoritative pass state; the material flags
		// above are only a fallback for draws without a snapshot.
		if (s.pipeline.alphaTest)
			constants.parameters[0] = s.pipeline.alphaRef;
		if (s.pipeline.vertexAlpha)
			constants.parameters[3] = 1.0f;
		p.m_bAlphaTest = s.pipeline.alphaTest;
		if (!s.pipeline.separateAlphaBlend)
		{
			// D3D9 without separate alpha blending applies the colour factors to
			// alpha as well; the packet defaults would otherwise be ONE/ZERO.
			p.m_SrcBlendAlpha = p.m_SrcBlend;
			p.m_DstBlendAlpha = p.m_DstBlend;
			p.m_BlendOpAlpha = p.m_BlendOp;
		}
	}
	// Scene output is encoded by the native shader; UI atlas bytes pass through.
	p.m_bSRGBWrite = false;
	// $alpha and render.SetBlend lower the material alpha at draw time without
	// recomputing its state snapshot, so the material's own translucency has to
	// win over the snapshot's blend bit.  Blended surfaces read depth but never
	// write it in Source.
	if (materialTranslucent)
		p.m_bBlendEnable = true;
	if (p.m_bBlendEnable)
		p.m_bDepthWrite = false;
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
	draw.m_nFirstIndex = (uint32)indexBase;
	draw.m_nBaseVertex = (uint32)vertexBase;
	draw.m_nVertexStreamCount = 1;
	draw.m_nFirstVertexStream = 0;
	draw.m_nFirstBinding = s_batchBindings.size();
	draw.m_nBindingCount = flashlightLit ? 5 : 2;
	const size_t constantOffset =
		(s_batchConstants.size() + s_constantAlignment - 1) / s_constantAlignment * s_constantAlignment;
	s_batchConstants.resize(constantOffset + sizeof(constants));
	memcpy(s_batchConstants.data() + constantOffset, &constants, sizeof(constants));
	draw.m_nFirstPushConstant = constantOffset;
	draw.m_nPushConstantBytes = sizeof(constants);
	pass.m_nFirstDraw = s_batchDraws.size();
	pass.m_nDrawCount = 1;
	// One pass covers every neighbouring draw that targets the same surface and
	// viewport.  The packet contract only requires that passes do not interleave
	// their draws, which appending preserves.
	if (!s_batchPasses.empty() && SamePassTarget(s_batchPasses.back(), pass))
		++s_batchPasses.back().m_nDrawCount;
	else
		s_batchPasses.push_back(pass);
	s_batchIndexCount += (size_t)mesh.m_nDrawIndexCount;
	{
		const unsigned short *source = mesh.m_pIndices + mesh.m_nFirstIndex;
		unsigned short *target = &s_batchIndices[indexBase];
		for (int index = 0; index < mesh.m_nDrawIndexCount; ++index)
			target[index] = (unsigned short)(source[index] - firstVertex);
	}
	s_batchBindings.insert(s_batchBindings.end(), bindings, bindings + (flashlightLit ? 5 : 2));
	bool mergedWithPrevious = false;
	if (!s_batchDraws.empty() && !s_batchPasses.empty() &&
		SamePassTarget(s_batchPasses.back(), pass) &&
		s_batchPasses.back().m_nFirstDraw + s_batchPasses.back().m_nDrawCount == s_batchDraws.size())
	{
		RenderDrawItem_t &previous = s_batchDraws.back();
		const size_t mergedVertexSpan = (size_t)draw.m_nBaseVertex + (size_t)vertexCount - (size_t)previous.m_nBaseVertex;
		const bool safeTriangleBatch = draw.m_PrimitiveType == RENDER_PRIM_TRIANGLES &&
			previous.m_PrimitiveType == RENDER_PRIM_TRIANGLES &&
			!draw.m_Pipeline.m_bBlendEnable && !draw.m_Pipeline.m_bStencilEnable &&
			!draw.m_Pipeline.m_bDepthBias && !draw.m_Pipeline.m_bAlphaTest &&
			!previous.m_Pipeline.m_bBlendEnable && !previous.m_Pipeline.m_bStencilEnable &&
			!previous.m_Pipeline.m_bDepthBias && !previous.m_Pipeline.m_bAlphaTest &&
			RenderHandle_Equals(draw.m_IndexBuffer, previous.m_IndexBuffer) &&
			draw.m_nBindingCount == previous.m_nBindingCount &&
			draw.m_nVertexStreamCount == 1 && previous.m_nVertexStreamCount == 1 &&
			(uint64)previous.m_nIndexCount + draw.m_nIndexCount <= s_maxIndices &&
			(uint64)previous.m_nBaseVertex + mergedVertexSpan <= s_maxVertices && mergedVertexSpan <= 65536;
		const bool sameStreams = draw.m_nFirstVertexStream == previous.m_nFirstVertexStream &&
			draw.m_nVertexStreamCount == previous.m_nVertexStreamCount;
		const bool sameDrawState = safeTriangleBatch && sameStreams &&
			memcmp(&draw.m_Pipeline, &previous.m_Pipeline, sizeof(draw.m_Pipeline)) == 0 &&
			SameRenderBinding(bindings[0], s_batchBindings[previous.m_nFirstBinding]) &&
			SameRenderBinding(bindings[1], s_batchBindings[previous.m_nFirstBinding + 1]) &&
			draw.m_nFirstVertexStream == previous.m_nFirstVertexStream &&
			draw.m_nVertexStreamCount == previous.m_nVertexStreamCount &&
			draw.m_nPushConstantBytes == previous.m_nPushConstantBytes &&
			memcmp(s_batchConstants.data() + draw.m_nFirstPushConstant,
				   s_batchConstants.data() + previous.m_nFirstPushConstant, draw.m_nPushConstantBytes) == 0;
		if (sameDrawState)
		{
			const size_t baseDelta = (size_t)draw.m_nBaseVertex - (size_t)previous.m_nBaseVertex;
			unsigned short *combinedIndices = &s_batchIndices[indexBase];
			for (int index = 0; index < mesh.m_nDrawIndexCount; ++index)
				combinedIndices[index] = (unsigned short)(combinedIndices[index] + baseDelta);
			previous.m_nIndexCount += draw.m_nIndexCount;
			--s_batchPasses.back().m_nDrawCount;
			s_batchBindings.resize(draw.m_nFirstBinding);
			s_batchConstants.resize(draw.m_nFirstPushConstant);
			mergedWithPrevious = true;
		}
	}
	if (!mergedWithPrevious)
	{
		s_batchDraws.push_back(draw);
		++s_windowDraws;
	}
	s_windowVerts += (uint64)vertexCount;
	s_drawCpu += (Plat_FloatTime() - flDrawStart) - (s_flushCpu - flFlushBefore);
}

