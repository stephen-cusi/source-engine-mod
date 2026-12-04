// Standalone native shader API smoke test. No engine, D3D9 or ToGL context.
// Usage: shaderapigl_selftest.exe [absolute-path-to-shaderapigl.dll]
#if !defined(_WIN32)
#error shaderapigl_selftest requires Win32
#endif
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
	Check(PixelNear(pixel, expectedR, expectedG, expectedB), "snapshot SRC_ALPHA blending combines half-alpha triangle with background");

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
	TestMeshDrawing(api, device);
	TestTextureUpload(api);
	TestBufferDrawing(api, device);
	TestLightingState(api);
	TestPipelineStates(api, device, shadow);
	printf("RESULT: %s (%d checks, %d failures)\n", s_failures ? "FAIL" : "PASS", s_checks, s_failures);
	return s_failures ? 1 : 0;
}
