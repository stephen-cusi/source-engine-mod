#include "shaderapigl_runtime.h"
#include "../../renderbackend/glad/glad.h"
#include "tier1/convar.h"
#include "itextureinternal.h"
#include "materialsystem/imaterialvar.h"
#include "shaderapi/ishaderutil.h"
#include "shaderapigl_backend.h"
#include "shaderapigl_state.h"
#include "shaderapigl_textures.h"
#include "shaderapigl_defaultshaders.h"
#include "tier1/strtools.h"
#include "tier1/utlmap.h"
#include <stddef.h>
#include <math.h>
#include <string>
#include <vector>
#include "shaderapigl_shaderpack.h"

extern IShaderUtil *g_pShaderUtil;
static IRenderDevice *s_device;
static int s_width = 1024, s_height = 768;
static RenderHandle_t s_layout, s_vb, s_ib, s_white;
// The generic program in its base variant.  It is what the renderer starts
// from, and what a draw falls back to when its own program does not build.
static RenderHandle_t s_vs, s_ps;

//-----------------------------------------------------------------------------
// Programs
//
// A material shader belongs to a family (GL46ShaderFamily_t) and a family has
// one vertex and one fragment source.  A source is compiled once per variant:
// the renderer inserts a "#define" line after "#version" for every feature the
// draw uses (GL46VariantBits_t), so that no program carries a case that no
// draw needs.  A shader pack may replace the sources, per material shader
// name or as a whole.
//-----------------------------------------------------------------------------
// One compiled stage of a GLSL text.
struct GL46Stage_t
{
	uint32 m_nBits;				// the variant it was compiled with
	RenderHandle_t m_Handle;
};

struct GL46SourceText_t
{
	RenderShaderStage_t m_Stage;
	std::string m_Text;
	uint32 m_nUsedBits;			// the variants the text tests with the preprocessor
	std::vector<GL46Stage_t> m_Stages;
};

// One linked variant of a pair of sources.
struct GL46Program_t
{
	uint32 m_nBits;
	RenderHandle_t m_Vertex, m_Fragment;
	bool m_bFailed;				// does not build, and so is never submitted
};

// A vertex and a fragment source together, and the variants built from them.
struct GL46ProgramSource_t
{
	int m_nVertex, m_nFragment;	// GL46SourceText_t indices
	bool m_bDefault;			// one of the renderer's own, not a pack's
	char m_DebugName[48];		// the family, or the material shader the pack files belong to
	std::vector<GL46Program_t> m_Programs;
};

// A material shader name that a pack holds files for.
struct GL46NamedProgram_t
{
	char m_Name[128];
	int m_nSource;
};

// The defaults come first and outlive the pack; what follows them is rebuilt
// whenever the pack is loaded again.
static std::vector<GL46SourceText_t> s_sourceTexts;
static std::vector<GL46ProgramSource_t> s_programSources;
static std::vector<GL46NamedProgram_t> s_namedPrograms;
static int s_defaultSource[GL46_FAMILY_COUNT];		// by family; several families share one
static size_t s_nDefaultTexts = 0, s_nDefaultPrograms = 0;
static int s_globalPackSource = -1;				// material.vert / material.frag of the pack
static bool s_bShaderPackActive = false;
static uint32 s_nBuiltPrograms = 0, s_nFailedPrograms = 0;
static void CountPrograms(uint32 &nLive, uint32 &nFailed);

static ConVar mat_shaderpack(
	"mat_shaderpack", "", FCVAR_ARCHIVE,
	"Shader pack folder under <game>/addons to use. Empty picks the first installed pack; \"off\" disables packs.");
static ConVar mat_shaderpack_autoreload(
	"mat_shaderpack_autoreload", "1", 0,
	"Reload the addon shader pack automatically when its GLSL files change on disk.");
static ConVar mat_shaderpack_generate(
	"mat_shaderpack_generate", "1", FCVAR_ARCHIVE,
	"Write the default GLSL programs into addons/shaderpack_default when no addon ships GLSL, as files to edit.");
static ConVar mat_shaderpack_trace(
	"mat_shaderpack_trace", "0", 0,
	"Log every material program variant as it is built.");
static ConVar mat_debug_draw(
	"mat_debug_draw", "", 0,
	"Log the draw state (shader, family, flags, vertex colour, blend) of every material whose name "
	"contains this text, once per material.");
static void GL46_ReloadShaderPack_f();
static void GL46_ListShaderPacks_f();
static void GL46_RegenerateShaderPack_f( const CCommand &args );
static void GL46_PollShaderPackHotReload();
static ConCommand mat_shaderpack_reload(
	"mat_shaderpack_reload", GL46_ReloadShaderPack_f, "Reload the addons shader pack from disk.");
static ConCommand mat_shaderpack_list(
	"mat_shaderpack_list", GL46_ListShaderPacks_f, "List the shader packs under <game>/addons and mark the active one.");
static ConCommand mat_shaderpack_regenerate(
	"mat_shaderpack_regenerate", GL46_RegenerateShaderPack_f,
	"Overwrite shader pack files with the default programs. Usage: mat_shaderpack_regenerate <pack|all> [shader name]");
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
// Size of the dynamic vertex buffer this backend streams a mesh draw through.
// The material system turns it into "how many vertices fit in one batch"
// (IMatRenderContext::GetMaxVerticesToRender / GetMaxToRender); reporting 0
// makes callers that loop over batches compute an empty batch and never make
// progress (see C_OP_RenderSprites::Render).
uint32 GL46_GetDynamicVertexBufferSize()
{
	return s_maxVertices * (uint32)sizeof( NativeVertex );
}
// Uploaded as the DrawData uniform block.  The order is the GLSL declaration
// in shaderapigl_defaultshaders.cpp; members are only ever appended.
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
	// Material features.  Which of these a program reads is decided by its variant.
	float selfIllum[4];		// rgb: self-illumination colour, a: multiply it by the base texture
	float detail[4];		// x: detail scale, y: blend mode, z: blend factor, w: bump scale
	float envmap[4];		// rgb: envmap tint, a: how much fresnel (0 = even, 1 = grazing angles only)
	float phong[4];			// x: exponent, y: boost, z: fresnel range start, w: fresnel range end
	float phongTint[4];		// rgb: specular tint, a: specular amount when the surface faces the viewer
	// Scene fog.
	float fogParams[4];		// x: start, y: end, z: maximum density, w: 1 = range fog, 2 = below the fog plane
	float fogColor[4];		// rgb: fog colour, a: height of the fog plane
	float cameraPos[4];		// xyz: the eye, in world space, w: the projection is perspective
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
// Draws are never held back: each one is converted into these staging pools
// and submitted on its own, so a later state change (clear, texture upload,
// readback) cannot overtake a draw that was recorded earlier.
static std::vector<NativeVertex> s_drawVertices;
static std::vector<unsigned short> s_drawIndices;
static std::vector<RenderBinding_t> s_drawBindings;
static std::vector<uint8> s_drawConstants;
// Last minZ/maxZ handed to glDepthRange.  Depth range lives outside the draw
// packet, so it is set right before the draw that needs it.
static float s_depthRange[2] = {0.0f, 1.0f};
static bool s_depthRangeValid = false;
static double s_lastReport = 0;
// Per-frame cost accounting. The counters are reset in Present, so the report
// below always describes one frame, not a window.
static double s_drawCpu = 0, s_submitCpu = 0, s_convertCpu = 0, s_bindCpu = 0;
static uint64 s_reportFrames = 0;
// Window totals for the one-line average report.
static uint64 s_windowDraws = 0, s_windowVerts = 0, s_windowBytes = 0;
static uint64 s_windowFastVerts = 0, s_windowGenericVerts = 0;

// Submit one draw.  Its vertices, indices and constants sit at the start of the
// staging pools; nothing is kept past this call.
static void SubmitDraw( RenderPassDesc_t &pass, RenderDrawItem_t &draw, size_t vertexCount, size_t indexCount )
{
	RenderFrame_t frame = {};
	RenderVertexStream_t stream = {};
	stream.m_Handle = s_vb;
	stream.m_nStride = sizeof(NativeVertex);
	RenderUpload_t uploads[2] = {};
	uploads[0].m_Target = s_vb;
	uploads[0].m_pData = s_drawVertices.data();
	uploads[0].m_nDataSize = (uint32)(vertexCount * sizeof(NativeVertex));
	uploads[1].m_Target = s_ib;
	uploads[1].m_pData = s_drawIndices.data();
	uploads[1].m_nDataSize = (uint32)(indexCount * sizeof(unsigned short));
	frame.m_pPasses = &pass;
	frame.m_nPassCount = frame.m_nPassCapacity = 1;
	frame.m_pDraws = &draw;
	frame.m_nDrawCount = frame.m_nDrawCapacity = 1;
	frame.m_pBindings = s_drawBindings.data();
	frame.m_nBindingCount = frame.m_nBindingCapacity = (uint32)s_drawBindings.size();
	frame.m_pVertexStreams = &stream;
	frame.m_nVertexStreamCount = frame.m_nVertexStreamCapacity = 1;
	frame.m_pUploads = uploads;
	frame.m_nUploadCount = frame.m_nUploadCapacity = 2;
	frame.m_pPushConstants = s_drawConstants.data();
	frame.m_nPushConstantBytes = frame.m_nPushConstantCapacity = (uint32)s_drawConstants.size();
	const double flSubmitStart = Plat_FloatTime();
	s_device->BeginFrame(frame);
	s_device->RenderFrame(frame);
	s_device->EndFrame(frame);
	s_submitCpu += Plat_FloatTime() - flSubmitStart;
	s_windowBytes += uploads[0].m_nDataSize + uploads[1].m_nDataSize + frame.m_nPushConstantBytes;
}

void GL46_PresentFrame()
{
	// SwapBuffers flushes the command stream itself; an explicit glFlush here
	// only added a driver round-trip to every frame.
	GL46_PollShaderPackHotReload();
	++s_reportFrames;
	const double now = Plat_FloatTime();
	if (now - s_lastReport > 5.0)
	{
		const double flElapsed = now - s_lastReport;
		const double fps = s_reportFrames > 0 ? s_reportFrames / flElapsed : 0.0;
		if (s_reportFrames > 0)
		{
			uint32 nPrograms = 0, nFailedPrograms = 0;
			CountPrograms(nPrograms, nFailedPrograms);
			Msg("[shaderapigl] fps=%.1f perframe: draws=%.0f verts=%.0f upload=%.2fMiB | "
				"cpu draw=%.2fms conv=%.2fms bind=%.2fms submit=%.2fms | fast verts=%.0f%% | programs=%u\n",
				fps, (double)s_windowDraws / s_reportFrames, (double)s_windowVerts / s_reportFrames,
				(double)s_windowBytes / s_reportFrames / (1024.0 * 1024.0), s_drawCpu * 1000.0 / s_reportFrames,
				s_convertCpu * 1000.0 / s_reportFrames, s_bindCpu * 1000.0 / s_reportFrames,
				s_submitCpu * 1000.0 / s_reportFrames,
				s_windowVerts ? 100.0 * s_windowFastVerts / s_windowVerts : 0.0, nPrograms);
			if (nFailedPrograms)
				Warning("[shaderapigl] %u material program variant(s) do not build and use the default program instead\n",
						nFailedPrograms);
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
		s_drawCpu = s_submitCpu = s_convertCpu = s_bindCpu = 0;
		s_reportFrames = 0;
		s_windowDraws = s_windowVerts = s_windowBytes = 0;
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
static RenderHandle_t MakeShader(const char *code, RenderShaderStage_t stage, const char *pDebugName)
{
	RenderShaderDesc_t d = {};
	d.m_pDebugName = pDebugName;
	d.m_pCode = code;
	d.m_nCodeSize = (uint32)strlen(code);
	d.m_Language = RENDER_SHADER_LANG_GLSL_SOURCE;
	d.m_Stage = stage;
	return s_device->CreateShader(d);
}

//-----------------------------------------------------------------------------
// Building the variants
//-----------------------------------------------------------------------------
static void VariantName(uint32 nBits, char *pOut, size_t nOutSize)
{
	pOut[0] = 0;
	for (int i = 0; i < GL46_GetVariantCount(); ++i)
	{
		if (nBits & GL46_GetVariantBit(i))
		{
			if (pOut[0])
				V_strncat(pOut, "|", nOutSize, COPY_ALL_CHARACTERS);
			V_strncat(pOut, GL46_GetVariantName(i), nOutSize, COPY_ALL_CHARACTERS);
		}
	}
	if (!pOut[0])
		V_strncpy(pOut, "base", nOutSize);
}

// The same, in a buffer that lasts until the next call.
static const char *VariantName(uint32 nBits)
{
	static char s_name[128];
	VariantName(nBits, s_name, sizeof(s_name));
	return s_name;
}

// The variant defines go right after the #version line, which has to be the
// first line of a GLSL source; a source without one gets it prepended.
static void BuildStageText(const char *pSource, uint32 nBits, std::string &out)
{
	const bool bHasVersion = !V_strnicmp(pSource, "#version", 8);
	const char *pNewline = strchr(pSource, '\n');
	const size_t nHead = bHasVersion && pNewline ? (size_t)(pNewline - pSource) + 1 : 0;
	out.assign("#version 460 core\n");
	if (bHasVersion)
		out.assign(pSource, nHead);	// keeps the file's own #version line
	for (int i = 0; i < GL46_GetVariantCount(); ++i)
	{
		if (nBits & GL46_GetVariantBit(i))
		{
			out += "#define ";
			out += GL46_GetVariantName(i);
			out += " 1\n";
		}
	}
	out.append(pSource + nHead);
}

// Adds a GLSL text, or returns the one already held if it is the same.  An
// unedited default pack is the defaults again, and so shares their stages.
static int AddSourceText(RenderShaderStage_t stage, const char *pText)
{
	if (!pText || !pText[0])
		return -1;
	std::string text(pText);
	if (text.find('\r') != std::string::npos)
	{
		// Line endings are not part of the program.
		std::string flat;
		flat.reserve(text.size());
		for (size_t i = 0; i < text.size(); ++i)
			if (text[i] != '\r')
				flat += text[i];
		text.swap(flat);
	}
	for (size_t i = 0; i < s_sourceTexts.size(); ++i)
	{
		const GL46SourceText_t &entry = s_sourceTexts[i];
		if (entry.m_Stage == stage && entry.m_Text == text)
			return (int)i;
	}
	GL46SourceText_t entry;
	entry.m_Stage = stage;
	entry.m_nUsedBits = GL46_GetSourceVariantMask(text.c_str());
	entry.m_Text.swap(text);
	s_sourceTexts.push_back(std::move(entry));
	return (int)s_sourceTexts.size() - 1;
}

static int ProgramSourceFor(int nVertex, int nFragment, bool bDefault, const char *pDebugName)
{
	for (size_t i = 0; i < s_programSources.size(); ++i)
	{
		const GL46ProgramSource_t &source = s_programSources[i];
		if (source.m_nVertex == nVertex && source.m_nFragment == nFragment)
			return (int)i;
	}
	GL46ProgramSource_t source;
	source.m_nVertex = nVertex;
	source.m_nFragment = nFragment;
	source.m_bDefault = bDefault;
	V_strncpy(source.m_DebugName, pDebugName ? pDebugName : "?", sizeof(source.m_DebugName));
	s_programSources.push_back(source);
	return (int)s_programSources.size() - 1;
}

static RenderHandle_t StageFor(int nText, uint32 nBits)
{
	GL46SourceText_t &text = s_sourceTexts[nText];
	nBits &= text.m_nUsedBits;
	for (size_t i = 0; i < text.m_Stages.size(); ++i)
	{
		if (text.m_Stages[i].m_nBits == nBits)
			return text.m_Stages[i].m_Handle;
	}
	std::string built;
	BuildStageText(text.m_Text.c_str(), nBits, built);
	char variant[128];
	VariantName(nBits, variant, sizeof(variant));
	char name[192];
	V_snprintf(name, sizeof(name), "material %s %s", text.m_Stage == RENDER_SHADER_STAGE_VERTEX ? "vs" : "ps", variant);
	GL46Stage_t stage;
	stage.m_nBits = nBits;
	stage.m_Handle = MakeShader(built.c_str(), text.m_Stage, name);
	text.m_Stages.push_back(stage);
	return stage.m_Handle;
}

// The variant of a pair of sources, compiled and linked if that has not
// happened yet.  A variant that does not build is remembered as failed, so
// that a broken pack file is compiled once and never submitted.
static void ProgramFor(int nSource, uint32 nBits, GL46Program_t &out)
{
	GL46ProgramSource_t &source = s_programSources[nSource];
	nBits &= s_sourceTexts[source.m_nVertex].m_nUsedBits | s_sourceTexts[source.m_nFragment].m_nUsedBits;
	for (size_t i = 0; i < source.m_Programs.size(); ++i)
	{
		if (source.m_Programs[i].m_nBits == nBits)
		{
			out = source.m_Programs[i];
			return;
		}
	}
	GL46Program_t program;
	memset(&program, 0, sizeof(program));
	program.m_nBits = nBits;
	program.m_Vertex = StageFor(source.m_nVertex, nBits);
	program.m_Fragment = StageFor(source.m_nFragment, nBits);
	if (RenderHandle_IsValid(program.m_Vertex) && RenderHandle_IsValid(program.m_Fragment) &&
		RenderDeviceGL_LinkProgram(s_device, program.m_Vertex, program.m_Fragment))
	{
		++s_nBuiltPrograms;
		if ( mat_shaderpack_trace.GetBool() )
			Msg( "[shaderapigl] built '%s' %s\n", s_programSources[nSource].m_DebugName, VariantName( nBits ) );
	}
	else
	{
		Warning( "[shaderapigl] '%s' (%s) does not build; the default program stands in\n", s_programSources[nSource].m_DebugName,
				 VariantName( nBits ) );
		program.m_bFailed = true;
		program.m_Vertex = RenderHandle_Invalid();
		program.m_Fragment = RenderHandle_Invalid();
		++s_nFailedPrograms;
	}
	source.m_Programs.push_back(program);
	out = program;
}

struct GL46SelectedProgram_t
{
	RenderHandle_t m_Vertex, m_Fragment;
	uint32 m_nBits;			// the variant that was built
	bool m_bFeatureAware;	// the program tests the feature macros
};

static void SelectProgram(int nSource, uint32 nBits, GL46ShaderFamily_t family, GL46SelectedProgram_t &selected)
{
	for (;;)
	{
		GL46Program_t program;
		ProgramFor(nSource, nBits, program);
		if (!program.m_bFailed)
		{
			const GL46ProgramSource_t &source = s_programSources[nSource];
			selected.m_Vertex = program.m_Vertex;
			selected.m_Fragment = program.m_Fragment;
			selected.m_nBits = program.m_nBits;
			selected.m_bFeatureAware =
				(s_sourceTexts[source.m_nVertex].m_nUsedBits | s_sourceTexts[source.m_nFragment].m_nUsedBits) != 0;
			return;
		}
		// A pack file that does not build gives way to the default program of
		// the family, and that one to the generic program.
		int nNext = -1;
		if (!s_programSources[nSource].m_bDefault)
			nNext = s_defaultSource[GL46_GetProgramFamily(family)];
		else if (nSource != s_defaultSource[GL46_FAMILY_GENERIC])
			nNext = s_defaultSource[GL46_FAMILY_GENERIC];
		if (nNext < 0 || nNext == nSource)
		{
			selected.m_Vertex = s_vs;
			selected.m_Fragment = s_ps;
			selected.m_nBits = 0;
			selected.m_bFeatureAware = false;
			return;
		}
		nSource = nNext;
	}
}

// The variants a scene meets as soon as it is played, compiled up front so
// that the first draw of a kind does not stall: the flashlight (on every lit
// surface once it has been used) and the lightmap (on every world surface),
// alone and together.  Fog arrives with the map and is compiled when first used.
static void PrecompileProgram(int nSource)
{
	const uint32 nSupported = s_sourceTexts[s_programSources[nSource].m_nVertex].m_nUsedBits |
							  s_sourceTexts[s_programSources[nSource].m_nFragment].m_nUsedBits;
	const uint32 nSceneBits = nSupported & (GL46_V_FLASHLIGHT | GL46_V_LIGHTMAP);
	for (uint32 subset = nSceneBits;; subset = (subset - 1) & nSceneBits)
	{
		GL46Program_t program;
		ProgramFor(nSource, subset, program);
		if (!subset)
			break;
	}
}

static void DestroyStages(size_t nFrom)
{
	if (!s_device)
		return;
	// Destroying a stage also drops the programs that linked it.
	for (size_t i = nFrom; i < s_sourceTexts.size(); ++i)
	{
		for (size_t j = 0; j < s_sourceTexts[i].m_Stages.size(); ++j)
		{
			if (RenderHandle_IsValid(s_sourceTexts[i].m_Stages[j].m_Handle))
				s_device->Destroy(s_sourceTexts[i].m_Stages[j].m_Handle);
		}
	}
}

//-----------------------------------------------------------------------------
// What the material asks for
//-----------------------------------------------------------------------------
// The material vars the draw path reads.  CMaterial::FindVar is a scan of
// every var of the material, so they are looked up once per material here and
// then read in place: a value changes in place, and a reloaded VMT is caught
// by the checks in MaterialInfo.
enum GL46MaterialVar_t
{
	MV_BASETEXTURE, MV_FRAME, MV_BASETEXTURETRANSFORM, MV_ALPHATESTREFERENCE,
	MV_BUMPMAP, MV_BUMPFRAME, MV_BUMPMAPSCALE,
	MV_ENVMAP, MV_ENVMAPMASK, MV_ENVMAPTINT, MV_FRESNELREFLECTION, MV_ENVMAPFRESNEL,
	MV_DETAIL, MV_DETAILSCALE, MV_DETAILBLENDMODE, MV_DETAILBLENDFACTOR,
	MV_SELFILLUM, MV_SELFILLUMTINT, MV_SELFILLUMMASK,
	MV_PHONG, MV_PHONGEXPONENT, MV_PHONGEXPONENTTEXTURE, MV_PHONGBOOST, MV_PHONGTINT, MV_PHONGFRESNELRANGES,
	MV_HALFLAMBERT,
	MV_TEXTURE2, MV_BASETEXTURE2, MV_TEXTURE3,
	MV_C1_X, MV_C1_Y, MV_C1_Z, MV_C1_W, MV_C2_X, MV_C2_Y, MV_C2_Z, MV_C2_W,
	MV_COUNT
};
static const char *const s_materialVarNames[MV_COUNT] =
{
	"$basetexture", "$frame", "$basetexturetransform", "$alphatestreference",
	"$bumpmap", "$bumpframe", "$bumpmapscale",
	"$envmap", "$envmapmask", "$envmaptint", "$fresnelreflection", "$envmapfresnel",
	"$detail", "$detailscale", "$detailblendmode", "$detailblendfactor",
	"$selfillum", "$selfillumtint", "$selfillummask",
	"$phong", "$phongexponent", "$phongexponenttexture", "$phongboost", "$phongtint", "$phongfresnelranges",
	"$halflambert",
	"$texture2", "$basetexture2", "$texture3",
	"$c1_x", "$c1_y", "$c1_z", "$c1_w", "$c2_x", "$c2_y", "$c2_z", "$c2_w",
};

struct GL46MaterialInfo_t
{
	IMaterialVar **m_pParams;	// the material's var array; another one means the VMT was reloaded
	const char *m_pShaderName;
	unsigned int m_nBaseToken;	// FindVarFast cache of $basetexture
	GL46ShaderFamily_t m_Family;
	int m_nNamedProgram;		// s_namedPrograms index, -1 when the pack has no files for the shader
	IMaterialVar *m_pVars[MV_COUNT];

	GL46MaterialInfo_t() { memset(this, 0, sizeof(*this)); m_nNamedProgram = -1; }
};
// CUtlMap does not sort without a comparison function, and calls it on every
// lookup once it holds an element, so it is given one from the start.  The
// entries of materials that are gone stay until a shader pack reload, since
// nothing tells of their going, hence the wide index.
static CUtlMap<IMaterial *, GL46MaterialInfo_t, int> s_materialInfo( DefLessFunc( IMaterial * ) );

static int NamedProgramIndex(const char *pShaderName)
{
	if (!pShaderName)
		return -1;
	for (size_t i = 0; i < s_namedPrograms.size(); ++i)
	{
		if (!V_stricmp(s_namedPrograms[i].m_Name, pShaderName))
			return (int)i;
	}
	return -1;
}

static void ResolveMaterialInfo(IMaterial *pMaterial, const char *pShaderName, GL46MaterialInfo_t &info)
{
	info = GL46MaterialInfo_t();
	info.m_pParams = pMaterial->GetShaderParams();
	info.m_pShaderName = pShaderName;
	info.m_Family = GL46_GetShaderFamily(pShaderName);
	info.m_nNamedProgram = NamedProgramIndex(pShaderName);
	for (int i = 0; i < MV_COUNT; ++i)
	{
		unsigned int nToken = 0;
		info.m_pVars[i] = pMaterial->FindVarFast(s_materialVarNames[i], &nToken);
	}
	// The base texture is the sentinel: it is looked up again on every draw,
	// from its warm cache, and a different var means the material was rebuilt.
	info.m_pVars[MV_BASETEXTURE] = pMaterial->FindVarFast("$basetexture", &info.m_nBaseToken);
}

static const GL46MaterialInfo_t &MaterialInfo(IMaterial *pMaterial, const char *pShaderName)
{
	int nIndex = s_materialInfo.Find(pMaterial);
	if (s_materialInfo.IsValidIndex(nIndex))
	{
		GL46MaterialInfo_t &info = s_materialInfo[nIndex];
		if (info.m_pParams == pMaterial->GetShaderParams() && info.m_pShaderName == pShaderName &&
			pMaterial->FindVarFast("$basetexture", &info.m_nBaseToken) == info.m_pVars[MV_BASETEXTURE])
			return info;
		ResolveMaterialInfo(pMaterial, pShaderName, info);
		return info;
	}
	GL46MaterialInfo_t info;
	ResolveMaterialInfo(pMaterial, pShaderName, info);
	nIndex = s_materialInfo.Insert(pMaterial, info);
	return s_materialInfo[nIndex];
}

// The sampler slots beyond the five the first program had.
enum
{
	GL46_SLOT_BUMP = 5,
	GL46_SLOT_DETAIL = 6,
	GL46_SLOT_ENVMAP = 7,
	GL46_SLOT_SELFILLUM = 8,
	GL46_SLOT_MASK = 9,
	GL46_SLOT_TEXTURE2 = 10,
	GL46_SLOT_TEXTURE3 = 11,
	GL46_SLOT_COUNT = 12
};
// The variant that makes a program declare the sampler of a slot.
static const uint32 s_slotBits[GL46_SLOT_COUNT] =
{
	0, 0, 0, 0, 0, GL46_V_BUMPMAP, GL46_V_DETAIL, GL46_V_ENVMAP, GL46_V_SELFILLUM_TEXTURE, GL46_V_MASK,
	GL46_V_TEXTURE2, GL46_V_TEXTURE3
};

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

static RenderBinding_t HandleBinding(ShaderAPITextureHandle_t handle, int slot)
{
	if (handle)
	{
		RenderBinding_t b = GL46_TextureBinding(handle, slot);
		if (RenderHandle_IsValid(b.m_Handle))
			return b;
	}
	return WhiteBinding(slot);
}

static bool VarDefined(IMaterialVar *pVar) { return pVar != NULL && pVar->IsDefined(); }
static bool VarTexture(IMaterialVar *pVar) { return VarDefined(pVar) && pVar->IsTexture(); }

// The shader API texture of a texture var, at its animation frame.
static ShaderAPITextureHandle_t VarTextureHandle(IMaterialVar *pVar, IMaterialVar *pFrameVar)
{
	if (!VarTexture(pVar))
		return 0;
	ITexture *pTexture = pVar->GetTextureValue();
	if (!pTexture)
		return 0;
	const int nFrames = MAX(1, pTexture->GetNumAnimationFrames());
	const int nFrame = VarDefined(pFrameVar) ? pFrameVar->GetIntValue() : 0;
	return static_cast<ITextureInternal *>(pTexture)->GetTextureHandle(((nFrame % nFrames) + nFrames) % nFrames);
}

// The base texture of the draw, and whether the GL texture decodes it as sRGB.
static RenderBinding_t MaterialTexture(IMaterial *material, const GL46MaterialInfo_t *info, int slot, bool *srgb,
									   ShaderAPITextureHandle_t *handleOut)
{
	if (srgb)
		*srgb = false;
	if (handleOut)
		*handleOut = 0;
	if (material)
	{
		ShaderAPITextureHandle_t handle = VarTextureHandle(info->m_pVars[MV_BASETEXTURE], info->m_pVars[MV_FRAME]);
		if (handle)
		{
			if (handleOut)
				*handleOut = handle;
			if (srgb)
				*srgb = GL46_TextureIsSRGB(handle);
			RenderBinding_t b = GL46_TextureBinding(handle, slot);
			if (RenderHandle_IsValid(b.m_Handle))
				return b;
		}
	}
	else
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

// A three-component value, and a default for a var that is not set or is not a vector.
static void GetVar3(IMaterialVar *pVar, float *pOut, float r, float g, float b)
{
	pOut[0] = r;
	pOut[1] = g;
	pOut[2] = b;
	if (!VarDefined(pVar))
		return;
	if (pVar->GetType() == MATERIAL_VAR_TYPE_VECTOR)
	{
		pVar->GetVecValue(pOut, 3);
		// "$phongtint 5" is read as (5, 0, 0); one number means all three.
		if (pOut[0] != 0.0f && pOut[1] == 0.0f && pOut[2] == 0.0f)
			pOut[1] = pOut[2] = pOut[0];
	}
	else
	{
		pOut[1] = pOut[2] = pOut[0] = pVar->GetFloatValue();
	}
}

static float GetVar1(IMaterialVar *pVar, float flDefault)
{
	return VarDefined(pVar) ? pVar->GetFloatValue() : flDefault;
}

// The eye, in world space: the translation of the inverse view matrix.
static void GetEyePosition(float *pOut, float *pPerspective)
{
	VMatrix viewInverse;
	MatrixInverseTR(GL46_GetState().matrices[MATERIAL_VIEW].Tail(), viewInverse);
	Vector eye = viewInverse.GetTranslation();
	pOut[0] = eye.x;
	pOut[1] = eye.y;
	pOut[2] = eye.z;
	// A perspective projection gets w from x, y or z; an orthographic one has 1.
	const VMatrix &projection = GL46_GetState().matrices[MATERIAL_PROJECTION].Tail();
	*pPerspective = (fabs(projection[3][0]) + fabs(projection[3][1]) + fabs(projection[3][2]) > 1e-6f) ? 1.0f : 0.0f;
}

// The colour a fogged draw fades to.  A material says which through the fog
// mode of its state snapshot: the scene fog colour, or black for additive
// materials and grey for mod2x decals, so that they vanish into the fog.
static void GetFogColor(ShaderFogMode_t fogMode, const GL46FogState_t &fog, bool bLinear, float *pOut)
{
	float color[3] = {0, 0, 0};
	switch (fogMode)
	{
	case SHADER_FOGMODE_FOGCOLOR:
		color[0] = fog.m_Color[0] / 255.0f;
		color[1] = fog.m_Color[1] / 255.0f;
		color[2] = fog.m_Color[2] / 255.0f;
		break;
	case SHADER_FOGMODE_GREY:
	case SHADER_FOGMODE_OO_OVERBRIGHT:
		color[0] = color[1] = color[2] = 0.5f;
		break;
	case SHADER_FOGMODE_WHITE:
		color[0] = color[1] = color[2] = 1.0f;
		break;
	default:
		break;	// SHADER_FOGMODE_BLACK
	}
	for (int c = 0; c < 3; ++c)
		pOut[c] = bLinear ? powf(color[c], 2.2f) : color[c];
}

//-----------------------------------------------------------------------------
// Loading the programs
//-----------------------------------------------------------------------------
static void GL46_DestroyAllPrograms()
{
	DestroyStages(0);
	s_sourceTexts.clear();
	s_programSources.clear();
	s_namedPrograms.clear();
	s_materialInfo.Purge();
	s_globalPackSource = -1;
	s_bShaderPackActive = false;
	s_nDefaultTexts = s_nDefaultPrograms = 0;
	s_nBuiltPrograms = s_nFailedPrograms = 0;
}

// Drops whatever came from a pack; the defaults and their variants stay.
static void GL46_DestroyPackPrograms()
{
	DestroyStages(s_nDefaultTexts);
	s_sourceTexts.resize(s_nDefaultTexts);
	s_programSources.resize(s_nDefaultPrograms);
	s_namedPrograms.clear();
	s_materialInfo.Purge();		// every material resolves its shader's entry again
	s_globalPackSource = -1;
	s_bShaderPackActive = false;
}

// What is built and in use right now, over the defaults and the pack.
static void CountPrograms(uint32 &nLive, uint32 &nFailed)
{
	nLive = nFailed = 0;
	for (size_t i = 0; i < s_programSources.size(); ++i)
	{
		for (size_t j = 0; j < s_programSources[i].m_Programs.size(); ++j)
		{
			if (s_programSources[i].m_Programs[j].m_bFailed)
				++nFailed;
			else
				++nLive;
		}
	}
}

static void GL46_BuildDefaultPrograms()
{
	for (int family = 0; family < GL46_FAMILY_COUNT; ++family)
	{
		if (GL46_GetProgramFamily((GL46ShaderFamily_t)family) != family)
			continue;	// shares the program of an earlier family
		const int nVertex = AddSourceText(RENDER_SHADER_STAGE_VERTEX, GL46_GetFamilySource((GL46ShaderFamily_t)family, true));
		const int nFragment = AddSourceText(RENDER_SHADER_STAGE_PIXEL, GL46_GetFamilySource((GL46ShaderFamily_t)family, false));
		const int nSource = ProgramSourceFor(nVertex, nFragment, true, GL46_GetShaderFamilyName((GL46ShaderFamily_t)family));
		for (int member = family; member < GL46_FAMILY_COUNT; ++member)
		{
			if (GL46_GetProgramFamily((GL46ShaderFamily_t)member) == family)
				s_defaultSource[member] = nSource;
		}
		PrecompileProgram(nSource);
	}
	s_nDefaultTexts = s_sourceTexts.size();
	s_nDefaultPrograms = s_programSources.size();
	GL46Program_t generic;
	ProgramFor(s_defaultSource[GL46_FAMILY_GENERIC], 0, generic);
	s_vs = generic.m_Vertex;
	s_ps = generic.m_Fragment;
}

// Reads the pack from disk and builds whatever programs it provides.  A file
// that does not build is left out of the drawing, see SelectProgram.
static void GL46_LoadShaderPackPrograms()
{
	GL46_DestroyPackPrograms();
	if (!s_device)
		return;

	bool bGenerated = false;
	const char *pRequested = mat_shaderpack.GetString();
	const bool bAuto = !pRequested || !pRequested[0];
	if (bAuto || V_stricmp(pRequested, "off") && V_stricmp(pRequested, "none") && V_stricmp(pRequested, "0"))
	{
		if (GL46_ShaderPack_Load(pRequested))
		{
			s_bShaderPackActive = true;
		}
		else if ((bAuto || !V_stricmp(pRequested, GL46_ShaderPack_GetDefaultPackName())) &&
				 mat_shaderpack_generate.GetBool() && GL46_ShaderPack_GenerateDefault())
		{
			// No addon ships GLSL.  Write the default programs out as a pack,
			// so that there is something to edit, and read that back.
			bGenerated = GL46_ShaderPack_Load(pRequested) != false;
			s_bShaderPackActive = bGenerated;
		}
	}
	if (!s_bShaderPackActive)
		return;

	const double flStart = Plat_FloatTime();
	GL46ShaderPackProgram_t global;
	if (GL46_ShaderPack_GetGlobalProgram(global))
	{
		// A stage the pack leaves out is the generic one, as before there were families.
		const GL46ProgramSource_t &generic = s_programSources[s_defaultSource[GL46_FAMILY_GENERIC]];
		const int nVertex = global.m_pVertex ? AddSourceText(RENDER_SHADER_STAGE_VERTEX, global.m_pVertex) : generic.m_nVertex;
		const int nFragment = global.m_pFragment ? AddSourceText(RENDER_SHADER_STAGE_PIXEL, global.m_pFragment) : generic.m_nFragment;
		s_globalPackSource = ProgramSourceFor(nVertex, nFragment, false, "pack material");
	}
	// A material shader's files.  A stage it leaves out is the default one of
	// the shader's family, so that a pack can change the fragment of a shader
	// and keep its vertex stage.
	int nResolved = 0;
	const int nMaterialCount = GL46_ShaderPack_GetMaterialCount();
	for (int i = 0; i < nMaterialCount; ++i)
	{
		const char *pName = GL46_ShaderPack_GetMaterialName(i);
		GL46ShaderPackProgram_t program;
		if (!pName || !GL46_ShaderPack_GetMaterialProgram(pName, program))
			continue;
		const GL46ProgramSource_t &fallback = s_programSources[s_defaultSource[GL46_GetShaderFamily(pName)]];
		const int nVertex = program.m_pVertex ? AddSourceText(RENDER_SHADER_STAGE_VERTEX, program.m_pVertex) : fallback.m_nVertex;
		const int nFragment = program.m_pFragment ? AddSourceText(RENDER_SHADER_STAGE_PIXEL, program.m_pFragment) : fallback.m_nFragment;
		GL46NamedProgram_t entry;
		V_strncpy(entry.m_Name, pName, sizeof(entry.m_Name));
		entry.m_nSource = ProgramSourceFor(nVertex, nFragment, false, pName);
		s_namedPrograms.push_back(entry);
		++nResolved;
	}
	const uint32 nProgramsBefore = s_nBuiltPrograms;
	for (size_t i = s_nDefaultPrograms; i < s_programSources.size(); ++i)
		PrecompileProgram((int)i);
	Msg("[shaderapigl] shader pack '%s' loaded from %s%s: %d material shader(s), %u program(s) built in %.0fms\n",
		GL46_ShaderPack_GetName(), GL46_ShaderPack_GetPath(), bGenerated ? " (generated from the default programs)" : "", nResolved,
		s_nBuiltPrograms - nProgramsBefore, (Plat_FloatTime() - flStart) * 1000.0);
}

static void GL46_ReloadShaderPack_f()
{
	if (!s_device)
		return;
	GL46_LoadShaderPackPrograms();
	if (!s_bShaderPackActive)
		Msg("[shaderapigl] no shader pack active; the built-in default programs are in use\n");
}

static void GL46_ListShaderPacks_f()
{
	GL46_ShaderPack_List();
}

static void GL46_RegenerateShaderPack_f(const CCommand &args)
{
	// Without a pack the active one is brought up to date, or the default pack
	// when none is; without a shader name, every shader of it.
	const char *pActive = GL46_ShaderPack_GetName();
	const char *pPack = args.ArgC() > 1 ? args[1] : NULL;
	if (!pPack || !pPack[0] || !V_stricmp(pPack, "all"))
		pPack = pActive[0] ? pActive : GL46_ShaderPack_GetDefaultPackName();
	const char *pShader = args.ArgC() > 2 ? args[2] : NULL;
	const int nWritten = GL46_ShaderPack_Generate(pPack, pShader, true);
	if (nWritten >= 0 && s_device)
		GL46_LoadShaderPackPrograms();
	Msg("[shaderapigl] %d shader file(s) written\n", nWritten);
}

// Called once per presented frame: notices edits to the pack's GLSL files (or a
// change to mat_shaderpack) and rebuilds between two frames.  Content is hashed
// at ~2 Hz, which is far cheaper than the frame itself and immune to same-second
// saves of identical size.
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
// Depth range lives outside the draw packet, so it is set right here, ahead of
// submitting the draw that was recorded with it.  Scissor and stencil travel
// inside the pipeline key and need nothing of the kind.
static void ApplyDepthRange()
{
	GL46State &s = GL46_GetState();
	const float minZ = s.viewportValid ? s.viewport.m_flMinZ : 0.0f;
	const float maxZ = s.viewportValid ? s.viewport.m_flMaxZ : 1.0f;
	if (s_depthRangeValid && s_depthRange[0] == minZ && s_depthRange[1] == maxZ)
		return;
	s_depthRange[0] = minZ;
	s_depthRange[1] = maxZ;
	s_depthRangeValid = true;
	glDepthRange(minZ, maxZ);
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
	// A fresh context starts with the default depth range; forget the cached one.
	s_depthRangeValid = false;
	GL46_SetBackBufferSize(w, h);
	// The pools are allocated once and filled by index: resizing per draw would
	// zero-fill every vertex again.
	s_drawVertices.resize(s_maxVertices);
	s_drawIndices.resize(s_maxIndices);
	s_drawBindings.reserve(GL46_SLOT_COUNT);
	s_drawConstants.resize(sizeof(DrawConstants));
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
	// One program per shader family, each in the variants the scene needs, and
	// then whatever a shader pack replaces.
	const double flStart = Plat_FloatTime();
	GL46_BuildDefaultPrograms();
	Msg("[shaderapigl] default material programs: %u program(s) built in %.0fms\n", s_nBuiltPrograms,
		(Plat_FloatTime() - flStart) * 1000.0);
	GL46_LoadShaderPackPrograms();
	V_strncpy(s_lastRequestedPack, mat_shaderpack.GetString(), sizeof(s_lastRequestedPack));
	return RenderHandle_IsValid(s_vs) && RenderHandle_IsValid(s_ps) && RenderHandle_IsValid(s_layout) &&
		   RenderHandle_IsValid(s_vb) && RenderHandle_IsValid(s_ib) && RenderHandle_IsValid(s_white);
}
void GL46_ShutdownRenderer()
{
	if (s_device)
	{
		GL46_DestroyAllPrograms();
		GL46_ShaderPack_Shutdown();
		GL46_ShutdownTextures();
		s_device->Shutdown();
		s_device = NULL;
		s_vs = s_ps = RenderHandle_Invalid();
	}
}

//-----------------------------------------------------------------------------
// Self-test hooks
//
// shaderapigl_selftest has no material system, so it stands a material in
// for the draws it makes (GL46SelfTestMaterial_t in shaderapigl_runtime.h).
//-----------------------------------------------------------------------------
COMPILE_TIME_ASSERT( GL46_SLOT_COUNT == sizeof( ( (GL46SelfTestMaterial_t *)NULL )->m_Textures ) /
									 sizeof( ShaderAPITextureHandle_t ) );
static const GL46SelfTestMaterial_t *s_pSelfTestMaterial = NULL;

#if defined(_WIN32)
#define GL46_SELFTEST_EXPORT extern "C" __declspec(dllexport)
#else
#define GL46_SELFTEST_EXPORT extern "C"
#endif

GL46_SELFTEST_EXPORT void GL46_SelfTestSetMaterial(const GL46SelfTestMaterial_t *pMaterial)
{
	s_pSelfTestMaterial = pMaterial;
}

// Builds every variant of a family's default program: each feature it supports
// on its own, all of them together, and the given extra combinations.  Returns
// how many do not build.
GL46_SELFTEST_EXPORT int GL46_SelfTestCompileFamily(int nFamily, uint32 nExtraBits)
{
	if (!s_device || nFamily < 0 || nFamily >= GL46_FAMILY_COUNT)
		return 1;
	int nFailures = 0;
	const uint32 nMask = GL46_GetFamilyVariantMask((GL46ShaderFamily_t)nFamily) | nExtraBits;
	for (int i = 0; i < GL46_GetVariantCount(); ++i)
	{
		GL46Program_t program;
		ProgramFor(s_defaultSource[GL46_GetProgramFamily((GL46ShaderFamily_t)nFamily)], nMask & GL46_GetVariantBit(i), program);
		nFailures += program.m_bFailed ? 1 : 0;
	}
	GL46Program_t program;
	ProgramFor(s_defaultSource[GL46_GetProgramFamily((GL46ShaderFamily_t)nFamily)], nMask, program);
	return nFailures + (program.m_bFailed ? 1 : 0);
}

void GL46_DrawMesh(const GL46MeshData &mesh)
{
	if (!s_device || mesh.m_nVertexCount <= 0 || mesh.m_nDrawIndexCount <= 0)
		return;
	const double flDrawStart = Plat_FloatTime();
	if ((unsigned)mesh.m_nVertexCount > s_maxVertices || (unsigned)mesh.m_nDrawIndexCount > s_maxIndices)
	{
		// Only this draw is lost; the ones before and after it are untouched.
		Warning("[shaderapigl] mesh exceeds streaming capacity\n");
		return;
	}
	GL46State &s = GL46_GetState();
	IMaterial *mat = s_pSelfTestMaterial ? NULL : (s.boundMaterial ? s.boundMaterial : mesh.m_pMaterial);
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
	ApplyDepthRange();
	const VertexDesc_t &d = mesh.m_VertexDesc;
	const bool hasNormal = (mesh.m_VertexFormat & VERTEX_NORMAL) != 0;
	const bool hasColor = (mesh.m_VertexFormat & VERTEX_COLOR) != 0;
	const bool compressed = CompressionType(mesh.m_VertexFormat) != VERTEX_COMPRESSION_NONE;
	const bool hasUV = TexCoordSize(0, mesh.m_VertexFormat) >= 2;
	const bool hasLightUV = TexCoordSize(1, mesh.m_VertexFormat) >= 2;
	const bool hasBones = s.numBoneWeights > 0 && (mesh.m_VertexFormat & VERTEX_BONE_INDEX) && s.numBones > 0;
	const bool hasFlex = mesh.m_pFlexVertices != NULL && mesh.m_FlexDesc.m_VertexSize_Position > 0;
	const bool hasColorMesh = mesh.m_pColorVertices != NULL;
	const char *pShaderName = mat ? mat->GetShaderName() : (s_pSelfTestMaterial ? s_pSelfTestMaterial->m_pShaderName : NULL);
	const GL46MaterialInfo_t *info = mat ? &MaterialInfo(mat, pShaderName) : NULL;
	const GL46ShaderFamily_t family = info ? info->m_Family : GL46_GetShaderFamily(pShaderName);
	const uint32 nFamilyMask = GL46_GetFamilyVariantMask(family);
	// The single program the renderer started with decides by shader name whether
	// it lights a material; a program that tests the feature macros is told.
	const bool bVertexLitByName = pShaderName && (V_stristr(pShaderName, "VertexLit") || V_stristr(pShaderName, "Skin"));
	const bool bLightmappedByName = pShaderName && V_stristr(pShaderName, "Lightmapped");

	// Which features this draw uses.
	uint32 nBits = 0;
	ShaderAPITextureHandle_t featureTexture[GL46_SLOT_COUNT] = {};
	if (s_pSelfTestMaterial)
	{
		nBits = s_pSelfTestMaterial->m_nVariantBits;
		for (int slot = 0; slot < GL46_SLOT_COUNT; ++slot)
			featureTexture[slot] = s_pSelfTestMaterial->m_Textures[slot];
	}
	else if (info)
	{
		IMaterialVar *const *vars = info->m_pVars;
		IMaterialVar *pBase = vars[MV_BASETEXTURE];
		IMaterialVar *pBump = vars[MV_BUMPMAP];
		IMaterialVar *pEnvmap = vars[MV_ENVMAP];
		IMaterialVar *pPhongExponent = vars[MV_PHONGEXPONENTTEXTURE];
		IMaterialVar *pEnvmapMask = vars[MV_ENVMAPMASK];
		if (VarTexture(pBump))
		{
			nBits |= GL46_V_BUMPMAP;
			featureTexture[GL46_SLOT_BUMP] = VarTextureHandle(pBump, vars[MV_BUMPFRAME]);
		}
		if (VarTexture(pEnvmap) && !mat->GetMaterialVarFlag(MATERIAL_VAR_ENVMAPSPHERE))
		{
			// The sampler is a cubemap; a sphere map is left out rather than sampled as one.
			ITexture *pTexture = pEnvmap->GetTextureValue();
			ShaderAPITextureHandle_t handle = VarTextureHandle(pEnvmap, NULL);
			if (pTexture && pTexture->IsCubeMap() && GL46_IsTexture(handle))
			{
				nBits |= GL46_V_ENVMAP;
				featureTexture[GL46_SLOT_ENVMAP] = handle;
			}
		}
		// One mask texture serves the reflection and the highlight: the exponent
		// texture where there is phong, else the envmap mask.
		IMaterialVar *pMask = GetVar1(vars[MV_PHONG], 0.0f) > 0.5f ? pPhongExponent : pEnvmapMask;
		if (VarDefined(vars[MV_PHONG]) && GetVar1(vars[MV_PHONG], 0.0f) > 0.5f)
			nBits |= GL46_V_PHONG;
		if (VarTexture(pMask))
		{
			nBits |= GL46_V_MASK;
			featureTexture[GL46_SLOT_MASK] = VarTextureHandle(pMask, NULL);
		}
		else if ((nBits & GL46_V_ENVMAP) && mat->GetMaterialVarFlag(MATERIAL_VAR_BASEALPHAENVMAPMASK))
		{
			// The mask is in the alpha of the base texture.
			nBits |= GL46_V_MASK;
			featureTexture[GL46_SLOT_MASK] = VarTextureHandle(pBase, vars[MV_FRAME]);
		}
		else if ((nBits & GL46_V_BUMPMAP) && mat->GetMaterialVarFlag(MATERIAL_VAR_NORMALMAPALPHAENVMAPMASK))
		{
			nBits |= GL46_V_MASK;
			featureTexture[GL46_SLOT_MASK] = featureTexture[GL46_SLOT_BUMP];
		}
		if (VarTexture(vars[MV_DETAIL]))
		{
			nBits |= GL46_V_DETAIL;
			featureTexture[GL46_SLOT_DETAIL] = VarTextureHandle(vars[MV_DETAIL], NULL);
		}
		IMaterialVar *pSelfIllumMask = vars[MV_SELFILLUMMASK];
		const bool bSelfIllum = mat->GetMaterialVarFlag(MATERIAL_VAR_SELFILLUM) || VarDefined(vars[MV_SELFILLUM]) ||
								VarTexture(pSelfIllumMask);
		if (bSelfIllum)
		{
			nBits |= GL46_V_SELFILLUM;
			if (VarTexture(pSelfIllumMask))
			{
				nBits |= GL46_V_SELFILLUM_TEXTURE;
				featureTexture[GL46_SLOT_SELFILLUM] = VarTextureHandle(pSelfIllumMask, NULL);
			}
		}
		if (VarDefined(vars[MV_HALFLAMBERT]) && GetVar1(vars[MV_HALFLAMBERT], 0.0f) > 0.5f)
			nBits |= GL46_V_HALFLAMBERT;
		IMaterialVar *pTexture2 = VarTexture(vars[MV_TEXTURE2]) ? vars[MV_TEXTURE2] : vars[MV_BASETEXTURE2];
		if (VarTexture(pTexture2))
		{
			nBits |= GL46_V_TEXTURE2;
			// A transition between two world materials picks between its textures
			// by vertex alpha; every other two-texture shader multiplies them.
			if (pShaderName && V_stristr(pShaderName, "transition"))
				nBits |= GL46_V_TEXTURE2_BLEND;
			featureTexture[GL46_SLOT_TEXTURE2] = VarTextureHandle(pTexture2, vars[MV_FRAME]);
		}
		if (VarTexture(vars[MV_TEXTURE3]))
		{
			nBits |= GL46_V_TEXTURE3;
			featureTexture[GL46_SLOT_TEXTURE3] = VarTextureHandle(vars[MV_TEXTURE3], NULL);
		}
	}
	// ... and the ones the scene switches on: the surface lightmap, the flashlight, the fog.
	const bool bHasLightmap = (nFamilyMask & GL46_V_LIGHTMAP) != 0;
	bool bLightmapBound = false;
	if (bHasLightmap && hasLightUV && g_pShaderUtil)
	{
		g_pShaderUtil->BindStandardTexture((Sampler_t)1, TEXTURE_LIGHTMAP);
		RenderBinding_t lm = GL46_GetTextureBinding(1);
		bLightmapBound = RenderHandle_IsValid(lm.m_Handle);
	}
	if (bLightmapBound)
		nBits |= GL46_V_LIGHTMAP;
	if (s_flashlight.m_bEnable)
		nBits |= GL46_V_FLASHLIGHT;
	// How the material fades into the fog is its shader's say (the fog mode of
	// its state snapshot); without a snapshot the material flags stand in.
	const GL46FogState_t &fog = s.fog;
	ShaderFogMode_t fogKind = SHADER_FOGMODE_DISABLED;
	const RenderPipelineKey *snapshot = s.passActive ? s.Snapshot(s.currentSnapshot) : NULL;
	if (fog.m_Mode != MATERIAL_FOG_NONE && (nFamilyMask & GL46_V_FOG))
	{
		if (snapshot)
			fogKind = snapshot->fogMode;
		else if (mat && mat->GetMaterialVarFlag(MATERIAL_VAR_NOFOG))
			fogKind = SHADER_FOGMODE_DISABLED;
		else if (mat && mat->GetMaterialVarFlag(MATERIAL_VAR_ADDITIVE))
			fogKind = SHADER_FOGMODE_BLACK;
		else
			fogKind = SHADER_FOGMODE_FOGCOLOR;
		if (fogKind != SHADER_FOGMODE_DISABLED)
			nBits |= GL46_V_FOG;
	}
	nBits &= nFamilyMask;

	// The program: the pack's files for this material shader, else the pack's
	// whole-program files, else the default program of the family.
	int nNamedProgram = info ? info->m_nNamedProgram : (pShaderName ? NamedProgramIndex(pShaderName) : -1);
	int nSource = s_defaultSource[family];
	if (nNamedProgram >= 0)
		nSource = s_namedPrograms[nNamedProgram].m_nSource;
	else if (s_globalPackSource >= 0)
		nSource = s_globalPackSource;
	GL46SelectedProgram_t selected;
	SelectProgram(nSource, nBits, family, selected);
	const uint32 nUsedBits = selected.m_nBits;
	const bool bAware = selected.m_bFeatureAware;
	// What the program is told about the draw.  The one program the renderer
	// started with goes by the shader name and the uniforms; a program that
	// tests the feature macros goes by its variant.
	const bool bLightFeeds = bVertexLitByName || (bAware && (family == GL46_FAMILY_VERTEXLIT || family == GL46_FAMILY_EYE));
	const bool bLightmapped = bAware ? (nUsedBits & GL46_V_LIGHTMAP) != 0 : (bLightmappedByName && bLightmapBound);
	const bool bFlashlightLit =
		bAware ? (nUsedBits & GL46_V_FLASHLIGHT) != 0 : (s_flashlight.m_bEnable && ((bLightmappedByName && hasLightUV) || bVertexLitByName));

	// Convert straight into the staging pool: a temporary copy would touch the
	// same vertex bytes twice for no benefit.  Every draw starts at offset 0.
	// The normal is read when something shades with it: CPU lighting, skinning,
	// or a feature of the program's variant (and per-pixel lighting itself).
	const bool needNormal = hasNormal && (bLightFeeds || hasBones || (nUsedBits & GL46_V_NEEDS_NORMAL) != 0);
	const double flConvertStart = Plat_FloatTime();
	// Nothing in this path needs the normal (no CPU lighting, no skinning), so
	// compressed normals cost nothing here either.
	if (!hasBones && !hasFlex && !hasColor && !hasColorMesh && !bVertexLitByName)
	{
		s_windowFastVerts += (uint64)vertexCount;
		// The common world-surface case: a plain attribute copy with no
		// per-vertex branching.
		NativeVertex *dst = s_drawVertices.data();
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
			NativeVertex &v = s_drawVertices[i - firstVertex];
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
	if (bLightFeeds)
	{
		// The ambient cube and the four local light slots; the single program
		// of the renderer lights with them in the vertex stage, and is told to.
		constants.extra[0] = bVertexLitByName ? 1.0f : 0.0f;
		constants.extra[1] = hasColorMesh ? 1.0f : 0.0f;
		for (int face = 0; face < 6; ++face)
			for (int c = 0; c < 3; ++c)
				constants.ambient[face][c] = s.ambientCube[face][c];
		for (int i = 0; i < 4; ++i)
		{
			const LightDesc_t &light = s.lights[i];
			// Five rows per light: type and cone, position, direction, colour, and
			// the attenuation scattered over the w components.
			float *row0 = constants.lights[i * 5 + 0];
			row0[0] = (float)light.m_Type;
			row0[1] = light.m_Range;
			row0[2] = light.m_ThetaDot;
			row0[3] = light.m_PhiDot;
			float *row1 = constants.lights[i * 5 + 1];
			row1[0] = light.m_Position[0];
			row1[1] = light.m_Position[1];
			row1[2] = light.m_Position[2];
			row1[3] = light.m_Falloff;
			float *row2 = constants.lights[i * 5 + 2];
			row2[0] = light.m_Direction[0];
			row2[1] = light.m_Direction[1];
			row2[2] = light.m_Direction[2];
			row2[3] = light.m_Attenuation0;
			float *row3 = constants.lights[i * 5 + 3];
			row3[0] = light.m_Color[0];
			row3[1] = light.m_Color[1];
			row3[2] = light.m_Color[2];
			row3[3] = light.m_Attenuation1;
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
	RenderBinding_t bindings[GL46_SLOT_COUNT];
	for (int slot = 0; slot < GL46_SLOT_COUNT; ++slot)
		bindings[slot] = WhiteBinding(slot);
	bindings[0] = MaterialTexture(mat, info, 0, &baseSRGB, &baseTexture);
	if (s_pSelfTestMaterial)
	{
		baseTexture = featureTexture[0];
		bindings[0] = HandleBinding(baseTexture, 0);
		baseSRGB = baseTexture ? GL46_TextureIsSRGB(baseTexture) : false;
	}
	// GL renders targets bottom-up; flip V when sampling one so the engine's
	// top-left texture convention still holds for sub-views and mirror cameras.
	constants.lighting[2] = (baseTexture && GL46_TextureIsRenderTarget(baseTexture)) ? 1.0f : 0.0f;
	constants.lighting[0] = 1.0f;
	if (bLightmapBound)
	{
		// The single program of the renderer multiplies the lightmap in when
		// told to by a uniform; a program that tests the feature macros needs
		// the lightmap in the variant, which is what bLightmapped says.
		bindings[1] = GL46_GetTextureBinding(1);
		constants.lighting[0] = GL46_LightmapScaleForSlot(1);
	}
	constants.parameters[2] = bLightmapped ? 1.0f : 0.0f;
	constants.lighting[1] = (baseSRGB || bVertexLitByName || bLightmapped || (bAware && (family == GL46_FAMILY_VERTEXLIT || family == GL46_FAMILY_EYE)))
								? 1.0f
								: 0.0f;
	if (bFlashlightLit)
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
		// A stale handle falls back to the white texture (unmasked cone) and the
		// shadow compare is switched off, rather than submitting an invalid binding.
		if (s_flashlight.m_hSpotTexture)
			bindings[2] = HandleBinding(s_flashlight.m_hSpotTexture, 2);
		if (s_flashlight.m_bEnableShadows && s_flashlight.m_hDepthTexture)
		{
			bindings[3] = HandleBinding(s_flashlight.m_hDepthTexture, 3);
			if (!RenderHandle_IsValid(GL46_TextureBinding(s_flashlight.m_hDepthTexture, 3).m_Handle))
				constants.flashlightFlags[1] = 0.0f;
		}
		if (g_pShaderUtil)
		{
			g_pShaderUtil->BindStandardTexture((Sampler_t)4, TEXTURE_SHADOW_NOISE_2D);
			RenderBinding_t noise = GL46_GetTextureBinding(4);
			if (RenderHandle_IsValid(noise.m_Handle))
				bindings[4] = noise;
		}
	}
	// The samplers and the constants of the material features this draw has.
	if (!s_pSelfTestMaterial && info)
	{
		IMaterialVar *const *vars = info->m_pVars;
		const bool bLinear = constants.lighting[1] > 0.5f;
		if (nUsedBits & GL46_V_SELFILLUM)
		{
			// As in the DX9 shaders: the self-illumination is $selfillumtint
			// times the base texture.  "$selfillum" "1" in a VMT only sets the
			// self-illumination flag of the material, which is what switched this on.
			GetVar3(vars[MV_SELFILLUMTINT], constants.selfIllum, 1, 1, 1);
			constants.selfIllum[3] = 1.0f;
			if (bLinear)
				for (int c = 0; c < 3; ++c)
					constants.selfIllum[c] = powf(constants.selfIllum[c], 2.2f);
		}
		if (nUsedBits & GL46_V_DETAIL)
		{
			constants.detail[0] = GetVar1(vars[MV_DETAILSCALE], 4.0f);
			constants.detail[1] = GetVar1(vars[MV_DETAILBLENDMODE], 0.0f);
			constants.detail[2] = GetVar1(vars[MV_DETAILBLENDFACTOR], 1.0f);
		}
		if (nUsedBits & GL46_V_BUMPMAP)
			constants.detail[3] = GetVar1(vars[MV_BUMPMAPSCALE], 1.0f);
		if (nUsedBits & GL46_V_ENVMAP)
		{
			GetVar3(vars[MV_ENVMAPTINT], constants.envmap, 1, 1, 1);
			// LightmappedGeneric fades its reflection in by $fresnelreflection,
			// the model shaders by $envmapfresnel (none, by default).
			IMaterialVar *pFresnel = vars[MV_FRESNELREFLECTION] ? vars[MV_FRESNELREFLECTION] : vars[MV_ENVMAPFRESNEL];
			constants.envmap[3] = pFresnel ? GetVar1(pFresnel, 0.0f) : 1.0f;
		}
		if (nUsedBits & GL46_V_PHONG)
		{
			constants.phong[0] = GetVar1(vars[MV_PHONGEXPONENT], 5.0f);
			constants.phong[1] = GetVar1(vars[MV_PHONGBOOST], 1.0f);
			// $phongfresnelranges: where the highlight fades out towards the
			// viewer, and how much of it is left when the surface faces them.
			constants.phong[2] = 0.0f;
			constants.phong[3] = 0.5f;
			constants.phongTint[3] = 1.0f;
			if (VarDefined(vars[MV_PHONGFRESNELRANGES]) && vars[MV_PHONGFRESNELRANGES]->GetType() == MATERIAL_VAR_TYPE_VECTOR)
			{
				float ranges[4] = {0, 0.5f, 1, 0};
				vars[MV_PHONGFRESNELRANGES]->GetVecValue(ranges, 3);
				constants.phong[2] = ranges[0];
				constants.phong[3] = ranges[1];
				constants.phongTint[3] = ranges[2];
			}
			GetVar3(vars[MV_PHONGTINT], constants.phongTint, 1, 1, 1);
			if (bLinear)
				for (int c = 0; c < 3; ++c)
					constants.phongTint[c] = powf(constants.phongTint[c], 2.2f);
		}
		if (family == GL46_FAMILY_SCREENSPACE)
		{
			// The weights of the second and third texture ($c1_x..$c1_w, $c2_x..$c2_w).
			for (int c = 0; c < 4; ++c)
				constants.selfIllum[c] = GetVar1(vars[MV_C1_X + c], 0.0f);
			for (int c = 0; c < 4; ++c)
				constants.phongTint[c] = GetVar1(vars[MV_C2_X + c], 0.0f);
		}
	}
	else if (s_pSelfTestMaterial)
	{
		memcpy(constants.selfIllum, s_pSelfTestMaterial->m_SelfIllum, sizeof(constants.selfIllum));
		memcpy(constants.detail, s_pSelfTestMaterial->m_Detail, sizeof(constants.detail));
		memcpy(constants.envmap, s_pSelfTestMaterial->m_Envmap, sizeof(constants.envmap));
		memcpy(constants.phong, s_pSelfTestMaterial->m_Phong, sizeof(constants.phong));
		memcpy(constants.phongTint, s_pSelfTestMaterial->m_PhongTint, sizeof(constants.phongTint));
	}
	if (nUsedBits & (GL46_V_FOG | GL46_V_ENVMAP | GL46_V_PHONG | GL46_V_BUMPMAP))
	{
		GetEyePosition(constants.cameraPos, &constants.cameraPos[3]);
		if (nUsedBits & GL46_V_FOG)
		{
			constants.fogParams[0] = fog.m_flStart;
			constants.fogParams[1] = fog.m_flEnd;
			constants.fogParams[2] = fog.m_flMaxDensity;
			constants.fogParams[3] = fog.m_Mode == MATERIAL_FOG_LINEAR_BELOW_FOG_Z ? 2.0f : 1.0f;
			constants.fogColor[3] = fog.m_flFogZ;
			GetFogColor(fogKind, fog, constants.lighting[1] > 0.5f, constants.fogColor);
		}
	}
	// Every sampler the program declares gets a texture, up to the last one it
	// declares; a texture that is missing is the white one.
	int nBindingCount = bFlashlightLit ? 5 : 2;
	for (int slot = GL46_SLOT_BUMP; slot < GL46_SLOT_COUNT; ++slot)
	{
		if (!(nUsedBits & s_slotBits[slot]))
			continue;
		bindings[slot] = HandleBinding(featureTexture[slot], slot);
		nBindingCount = slot + 1;
	}
	s_bindCpu += Plat_FloatTime() - flBindStart;
	RenderPassDesc_t pass = {};
	RenderDrawItem_t draw = {};
	SetPassViewport(pass);
	pass.m_nDrawCount = 1;
	draw.m_Pipeline.m_VertexShader = selected.m_Vertex;
	draw.m_Pipeline.m_PixelShader = selected.m_Fragment;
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
	// Scissor rectangle and stencil state ride on the draw's pipeline key, so the
	// device applies them for this draw alone.
	p.m_nScissorX = (uint16)MAX(0, s.scissorRect[0]);
	p.m_nScissorY = (uint16)MAX(0, s.scissorRect[1]);
	p.m_nScissorW = (uint16)MAX(0, s.scissorRect[2] - s.scissorRect[0]);
	p.m_nScissorH = (uint16)MAX(0, s.scissorRect[3] - s.scissorRect[1]);
	p.m_bStencilEnable = s.pipeline.stencil;
	p.m_nStencilFunc = (uint8)clamp((int)s.pipeline.stencilFunc, 0, 7);
	p.m_nStencilRef = (uint8)s.pipeline.stencilReference;
	p.m_nStencilReadMask = (uint8)s.pipeline.stencilMask;
	p.m_nStencilWriteMask = (uint8)s.pipeline.stencilWriteMask;
	p.m_nStencilFail = (uint8)clamp((int)s.pipeline.stencilFail, 0, 7);
	p.m_nStencilZFail = (uint8)clamp((int)s.pipeline.stencilDepthFail, 0, 7);
	p.m_nStencilPass = (uint8)clamp((int)s.pipeline.stencilPass, 0, 7);
	p.m_SrcBlend = RENDER_BLEND_SRC_ALPHA;
	p.m_DstBlend = RENDER_BLEND_ONE_MINUS_SRC_ALPHA;
	p.m_SrcBlendAlpha = RENDER_BLEND_ONE;
	p.m_DstBlendAlpha = RENDER_BLEND_ONE_MINUS_SRC_ALPHA;
	bool materialTranslucent = false;
	// Families that are composited over the scene rather than painted into it.
	// They must blend even when the material never says $translucent/$additive,
	// which is the case for most sprite, particle and screenspace content.
	bool bCompositedFamily = family == GL46_FAMILY_PARTICLE || family == GL46_FAMILY_SCREENSPACE;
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
		// The vertex stream only carries a colour when the shader's vertex format
		// asked for one, so it is authoritative: apply it for every family that
		// shades from its base texture.  The lightmapped world families keep their
		// own rules (their colour stream is a blend weight, not a tint).
		const bool bColorStream = hasColor || mesh.m_pColorVertices != NULL;
		const bool bTintFamily = family != GL46_FAMILY_LIGHTMAPPED && family != GL46_FAMILY_TWOTEXTURE;
		const bool bVertexColorFlag = mat->GetMaterialVarFlag(MATERIAL_VAR_VERTEXCOLOR) != 0;
		const bool bVertexAlphaFlag = mat->GetMaterialVarFlag(MATERIAL_VAR_VERTEXALPHA) != 0;
		constants.parameters[1] = (bColorStream && (bTintFamily || bVertexColorFlag)) ? 1.f : 0.f;
		constants.parameters[3] = (bColorStream && (bTintFamily || bVertexAlphaFlag)) ? 1.f : 0.f;
		if (mat->IsAlphaTested())
		{
			constants.parameters[0] = GetVar1(info->m_pVars[MV_ALPHATESTREFERENCE], 0.5f);
		}
		float modulation[3];
		mat->GetColorModulation(&modulation[0], &modulation[1], &modulation[2]);
		for (int c = 0; c < 3; ++c)
			constants.color[c] *= modulation[c];
		constants.color[3] *= mat->GetAlphaModulation();
		IMaterialVar *transform = info->m_pVars[MV_BASETEXTURETRANSFORM];
		if (VarDefined(transform) && transform->GetType() == MATERIAL_VAR_TYPE_MATRIX)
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
	if (bCompositedFamily)
		p.m_bBlendEnable = true;
	// render.SetBlend and $alpha lower the draw's alpha without a new material
	// state.  Whatever the family, a draw that is told to be partly transparent
	// has to blend, or the value is silently ignored.
	if (s.color[3] < 0.999f)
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
	// The draw owns the whole staging pool: its vertices, indices, bindings and
	// constants all start at offset 0, and it is submitted before returning.
	draw.m_nFirstIndex = 0;
	draw.m_nBaseVertex = 0;
	draw.m_nVertexStreamCount = 1;
	draw.m_nFirstVertexStream = 0;
	draw.m_nFirstBinding = 0;
	draw.m_nBindingCount = nBindingCount;
	memcpy(s_drawConstants.data(), &constants, sizeof(constants));
	draw.m_nFirstPushConstant = 0;
	draw.m_nPushConstantBytes = sizeof(constants);
	pass.m_nFirstDraw = 0;
	pass.m_nDrawCount = 1;
	{
		const unsigned short *source = mesh.m_pIndices + mesh.m_nFirstIndex;
		unsigned short *target = s_drawIndices.data();
		for (int index = 0; index < mesh.m_nDrawIndexCount; ++index)
			target[index] = (unsigned short)(source[index] - firstVertex);
	}
	s_drawBindings.assign(bindings, bindings + nBindingCount);
	if (mat && mat_debug_draw.GetString()[0] && V_stristr(mat->GetName(), mat_debug_draw.GetString()))
	{
		// Once per material: what this draw decided.  A surface that stays opaque
		// or untinted can then be explained from the log alone.
		static char s_loggedNames[64][96];
		static int s_nLogged;
		bool bSeen = false;
		for (int i = 0; i < s_nLogged; ++i)
		{
			if (!V_stricmp(s_loggedNames[i], mat->GetName()))
			{
				bSeen = true;
				break;
			}
		}
		if (!bSeen && s_nLogged < ARRAYSIZE(s_loggedNames))
		{
			V_strncpy(s_loggedNames[s_nLogged++], mat->GetName(), sizeof(s_loggedNames[0]));
			const char *pShaderName = mat->GetShaderName();
			Msg("[mat_debug_draw] %s shader=%s family=%d bits=0x%X lightmap=%d hasColor=%d vfmt=0x%X translucent=%d "
				"additive=%d alphatest=%d vcolorFlag=%d valphaFlag=%d useVColor=%.0f useVAlpha=%.0f blend=%d "
				"alphaMod=%.3f\n",
				mat->GetName(), pShaderName ? pShaderName : "?", (int)family, nUsedBits, bLightmapBound ? 1 : 0,
				hasColor ? 1 : 0, (int)mesh.m_VertexFormat, materialTranslucent ? 1 : 0,
				mat->GetMaterialVarFlag(MATERIAL_VAR_ADDITIVE) ? 1 : 0, mat->IsAlphaTested() ? 1 : 0,
				mat->GetMaterialVarFlag(MATERIAL_VAR_VERTEXCOLOR) ? 1 : 0,
				mat->GetMaterialVarFlag(MATERIAL_VAR_VERTEXALPHA) ? 1 : 0, constants.parameters[1],
				constants.parameters[3], draw.m_Pipeline.m_bBlendEnable ? 1 : 0, constants.color[3]);
		}
	}
	++s_windowDraws;
	s_windowVerts += (uint64)vertexCount;
	SubmitDraw(pass, draw, (size_t)vertexCount, (size_t)mesh.m_nDrawIndexCount);
	s_drawCpu += Plat_FloatTime() - flDrawStart;
}
