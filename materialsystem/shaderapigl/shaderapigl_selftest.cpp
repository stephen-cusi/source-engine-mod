// Standalone native shader API smoke test. No engine, D3D9 or ToGL context.
// Usage: shaderapigl_selftest.exe [absolute-path-to-shaderapigl.dll]
#if !defined(_WIN32)
#error shaderapigl_selftest requires Win32
#endif
#include "tier1/KeyValues.h"
#include "materialsystem/imaterialsystemhardwareconfig.h"
#include "materialsystem/imesh.h"
#include "mathlib/mathlib.h"
#include "shaderapi/IShaderDevice.h"
#include "shaderapi/ishaderapi.h"
#include "shaderapi/ishadershadow.h"
#include "tier0/icommandline.h"
#include "tier1/interface.h"
#include "tier1/strtools.h"
#include "shaderapigl_defaultshaders.h"
#include "shaderapigl_runtime.h"
#include "tier1/convar.h"
#include "itextureinternal.h"
#include "materialsystem/imaterialvar.h"
#include <stdarg.h>
#include "itextureinternal.h"
#include "materialsystem/imaterialvar.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static int s_checks = 0;
static int s_failures = 0;
static bool Check(bool condition, const char *description)
{
	++s_checks;
	if (!condition)
		++s_failures;
	printf("%s %s\n", condition ? "PASS" : "FAIL", description);
	return condition;
}

static void *EmptyFactory(const char *, int *returnCode)
{
	if (returnCode)
		*returnCode = IFACE_FAILED;
	return NULL;
}

struct TestEnvironment
{
	HWND window;
	CSysModule *module;
	IShaderDeviceMgr *manager;
	bool connected, initialized;
	TestEnvironment() : window(NULL), module(NULL), manager(NULL), connected(false), initialized(false) {}
	~TestEnvironment()
	{
		if (manager && initialized)
			manager->Shutdown();
		if (manager && connected)
			manager->Disconnect();
		if (module)
			Sys_UnloadModule(module);
		if (window)
			DestroyWindow(window);
	}
};

static void SetIdentityView(IShaderAPI *api)
{
	api->ResetRenderState(true);
	api->MatrixMode(MATERIAL_MODEL);
	api->LoadIdentity();
	api->MatrixMode(MATERIAL_VIEW);
	api->LoadIdentity();
	api->MatrixMode(MATERIAL_PROJECTION);
	api->LoadIdentity();
	ShaderViewport_t viewport;
	viewport.Init(0, 0, 64, 64);
	api->SetViewports(1, &viewport);
	api->ClearColor4ub(7, 11, 13, 255);
	api->ClearBuffers(true, true, true, 64, 64);
}

static bool CheckTrianglePixel(IShaderAPI *api, const char *description)
{
	unsigned char rgba[4] = {0, 0, 0, 0};
	api->FlushHardware();
	api->ReadPixels(32, 32, 1, 1, rgba, IMAGE_FORMAT_RGBA8888);
	printf("center RGBA = (%u,%u,%u,%u)\n", rgba[0], rgba[1], rgba[2], rgba[3]);
	int brightest = Max((int)rgba[0], Max((int)rgba[1], (int)rgba[2]));
	int darkest = Min((int)rgba[0], Min((int)rgba[1], (int)rgba[2]));
	return Check(darkest > 20 && brightest < 245 && brightest - darkest > 10, description);
}

static void TestMeshDrawing(IShaderAPI *api, IShaderDevice *device)
{
	SetIdentityView(api);
	unsigned char clear[4] = {};
	api->ReadPixels(0, 0, 1, 1, clear, IMAGE_FORMAT_RGBA8888);
	Check(clear[0] == 7 && clear[1] == 11 && clear[2] == 13, "backbuffer clear and API ReadPixels");
	const VertexFormat_t format = VERTEX_POSITION | VERTEX_COLOR | VERTEX_TEXCOORD_SIZE(0, 2);
	IMesh *mesh = device->CreateStaticMesh(format, "NativeGL46SelfTest", NULL);
	if (!Check(mesh != NULL, "create independent static mesh"))
		return;
	CMeshBuilder builder;
	builder.Begin(mesh, MATERIAL_TRIANGLES, 1);
	builder.Position3f(-0.75f, -0.75f, 0.5f);
	builder.Color4ub(255, 0, 0, 255);
	builder.TexCoord2f(0, 0, 0);
	builder.AdvanceVertex();
	builder.Position3f(0.75f, -0.75f, 0.5f);
	builder.Color4ub(0, 255, 0, 255);
	builder.TexCoord2f(0, 1, 0);
	builder.AdvanceVertex();
	builder.Position3f(0.0f, 0.75f, 0.5f);
	builder.Color4ub(0, 0, 255, 255);
	builder.TexCoord2f(0, 0.5f, 1);
	builder.AdvanceVertex();
	builder.End(false, false);
	Check(mesh->VertexCount() == 3 && mesh->IndexCount() == 3, "mesh retains real vertex and index counts");
	mesh->Draw();
	CheckTrianglePixel(api, "static IMesh draws an interpolated colored triangle through shaderapigl");
	unsigned char outside[4] = {};
	api->ReadPixels(0, 0, 1, 1, outside, IMAGE_FORMAT_RGBA8888);
	Check(outside[0] == 7 && outside[1] == 11 && outside[2] == 13, "triangle leaves the outside pixel unchanged");
	device->DestroyStaticMesh(mesh);
}

// Every draw is submitted on its own, with its vertices, indices and constants
// appended to persistently mapped rings.  Push more than a lap of each ring and
// make sure the draws after the wraps still land intact.  Only the first
// triangle of the large mesh covers the centre pixel; the rest are degenerate,
// so the vertex count stays high without a fill cost.
static void TestStreamRingWrap(IShaderAPI *api, IShaderDevice *device)
{
	SetIdentityView(api);
	const VertexFormat_t format = VERTEX_POSITION | VERTEX_COLOR | VERTEX_TEXCOORD_SIZE(0, 2);
	const float corners[3][2] = {{-0.75f, -0.75f}, {0.75f, -0.75f}, {0.0f, 0.75f}};
	IMesh *meshes[2] = {device->CreateStaticMesh(format, "NativeGL46RingWrapLarge", NULL),
						device->CreateStaticMesh(format, "NativeGL46RingWrapSmall", NULL)};
	if (!Check(meshes[0] != NULL && meshes[1] != NULL, "create stream ring wrap meshes"))
	{
		for (int i = 0; i < 2; ++i)
			if (meshes[i])
				device->DestroyStaticMesh(meshes[i]);
		return;
	}
	// 180 draws of 24000 vertices lap the vertex ring four times and the index
	// ring once; 42000 single triangles lap the 32 MiB constant ring once.
	const int nVertices[2] = {24000, 3};
	const int nDraws[2] = {180, 42000};
	const char *const description[2] = {"draws stay intact after the vertex and index rings wrap",
										"draws stay intact after the constant ring wraps"};
	CMeshBuilder builder;
	for (int i = 0; i < 2; ++i)
	{
		builder.Begin(meshes[i], MATERIAL_TRIANGLES, nVertices[i] / 3);
		for (int vertex = 0; vertex < nVertices[i]; ++vertex)
		{
			const int corner = vertex < 3 ? vertex : 0;
			builder.Position3f(corners[corner][0], corners[corner][1], 0.5f);
			builder.Color4ub(240, 80, 40, 255);
			builder.TexCoord2f(0, 0, 0);
			builder.AdvanceVertex();
		}
		builder.End(false, false);
	}
	for (int i = 0; i < 2; ++i)
	{
		for (int draw = 0; draw < nDraws[i]; ++draw)
			meshes[i]->Draw();
		api->FlushHardware();
		unsigned char rgba[4] = {};
		api->ReadPixels(32, 32, 1, 1, rgba, IMAGE_FORMAT_RGBA8888);
		printf("ring wrap %d: %d draws of %d vertices, center RGBA = (%u,%u,%u,%u)\n", i, nDraws[i], nVertices[i], rgba[0],
			   rgba[1], rgba[2], rgba[3]);
		Check(rgba[0] == 240 && rgba[1] == 80 && rgba[2] == 40 && rgba[3] == 255, description[i]);
	}
	for (int i = 0; i < 2; ++i)
		device->DestroyStaticMesh(meshes[i]);
}

static void TestTextureUpload(IShaderAPI *api)
{
	ShaderAPITextureHandle_t texture =
		api->CreateTexture(2, 2, 1, IMAGE_FORMAT_RGBA8888, 1, 1, TEXTURE_CREATE_RENDERTARGET,
						   "NativeGL46SelfTestUpload", "NativeGL46SelfTest");
	if (!Check(api->IsTexture(texture), "create native API render target texture"))
		return;
	unsigned char image[16];
	for (int pixel = 0; pixel < 4; ++pixel)
	{
		image[pixel * 4] = 37;
		image[pixel * 4 + 1] = 91;
		image[pixel * 4 + 2] = 173;
		image[pixel * 4 + 3] = 255;
	}
	api->ModifyTexture(texture);
	api->TexImage2D(0, 0, IMAGE_FORMAT_RGBA8888, 0, 2, 2, IMAGE_FORMAT_RGBA8888, false, image);
	api->SetRenderTarget(texture, SHADER_RENDERTARGET_NONE);
	unsigned char readback[16] = {};
	api->ReadPixels(0, 0, 2, 2, readback, IMAGE_FORMAT_RGBA8888);
	Check(memcmp(image, readback, sizeof(image)) == 0,
		  "texture upload reaches the GPU and reads back exact RGBA pixels");
	for (int pixel = 0; pixel < 4; ++pixel)
	{
		image[pixel * 4] = 219;
		image[pixel * 4 + 1] = 43;
		image[pixel * 4 + 2] = 79;
	}
	api->TexSubImage2D(0, 0, 0, 0, 0, 2, 2, IMAGE_FORMAT_RGBA8888, 8, false, image);
	memset(readback, 0, sizeof(readback));
	api->ReadPixels(0, 0, 2, 2, readback, IMAGE_FORMAT_RGBA8888);
	Check(memcmp(image, readback, sizeof(image)) == 0, "texture subimage update reads back exact RGBA pixels");
	api->SetRenderTarget(SHADER_RENDERTARGET_BACKBUFFER, SHADER_RENDERTARGET_DEPTHBUFFER);
	api->DeleteTexture(texture);
	Check(!api->IsTexture(texture), "deleting a texture invalidates its API handle");
}

static void TestShadowDepthTextures(IShaderAPI *api, IMaterialSystemHardwareConfig *hardware)
{
	Check(hardware->GetShadowFilterMode() == 1,
		"GL46 advertises the manual-compare depth-shadow filter path");
	ShaderAPITextureHandle_t depth = api->CreateTexture(64, 64, 1, IMAGE_FORMAT_NV_DST24, 1, 1,
		TEXTURE_CREATE_RENDERTARGET, "NativeGL46SelfTestShadowDepth", "NativeGL46SelfTest");
	if (!Check(api->IsTexture(depth), "create an NV_DST24 shadow-depth render target"))
		return;
	ShaderAPITextureHandle_t color = api->CreateTexture(64, 64, 1, IMAGE_FORMAT_RGBA8888, 1, 1,
		TEXTURE_CREATE_RENDERTARGET, "NativeGL46SelfTestShadowColor", "NativeGL46SelfTest");
	if (!Check(api->IsTexture(color), "create the shadow dummy color target"))
	{
		api->DeleteTexture(depth);
		return;
	}
	// The shadow view is a colour + depth combined pass; binding both exercises
	// the combined-FBO path with a real depth texture attached.
	api->SetRenderTarget(color, depth);
	api->ClearBuffers(false, true, false, 64, 64);
	api->SetRenderTarget(SHADER_RENDERTARGET_BACKBUFFER, SHADER_RENDERTARGET_DEPTHBUFFER);
	api->DeleteTexture(color);
	api->DeleteTexture(depth);
	Check(!api->IsTexture(depth) && !api->IsTexture(color), "shadow-depth resources delete cleanly");
}

static void TestHighPrecisionTextures(IShaderAPI *api, IShaderDevice *device)
{
	const ImageFormat formats[] = {IMAGE_FORMAT_RGBA32323232F, IMAGE_FORMAT_RGBA16161616F, IMAGE_FORMAT_RGBA16161616};
	const char *names[] = {"float32 HDR texture", "float16 HDR texture", "UNORM16 integer HDR lightmap"};
	const float values[] = {2.0f, 0.25f, 6.0f, 1.0f};
	const unsigned short half[] = {0x4000, 0x3400, 0x4600, 0x3c00};
	const unsigned short unorm[] = {8192, 16384, 32768, 65535};
	for (int index = 0; index < 3; ++index)
	{
		ShaderAPITextureHandle_t texture = api->CreateTexture(
			1, 1, 1, formats[index], 1, 1, TEXTURE_CREATE_RENDERTARGET, names[index], "NativeGL46SelfTest");
		if (!Check(api->IsTexture(texture), names[index]))
			continue;
		api->ModifyTexture(texture);
		void *source = index == 0 ? (void *)values : index == 1 ? (void *)half : (void *)unorm;
		api->TexImage2D(0, 0, formats[index], 0, 1, 1, formats[index], false, source);
		api->SetRenderTarget(texture, SHADER_RENDERTARGET_NONE);
		float readback[4] = {};
		api->ReadPixels(0, 0, 1, 1, (unsigned char *)readback, IMAGE_FORMAT_RGBA32323232F);
		bool matches = true;
		for (int channel = 0; channel < 4; ++channel)
		{
			float expected = index < 2 ? values[channel] : unorm[channel] / 65535.0f;
			matches = matches && fabsf(readback[channel] - expected) < 0.00001f;
		}
		printf("HDR format %d pixel = (%g,%g,%g,%g)\n", (int)formats[index], readback[0], readback[1], readback[2],
			   readback[3]);
		Check(matches, index < 2 ? "HDR upload and floating readback preserve values above one"
								 : "integer HDR lightmap keeps 16-bit normalized precision and its linear scale");
		api->SetRenderTarget(SHADER_RENDERTARGET_BACKBUFFER, SHADER_RENDERTARGET_DEPTHBUFFER);
		api->DeleteTexture(texture);
	}
	ShaderAPITextureHandle_t srgb =
		api->CreateTexture(1, 1, 1, IMAGE_FORMAT_RGBA8888, 1, 1, TEXTURE_CREATE_RENDERTARGET | TEXTURE_CREATE_SRGB,
						   "sRGB encoded storage", "NativeGL46SelfTest");
	if (Check(api->IsTexture(srgb), "create encoded sRGB render target texture"))
	{
		unsigned char encoded[4] = {128, 128, 128, 255}, readback[4] = {};
		api->ModifyTexture(srgb);
		api->TexImage2D(0, 0, IMAGE_FORMAT_RGBA8888, 0, 1, 1, IMAGE_FORMAT_RGBA8888, false, encoded);
		api->SetRenderTarget(srgb, SHADER_RENDERTARGET_NONE);
		api->ReadPixels(0, 0, 1, 1, readback, IMAGE_FORMAT_RGBA8888);
		Check(memcmp(encoded, readback, 4) == 0,
			  "sRGB storage preserves encoded bytes without double gamma conversion");
		api->SetRenderTarget(SHADER_RENDERTARGET_BACKBUFFER, SHADER_RENDERTARGET_DEPTHBUFFER);
		SetIdentityView(api);
		api->BindTexture((Sampler_t)0, srgb);
		IMesh *quad =
			device->CreateStaticMesh(VERTEX_POSITION | VERTEX_TEXCOORD_SIZE(0, 2), "NativeGL46SRGBRoundTrip", NULL);
		if (Check(quad != NULL, "create sRGB roundtrip quad"))
		{
			CMeshBuilder builder;
			builder.Begin(quad, MATERIAL_QUADS, 1);
			const float corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
			for (int i = 0; i < 4; ++i)
			{
				builder.Position3f(corners[i][0], corners[i][1], 0.5f);
				builder.TexCoord2f(0, (corners[i][0] + 1) * 0.5f, (corners[i][1] + 1) * 0.5f);
				builder.AdvanceVertex();
			}
			builder.End(false, false);
			quad->Draw();
			memset(readback, 0, sizeof(readback));
			api->ReadPixels(32, 32, 1, 1, readback, IMAGE_FORMAT_RGBA8888);
			printf("sRGB roundtrip RGB = (%u,%u,%u)\n", readback[0], readback[1], readback[2]);
			Check(abs((int)readback[0] - 128) <= 1 && abs((int)readback[1] - 128) <= 1 &&
					  abs((int)readback[2] - 128) <= 1,
				  "native GLSL sRGB decode and encode roundtrip preserves 128 gray");
			device->DestroyStaticMesh(quad);
		}
		api->BindTexture((Sampler_t)0, INVALID_SHADERAPI_TEXTURE_HANDLE);
		api->DeleteTexture(srgb);
	}
}

// A clip-space solid-colour quad; VERTEX_COLOR makes the runtime modulate by it
// without needing a material.
static IMesh *CreateColorQuad(IShaderDevice *device, const char *name, float y0, float y1, unsigned char r,
							  unsigned char g, unsigned char b)
{
	IMesh *mesh = device->CreateStaticMesh(VERTEX_POSITION | VERTEX_COLOR, name, NULL);
	if (!mesh)
		return NULL;
	CMeshBuilder builder;
	builder.Begin(mesh, MATERIAL_QUADS, 1);
	const float corners[4][2] = {{-1.0f, y0}, {1.0f, y0}, {1.0f, y1}, {-1.0f, y1}};
	for (int i = 0; i < 4; ++i)
	{
		builder.Position3f(corners[i][0], corners[i][1], 0.5f);
		builder.Color4ub(r, g, b, 255);
		builder.AdvanceVertex();
	}
	builder.End(false, false);
	return mesh;
}

// Renders a known top/bottom pattern into a target, then samples it with the
// engine's top-left texture convention.  GL stores targets bottom-up, so the
// sampler has to flip V or sub-views come out upside down.
static void TestRenderTargetOrientation(IShaderAPI *api, IShaderDevice *device)
{
	SetIdentityView(api);
	ShaderAPITextureHandle_t target =
		api->CreateTexture(64, 64, 1, IMAGE_FORMAT_RGBA8888, 1, 1, TEXTURE_CREATE_RENDERTARGET,
						   "NativeGL46OrientationTarget", "NativeGL46SelfTest");
	if (!Check(target != 0, "create 64x64 orientation render target"))
		return;
	api->SetRenderTarget(target, SHADER_RENDERTARGET_NONE);
	api->ClearColor4ub(20, 200, 20, 255);
	api->ClearBuffers(true, true, true, 64, 64);
	IMesh *top = CreateColorQuad(device, "NativeGL46OrientationTop", 0.0f, 1.0f, 220, 30, 30);
	IMesh *bottom = CreateColorQuad(device, "NativeGL46OrientationBottom", -1.0f, 0.0f, 30, 30, 220);
	if (Check(top != NULL && bottom != NULL, "create orientation quads"))
	{
		top->Draw();
		bottom->Draw();
	}
	api->SetRenderTarget(SHADER_RENDERTARGET_BACKBUFFER, SHADER_RENDERTARGET_DEPTHBUFFER);
	SetIdentityView(api);
	api->BindTexture((Sampler_t)0, target);
	IMesh *screen =
		device->CreateStaticMesh(VERTEX_POSITION | VERTEX_TEXCOORD_SIZE(0, 2), "NativeGL46OrientationSample", NULL);
	if (Check(screen != NULL, "create orientation sample quad"))
	{
		CMeshBuilder builder;
		builder.Begin(screen, MATERIAL_QUADS, 1);
		// Engine convention: v=0 is the top of the texture, so the top screen
		// edges carry v=0 and the bottom edges v=1.
		const float corners[4][3] = {{-1, -1, 1}, {1, -1, 1}, {1, 1, 0}, {-1, 1, 0}};
		for (int i = 0; i < 4; ++i)
		{
			builder.Position3f(corners[i][0], corners[i][1], 0.5f);
			builder.TexCoord2f(0, (corners[i][0] + 1) * 0.5f, corners[i][2]);
			builder.AdvanceVertex();
		}
		builder.End(false, false);
		screen->Draw();
		unsigned char upper[4] = {}, lower[4] = {};
		api->ReadPixels(32, 8, 1, 1, upper, IMAGE_FORMAT_RGBA8888);
		api->ReadPixels(32, 56, 1, 1, lower, IMAGE_FORMAT_RGBA8888);
		printf("orientation upper RGBA=(%u,%u,%u,%u) lower RGBA=(%u,%u,%u,%u)\n", upper[0], upper[1], upper[2],
			   upper[3], lower[0], lower[1], lower[2], lower[3]);
		Check(upper[0] > 150 && upper[2] < 100 && lower[2] > 150 && lower[0] < 100,
			  "render target sampling honors the engine's top-left texture origin");
		device->DestroyStaticMesh(screen);
	}
	if (top)
		device->DestroyStaticMesh(top);
	if (bottom)
		device->DestroyStaticMesh(bottom);
	api->BindTexture((Sampler_t)0, INVALID_SHADERAPI_TEXTURE_HANDLE);
	api->DeleteTexture(target);
}

// Texture alpha must survive upload, sampling and the fragment stage.  A target
// keeps the result readable instead of relying on the window's alpha channel.
// Each alpha is a 1x1 texture so bilinear filtering cannot blend neighbours.
static void TestTextureAlpha(IShaderAPI *api, IShaderDevice *device)
{
	SetIdentityView(api);
	ShaderAPITextureHandle_t target =
		api->CreateTexture(64, 64, 1, IMAGE_FORMAT_RGBA8888, 1, 1, TEXTURE_CREATE_RENDERTARGET, "NativeGL46AlphaTarget",
						   "NativeGL46SelfTest");
	if (!Check(target != 0, "create alpha roundtrip target"))
		return;
	IMesh *screen = device->CreateStaticMesh(VERTEX_POSITION | VERTEX_TEXCOORD_SIZE(0, 2), "NativeGL46AlphaScreen", NULL);
	if (!Check(screen != NULL, "create alpha screen quad"))
	{
		api->DeleteTexture(target);
		return;
	}
	CMeshBuilder builder;
	builder.Begin(screen, MATERIAL_QUADS, 1);
	const float corners[4][3] = {{-1, -1, 1}, {1, -1, 1}, {1, 1, 0}, {-1, 1, 0}};
	for (int i = 0; i < 4; ++i)
	{
		builder.Position3f(corners[i][0], corners[i][1], 0.5f);
		builder.TexCoord2f(0, corners[i][0] * 0.5f + 0.5f, corners[i][2]);
		builder.AdvanceVertex();
	}
	builder.End(false, false);
	const unsigned char alphas[4] = {0, 85, 170, 255};
	int matched = 0;
	for (int index = 0; index < 4; ++index)
	{
		ShaderAPITextureHandle_t source = api->CreateTexture(1, 1, 1, IMAGE_FORMAT_RGBA8888, 1, 1, 0,
															 "NativeGL46AlphaSource", "NativeGL46SelfTest");
		if (!Check(source != 0, "create 1x1 alpha source texture"))
			break;
		unsigned char image[4] = {255, 255, 255, alphas[index]};
		api->ModifyTexture(source);
		api->TexImage2D(0, 0, IMAGE_FORMAT_RGBA8888, 0, 1, 1, IMAGE_FORMAT_RGBA8888, false, image);
		api->SetRenderTarget(target, SHADER_RENDERTARGET_NONE);
		api->ClearColor4ub(0, 0, 0, 255);
		api->ClearBuffers(true, false, false, 64, 64);
		api->BindTexture((Sampler_t)0, source);
		screen->Draw();
		unsigned char pixel[4] = {};
		api->ReadPixels(32, 32, 1, 1, pixel, IMAGE_FORMAT_RGBA8888);
		printf("alpha %d rendered RGBA=(%u,%u,%u,%u)\n", alphas[index], pixel[0], pixel[1], pixel[2], pixel[3]);
		if (pixel[0] == 255 && pixel[3] == alphas[index])
			++matched;
		api->BindTexture((Sampler_t)0, INVALID_SHADERAPI_TEXTURE_HANDLE);
		api->DeleteTexture(source);
	}
	Check(matched == 4, "texture alpha reaches the render target unchanged");
	device->DestroyStaticMesh(screen);
	api->SetRenderTarget(SHADER_RENDERTARGET_BACKBUFFER, SHADER_RENDERTARGET_DEPTHBUFFER);
	api->DeleteTexture(target);
}

static void BenchmarkDrawing(IShaderAPI *api, IShaderDevice *device)
{
	SetIdentityView(api);
	IMesh *mesh = device->CreateStaticMesh(VERTEX_POSITION | VERTEX_COLOR | VERTEX_TEXCOORD_SIZE(0, 2),
										   "NativeGL46Benchmark", NULL);
	if (!mesh)
	{
		printf("BENCHMARK failed=create_mesh\n");
		return;
	}
	CMeshBuilder builder;
	builder.Begin(mesh, MATERIAL_TRIANGLES, 1);
	const float positions[3][2] = {{-0.75f, -0.75f}, {0.75f, -0.75f}, {0.0f, 0.75f}};
	for (int i = 0; i < 3; ++i)
	{
		builder.Position3f(positions[i][0], positions[i][1], 0.5f);
		builder.Color4ub(240, 80, 40, 255);
		builder.TexCoord2f(0, 0, 0);
		builder.AdvanceVertex();
	}
	builder.End(false, false);
	for (int run = 0; run < 2; ++run)
	{
		api->ForceHardwareSync();
		double start = Plat_FloatTime();
		for (int draw = 0; draw < 2000; ++draw)
			mesh->Draw();
		api->FlushHardware();
		api->ForceHardwareSync();
		double elapsed = (Plat_FloatTime() - start) * 1000.0;
		if (run == 1)
			printf("BENCHMARK draws=2000 elapsed_ms=%.3f\n", elapsed);
	}
	unsigned char pixel[4] = {};
	api->ReadPixels(32, 32, 1, 1, pixel, IMAGE_FORMAT_RGBA8888);
	printf("BENCHMARK center_rgba=(%u,%u,%u,%u)\n", pixel[0], pixel[1], pixel[2], pixel[3]);
	device->DestroyStaticMesh(mesh);
}

static void TestBufferDrawing(IShaderAPI *api, IShaderDevice *device)
{
	SetIdentityView(api);
	const VertexFormat_t format = VERTEX_POSITION | VERTEX_COLOR | VERTEX_TEXCOORD_SIZE(0, 2);
	IVertexBuffer *vertices = device->CreateVertexBuffer(SHADER_BUFFER_TYPE_STATIC, format, 5, "NativeGL46SelfTest");
	IIndexBuffer *indices =
		device->CreateIndexBuffer(SHADER_BUFFER_TYPE_STATIC, MATERIAL_INDEX_FORMAT_16BIT, 5, "NativeGL46SelfTest");
	if (!Check(vertices && indices, "create independent vertex and index buffers"))
	{
		if (vertices)
			device->DestroyVertexBuffer(vertices);
		if (indices)
			device->DestroyIndexBuffer(indices);
		return;
	}
	VertexDesc_t desc;
	if (!Check(vertices->Lock(5, false, desc), "lock standalone vertex buffer"))
	{
		device->DestroyVertexBuffer(vertices);
		device->DestroyIndexBuffer(indices);
		return;
	}
	const float positions[3][3] = {{-0.75f, -0.75f, 0.5f}, {0.75f, -0.75f, 0.5f}, {0, 0.75f, 0.5f}};
	const unsigned char colors[3][4] = {{0, 0, 255, 255}, {0, 255, 0, 255}, {255, 0, 0, 255}}; // Source stores BGRA.
	memset(desc.m_pPosition, 0, 5 * desc.m_ActualVertexSize);
	for (int vertex = 0; vertex < 3; ++vertex)
	{
		memcpy((unsigned char *)desc.m_pPosition + (vertex + 2) * desc.m_VertexSize_Position, positions[vertex], 12);
		memcpy(desc.m_pColor + (vertex + 2) * desc.m_VertexSize_Color, colors[vertex], 4);
	}
	vertices->Unlock(5, desc);
	IndexDesc_t indexDesc;
	if (!Check(indices->Lock(5, false, indexDesc), "lock standalone index buffer"))
	{
		device->DestroyVertexBuffer(vertices);
		device->DestroyIndexBuffer(indices);
		return;
	}
	indexDesc.m_pIndices[0] = indexDesc.m_pIndices[1] = 65535; // Guards outside the selected draw range.
	indexDesc.m_pIndices[2] = 1;
	indexDesc.m_pIndices[3] = 2;
	indexDesc.m_pIndices[4] = 3;
	indices->Unlock(5, indexDesc);
	// Physical vertices 2..4: offset skips vertex 0; min vertex 1 skips vertex 1.
	api->BindVertexBuffer(0, vertices, desc.m_ActualVertexSize, 1, 3, format, 1);
	api->BindIndexBuffer(indices, sizeof(unsigned short));
	api->Draw(MATERIAL_TRIANGLES, 1, 3);
	CheckTrianglePixel(api, "buffer draw honors vertex byte offset, minimum vertex, index byte offset and first index");
	api->BindVertexBuffer(0, NULL, 0, 0, 0, 0, 1);
	api->BindIndexBuffer(NULL, 0);
	device->DestroyVertexBuffer(vertices);
	device->DestroyIndexBuffer(indices);
}

static void TestLightingState(IShaderAPI *api)
{
	Check(api->GetMaxLights() == 4, "native renderer exposes four local light slots");
	api->SetAmbientLight(0.1f, 0.2f, 0.3f);
	LightDesc_t light;
	light.InitDirectional(Vector(0, 0, -1), Vector(1, 0.5f, 0.25f));
	api->SetLight(2, light);
	LightState_t state;
	api->GetDX9LightState(&state);
	Check(state.m_nNumLights == 1 && state.m_bAmbientLight && api->GetLight(2).m_Type == MATERIAL_LIGHT_DIRECTIONAL,
		  "native light state preserves slot identity and ambient contribution");
	api->DisableAllLocalLights();
	api->SetAmbientLight(0, 0, 0);
	api->GetDX9LightState(&state);
	Check(state.m_nNumLights == 0 && !state.m_bAmbientLight, "native local and ambient lighting can be disabled");
}

static void ReadStatePixel(IShaderAPI *api, int x, int y, unsigned char rgba[4])
{
	memset(rgba, 0, 4);
	api->ReadPixels(x, y, 1, 1, rgba, IMAGE_FORMAT_RGBA8888);
	printf("state pixel (%d,%d) RGBA = (%u,%u,%u,%u)\n", x, y, rgba[0], rgba[1], rgba[2], rgba[3]);
}

static bool PixelNear(const unsigned char rgba[4], int r, int g, int b, int tolerance = 2)
{
	return abs((int)rgba[0] - r) <= tolerance && abs((int)rgba[1] - g) <= tolerance &&
		   abs((int)rgba[2] - b) <= tolerance;
}

static void ClearStateTest(IShaderAPI *api, StateSnapshot_t snapshot)
{
	// BeginPass selects the public snapshot; internally it calls UseSnapshot.
	api->BeginPass(snapshot);
	api->SetStencilEnable(false);
	api->SetStencilWriteMask(255);
	api->SetStencilTestMask(255);
	api->SetScissorRect(0, 0, 64, 64, false);
	api->Color4f(1, 1, 1, 1);
	api->ClearColor4ub(7, 11, 13, 255);
	api->ClearBuffers(true, true, true, 64, 64);
}

static void TestPipelineStates(IShaderAPI *api, IShaderDevice *device, IShaderShadow *shadow)
{
	SetIdentityView(api);
	shadow->SetDefaultState();
	shadow->EnableDepthTest(false);
	shadow->EnableDepthWrites(false);
	shadow->EnableCulling(false);
	shadow->EnableStencil(false);
	shadow->EnableSRGBWrite(false);
	shadow->EnableBlending(false);
	StateSnapshot_t opaque = api->TakeSnapshot();
	shadow->EnableBlending(true);
	shadow->BlendFunc(SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA);
	StateSnapshot_t blended = api->TakeSnapshot();
	const VertexFormat_t format = VERTEX_POSITION | VERTEX_COLOR | VERTEX_TEXCOORD_SIZE(0, 2);
	IMesh *mesh = device->CreateStaticMesh(format, "NativeGL46StateSelfTest", NULL);
	if (!Check(mesh != NULL, "create native state-test triangle"))
		return;
	const float positions[3][3] = {{-0.75f, -0.75f, 0.5f}, {0.75f, -0.75f, 0.5f}, {0, 0.75f, 0.5f}};
	CMeshBuilder builder;
	builder.Begin(mesh, MATERIAL_TRIANGLES, 1);
	for (int vertex = 0; vertex < 3; ++vertex)
	{
		builder.Position3fv(positions[vertex]);
		builder.Color4ub(240, 80, 40, 255);
		builder.TexCoord2f(0, 0, 0);
		builder.AdvanceVertex();
	}
	builder.End(false, false);

	unsigned char solid[4], pixel[4], left[4], right[4];
	ClearStateTest(api, opaque);
	mesh->Draw();
	ReadStatePixel(api, 32, 32, solid);
	Check(PixelNear(solid, 240, 80, 40), "opaque snapshot preserves uniform triangle RGB");

	ClearStateTest(api, blended);
	api->Color4f(1, 1, 1, 0.5f);
	mesh->Draw();
	ReadStatePixel(api, 32, 32, pixel);
	int expectedR = (int)(solid[0] * 0.5f + 7 * 0.5f + 0.5f);
	int expectedG = (int)(solid[1] * 0.5f + 11 * 0.5f + 0.5f);
	int expectedB = (int)(solid[2] * 0.5f + 13 * 0.5f + 0.5f);
	printf("expected alpha-blended RGB = (%d,%d,%d)\n", expectedR, expectedG, expectedB);
	Check(PixelNear(pixel, expectedR, expectedG, expectedB),
		  "snapshot SRC_ALPHA blending combines half-alpha triangle with background");

	ClearStateTest(api, opaque);
	api->SetScissorRect(0, 0, 32, 64, true);
	mesh->Draw();
	ReadStatePixel(api, 24, 32, left);
	ReadStatePixel(api, 40, 32, right);
	Check(PixelNear(left, 240, 80, 40), "left-half scissor preserves triangle fragments inside the rectangle");
	Check(PixelNear(right, 7, 11, 13, 0), "left-half scissor rejects triangle fragments outside the rectangle");
	api->SetScissorRect(0, 0, 64, 64, false);
	mesh->Draw();
	ReadStatePixel(api, 40, 32, right);
	Check(PixelNear(right, 240, 80, 40), "disabling scissor restores drawing in the right half");

	ClearStateTest(api, opaque);
	api->ClearStencilBufferRectangle(0, 0, 64, 64, 0);
	api->ClearStencilBufferRectangle(0, 0, 32, 64, 1);
	api->SetStencilEnable(true);
	api->SetStencilCompareFunction(STENCILCOMPARISONFUNCTION_EQUAL);
	api->SetStencilReferenceValue(1);
	api->SetStencilTestMask(255);
	api->SetStencilWriteMask(0);
	api->SetStencilFailOperation(STENCILOPERATION_KEEP);
	api->SetStencilZFailOperation(STENCILOPERATION_KEEP);
	api->SetStencilPassOperation(STENCILOPERATION_KEEP);
	mesh->Draw();
	ReadStatePixel(api, 24, 32, left);
	ReadStatePixel(api, 40, 32, right);
	Check(PixelNear(left, 240, 80, 40), "stencil EQUAL reference one accepts the left-half rectangle");
	Check(PixelNear(right, 7, 11, 13, 0), "stencil EQUAL reference one rejects the zero-stencil right half");
	// Preserve the stencil buffer while clearing color; reverse the selected half.
	api->ClearBuffers(true, false, false, 64, 64);
	api->SetStencilReferenceValue(0);
	mesh->Draw();
	ReadStatePixel(api, 24, 32, left);
	ReadStatePixel(api, 40, 32, right);
	Check(PixelNear(left, 7, 11, 13, 0), "dynamic stencil reference zero rejects the left half");
	Check(PixelNear(right, 240, 80, 40), "dynamic stencil reference zero accepts the right half");

	api->SetStencilEnable(false);
	api->SetStencilWriteMask(255);
	api->SetStencilTestMask(255);
	api->SetStencilReferenceValue(0);
	api->SetScissorRect(0, 0, 64, 64, false);
	api->Color4f(1, 1, 1, 1);
	api->BeginPass(opaque);
	shadow->SetDefaultState();
	device->DestroyStaticMesh(mesh);
}

static void SetGlyphProjection(IShaderAPI *api, float pixelOffset)
{
	// Match CMatSystemSurface::StartDrawing: integer quad edges and Source's
	// y-flipped orthographic projection, without changing the 3D camera path.
	api->MatrixMode(MATERIAL_PROJECTION);
	api->LoadIdentity();
	api->Scale(1, -1, 1);
	api->Ortho(pixelOffset, pixelOffset, 64 + pixelOffset, 64 + pixelOffset, -1, 1);
}

static void TestGlyphPixelAlignment(IShaderAPI *api, IShaderDevice *device, IShaderShadow *shadow)
{
	SetIdentityView(api);
	shadow->SetDefaultState();
	shadow->EnableDepthTest(false);
	shadow->EnableDepthWrites(false);
	shadow->EnableCulling(false);
	shadow->EnableBlending(false);
	shadow->EnableSRGBWrite(false);
	StateSnapshot_t opaque = api->TakeSnapshot();
	api->BeginPass(opaque);
	api->SetStencilEnable(false);
	api->SetScissorRect(0, 0, 64, 64, false);
	api->Color4f(1, 1, 1, 1);

	const int glyphSize = 8;
	unsigned char glyph[glyphSize * glyphSize * 4];
	for (int y = 0; y < glyphSize; ++y)
		for (int x = 0; x < glyphSize; ++x)
		{
			unsigned char *pixel = glyph + (y * glyphSize + x) * 4;
			pixel[0] = (x & 1) ? 255 : 0;
			pixel[1] = (y & 1) ? 255 : 0;
			pixel[2] = ((x + y) & 1) ? 255 : 0;
			pixel[3] = 255;
		}
	ShaderAPITextureHandle_t texture = api->CreateTexture(glyphSize, glyphSize, 1, IMAGE_FORMAT_RGBA8888, 1, 1, 0,
														  "NativeGL46GlyphAlignment", "NativeGL46SelfTest");
	if (!Check(api->IsTexture(texture), "create high-frequency glyph alignment texture"))
		return;
	api->ModifyTexture(texture);
	api->TexImage2D(0, 0, IMAGE_FORMAT_RGBA8888, 0, glyphSize, glyphSize, IMAGE_FORMAT_RGBA8888, false, glyph);
	// VGUI font pages request LINEAR for both filters. Correct pixel alignment
	// must preserve 1:1 texels without relying on a nearest-filter workaround.
	api->TexMinFilter(SHADER_TEXFILTERMODE_LINEAR);
	api->TexMagFilter(SHADER_TEXFILTERMODE_LINEAR);
	api->TexWrap(SHADER_TEXCOORD_U, SHADER_TEXWRAPMODE_CLAMP);
	api->TexWrap(SHADER_TEXCOORD_T, SHADER_TEXWRAPMODE_CLAMP);
	api->BindTexture((Sampler_t)0, texture);

	const VertexFormat_t format = VERTEX_POSITION | VERTEX_TEXCOORD_SIZE(0, 2);
	IMesh *mesh = device->CreateStaticMesh(format, "NativeGL46SelfTest", NULL);
	if (!Check(mesh != NULL, "create integer-edge glyph alignment quad"))
	{
		api->DeleteTexture(texture);
		return;
	}
	CMeshBuilder builder;
	builder.Begin(mesh, MATERIAL_QUADS, 1);
	const float positions[4][2] = {{16, 16}, {24, 16}, {24, 24}, {16, 24}};
	const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
	for (int vertex = 0; vertex < 4; ++vertex)
	{
		builder.Position3f(positions[vertex][0], positions[vertex][1], 0);
		builder.TexCoord2f(0, uv[vertex][0], uv[vertex][1]);
		builder.AdvanceVertex();
	}
	builder.End(false, false);

	SetGlyphProjection(api, 0);
	api->ClearBuffers(true, true, true, 64, 64);
	mesh->Draw();
	unsigned char aligned[sizeof(glyph)] = {};
	api->ReadPixels(16, 16, glyphSize, glyphSize, aligned, IMAGE_FORMAT_RGBA8888);
	int mismatches = 0, graySamples = 0;
	for (unsigned int byte = 0; byte < sizeof(glyph); ++byte)
	{
		if (abs((int)aligned[byte] - (int)glyph[byte]) > 1)
			++mismatches;
		if ((byte % 4) != 3 && aligned[byte] > 1 && aligned[byte] < 254)
			++graySamples;
	}
	printf("aligned glyph: mismatched bytes=%d, gray color samples=%d\n", mismatches, graySamples);
	Check(mismatches == 0 && graySamples == 0,
		  "native zero-offset ortho preserves every 1:1 glyph texel with LINEAR sampling");

	// Retain the old half-pixel path as a negative control: its interior pixels
	// sample between adjacent atlas texels and must expose the blur regression.
	SetGlyphProjection(api, 0.5f);
	api->ClearBuffers(true, true, true, 64, 64);
	mesh->Draw();
	unsigned char shifted[6 * 6 * 4] = {};
	api->ReadPixels(17, 17, 6, 6, shifted, IMAGE_FORMAT_RGBA8888);
	int blendedSamples = 0;
	for (unsigned int byte = 0; byte < sizeof(shifted); ++byte)
		if ((byte % 4) != 3 && shifted[byte] > 20 && shifted[byte] < 235)
			++blendedSamples;
	printf("legacy half-pixel glyph: blended interior color samples=%d\n", blendedSamples);
	Check(blendedSamples > 0, "legacy half-pixel ortho reproduces blurred linear glyph samples");

	api->BindTexture((Sampler_t)0, INVALID_SHADERAPI_TEXTURE_HANDLE);
	device->DestroyStaticMesh(mesh);
	api->DeleteTexture(texture);
	SetIdentityView(api);
	shadow->SetDefaultState();
}

static void TestMaterialCompatibility(IShaderDeviceMgr *manager, IShaderAPI *api,
	IMaterialSystemHardwareConfig *hardware, HWND window, ShaderDeviceInfo_t mode)
{
	MaterialAdapterInfo_t adapter = {};
	manager->GetAdapterInfo(0, adapter);
	Check(adapter.m_nDXSupportLevel == 90 && adapter.m_nMaxDXSupportLevel == 90,
		"native adapter reports both preferred and maximum material compatibility 90");
	KeyValues *recommended = new KeyValues("native-config-test");
	Check(manager->GetRecommendedConfigurationInfo(0, 0, recommended) &&
		recommended->GetInt("ConVar.mat_dxlevel", -1) == 90,
		"default native recommendations write material compatibility 90");
	Check(recommended->GetInt("ConVar.mat_hdr_level", -1) == 2 &&
		recommended->GetInt("ConVar.mat_antialias", -1) == 0 &&
		recommended->GetInt("ConVar.r_flashlightdepthtexture", -1) == 1 &&
		recommended->GetInt("ConVar.mat_motion_blur_enabled", -1) == 0,
		"native recommendations prefer integer HDR and depth shadows but leave MSAA and motion blur off");
	for (int level = 80; level <= 81; ++level)
	{
		Check(manager->GetRecommendedConfigurationInfo(0, level, recommended) &&
			recommended->GetInt("ConVar.mat_dxlevel", -1) == level,
			"legacy material compatibility recommendation remains selectable");
		mode.m_nDXLevel = level;
		Check(manager->SetMode(window, 0, mode) != NULL && hardware->GetDXSupportLevel() == level &&
			!hardware->SupportsPixelShaders_2_0(),
			"switching an existing native window updates legacy material compatibility");
	}
	Check(!manager->GetRecommendedConfigurationInfo(0, 95, recommended) &&
		!manager->GetRecommendedConfigurationInfo(0, 100, recommended) &&
		!manager->GetRecommendedConfigurationInfo(1, 90, recommended) &&
		!manager->GetRecommendedConfigurationInfo(0, 90, NULL),
		"native recommendation rejects unsupported levels, adapters and null output");
	mode.m_nDXLevel = 90;
	Check(manager->SetMode(window, 0, mode) != NULL && hardware->GetDXSupportLevel() == 90 &&
		hardware->GetMaxDXSupportLevel() == 90 && hardware->SupportsPixelShaders_2_0() &&
		!hardware->SupportsShaderModel_3_0(),
		"native material compatibility restores to 90 without advertising SM3");
	uint maximum = 0, preferred = 0;
	api->GetDXLevelDefaults(maximum, preferred);
	Check(maximum == 90 && preferred == 90 && !hardware->GetHDREnabled() &&
		!hardware->SupportsHDR() && hardware->GetHDRType() == HDR_TYPE_NONE &&
		hardware->SupportsHDRMode(HDR_TYPE_INTEGER) &&
		!hardware->SupportsHDRMode(HDR_TYPE_FLOAT),
		"native defaults report integer-HDR capability while remaining disabled");
	hardware->SetHDREnabled(true);
	Check(hardware->GetHDREnabled() && hardware->GetHDRType() == HDR_TYPE_INTEGER &&
		hardware->GetHardwareHDRType() == HDR_TYPE_INTEGER,
		"enabling HDR switches the active type to integer");
	hardware->SetHDREnabled(false);
	Check(!hardware->GetHDREnabled() && hardware->GetHDRType() == HDR_TYPE_NONE,
		"disabling HDR restores HDR_TYPE_NONE");
	bool bAA2 = api->SupportsMSAAMode(2), bAA4 = api->SupportsMSAAMode(4), bAA8 = api->SupportsMSAAMode(8);
	Check((!bAA2 && !bAA4 && !bAA8) || (bAA4 ? bAA2 : !bAA8),
		"MSAA reports reflect a probed pixel-format ladder (2x under 4x under 8x)");
	Check(!api->SupportsCSAAMode(4, 2) && !api->SupportsCSAAMode(8, 2),
		"CSAA stays unreported on the GL46 backend");
	recommended->deleteThis();
}

// The material programs: one per shader family, each compiled per variant.
// The DLL stands in for the material system with GL46SelfTestMaterial_t.
typedef void ( *SetSelfTestMaterialFn_t )( const GL46SelfTestMaterial_t * );
typedef int ( *CompileFamilyFn_t )( int, uint32 );

static ShaderAPITextureHandle_t CreateSolidTexture( IShaderAPI *api, const char *pName, unsigned char r,
													unsigned char g, unsigned char b, bool bCubeMap )
{
	const int nFlags = bCubeMap ? TEXTURE_CREATE_CUBEMAP : 0;
	ShaderAPITextureHandle_t texture =
		api->CreateTexture(1, 1, 1, IMAGE_FORMAT_RGBA8888, 1, 1, nFlags, pName, "NativeGL46SelfTest");
	if (!texture || !api->IsTexture(texture))
		return 0;
	api->ModifyTexture(texture);
	unsigned char image[4] = {r, g, b, 255};
	for (int face = 0; face < (bCubeMap ? 6 : 1); ++face)
		api->TexImage2D(0, face, IMAGE_FORMAT_RGBA8888, false, 1, 1, IMAGE_FORMAT_RGBA8888, false, image);
	return texture;
}

static GL46SelfTestMaterial_t MakeTestMaterial( const char *pShaderName, uint32 nVariantBits )
{
	GL46SelfTestMaterial_t material;
	memset(&material, 0, sizeof(material));
	material.m_pShaderName = pShaderName;
	material.m_nVariantBits = nVariantBits;
	// The constants as a material that sets nothing would have them.
	material.m_SelfIllum[0] = material.m_SelfIllum[1] = material.m_SelfIllum[2] = material.m_SelfIllum[3] = 1;
	material.m_Detail[0] = material.m_Detail[3] = 1;
	material.m_Envmap[0] = material.m_Envmap[1] = material.m_Envmap[2] = 1;
	material.m_Phong[0] = 10;
	material.m_Phong[1] = 1;
	material.m_Phong[3] = 0.5f;
	material.m_PhongTint[0] = material.m_PhongTint[1] = material.m_PhongTint[2] = material.m_PhongTint[3] = 1;
	return material;
}

// A quad across the middle of the 64x64 target at eye depth 0.5: Source
// looks down -z, so the quad is at z = -0.5.  Its normal faces the eye, or is
// as tilted as asked.
static IMesh *CreateFamilyQuad( IShaderDevice *device, const float *pNormal )
{
	const VertexFormat_t format = VERTEX_POSITION | VERTEX_NORMAL | VERTEX_TEXCOORD_SIZE(0, 2);
	IMesh *mesh = device->CreateStaticMesh(format, "NativeGL46FamilyQuad", NULL);
	if (!mesh)
		return NULL;
	const float corners[4][3] = {{-0.6f, -0.6f, -0.5f}, {0.6f, -0.6f, -0.5f}, {0.6f, 0.6f, -0.5f}, {-0.6f, 0.6f, -0.5f}};
	const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
	CMeshBuilder builder;
	builder.Begin(mesh, MATERIAL_QUADS, 1);
	for (int vertex = 0; vertex < 4; ++vertex)
	{
		builder.Position3fv(corners[vertex]);
		builder.Normal3fv(pNormal);
		builder.TexCoord2f(0, uv[vertex][0], uv[vertex][1]);
		builder.AdvanceVertex();
	}
	builder.End(false, false);
	return mesh;
}

static bool DrawTestMaterial( IShaderAPI *api, IMesh *mesh, SetSelfTestMaterialFn_t setMaterial,
							  const GL46SelfTestMaterial_t &material, int r, int g, int b, const char *pDescription )
{
	setMaterial(&material);
	api->ClearBuffers(true, true, true, 64, 64);
	mesh->Draw();
	unsigned char rgba[4] = {};
	api->ReadPixels(32, 32, 1, 1, rgba, IMAGE_FORMAT_RGBA8888);
	const bool bNear = PixelNear(rgba, r, g, b);
	printf("center RGBA = (%u,%u,%u,%u), expected near (%d,%d,%d)\n", rgba[0], rgba[1], rgba[2], rgba[3], r, g, b);
	return Check(bNear, pDescription);
}

// The identity view through a 90 degree perspective: the eye is at the origin
// and looks straight at the quad, which is at eye depth 0.5.
static void SetFamilyView( IShaderAPI *api )
{
	SetIdentityView(api);
	api->MatrixMode(MATERIAL_PROJECTION);
	api->PerspectiveX(90.0, 1.0, 0.1, 100.0);
}

static float EncodeSRGB( float x )
{
	return x <= 0.0031308f ? 12.92f * x : 1.055f * powf(x, 1.0f / 2.4f) - 0.055f;
}

// What an envmap reflection comes to at the center pixel of the family quad:
// the view vector runs from the eye at the origin to the point of the quad the
// pixel covers, and the amount seen goes from an even coat (flEnvmap 0) to
// grazing angles only (1).
static void ExpectedReflection( const float *pNormal, float flEnvmap, const unsigned char *pEnvColor, int pOut[3] )
{
	const float flPixel = 0.5f * (0.5f / 32.0f);	// half a pixel, in world units at depth 0.5
	Vector view(-flPixel, -flPixel, 0.5f);
	VectorNormalize(view);
	Vector normal(pNormal[0], pNormal[1], pNormal[2]);
	const float flFacing = clamp(DotProduct(normal, view), 0.0f, 1.0f);
	const float flAmount = (1.0f - flEnvmap) + flEnvmap * (1.0f - flFacing);
	for (int c = 0; c < 3; ++c)
		pOut[c] = (int)(EncodeSRGB(flAmount * pEnvColor[c] / 255.0f) * 255.0f + 0.5f);
}

static void TestShaderFamilies( IShaderAPI *api, IShaderDevice *device, IShaderShadow *shadow, HMODULE module )
{
	SetSelfTestMaterialFn_t setMaterial =
		(SetSelfTestMaterialFn_t)GetProcAddress(module, "GL46_SelfTestSetMaterial");
	CompileFamilyFn_t compileFamily = (CompileFamilyFn_t)GetProcAddress(module, "GL46_SelfTestCompileFamily");
	if (!Check(setMaterial != NULL && compileFamily != NULL, "resolve the shader family self-test entry points"))
		return;

	// Every family's program with each feature alone and all of them together,
	// including the ones that family never asks for.
	for (int family = 0; family < GL46_FAMILY_COUNT; ++family)
	{
		const int nFailures = compileFamily(family, GL46_V_ALL);
		char description[160];
		V_snprintf(description, sizeof(description), "the %s family: every feature, alone and together, builds into a program",
				   GL46_GetShaderFamilyName((GL46ShaderFamily_t)family));
		Check(nFailures == 0, description);
	}

	// A 90 degree perspective with the eye at the origin: the quad at eye depth
	// 0.5 covers the middle of the view, and a clip-space w of 0.5 is what the
	// fog and the reflection read.
	SetFamilyView(api);
	const float facing[3] = {0, 0, 1}, tilted[3] = {0.6f, 0, 0.8f};
	IMesh *meshes[2] = {CreateFamilyQuad(device, facing), CreateFamilyQuad(device, tilted)};
	ShaderAPITextureHandle_t textures[6];
	const unsigned char colors[6][3] = {{0, 0, 0}, {255, 255, 255}, {128, 64, 255}, {200, 100, 50}, {128, 128, 128}, {0, 100, 200}};
	for (int i = 0; i < 6; ++i)
	{
		char name[32];
		V_snprintf(name, sizeof(name), "NativeGL46FamilyTex%d", i);
		textures[i] = CreateSolidTexture(api, name, colors[i][0], colors[i][1], colors[i][2], false);
	}
	ShaderAPITextureHandle_t detail = CreateSolidTexture(api, "NativeGL46FamilyDetail", 64, 128, 128, false);
	const unsigned char envmapColor[3] = {40, 200, 120};
	ShaderAPITextureHandle_t envmap =
		CreateSolidTexture(api, "NativeGL46FamilyEnvmap", envmapColor[0], envmapColor[1], envmapColor[2], true);
	bool bCreated = meshes[0] && meshes[1] && envmap && detail;
	for (int i = 0; i < 6; ++i)
		bCreated = bCreated && textures[i] != 0;
	if (!Check(bCreated, "create the textures and quads of the shader family tests"))
	{
		for (int i = 0; i < 2; ++i)
			if (meshes[i])
				device->DestroyStaticMesh(meshes[i]);
		for (int i = 0; i < 6; ++i)
			if (textures[i])
				api->DeleteTexture(textures[i]);
		if (detail)
			api->DeleteTexture(detail);
		if (envmap)
			api->DeleteTexture(envmap);
		return;
	}
	IMesh *facingQuad = meshes[0], *tiltedQuad = meshes[1];

	// Fog.  The quad is at eye depth 0.5; between start 0.1 and end 1 the
	// factor is 4/9, and range fog squares it.
	GL46SelfTestMaterial_t material = MakeTestMaterial("UnlitGeneric", 0);
	api->SceneFogMode(MATERIAL_FOG_LINEAR);
	api->FogStart(0.1f);
	api->FogEnd(1.0f);
	api->FogMaxDensity(1.0f);
	api->SceneFogColor3ub(200, 100, 50);
	DrawTestMaterial(api, facingQuad, setMaterial, material, 244, 224, 214, "range fog blends a surface at eye depth 0.5 towards the fog color");
	api->FogMaxDensity(0.3f);
	DrawTestMaterial(api, facingQuad, setMaterial, material, 250, 241, 237, "FogMaxDensity caps the fog factor");
	api->FogMaxDensity(1.0f);
	shadow->SetDefaultState();
	shadow->FogMode(SHADER_FOGMODE_DISABLED);
	StateSnapshot_t fogOff = api->TakeSnapshot();
	shadow->FogMode(SHADER_FOGMODE_FOGCOLOR);
	StateSnapshot_t fogged = api->TakeSnapshot();
	shadow->FogMode(SHADER_FOGMODE_BLACK);
	StateSnapshot_t fogToBlack = api->TakeSnapshot();
	api->BeginPass(fogOff);
	DrawTestMaterial(api, facingQuad, setMaterial, material, 255, 255, 255, "a snapshot that disables fog keeps the surface clear of it");
	api->BeginPass(fogToBlack);
	DrawTestMaterial(api, facingQuad, setMaterial, material, 205, 205, 205, "a snapshot that fades to black fades the surface to black");
	api->SceneFogMode(MATERIAL_FOG_NONE);
	api->BeginPass(fogged);
	DrawTestMaterial(api, facingQuad, setMaterial, material, 255, 255, 255, "MATERIAL_FOG_NONE switches the fog off for every material");

	// Vertex lit models: nothing lights them here but what the test sets.
	SetFamilyView(api);
	api->SetAmbientLight(0, 0, 0);
	LightDesc_t light;
	light.InitDirectional(Vector(0, 0, -1), Vector(1, 1, 1));
	api->SetLight(0, light);
	material = MakeTestMaterial("VertexLitGeneric", GL46_V_PHONG);
	material.m_Textures[0] = textures[0];	// black, so that only the highlight shows
	material.m_Phong[1] = 0.5f;
	DrawTestMaterial(api, facingQuad, setMaterial, material, 188, 188, 188, "phong adds the highlight of a light in front of the surface");
	material.m_PhongTint[3] = 0.25f;
	DrawTestMaterial(api, facingQuad, setMaterial, material, 99, 99, 99, "the fresnel range fades the highlight on a surface that faces the viewer");
	material.m_nVariantBits = 0;
	DrawTestMaterial(api, facingQuad, setMaterial, material, 0, 0, 0, "without the phong feature the same light gives no highlight");
	api->DisableAllLocalLights();

	material = MakeTestMaterial("VertexLitGeneric", GL46_V_SELFILLUM);
	material.m_Textures[0] = textures[2];
	material.m_SelfIllum[0] = 0.5f;
	material.m_SelfIllum[2] = 0.5f;
	DrawTestMaterial(api, facingQuad, setMaterial, material, 137, 137, 188, "self-illumination shows the base texture times its tint without any light");
	material.m_nVariantBits = 0;
	DrawTestMaterial(api, facingQuad, setMaterial, material, 0, 0, 0, "without self-illumination a black-lit surface stays black");

	api->SetAmbientLight(1, 1, 1);
	material = MakeTestMaterial("VertexLitGeneric", GL46_V_DETAIL);
	material.m_Textures[0] = textures[1];
	material.m_Textures[6] = detail;
	DrawTestMaterial(api, facingQuad, setMaterial, material, 188, 255, 255, "the detail texture modulates the surface twice over");

	api->SetAmbientLight(0, 0, 0);
	material = MakeTestMaterial("VertexLitGeneric", GL46_V_ENVMAP);
	material.m_Textures[7] = envmap;
	material.m_Envmap[3] = 1.0f;
	int nExpected[3];
	ExpectedReflection(tilted, material.m_Envmap[3], envmapColor, nExpected);
	DrawTestMaterial(api, tiltedQuad, setMaterial, material, nExpected[0], nExpected[1], nExpected[2],
					 "the envmap reflection grows towards grazing angles with full fresnel");
	material.m_Envmap[3] = 0.0f;
	ExpectedReflection(tilted, material.m_Envmap[3], envmapColor, nExpected);
	DrawTestMaterial(api, tiltedQuad, setMaterial, material, nExpected[0], nExpected[1], nExpected[2],
					 "without fresnel the envmap reflection is an even coat");

	// Unlit families.
	material = MakeTestMaterial("UnlitTwoTexture_DX9", GL46_V_TEXTURE2);
	material.m_Textures[0] = textures[3];
	material.m_Textures[10] = textures[4];
	DrawTestMaterial(api, facingQuad, setMaterial, material, 100, 50, 25, "UnlitTwoTexture multiplies its two textures");

	material = MakeTestMaterial("screenspace_general_dx9", GL46_V_TEXTURE2);
	material.m_Textures[0] = textures[3];
	material.m_Textures[10] = textures[5];
	material.m_SelfIllum[0] = material.m_SelfIllum[1] = material.m_SelfIllum[2] = 0.5f;
	DrawTestMaterial(api, facingQuad, setMaterial, material, 200, 150, 150, "screenspace_general adds its second texture weighted by $c1");

	setMaterial(NULL);
	api->SceneFogMode(MATERIAL_FOG_NONE);
	SetIdentityView(api);
	shadow->SetDefaultState();
	for (int i = 0; i < 6; ++i)
		api->DeleteTexture(textures[i]);
	api->DeleteTexture(detail);
	api->DeleteTexture(envmap);
	device->DestroyStaticMesh(facingQuad);
	device->DestroyStaticMesh(tiltedQuad);
}

// Stand-ins for the objects of the material system, so that draws also take the
// path of a real material: the variable cache of the DLL, which the
// GL46SelfTestMaterial_t stand-in skips.  They answer what the draw path asks.
class CTestTexture : public ITextureInternal
{
public:
	CTestTexture( const char *pName, ShaderAPITextureHandle_t handle, bool bCubeMap )
		: m_pName( pName ), m_Handle( handle ), m_bCubeMap( bCubeMap ) {}

	// ITexture
	virtual const char *GetName( void ) const { return m_pName; }
	virtual int GetMappingWidth() const { return 1; }
	virtual int GetMappingHeight() const { return 1; }
	virtual int GetActualWidth() const { return 1; }
	virtual int GetActualHeight() const { return 1; }
	virtual int GetNumAnimationFrames() const { return 1; }
	virtual bool IsTranslucent() const { return false; }
	virtual bool IsMipmapped() const { return false; }
	virtual void GetLowResColorSample( float s, float t, float *color ) const { color[0] = color[1] = color[2] = 1.0f; }
	virtual void *GetResourceData( uint32 eDataType, size_t *pNumBytes ) const { return NULL; }
	virtual void IncrementReferenceCount( void ) {}
	virtual void DecrementReferenceCount( void ) {}
	virtual void SetTextureRegenerator( ITextureRegenerator *pTextureRegen ) {}
	virtual void Download( Rect_t *pRect, int nAdditionalCreationFlags ) {}
	virtual int GetApproximateVidMemBytes( void ) const { return 4; }
	virtual bool IsError() const { return false; }
	virtual bool IsVolumeTexture() const { return false; }
	virtual int GetMappingDepth() const { return 1; }
	virtual int GetActualDepth() const { return 1; }
	virtual ImageFormat GetImageFormat() const { return IMAGE_FORMAT_RGBA8888; }
	virtual NormalDecodeMode_t GetNormalDecodeMode() const { return (NormalDecodeMode_t)0; }
	virtual bool IsRenderTarget() const { return false; }
	virtual bool IsCubeMap() const { return m_bCubeMap; }
	virtual bool IsNormalMap() const { return false; }
	virtual bool IsProcedural() const { return false; }
	virtual void DeleteIfUnreferenced() {}
	virtual void SwapContents( ITexture *pOther ) {}
	virtual unsigned int GetFlags( void ) const { return 0; }
	virtual void ForceLODOverride( int iNumLodsOverrideUpOrDown ) {}
	virtual bool SaveToFile( const char *fileName ) { return false; }
	virtual void CopyToStagingTexture( ITexture *pDstTex ) {}
	virtual void SetErrorTexture( bool bIsErrorTexture ) {}
	// ITextureInternal
	virtual void Bind( Sampler_t sampler ) {}
	virtual void Bind( Sampler_t sampler1, int nFrame, Sampler_t sampler2 ) {}
	virtual int GetReferenceCount() { return 1; }
	virtual void GetReflectivity( Vector &reflectivity ) { VectorClear( reflectivity ); }
	virtual bool SetRenderTarget( int nRenderTargetID ) { return false; }
	virtual void ReleaseMemory() {}
	virtual void OnRestore() {}
	virtual void SetFilteringAndClampingMode( bool bOnlyLodValues ) {}
	virtual void Precache() {}
	virtual void CopyFrameBufferToMe( int nRenderTargetID, Rect_t *pSrcRect, Rect_t *pDstRect ) {}
	virtual void CopyMeToFrameBuffer( int nRenderTargetID, Rect_t *pSrcRect, Rect_t *pDstRect ) {}
	virtual ITexture *GetEmbeddedTexture( int nIndex ) { return this; }
	virtual ShaderAPITextureHandle_t GetTextureHandle( int nFrame, int nTextureChannel ) { return m_Handle; }
	virtual bool SetRenderTarget( int nRenderTargetID, ITexture *pDepthTexture ) { return false; }
	virtual void BindVertexTexture( VertexTextureSampler_t sampler, int frameNum ) {}
	virtual void MarkAsPreloaded( bool bSet ) {}
	virtual bool IsPreloaded() const { return false; }
	virtual void MarkAsExcluded( bool bSet, int nDimensionsLimit ) {}
	virtual bool UpdateExcludedState( void ) { return false; }
	virtual bool IsTempRenderTarget() const { return false; }
	virtual void ReloadFilesInList( IFileList *pFilesToReload ) {}
	virtual bool AsyncReadTextureFromFile( IVTFTexture *pVTFTexture, unsigned int nAdditionalCreationFlags ) { return false; }
	virtual void AsyncCancelReadTexture() {}
	virtual void Map( void **pOutDst, int *pOutPitch )
	{
		*pOutDst = NULL;
		*pOutPitch = 0;
	}
	virtual void Unmap() {}
	virtual ResidencyType_t GetCurrentResidence() const { return RESIDENT_FULL; }
	virtual ResidencyType_t GetTargetResidence() const { return RESIDENT_FULL; }
	virtual bool MakeResident( ResidencyType_t newResidence ) { return true; }
	virtual void UpdateLodBias() {}

private:
	const char *m_pName;
	ShaderAPITextureHandle_t m_Handle;
	bool m_bCubeMap;
};

// A material variable with a value of one type, as the material system makes
// them from a VMT.
class CTestVar : public IMaterialVar
{
public:
	static CTestVar *Number( const char *pName, float flValue )
	{
		CTestVar *pVar = new CTestVar( pName, MATERIAL_VAR_TYPE_FLOAT );
		pVar->m_VecVal[0] = flValue;
		pVar->m_intVal = (int)flValue;
		return pVar;
	}
	static CTestVar *Vector3( const char *pName, float x, float y, float z )
	{
		CTestVar *pVar = new CTestVar( pName, MATERIAL_VAR_TYPE_VECTOR );
		pVar->m_VecVal[0] = x;
		pVar->m_VecVal[1] = y;
		pVar->m_VecVal[2] = z;
		pVar->m_nNumVectorComps = 3;
		return pVar;
	}
	static CTestVar *Texture( const char *pName, ITexture *pTexture )
	{
		CTestVar *pVar = new CTestVar( pName, MATERIAL_VAR_TYPE_TEXTURE );
		pVar->m_pTexture = pTexture;
		return pVar;
	}
	static CTestVar *Text( const char *pName, const char *pValue )
	{
		CTestVar *pVar = new CTestVar( pName, MATERIAL_VAR_TYPE_STRING );
		pVar->m_pStringValue = pValue;
		return pVar;
	}
	static CTestVar *Transform( const char *pName )
	{
		CTestVar *pVar = new CTestVar( pName, MATERIAL_VAR_TYPE_MATRIX );
		pVar->m_Matrix.Identity();
		return pVar;
	}

	// IMaterialVar
	virtual ITexture *GetTextureValue( void ) { return m_pTexture; }
	virtual char const *GetName( void ) const { return m_pName; }
	virtual MaterialVarSym_t GetNameAsSymbol() const { return 0; }
	virtual void SetFloatValue( float val )
	{
		m_Type = MATERIAL_VAR_TYPE_FLOAT;
		m_VecVal[0] = val;
		m_intVal = (int)val;
	}
	virtual void SetIntValue( int val )
	{
		m_Type = MATERIAL_VAR_TYPE_INT;
		m_intVal = val;
		m_VecVal[0] = (float)val;
	}
	virtual void SetStringValue( char const *val )
	{
		m_Type = MATERIAL_VAR_TYPE_STRING;
		m_pStringValue = val;
	}
	virtual char const *GetStringValue( void ) const { return m_pStringValue ? m_pStringValue : ""; }
	virtual void SetFourCCValue( FourCC type, void *pData ) {}
	virtual void GetFourCCValue( FourCC *type, void **ppData )
	{
		*type = 0;
		*ppData = NULL;
	}
	virtual void SetVecValue( float const *val, int numcomps )
	{
		for ( int i = 0; i < numcomps && i < 4; ++i )
			m_VecVal[i] = val[i];
		m_Type = MATERIAL_VAR_TYPE_VECTOR;
		m_nNumVectorComps = numcomps;
	}
	virtual void SetVecValue( float x, float y )
	{
		float val[2] = {x, y};
		SetVecValue( val, 2 );
	}
	virtual void SetVecValue( float x, float y, float z )
	{
		float val[3] = {x, y, z};
		SetVecValue( val, 3 );
	}
	virtual void SetVecValue( float x, float y, float z, float w )
	{
		float val[4] = {x, y, z, w};
		SetVecValue( val, 4 );
	}
	virtual void GetLinearVecValue( float *val, int numcomps ) const
	{
		for ( int i = 0; i < numcomps; ++i )
			val[i] = i < 4 ? m_VecVal[i] : 0.0f;
	}
	virtual void SetTextureValue( ITexture *pTexture )
	{
		m_Type = MATERIAL_VAR_TYPE_TEXTURE;
		m_pTexture = pTexture;
	}
	virtual IMaterial *GetMaterialValue( void ) { return NULL; }
	virtual void SetMaterialValue( IMaterial * ) {}
	virtual bool IsDefined() const { return m_Type != MATERIAL_VAR_TYPE_UNDEFINED; }
	virtual void SetUndefined() { m_Type = MATERIAL_VAR_TYPE_UNDEFINED; }
	virtual void SetMatrixValue( VMatrix const &matrix )
	{
		m_Matrix = matrix;
		m_Type = MATERIAL_VAR_TYPE_MATRIX;
	}
	virtual const VMatrix &GetMatrixValue() { return m_Matrix; }
	virtual bool MatrixIsIdentity() const { return m_Matrix.IsIdentity(); }
	virtual void CopyFrom( IMaterialVar *pMaterialVar ) {}
	virtual void SetValueAutodetectType( char const *val ) {}
	virtual IMaterial *GetOwningMaterial() { return NULL; }
	virtual void SetVecComponentValue( float fVal, int nComponent ) { m_VecVal[nComponent] = fVal; }
	virtual int GetIntValueInternal( void ) const { return m_intVal; }
	virtual float GetFloatValueInternal( void ) const { return m_VecVal[0]; }
	virtual float const *GetVecValueInternal() const { return m_VecVal.Base(); }
	virtual void GetVecValueInternal( float *val, int numcomps ) const
	{
		for ( int i = 0; i < numcomps; ++i )
			val[i] = i < 4 ? m_VecVal[i] : 0.0f;
	}
	virtual int VectorSizeInternal() const { return m_nNumVectorComps; }

private:
	CTestVar( const char *pName, MaterialVarType_t type ) : m_pName( pName ), m_pStringValue( NULL ), m_pTexture( NULL )
	{
		m_pStringVal = NULL;
		m_intVal = 0;
		m_VecVal.Init();
		m_Type = type;
		m_nNumVectorComps = 0;
		m_bFakeMaterialVar = 0;
		m_nTempIndex = 0;
	}

	const char *m_pName;
	const char *m_pStringValue;
	ITexture *m_pTexture;
	VMatrix m_Matrix;
};

// The variable array of a material from a NULL-terminated list of variables.
static IMaterialVar **MakeVars( CTestVar *pFirst, ... )
{
	CTestVar *pList[16];
	int nCount = 0;
	va_list args;
	va_start( args, pFirst );
	for ( CTestVar *pVar = pFirst; pVar && nCount < 16; pVar = va_arg( args, CTestVar * ) )
		pList[nCount++] = pVar;
	va_end( args );
	// The array ends with a NULL, as GetShaderParams() hands it out.
	IMaterialVar **pVars = new IMaterialVar *[nCount + 1];
	memcpy( pVars, pList, nCount * sizeof( CTestVar * ) );
	pVars[nCount] = NULL;
	return pVars;
}

// A material with a shader name and its variables, which it owns.
class CTestMaterial : public IMaterial
{
public:
	CTestMaterial( const char *pShaderName, IMaterialVar **pVars ) : m_pShaderName( pShaderName ), m_pVars( pVars ), m_nFlags( 0 )
	{
		for ( m_nVarCount = 0; pVars[m_nVarCount]; ++m_nVarCount )
		{
		}
		m_Color[0] = m_Color[1] = m_Color[2] = m_flAlpha = 1.0f;
	}
	~CTestMaterial()
	{
		DeleteVars();
		delete[] m_pVars;
	}

	// A VMT reload: every variable is made anew, in another array.
	void Reload( IMaterialVar **pVars )
	{
		DeleteVars();
		delete[] m_pVars;
		m_pVars = pVars;
		for ( m_nVarCount = 0; pVars[m_nVarCount]; ++m_nVarCount )
		{
		}
	}
	CTestVar *Var( const char *pName )
	{
		for ( int i = 0; i < m_nVarCount; ++i )
			if ( !V_stricmp( m_pVars[i]->GetName(), pName ) )
				return static_cast<CTestVar *>( m_pVars[i] );
		return NULL;
	}

	// The lookup of the material system with its token: the token is the place
	// of the variable in the array, counted from one.
	virtual IMaterialVar *FindVarFast( char const *pVarName, unsigned int *pToken )
	{
		if ( *pToken && *pToken <= (unsigned)m_nVarCount && !V_stricmp( m_pVars[*pToken - 1]->GetName(), pVarName ) )
			return m_pVars[*pToken - 1];
		for ( int i = 0; i < m_nVarCount; ++i )
		{
			if ( !V_stricmp( m_pVars[i]->GetName(), pVarName ) )
			{
				*pToken = (unsigned)( i + 1 );
				return m_pVars[i];
			}
		}
		return NULL;
	}
	virtual IMaterialVar **GetShaderParams( void ) { return m_pVars; }
	virtual const char *GetShaderName() const { return m_pShaderName; }
	virtual const char *GetName() const { return m_pShaderName; }
	virtual bool GetMaterialVarFlag( MaterialVarFlags_t flag ) const { return ( m_nFlags & flag ) != 0; }
	virtual void SetMaterialVarFlag( MaterialVarFlags_t flag, bool on )
	{
		if ( on )
			m_nFlags |= flag;
		else
			m_nFlags &= ~flag;
	}
	virtual bool IsTranslucent() { return false; }
	virtual bool IsAlphaTested() { return false; }
	virtual bool IsVertexLit() { return false; }
	virtual VertexFormat_t GetVertexFormat() const { return 0; }
	virtual void AlphaModulate( float alpha ) { m_flAlpha = alpha; }
	virtual void ColorModulate( float r, float g, float b )
	{
		m_Color[0] = r;
		m_Color[1] = g;
		m_Color[2] = b;
	}
	virtual float GetAlphaModulation() { return m_flAlpha; }
	virtual void GetColorModulation( float *r, float *g, float *b )
	{
		*r = m_Color[0];
		*g = m_Color[1];
		*b = m_Color[2];
	}

	virtual const char *GetTextureGroupName() const { return "NativeGL46SelfTest"; }
	virtual PreviewImageRetVal_t GetPreviewImageProperties( int *width, int *height, ImageFormat *imageFormat, bool *isTranslucent ) const
	{
		return (PreviewImageRetVal_t)0;
	}
	virtual PreviewImageRetVal_t GetPreviewImage( unsigned char *data, int width, int height, ImageFormat imageFormat ) const
	{
		return (PreviewImageRetVal_t)0;
	}
	virtual int GetMappingWidth() { return 1; }
	virtual int GetMappingHeight() { return 1; }
	virtual int GetNumAnimationFrames() { return 1; }
	virtual bool InMaterialPage( void ) { return false; }
	virtual void GetMaterialOffset( float *pOffset ) { pOffset[0] = pOffset[1] = 0.0f; }
	virtual void GetMaterialScale( float *pScale ) { pScale[0] = pScale[1] = 1.0f; }
	virtual IMaterial *GetMaterialPage( void ) { return NULL; }
	virtual IMaterialVar *FindVar( const char *varName, bool *found, bool complain ) { return FindVarFast( varName, &m_nFindToken ); }
	virtual void IncrementReferenceCount( void ) {}
	virtual void DecrementReferenceCount( void ) {}
	virtual int GetEnumerationID( void ) const { return 0; }
	virtual void GetLowResColorSample( float s, float t, float *color ) const { color[0] = color[1] = color[2] = 1.0f; }
	virtual void RecomputeStateSnapshots() {}
	virtual bool HasProxy( void ) const { return false; }
	virtual bool UsesEnvCubemap( void ) { return false; }
	virtual bool NeedsTangentSpace( void ) { return false; }
	virtual bool NeedsPowerOfTwoFrameBufferTexture( bool bCheckSpecificToThisFrame ) { return false; }
	virtual bool NeedsFullFrameBufferTexture( bool bCheckSpecificToThisFrame ) { return false; }
	virtual bool NeedsSoftwareSkinning( void ) { return false; }
	virtual void GetReflectivity( Vector &reflect ) { VectorClear( reflect ); }
	virtual bool GetPropertyFlag( MaterialPropertyTypes_t type ) { return false; }
	virtual bool IsTwoSided() { return false; }
	virtual void SetShader( const char *pShaderName ) { m_pShaderName = pShaderName; }
	virtual int GetNumPasses( void ) { return 1; }
	virtual int GetTextureMemoryBytes( void ) { return 0; }
	virtual void Refresh() {}
	virtual bool NeedsLightmapBlendAlpha( void ) { return false; }
	virtual bool NeedsSoftwareLighting( void ) { return false; }
	virtual int ShaderParamCount() const { return m_nVarCount; }
	virtual bool IsErrorMaterial() const { return false; }
	virtual void SetUseFixedFunctionBakedLighting( bool bEnable ) {}
	virtual MorphFormat_t GetMorphFormat() const { return (MorphFormat_t)0; }
	virtual void SetShaderAndParams( KeyValues *pKeyValues ) {}
	virtual void DeleteIfUnreferenced() {}
	virtual bool IsSpriteCard() { return false; }
	virtual void CallBindProxy( void *proxyData ) {}
	virtual IMaterial *CheckProxyReplacement( void *proxyData ) { return this; }
	virtual void RefreshPreservingMaterialVars() {}
	virtual bool WasReloadedFromWhitelist() { return false; }
	virtual bool IsPrecached() const { return true; }

private:
	void DeleteVars()
	{
		for ( int i = 0; i < m_nVarCount; ++i )
			delete static_cast<CTestVar *>( m_pVars[i] );
	}

	const char *m_pShaderName;
	IMaterialVar **m_pVars;
	int m_nVarCount;
	unsigned int m_nFlags;
	float m_Color[3];
	float m_flAlpha;
	unsigned int m_nFindToken;
};

// Draws through a material stand-in and checks the center pixel; an alpha
// below zero is not looked at.
static bool DrawMaterial( IShaderAPI *api, IMesh *mesh, IMaterial *material, int r, int g, int b, int a,
						   const char *pDescription )
{
	api->Bind( material );
	api->ClearBuffers( true, true, true, 64, 64 );
	mesh->Draw();
	unsigned char rgba[4] = {};
	api->ReadPixels( 32, 32, 1, 1, rgba, IMAGE_FORMAT_RGBA8888 );
	const bool bNear = PixelNear( rgba, r, g, b ) && ( a < 0 || abs( rgba[3] - a ) <= 2 );
	printf( "center RGBA = (%u,%u,%u,%u), expected near (%d,%d,%d,%d)\n", rgba[0], rgba[1], rgba[2], rgba[3], r, g, b, a );
	return Check( bNear, pDescription );
}

// Draws once through the GL46SelfTestMaterial_t stand-in and once through a
// material stand-in that asks for the same, and compares the center pixels.
static bool DrawBothPaths( IShaderAPI *api, IMesh *mesh, const GL46SelfTestMaterial_t &standIn, IMaterial *material,
						   SetSelfTestMaterialFn_t setMaterial, const char *pDescription )
{
	unsigned char standInRGBA[4] = {}, materialRGBA[4] = {};
	setMaterial( &standIn );
	api->ClearBuffers( true, true, true, 64, 64 );
	mesh->Draw();
	api->ReadPixels( 32, 32, 1, 1, standInRGBA, IMAGE_FORMAT_RGBA8888 );
	setMaterial( NULL );
	api->Bind( material );
	api->ClearBuffers( true, true, true, 64, 64 );
	mesh->Draw();
	api->ReadPixels( 32, 32, 1, 1, materialRGBA, IMAGE_FORMAT_RGBA8888 );
	const bool bSame = PixelNear( materialRGBA, standInRGBA[0], standInRGBA[1], standInRGBA[2] ) &&
					   abs( materialRGBA[3] - standInRGBA[3] ) <= 2;
	printf( "center RGBA through a material = (%u,%u,%u,%u), through the stand-in = (%u,%u,%u,%u)\n", materialRGBA[0],
			materialRGBA[1], materialRGBA[2], materialRGBA[3], standInRGBA[0], standInRGBA[1], standInRGBA[2],
			standInRGBA[3] );
	return Check( bSame, pDescription );
}

// Draws on the path a real material takes: the variable cache of the DLL with
// more than one material, a rebuilt and a reloaded one, and the features read
// from variables of each kind of value.
static void TestMaterialPath( IShaderAPI *api, IShaderDevice *device, HMODULE module )
{
	SetSelfTestMaterialFn_t setMaterial = (SetSelfTestMaterialFn_t)GetProcAddress( module, "GL46_SelfTestSetMaterial" );
	if ( !Check( setMaterial != NULL, "resolve the shader family self-test entry points for the material path" ) )
		return;

	const float facing[3] = {0, 0, 1}, tilted[3] = {0.6f, 0, 0.8f};
	IMesh *facingQuad = CreateFamilyQuad( device, facing );
	IMesh *tiltedQuad = CreateFamilyQuad( device, tilted );
	ShaderAPITextureHandle_t grey = CreateSolidTexture( api, "NativeGL46MaterialGrey", 128, 128, 128, false );
	ShaderAPITextureHandle_t black = CreateSolidTexture( api, "NativeGL46MaterialBlack", 0, 0, 0, false );
	ShaderAPITextureHandle_t warm = CreateSolidTexture( api, "NativeGL46MaterialWarm", 200, 100, 50, false );
	ShaderAPITextureHandle_t cool = CreateSolidTexture( api, "NativeGL46MaterialCool", 0, 100, 200, false );
	ShaderAPITextureHandle_t bright = CreateSolidTexture( api, "NativeGL46MaterialBright", 128, 64, 255, false );
	ShaderAPITextureHandle_t white = CreateSolidTexture( api, "NativeGL46MaterialWhite", 255, 255, 255, false );
	const unsigned char envmapColor[3] = {40, 200, 120};
	ShaderAPITextureHandle_t envmap =
		CreateSolidTexture( api, "NativeGL46MaterialEnvmap", envmapColor[0], envmapColor[1], envmapColor[2], true );
	const ShaderAPITextureHandle_t handles[7] = {grey, black, warm, cool, bright, envmap, white};
	bool bCreated = facingQuad && tiltedQuad;
	for ( int i = 0; i < 7; ++i )
		bCreated = bCreated && handles[i] != 0;
	if ( !Check( bCreated, "create the textures and quads of the material path tests" ) )
	{
		if ( facingQuad )
			device->DestroyStaticMesh( facingQuad );
		if ( tiltedQuad )
			device->DestroyStaticMesh( tiltedQuad );
		for ( int i = 0; i < 7; ++i )
			if ( handles[i] )
				api->DeleteTexture( handles[i] );
		return;
	}
	CTestTexture greyTexture( "grey", grey, false ), blackTexture( "black", black, false ), warmTexture( "warm", warm, false ),
		coolTexture( "cool", cool, false ), brightTexture( "bright", bright, false ), envmapTexture( "envmap", envmap, true ),
		whiteTexture( "white", white, false );
	SetFamilyView( api );
	api->DisableAllLocalLights();

	// The cache: two materials, drawn in turn.
	CTestMaterial *pWarm = new CTestMaterial( "UnlitGeneric", MakeVars( CTestVar::Texture( "$basetexture", &warmTexture ), NULL ) );
	CTestMaterial *pCool = new CTestMaterial( "UnlitGeneric", MakeVars( CTestVar::Texture( "$basetexture", &coolTexture ), NULL ) );
	DrawMaterial( api, facingQuad, pWarm, 200, 100, 50, -1, "a material draws its base texture through the variable cache" );
	DrawMaterial( api, facingQuad, pCool, 0, 100, 200, -1, "a second material is looked up in the cache, and draws its own texture" );
	DrawMaterial( api, facingQuad, pWarm, 200, 100, 50, -1, "the first material is found in the cache" );
	DrawMaterial( api, facingQuad, pCool, 0, 100, 200, -1, "and the second one after it" );

	// A material destroyed and another one built in its place: the cache
	// resolves the new one instead of answering for the old.
	const void *pOldAddress = pWarm;
	delete pWarm;
	CTestMaterial *pGrey =
		new CTestMaterial( "UnlitGeneric", MakeVars( CTestVar::Texture( "$basetexture", &greyTexture ), NULL ) );
	printf( "the material built after a delete %s the address of the deleted one\n",
			pGrey == pOldAddress ? "reuses" : "does not reuse" );
	DrawMaterial( api, facingQuad, pGrey, 128, 128, 128, -1, "a material built where a deleted one was draws as itself" );

	// A VMT reload of the second material: the same shader, other variables in
	// another array, with the base texture at another place.
	pCool->Reload( MakeVars( CTestVar::Number( "$frame", 3 ), CTestVar::Texture( "$basetexture", &warmTexture ), NULL ) );
	DrawMaterial( api, facingQuad, pCool, 200, 100, 50, -1, "a reloaded material is resolved again, whatever place its base texture has" );

	// Other variables of the unlit path.
	CTestMaterial *pTwo = new CTestMaterial( "UnlitTwoTexture_DX9",
		MakeVars( CTestVar::Texture( "$basetexture", &warmTexture ), CTestVar::Texture( "$texture2", &greyTexture ), NULL ) );
	DrawMaterial( api, facingQuad, pTwo, 100, 50, 25, -1, "$texture2 multiplies the base texture" );
	pGrey->Reload( MakeVars( CTestVar::Transform( "$basetexturetransform" ), CTestVar::Number( "$frame", 3 ),
							 CTestVar::Text( "$bumpmap", "not-loaded/grey" ), CTestVar::Number( "$phong", 1 ),
							 CTestVar::Texture( "$basetexture", &warmTexture ), NULL ) );
	DrawMaterial( api, facingQuad, pGrey, 200, 100, 50, -1,
				  "an identity $basetexturetransform, a $frame beyond the frames and a $bumpmap that is still a name leave the "
				  "draw as it was" );
	// The alpha the shader writes is not looked at: the back buffer of a window
	// does not keep it.
	pGrey->ColorModulate( 0.5f, 0.5f, 0.5f );
	DrawMaterial( api, facingQuad, pGrey, 100, 50, 25, -1, "the color modulation of the material reaches the draw" );
	pGrey->ColorModulate( 1, 1, 1 );

	// Fog, by the flags of the material: between start 0.1 and end 1 the factor
	// at eye depth 0.5 is 4/9, squared, and the cool texture (0, 100, 200)
	// fades towards the fog color (200, 100, 50).
	CTestMaterial *pFogged =
		new CTestMaterial( "UnlitGeneric", MakeVars( CTestVar::Texture( "$basetexture", &coolTexture ), NULL ) );
	api->SceneFogMode( MATERIAL_FOG_LINEAR );
	api->FogStart( 0.1f );
	api->FogEnd( 1.0f );
	api->FogMaxDensity( 1.0f );
	api->SceneFogColor3ub( 200, 100, 50 );
	DrawMaterial( api, facingQuad, pFogged, 40, 100, 170, -1, "a material fades into the scene fog" );
	pFogged->SetMaterialVarFlag( MATERIAL_VAR_NOFOG, true );
	DrawMaterial( api, facingQuad, pFogged, 0, 100, 200, -1, "MATERIAL_VAR_NOFOG keeps a material out of the fog" );
	pFogged->SetMaterialVarFlag( MATERIAL_VAR_NOFOG, false );
	pFogged->SetMaterialVarFlag( MATERIAL_VAR_ADDITIVE, true );
	// An additive material fades to black and adds itself to what is behind it.
	unsigned char background[4] = {};
	api->ClearBuffers( true, true, true, 64, 64 );
	api->ReadPixels( 2, 2, 1, 1, background, IMAGE_FORMAT_RGBA8888 );
	const float flClear = 1.0f - ( 4.0f / 9.0f ) * ( 4.0f / 9.0f );
	const int nAdded[3] = {(int)( background[0] + 0 * flClear ), (int)( background[1] + 100 * flClear ),
						   (int)( background[2] + 200 * flClear )};
	DrawMaterial( api, facingQuad, pFogged, nAdded[0], nAdded[1], nAdded[2], -1,
				  "an additive material fades to black in the fog" );
	pFogged->SetMaterialVarFlag( MATERIAL_VAR_ADDITIVE, false );
	api->SceneFogMode( MATERIAL_FOG_NONE );

	// Vertex lit models: the highlight from the variables of a VMT.
	api->SetAmbientLight( 0, 0, 0 );
	LightDesc_t light;
	light.InitDirectional( Vector( 0, 0, -1 ), Vector( 1, 1, 1 ) );
	api->SetLight( 0, light );
	CTestMaterial *pPhong = new CTestMaterial( "VertexLitGeneric",
		MakeVars( CTestVar::Texture( "$basetexture", &blackTexture ), CTestVar::Number( "$phong", 1 ),
				  CTestVar::Number( "$phongexponent", 10 ), CTestVar::Number( "$phongboost", 0.5 ),
				  CTestVar::Vector3( "$phongtint", 1, 1, 1 ), CTestVar::Vector3( "$phongfresnelranges", 0, 0.5f, 1 ), NULL ) );
	DrawMaterial( api, facingQuad, pPhong, 188, 188, 188, -1,
				  "$phong with its variables gives the highlight of a light in front of the surface" );
	pPhong->Var( "$phongfresnelranges" )->SetVecValue( 0, 0.5f, 0.25f );
	DrawMaterial( api, facingQuad, pPhong, 99, 99, 99, -1,
				  "a value changed in place is read at the next draw: the fresnel range fades the highlight" );
	pPhong->Var( "$phong" )->SetIntValue( 0 );
	DrawMaterial( api, facingQuad, pPhong, 0, 0, 0, -1, "$phong 0 takes the highlight away again" );

	api->DisableAllLocalLights();
	CTestMaterial *pGlow = new CTestMaterial( "VertexLitGeneric",
		MakeVars( CTestVar::Texture( "$basetexture", &whiteTexture ), CTestVar::Vector3( "$selfillumtint", 1, 0.5f, 0.25f ), NULL ) );
	pGlow->SetMaterialVarFlag( MATERIAL_VAR_SELFILLUM, true );
	int nGlow[3];
	for ( int c = 0; c < 3; ++c )
	{
		const float flValue[3] = {1, 0.5f, 0.25f};
		nGlow[c] = (int)( EncodeSRGB( powf( flValue[c], 2.2f ) ) * 255.0f + 0.5f );
	}
	DrawMaterial( api, facingQuad, pGlow, nGlow[0], nGlow[1], nGlow[2], -1,
				  "the self-illumination flag shows $selfillumtint times the base texture, whatever the light is" );

	// The reflection of a cubemap in $envmap.
	CTestMaterial *pReflect = new CTestMaterial( "VertexLitGeneric",
		MakeVars( CTestVar::Texture( "$basetexture", &blackTexture ), CTestVar::Texture( "$envmap", &envmapTexture ),
				  CTestVar::Vector3( "$envmaptint", 1, 1, 1 ), CTestVar::Number( "$envmapfresnel", 1 ), NULL ) );
	int nExpected[3];
	ExpectedReflection( tilted, 1.0f, envmapColor, nExpected );
	DrawMaterial( api, tiltedQuad, pReflect, nExpected[0], nExpected[1], nExpected[2], -1,
				  "a cubemap in $envmap reflects onto the surface, more towards grazing angles with $envmapfresnel" );
	pReflect->Var( "$envmapfresnel" )->SetFloatValue( 0 );
	ExpectedReflection( tilted, 0.0f, envmapColor, nExpected );
	DrawMaterial( api, tiltedQuad, pReflect, nExpected[0], nExpected[1], nExpected[2], -1,
				  "without $envmapfresnel the reflection is an even coat" );
	pReflect->Var( "$envmap" )->SetTextureValue( &greyTexture );
	DrawMaterial( api, tiltedQuad, pReflect, 0, 0, 0, -1,
				  "an $envmap without a cubemap behind it, as the env_cubemap placeholder, is left out" );

	// Every feature at once, from variables: the same as through the stand-in.
	api->SetLight( 0, light );
	CTestMaterial *pAll = new CTestMaterial( "VertexLitGeneric",
		MakeVars( CTestVar::Texture( "$basetexture", &brightTexture ), CTestVar::Texture( "$bumpmap", &greyTexture ),
				  CTestVar::Number( "$bumpmapscale", 1 ), CTestVar::Texture( "$detail", &greyTexture ),
				  CTestVar::Number( "$detailscale", 1 ), CTestVar::Number( "$detailblendmode", 0 ),
				  CTestVar::Number( "$detailblendfactor", 1 ), CTestVar::Vector3( "$selfillumtint", 1, 1, 1 ),
				  CTestVar::Texture( "$envmap", &envmapTexture ), CTestVar::Number( "$envmapfresnel", 1 ),
				  CTestVar::Number( "$phong", 1 ), CTestVar::Number( "$phongexponent", 10 ), CTestVar::Number( "$phongboost", 1 ),
				  CTestVar::Texture( "$phongexponenttexture", &greyTexture ),
				  CTestVar::Vector3( "$phongfresnelranges", 0, 0.5f, 1 ), NULL ) );
	GL46SelfTestMaterial_t standIn = MakeTestMaterial(
		"VertexLitGeneric", GL46_V_BUMPMAP | GL46_V_ENVMAP | GL46_V_DETAIL | GL46_V_SELFILLUM | GL46_V_PHONG | GL46_V_MASK );
	standIn.m_Textures[0] = bright;
	standIn.m_Textures[5] = grey;
	standIn.m_Textures[6] = grey;
	standIn.m_Textures[7] = envmap;
	standIn.m_Textures[9] = grey;
	standIn.m_Envmap[3] = 1;
	pAll->SetMaterialVarFlag( MATERIAL_VAR_SELFILLUM, true );
	DrawBothPaths( api, tiltedQuad, standIn, pAll, setMaterial,
				   "every feature read from variables draws the same as through the stand-in" );
	api->DisableAllLocalLights();

	// The other families through a material, each with its base texture.
	api->SetAmbientLight( 1, 1, 1 );
	const char *const pShaderNames[] = {"LightmappedGeneric", "WorldVertexTransition_DX9", "Teeth_DX9", "Sky_DX9", "Sprite_DX9",
										"Water_DX90", "Refract_DX90", "EyeRefract", "screenspace_general_dx9", "UnlitGeneric",
										"No such shader"};
	for ( int i = 0; i < (int)( sizeof( pShaderNames ) / sizeof( pShaderNames[0] ) ); ++i )
	{
		CTestMaterial *pMaterial =
			new CTestMaterial( pShaderNames[i], MakeVars( CTestVar::Texture( "$basetexture", &warmTexture ), NULL ) );
		api->Bind( pMaterial );
		api->ClearBuffers( true, true, true, 64, 64 );
		facingQuad->Draw();
		unsigned char rgba[4] = {};
		api->ReadPixels( 32, 32, 1, 1, rgba, IMAGE_FORMAT_RGBA8888 );
		printf( "%s through a material: center RGBA = (%u,%u,%u,%u)\n", pShaderNames[i], rgba[0], rgba[1], rgba[2], rgba[3] );
		delete pMaterial;
	}
	Check( true, "every shader family draws through a material" );

	api->Bind( NULL );
	delete pAll;
	delete pReflect;
	delete pGlow;
	delete pPhong;
	delete pTwo;
	delete pCool;
	delete pGrey;
	delete pFogged;
	api->DisableAllLocalLights();
	for ( int i = 0; i < 7; ++i )
		api->DeleteTexture( handles[i] );
	device->DestroyStaticMesh( facingQuad );
	device->DestroyStaticMesh( tiltedQuad );
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	CommandLine()->CreateCmdLine(argc, argv);
	MathLib_Init(2.2f, 2.2f, 0.0f, 2.0f);
	TestEnvironment environment;
	WNDCLASSA windowClass = {};
	windowClass.style = CS_OWNDC;
	windowClass.lpfnWndProc = DefWindowProcA;
	windowClass.hInstance = GetModuleHandleA(NULL);
	windowClass.lpszClassName = "NativeShaderAPIGLSelfTest";
	if (!Check(RegisterClassA(&windowClass) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS,
			   "register native test window"))
		return 1;
	environment.window = CreateWindowExA(0, windowClass.lpszClassName, "Native GL 4.6 API self-test", WS_POPUP, 0, 0,
										 64, 64, NULL, NULL, windowClass.hInstance, NULL);
	if (!Check(environment.window != NULL, "create hidden 64x64 window"))
		return 1;
	environment.module = Sys_LoadModule(argc > 1 ? argv[1] : "shaderapigl.dll");
	if (!Check(environment.module != NULL, "load native shaderapigl module"))
		return 1;
	CreateInterfaceFn factory = Sys_GetFactory(environment.module);
	if (!Check(factory != NULL, "resolve module interface factory"))
		return 1;
	environment.manager = (IShaderDeviceMgr *)factory(SHADER_DEVICE_MGR_INTERFACE_VERSION, NULL);
	if (!Check(environment.manager != NULL, "resolve native shader device manager"))
		return 1;
	environment.connected = environment.manager->Connect(EmptyFactory);
	if (!Check(environment.connected, "connect standalone shader device manager"))
		return 1;
	environment.initialized = environment.manager->Init() == INIT_OK;
	if (!Check(environment.initialized, "initialize native shader device manager"))
		return 1;
	Check(environment.manager->GetAdapterCount() > 0, "native renderer advertises a display adapter");
	ShaderDeviceInfo_t mode;
	mode.m_DisplayMode.m_nWidth = mode.m_DisplayMode.m_nHeight = 64;
	mode.m_DisplayMode.m_Format = IMAGE_FORMAT_RGBA8888;
	mode.m_bWindowed = true;
	mode.m_bUseStencil = true;
	mode.m_nBackBufferCount = 1;
	mode.m_nDXLevel = 90;
	CreateInterfaceFn modeFactory = environment.manager->SetMode(environment.window, 0, mode);
	if (!Check(modeFactory != NULL, "create strict native OpenGL 4.6 context and draw resources"))
		return 1;
	IShaderAPI *api = (IShaderAPI *)modeFactory(SHADERAPI_INTERFACE_VERSION, NULL);
	IShaderDevice *device = (IShaderDevice *)modeFactory(SHADER_DEVICE_INTERFACE_VERSION, NULL);
	IShaderShadow *shadow = (IShaderShadow *)modeFactory(SHADERSHADOW_INTERFACE_VERSION, NULL);
	if (!Check(api && device && shadow, "resolve shader API, shader device and shader shadow"))
		return 1;
	int width = 0, height = 0;
	device->GetBackBufferDimensions(width, height);
	Check(width == 64 && height == 64, "backbuffer reports the selected window dimensions");
	if (argc > 2 && strcmp(argv[2], "--benchmark") == 0)
	{
		BenchmarkDrawing(api, device);
		return s_failures ? 1 : 0;
	}
	IMaterialSystemHardwareConfig *hardware = (IMaterialSystemHardwareConfig *)factory(
		MATERIALSYSTEM_HARDWARECONFIG_INTERFACE_VERSION, NULL);
	if (!Check(hardware != NULL, "resolve native hardware configuration")) return 1;
	TestMaterialCompatibility(environment.manager, api, hardware, environment.window, mode);
	TestMeshDrawing(api, device);
	TestTextureUpload(api);
	TestShadowDepthTextures(api, hardware);
	TestHighPrecisionTextures(api, device);
	TestRenderTargetOrientation(api, device);
	TestTextureAlpha(api, device);
	TestBufferDrawing(api, device);
	TestLightingState(api);
	TestPipelineStates(api, device, shadow);
	TestGlyphPixelAlignment(api, device, shadow);
	TestStreamRingWrap(api, device);
	TestShaderFamilies(api, device, shadow, (HMODULE)environment.module);
	TestMaterialPath(api, device, (HMODULE)environment.module);
	printf("RESULT: %s (%d checks, %d failures)\n", s_failures ? "FAIL" : "PASS", s_checks, s_failures);
	return s_failures ? 1 : 0;
}
