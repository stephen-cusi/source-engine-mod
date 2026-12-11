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
	printf("RESULT: %s (%d checks, %d failures)\n", s_failures ? "FAIL" : "PASS", s_checks, s_failures);
	return s_failures ? 1 : 0;
}
