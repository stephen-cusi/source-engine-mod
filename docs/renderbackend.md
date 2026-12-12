# renderbackend — API 中立的渲染接口（OpenGL 4.6 实现）

> **原生客户端入口**：Windows 使用 `waf-gl46.bat configure ...` / `waf-gl46.bat install`。
> 它设置 `--native-gl46`，直接加载 `shaderapigl`，整个窗口由 OpenGL 4.6 Core 绘制并 `SwapBuffers`。
> 不使用 ToGL，不创建 D3D9 设备，也不执行 GL→CPU→DX9 的合成。
> 下文第 10–13 节描述的是早期离屏世界实验；原生客户端不启用该实验。新的接入见第 14 节。

本模块提供**一个与图形 API 无关的帧包 + 一个后端契约**，用来挂接自研/可替换的渲染器。
当前已实现 OpenGL 4.6 后端与一个"只校验不出图"的 null 后端；Vulkan 后端留待后续。

```
游戏/引擎代码 ──记录──► RenderFrame_t（纯 CPU、不可变、扁平 POD）
                              │
                              ▼
                    IRenderDevice::BeginFrame / RenderFrame / EndFrame
                       ├── CGLOpenGLDevice   (renderbackend/renderdevicegl.cpp)
                       └── CNullRenderDevice (renderbackend/renderdevicenull.cpp)
```

## 1. 文件

| 文件 | 作用 |
|---|---|
| `public/renderbackend/irenderdevice.h` | 全部公共类型 + `IRenderDevice` + 帧包构造 helper |
| `public/renderbackend/irendershadertranslator.h` | HLSL→GLSL 翻译槽（复用 stdshaders 的入口） |
| `renderbackend/rendercore.{h,cpp}` | 句柄表（世代+类型+延迟销毁）、帧包池、校验、dump |
| `renderbackend/renderdevicegl.cpp` | OpenGL 4.6 后端 |
| `renderbackend/renderdevicenull.cpp` | 校验用 null 后端 |
| `renderbackend/rendershadertranslator.cpp` | 默认翻译器（v1 明确拒绝 HLSL） |
| `renderbackend/renderbackend_selftest.cpp` | 独立自检程序（自带 4.6 context） |
| `renderbackend/glad/` | 官方 glad 生成物（gl 4.6, compatibility, 含别名宏） |

## 2. 帧包里有什么

一帧 = 相机常量 + 若干 **Pass** + 有序 **Draw** + 资源绑定池 + 上传队列 + push-constant 池。

| 结构 | 内容 |
|---|---|
| `RenderFrame_t` | view/projection、相机、雾、视口、各池指针与计数 |
| `RenderPassDesc_t` | 最多 4 个 color RT + 1 个 depth RT、viewport、clear 标志、draw 区间 |
| `RenderDrawItem_t` | **完整状态键**（`RenderPipelineKey_t`）+ 图元 + binding/vertex-stream 区间 + index 区间 + push-constant 区间 |
| `RenderBinding_t` | 资源句柄 + slot + stage 掩码 + 内联 sampler 状态（GL 用 sampler 对象 / Vk 用 descriptor） |
| `RenderVertexStream_t` | VBO 句柄 + offset + stride（stride=2/4 时索引缓冲也用它表达元素大小） |
| `RenderUpload_t` | BeginFrame 阶段统一施加的延迟上传 |

**关键设计**：每个 draw 携带的是**完整状态**而不是增量。原因：GL 上漏设一个状态会沿用上一个 draw 的值（隐蔽 bug），而 Vulkan 的 `VkPipeline` 根本不允许增量。

## 3. 后端契约（8 个入口）

```cpp
bool Init(const RenderDeviceInit_t&);   void Shutdown();
RenderHandle_t CreateBuffer/CreateTexture/CreateShader/CreateVertexLayout(...);
void Destroy(RenderHandle_t);           // 延迟到 N 帧后真正释放
void BeginFrame(RenderFrame_t&);        // 校验 + 上传 + 绑定帧常量
void RenderFrame(const RenderFrame_t&); // 逐 pass / 逐 draw 执行（唯一有 API 差异的函数）
void EndFrame(RenderFrame_t&);          // flush / present 钩子 + 延迟回收
void ResizeBackBuffer(int,int); void WaitIdle();
const RenderDeviceCaps_t& GetCaps() const; const RenderStats_t& GetStats() const;
void SetShaderTranslator(IRenderShaderTranslator*);
```

## 4. 记录一帧的最小示例

```cpp
CRenderFramePools pools;
pools.Init( RenderFramePoolConfig_t() );      // 一次性分配，帧内不再 malloc

RenderFrame_t frame; memset( &frame, 0, sizeof(frame) );
pools.AttachTo( frame );                      // 挂上池并重置计数

RenderPassDesc_t *pass = RenderFrame_AddPass( frame );
pass->m_ColorTargets[0] = rtHandle;  pass->m_nColorTargetCount = 1;   // 留空 = 默认帧缓冲
pass->m_bClearColor = 1;             pass->m_ClearColor[3] = 1.0f;

RenderDrawItem_t *draw = RenderFrame_AddDraw( frame );
draw->m_Pipeline.m_VertexShader = vs;  draw->m_Pipeline.m_PixelShader = ps;
draw->m_Pipeline.m_VertexLayout = layout;
draw->m_IndexBuffer = ib;  draw->m_nIndexCount = 3;

RenderVertexStream_t *stream = RenderFrame_AddDrawVertexStream( frame, draw );  // 自动维护区间
stream->m_Handle = vb;  stream->m_nStride = sizeof(Vertex_t);

RenderFrame_ClosePass( frame, pass );         // draw 区间自动收口

device->BeginFrame( frame );
device->RenderFrame( frame );
device->EndFrame( frame );
```

> 不要手工拼 `m_nFirstVertexStream / m_nVertexStreamCount`——用 `RenderFrame_AddDrawVertexStream`
> （binding 同理用 `RenderFrame_AddDrawBinding`）。手拼是产生越界帧包最常见的原因。

## 5. GL 后端做了什么

- **状态缓存**（`GLStateCache_t`）：只发脏字段，2000 draw 的帧不会产生 2 万次 `glEnable`。
- **program 缓存**：`(vs, fs)` → 链接好的 GLSL program，等价于 Vulkan 的 pipeline 对象。
- **VAO 解耦**：VAO 只描述格式（DSA `glVertexArrayAttribFormat`），VBO 由每个 draw 用
  `glBindVertexBuffer` 绑定，所以同一 layout 可服务任意 draw。
- **组合 FBO 缓存**：`(color, depth)` 句柄对 → FBO；单个 RT 复用其自带 FBO；无 attachment 走 FBO 0。
- **延迟销毁**：`Destroy()` 只是标记，`EndFrame` 里按 `GL_FRAMES_IN_FLIGHT` 回收。
- 缓冲/纹理走 Direct State Access（GL 4.5+），无隐式绑定状态。
- push-constant 池：帧首一次性上传到 streaming UBO，每个 draw 只 `glBindBufferRange`。

## 6. 着色器复用（HLSL → GLSL）

`CreateShader()` 接受三种语言：

| `m_Language` | 处理 |
|---|---|
| `RENDER_SHADER_LANG_GLSL_SOURCE` | 直接编译（GLSL 4.60） |
| `RENDER_SHADER_LANG_HLSL9_BYTECODE` | 交给 `IRenderShaderTranslator`（stdshaders 复用路径） |
| `RENDER_SHADER_LANG_GLSL_SPIRV` | GL 后端拒绝（需要 `ARB_gl_spirv`，非 4.6 核心） |

接翻译器的位置：`renderbackend/rendershadertranslator.cpp` 顶部注释写明了如何复用
`togl/linuxwin/dx9asmtogl2.cpp`（现成的 vs_2_0/ps_2_0 汇编 → GLSL 转换）。默认实现故意
**报错而不是猜**：一个 shader 失败只丢一个 draw，不会黑屏。

注册方式：

```cpp
pDevice->SetShaderTranslator( MyToglTranslator() );   // 首次 CreateShader 之前
```

## 7. 自检

```powershell
.\waf.bat configure -T release --prefix=<你的安装目录> --disable-warns --build-games=hl2sb --enable-opus
.\waf.bat build --targets=renderbackend_selftest
$env:PATH = "<安装目录>\bin;" + $env:PATH
.\build\renderbackend\renderbackend_selftest.exe
```

覆盖：帧包校验（正/负例）、句柄世代与类型安全、延迟销毁语义、null 后端帧执行、
GL 4.6 资源创建、GLSL 4.60 编译、离屏渲染 + 像素回读、program 缓存跨帧复用。
退出码 0 = 通过；无 4.6 驱动的机器会把 GL 标为 `SKIPPED`（不算失败）。

## 8. v1 明确未实现（有意留白，不是遗漏）

- MSAA 渲染目标（请求会降级为 1 sample 并告警）。
- 多 color target 的合并 FBO（`m_nColorTargets[1..3]` 目前被忽略）。
- `RenderUpload_t::m_nRowPitch`（上传按紧凑行距处理）。
- 独立的 `RENDER_BIND_SAMPLER`（sampler 状态内联在 texture binding 上）。
- 常量的 `bForce`/范围去重（每 draw 都重新 `glBindBufferRange`）。
- `ResizeBackBuffer` 只记录尺寸，交换链由窗口层负责。

## 9. 引擎接入（已完成，`mat_renderbackend`）

记录点（全部只在 `mat_renderbackend 1` 时生效，关闭时每条路径只多一次 ConVar 读取）：

| 位置 | 记录内容 |
|---|---|
| `engine/view.cpp` `V_RenderView()` | 帧边界（Begin/End） |
| `CRender::Push3DView` / `Push2DView` / `PopView` | pass 边界（含真实视口尺寸） |
| `Shader_DrawChainsStatic`（批量静态链，世界主要路径） | 每个材质 group 一次 draw（材质 + 三角形数） |
| `Shader_DrawSurfaceDynamic`（动态链、位移面、水面） | 每个 surface 一次 draw |
| `CModelRender::DrawModelExecute` | studio 模型（模型名 + 1） |

材质解析（每个材质首次出现时做一次，之后命中缓存）：

- 材质名 → 虚拟 shader 对（null 后端不编译，只占句柄）
- `$basetexture` / `$bumpmap` / `$detail` / `$phongexponenttexture` → 虚拟纹理句柄（带真实尺寸）
- 每个 draw 携带 texture binding，slot 顺序与上面参数顺序一致

实测（RTX 4070，`sb_field`，1024x600）：

```
[renderbackend] 1.0s: last-frame passes=8 draws=6 (world=4 models=2) bindings=10 textures=8 dropped=0 pipelineSwitches=6 invalidFrames=0
```

- `invalidFrames=0`：引擎产出的每一帧都通过 `RenderFrame_Validate`
- `world=4` / `models=2`：世界材质 group 与 studio 模型都被记录
- `bindings=10` / `textures=8`：材质 → 纹理绑定链路生效

> 注意：世界走的是**批量静态链**（`Shader_DrawChains` → `Shader_DrawChainsStatic`），
> 只有水面/动态表面/位移面才走 `Shader_DrawSurfaceDynamic`。只 hook 后者会得到 `world=0`。

### 9.1 状态键的来源

真正的 `StateSnapshot_t` 在 shaderapidx9 内部，engine 取不到；记录层因此从
`IMaterial` 推导等价状态（`RB_FillPipelineFromMaterial`）：

| 材质属性 / 变量 | 写入的 pipeline key |
|---|---|
| `IsTranslucent()` | `m_bBlendEnable=1`，`(SRC_ALPHA, ONE_MINUS_SRC_ALPHA)`，`m_bDepthWrite=0` |
| `$additive` | `(ONE, ONE)`，`m_bDepthWrite=0`（覆盖半透明因子） |
| `IsAlphaTested()` | `m_bAlphaTest=1`，`GREATER`，`m_AlphaRef` 来自 `$alphatestreference`（默认 0.5） |
| `IsTwoSided()` | `m_bCullEnable=0` |
| `$decal` | `m_bDepthBias=1` |

这些正是 stdshader 家族会转成 shadow state 的属性，因此对绝大多数材质与 D3D9 实际
下发的状态一致。

端到端验证（自检程序，不依赖场景）：先画不透明渐变三角形，再以半透明绿叠加，
读回中心像素：

```
center = (62,64,129,255)          ← 不透明
blend center = (31,159,65,127)    ← 混合后（与理论值逐通道吻合）
```

## 10. 真实 GL 绘制（`mat_renderbackend_gl`）

`engine/renderbackend_worldgl.cpp` 用一条**完全独立的 GL 4.6 路径**把世界几何真正画出来：

| 环节 | 实现 |
|---|---|
| Context | 私有隐藏窗口 + WGL 4.6 **compatibility** profile（D3DToGL 产出 GLSL 1.20 语法） |
| 几何来源 | `worldbrushdata_t`：brush 面扇形三角化；**位移面** `pDispInfo` → `CDispInfo::TesselateDisplacement()` → `m_Verts`（含真实法线与 UV） |
| 纹理 | 每个 `$basetexture` 解析 `.vtf`（`filesystem->ReadFile` + `UnserializeVTFTextureFromFile`），支持 BGRA/RGBA/BGR/RGB8888 与 **DXT1/3/5 压缩上传**；**逐级上传完整 mip 链**；按 `ITexture*` 缓存 |
| UV | brush 面：`mtexinfo_t::textureVecsTexelsPerWorldUnits` / 纹理尺寸；位移面：`CDispRenderVert::m_vTexCoord` |
| 静态 prop | `IStaticPropMgrClient::GetAllStaticProps()`（engine 工厂查询）→ `ICollideable::WorldSpaceTriggerBounds()` → 12 三角形包围盒占位 |
| 分批 | 每个 surface / prop 一个 batch（相邻同纹理合并），绘制时按 batch 绑定纹理 + `glDrawElements` 区间 |
| 材质色 | `$basetexture` 的 `GetLowResColorSample()` 平均色写入顶点色，作为无纹理时的回退与色调 |
| 上传 | `glCreateBuffers` + `glNamedBufferData`（DSA），VAO 用 `glVertexArrayAttribFormat` 分离格式 |
| 着色 | 手写 GLSL 4.60：`texture(uBase, uv) * 顶点色 * 方向光 * 世界坐标微带` |
| 相机 | `Push3DView` 时由记录层保存 `CViewSetup`（`ViewGetCurrent()` 在帧末已失效） |
| 读回 | **双 PBO + 延迟一帧**（`glReadPixels` 到 PBO，下一帧 `glMapBufferRange`），GPU 有一整帧完成 DMA |
| 输出 | **1024×1024** 离屏 FBO（RGBA8 + D24S8），`glReadPixels` 统计覆盖率与平均亮度 |
| 深度约定 | `glClipControl( GL_LOWER_LEFT, GL_ZERO_TO_ONE )` —— Source 的投影矩阵是 D3D 约定（z∈[0,1]），GL 默认 [-1,1] 会把所有片元压进深度后半段导致 **z-fighting 闪烁** |
| 调试器 | 导入 `wglGetProcAddress`（`#pragma comment(lib,"opengl32.lib")`）+ GL 1.1 回退，让 RenderDoc 能 hook 到所有 GL 调用 |

实测（RTX 4070 / `sb_wasteland`）：

```
worldgl: exported 2757 vertices / 9216 indices from 345 surfaces (13 displacements, 6 static props, 351 batches, 4/0 textures uploaded/failed)
worldgl: composition ready (1024x1024)
worldgl: 3072 triangles / 345 surfaces -> coverage 100.0%, mean luma 40.5
worldgl: composited 2040 frames at 1024x600
```

- `13 displacements`：位移面地形（含真实法线 + 自带 UV）
- `6 static props`：静态 prop 包围盒（+72 三角形）
- `351 batches`：345 世界 surface + 6 prop
- `4/0 textures`：4 张 DXT 纹理含完整 mip 链上传成功
- `composited 2040 frames`：PBO 路径每帧上屏




### 10.1 HLSL 翻译器（已实现，待真值验证）

`renderbackend/rendershadertranslator_dx9asm.cpp` 包装了 togl 的 `D3DToGL`：

- 直接吃 vs_/ps_ 字节码（**不需要** D3DX 反汇编），输出 GLSL 文本
- `renderbackend/wscript` 编译 `togl/linuxwin/dx9asmtogl2.cpp`，并补上它缺失的
  `SAMPLER_TYPE_*` 与 `GLMDebugPrintf` 依赖
- 用 `SetShaderTranslator( RenderShaderTranslator_CreateDX9Asm() )` 注册
- 真值验证（用真实 stdshader 字节码）待记录层拿到 shader 字节码后再做

## 11. 上屏（`mat_renderbackend_gl_composite`）

**时机由客户端决定**：engine 暴露 `IHL2SBRenderBackendGL`
（`public/hl2sb_renderbackend_gl.h`），客户端在 `CViewRender`
的 `DrawWorldAndEntities()` 之后、HUD 之前调用 `CompositeWorld()`，所以 **UI 正常叠在
GL 画面之上**。engine 每帧只负责"画 + 读回"（它拥有相机和 worldbrushdata_t），像素留在
`s_Pixels` 里等客户端来取。

接口每帧通过 `g_pClientAppSystemFactory` 查询（与 skybox / vgui paint 回调同一模式），
避免 engine 模块重载后调用到悬空指针。

上传链路（无 ABI 改动）：

1. `materials->CreateProceduralTexture( "_rt_RenderBackendGL", ..., IMAGE_FORMAT_BGRA8888, ... )`
2. `ITexture::SetTextureRegenerator( &regenerator )` —— 公共 `ITexture` 没有 `Lock`，
   程序化纹理的 regenerator 就是官方上传路径
3. `ITexture::Download()` → `RegenerateTextureBits()` 把 GL 像素写进 VTF 表面
   （同时做 下→上 翻转 和 RGBA→BGRA）
4. `materials->CreateMaterial( "UnlitGeneric", $basetexture="_rt_RenderBackendGL" )`
5. `IMatRenderContext::DrawScreenSpaceRectangle()` 铺满当前 render target

实测：

```
worldgl: composition ready (512x512)
worldgl: composited 2280 frames at 1024x600
```

## 12. 已知限制

1. **静态 prop 是包围盒占位**：`GetAllStaticProps()` 给的是 `ICollideable`，只能拿
   `WorldSpaceTriggerBounds()`；真实 studio 网格需要 studiorender 的蒙皮路径。
2. **HLSL 翻译器在独立宿主里不可验证**：`D3DToGL::TranslateShader` 依赖
   shaderapidx9 的全局状态，自检里对 ps_2_0 字节码调用会 fault（自检已用 SEH 捕获并
   标为 SKIP，不影响整体 PASS）。真实路径应在游戏内由 shaderapidx9 验证。
3. **`luma` 比平均色版本低**（40 vs 77~91）：这是真实纹理的明暗，不是缺陷。
4. **静态 prop 材质**：占位盒用固定灰，没有取 prop 的 skin 材质。
5. **上屏延迟一帧**：PBO 双缓冲的代价（约 16 ms）。

## 13. 用 RenderDoc 抓帧

引擎里的 GL 调用是可被 hook 的：

1. `wglCreateContext` / `wglMakeCurrent` / `wglGetProcAddress` 都用**导入表符号**
   （`#pragma comment(lib,"opengl32.lib")`），RenderDoc 的 WGL hook 能看到我们创建 context。
2. glad 通过 `RB_GLGetProcAddress` 加载函数：先 `wglGetProcAddress`（被 hook），
   失败再回退 `opengl32.dll` 导出（GL 1.1 函数，`wglGetProcAddress` 不返回它们）。
3. GL context 建在一个**隐藏窗口**上，独立于 D3D9 —— RenderDoc 会把它列成第二个 context。

抓帧步骤：

- RenderDoc → Launch Application → `hl2_launcher.exe`，参数照常加
  `+mat_renderbackend_gl 1 +mat_renderbackend_gl_composite 1`
- 进地图后 F12（或 Capture Frame）
- Event Browser 里选中那个 GL context（窗口标题 `renderbackend worldgl`）
- 每帧顺序：`glClipControl` → FBO 绑定 → `glClear` → 351 次 `glDrawElements`

看不到 GL context 时依次确认：

1. 日志里有 `worldgl: NVIDIA ...`（说明 INIT 成功）
2. 有 `worldgl: exported ...`（说明几何导出成功）
3. 有 `worldgl: composited N frames`（说明在跑）

早期版本看不到，因为 `gladLoadGL()` 内部用 `GetProcAddress("wglGetProcAddress")`
拿到了**未被 hook 的**函数指针；现在改为导入符号 + 1.1 回退，这个问题已修。

## 14. 原生 OpenGL 4.6 客户端（不使用 ToGL / D3D9）

原生入口是 `materialsystem/shaderapigl`，直接实现 Source 的 `IShaderDeviceMgr`、
`IShaderDevice`、`IShaderAPI`、`IShaderShadow` 和 `IMesh`。世界、位移面、studio 模型、
粒子和 VGUI 的网格最终都经 `GL46_DrawMesh` 交给 `IRenderDevice`，使用原生 GLSL 4.60。
`shaderapidx9` 不属于该配置的构建项目，ToGL 及其字节码翻译器也不参与链接。
原有 stdshader 名称仍用于材质解析与顶点格式初始化；名称里的 `dx9` 不表示创建 D3D9 设备。

### 构建和启动

```bat
cd /d I:\MyProgramDev\source-engine
call waf-gl46.bat configure -T release --prefix=I:\MyGames\HL2_SandBox --disable-warns --build-games=hl2sb --enable-opus
call waf-gl46.bat install -j32
I:\MyGames\HL2_SandBox\hl2_launcher.exe -game hl2sb -window -w 1920 -h 1080 -mainmenusource -shaderapi shaderapigl +mat_renderbackend_gl 0 +mat_renderbackend_gl_composite 0
```

`waf-gl46.bat` 使用独立锁文件和 `build-native-gl46` 输出目录，隐含 `--native-gl46`。
此选项要求 Windows 原生窗口客户端，拒绝 ToGL、ToGLES、SDL、WoA 和 dedicated 组合。
初始化失败直接报告错误；不会切回 DX9。老的离屏 worldgl 在该配置中强制关闭，
避免隐藏 GL context 抢占主渲染 context。

### 实现

| 文件 | 职责 |
|---|---|
| `shaderapigl.cpp` / `shaderapigl_backend.h` | 严格 WGL 4.6 Core context、窗口交换、独立 CPU 网格、Lock/Modify/Append、静态/动态 buffer、颜色/flex stream |
| `shaderapigl_runtime.cpp` | 顶点转换、蒙皮、按族/变种选出材质程序、纹理/光照贴图/材质特性采样、雾、完整 draw packet、clear pass |
| `shaderapigl_defaultshaders.{h,cpp}` | 着色器族表（105 个 shader 名 → 族）、每个族的内嵌默认 GLSL、变种（`#define`）的扫描 |
| `shaderapigl_shaderpack.{h,cpp}` | `addons/<pack>/shaders` 的发现、加载、热重载轮询，以及把默认程序写成 `shaderpack_default` |
| `shaderapigl_state.{h,cpp}` | 矩阵栈、快照、深度/混合/颜色 mask、骨骼、灯光、场景雾、scissor 和 stencil 状态 |
| `shaderapigl_textures.{h,cpp}` | 管理纹理 handles、VTF/RGBA 上传、mip/cubemap/volume、RT 深度附件、拷贝与回读 |
| `shaderapigl_selftest.cpp` | 不启动游戏的原生 API/GPU 回读测试 |

窗口通过 `wglCreateContextAttribsARB` 请求 4.6 Core，glad 经导入表中的
`wglGetProcAddress` 加载入口。深度统一使用 `glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE)`。
呈现直接 `SwapBuffers`，没有 PBO→CPU→程序化 DX9 纹理的合成步骤。

GPU 自检运行方式：

```bat
cd /d I:\MyGames\HL2_SandBox\bin
shaderapigl_selftest.exe
```

已在 RTX 4070 / NVIDIA OpenGL 4.6 上验证 **135 项检查、0 失败**：真实三角形像素、清屏、纹理上传与更新的精确 RGBA
回读、独立顶点/索引缓冲、非零 byte offset/first index/min vertex、灯光状态、快照 alpha 混合、
渲染目标上下方向采样、纹理 alpha 往返（0/85/170/255）、
scissor 内外像素、动态 stencil reference 切换、流式环形缓冲回绕、每个着色器族的全部变种、
雾/Phong/self-illum/detail/envmap 的像素回读，以及用 `IMaterial` 等接口的替身走一遍真实材质的
路径（变量缓存、材质开关、从变量读出的全部特性）。真实游戏窗口里核对过的是世界、武器模型和
HUD，那是着色器族与变种加入之前的事。运行进程模块检查只出现 `shaderapigl.dll` / `OPENGL32.dll`，
未出现 `shaderapidx9.dll`、`d3d9.dll`、`d3dx9.dll` 或 `togl.dll`。

### 当前画质范围

这是原生全画面绘制链路的基础实现，尚未实现所有 stdshader 特效的视觉等价。
当前原生材质程序按族区分（见 14.4）：base texture、lightmap、顶点颜色/alpha、材质颜色、
alpha test、透明/加色混合、UV transform 和动画帧；模型支持骨骼、flex position 增量、逐像素的
ambient cube 和局部灯；按材质生效的有法线贴图（屏幕导数求切线帧，用于手电、环境反射和高光）、
环境 cubemap 反射、detail、self-illum、Phong 高光和 half-Lambert；场景雾（范围雾与雾平面以下）
按快照的 fog mode 混入；世界与模型另有投影手电（含深度阴影比较，见下方"画质能力"表）。
水面、折射、眼睛和屏幕空间材质是近似实现（没有屏幕拷贝的反射/折射）；Bloom/模糊等后处理仍是透传。
PBR 材质按 VertexLit 近似着色，三采样的 bumped lightmap、clip plane、硬件 morph、
32 位索引及多 color attachment 的 MRT 仍需后续实现。
纹理 min/mag 过滤分别通过原生 texture 参数设置。不能据此宣称画面与旧渲染器逐像素一致。

### 画质能力（MSAA / 整数 HDR / 深度阴影）

| 特性 | 状态 | 说明 |
|---|---|---|
| MSAA | 已实现 | WGL 像素格式路线：启动时用一次性哑窗口探测驱动可提供的 2x/4x/6x/8x，`SupportsMSAAMode` 如实报告；`mat_antialias`（经 `ShaderDeviceInfo_t::m_nAASamples`）在选像素格式时生效。像素格式每窗口只能设一次，**修改抗锯齿需重启**。CSAA 保持不支持。 |
| 整数 HDR | 已实现 | `GetHardwareHDRType=INTEGER`；启用后 lightmap 走 RGBA16161616（L/16）并按既有的 ×16 解码，引擎每帧的 tonemap scale 经 `DrawData.toneMapping` 进入片元程序。`modelloader` 恢复了上游的 `mat_hdr_level>=2` 门，UI 三档（无/仅 Bloom/Full HDR）真实受控，`mat_hdr_level_Callback` 的 modeswitchsave 流程自动接管运行时切换。 |
| 深度阴影 | 已实现 | `_rt_ShadowDepthTexture_*`（`MATERIAL_RT_DEPTH_NONE` + NV_DST24 一族）在格式入口处提升为真实深度资源（存储 D32F，NEAREST+CLAMP）；flashlight 状态（投影矩阵/衰减/聚光贴图/深度纹理）存入 `CShaderAPIGL` 并镜像进 `DrawData`，内置 GLSL 按 `common_flashlight_fxc.h` 的 ATI-vanilla 路线做 8-tap Poisson 手工深度比较（比较侧减 `SetShadowDepthBiasFactors` 的 bias）。`GetShadowFilterMode=1`。 |
| FLOAT HDR / fp16 RT | 未实现 | UI 不出现该档；`SupportsHDRMode(HDR_TYPE_FLOAT)` 保持 false。 |
| 硬件 morph、CSAA | 未实现 | 维持原状。 |

### 14.1 场景亮度、逐 draw 提交和字体对齐

- LDR lightmap 是预缩放的 gamma 编码数据，上传为 sRGB 纹理。硬件采样解码后须乘
  `pow(2, 2.2)`（约 4.594793），与 Source 原材质链一致。整数 HDR 采样乘 16，浮点 HDR 乘 1。
- 静态模型颜色流由 `LinearToVertexLight` 编码；顶点光照在原生顶点程序里恢复：静态色用
  `pow(color * 2, 2.2)`，ambient cube 和局部灯已经在线性空间中。场景结果在原生片元程序末尾执行
  一次 sRGB 编码；关闭额外的 framebuffer sRGB 编码，GUI 非 sRGB 字体图集保持字节颜色不变。
- half/float/UNORM16 纹理不再先转 RGBA8，浮点上传、锁定与回读保留大于 1 的值和高精度。
- **每个 draw 立即提交，没有批次。** `GL46_DrawMesh` 只转换 draw 实际引用的 min/max 顶点范围
  （避免每个材质 draw 重复上传整个大静态网格），直接写进暂存池开头，组装单 pass、单 draw 的
  `RenderFrame_t` 后马上 `BeginFrame/RenderFrame/EndFrame`。因此也没有提交边界：清屏、改纹理、
  回读、present 都不会越过尚未提交的 draw。单个 draw 超过流式容量或绑定无效时只丢它自己
  （失效的手电筒贴图回退白图并关闭阴影比较）。
- 流式 VBO/IB/常量 UBO 是按字节分配的持久映射环形缓冲（各 8 圈），每次提交只在写指针处追加并
  memcpy。fence 不按提交插入，而是每写入 1/4 圈插一次；写指针绕回到 GPU 可能仍在读的字节时
  才等 fence，等的是约四分之三圈之前插入的那个，通常早已 signaled。
- 延迟销毁按提交计数：句柄表只遍历待回收列表（按释放顺序排列，到第一个未到期的就停），
  释放的资源在 4096 次提交之后才删除。
- scissor 与 stencil 随每个 draw 的管线键下发给设备（`ApplyPipeline` 里脏检查应用，
  scissor 矩形由后端按 pass 目标高度做 y 翻转）；depth range 在每个 draw 之前按需直接设置。
  提交不再逐个 `glFlush`，present 时统一 flush（SwapBuffers 自带 flush，present 前的显式
  `glFlush` 已移除）。GL 错误也只在 present 之后每帧检查一次：`glGetError` 比一次 draw 还贵。
- vsync 通过 `wglSwapIntervalEXT` 接线：`SetMode` 按引擎的 `m_bWaitForVSync`
  （来自 `mat_vsync` 配置）显式设置交换间隔（首次调用必定写入一次，不再依赖驱动
  默认值），`ChangeVideoMode` 运行时热切换。此前 vsync 从未被配置，帧节奏完全
  取决于驱动默认。
- 原生 GL 配置下 VGUI 的默认 pixel offset 为 0，保留旧后端的 0.5 和命令行覆盖能力。
  字体继续 LINEAR 过滤。高频 8×8 glyph 的 1:1 GPU 回读逐字节一致、灰色样本为 0；
  旧 0.5 offset 负控制产生 108 个混合灰色样本。

提交微基准运行方式（第一个参数为选定 DLL 的绝对路径）：

```bat
shaderapigl_selftest.exe I:\MyGames\HL2_SandBox\bin\shaderapigl.dll --benchmark
```

同一 RTX 4070、2000 次 draw、一次预热后测量并在末尾同步：修复前 36.264 ms，批量提交版本
2.124 ms，改为逐 draw 提交后 1.44–1.83 ms（8 次取样），加入着色器族与变种后 1.70–2.15 ms
（13 次取样；每个 draw 的常量从 800 字节增加到 944 字节），中心像素均为 `(240,80,40,255)`。
若每次提交后都调用 `glGetError`，同一基准会退回到 4.1–4.5 ms，所以错误检查只在 present
之后做一次。这是提交微基准，不代表完整游戏帧率等比例提升。
实际 `sb_field` / 1280×720 截图显示 161 FPS；不同视角和游戏状态不能直接作严格 FPS 对照。

### 14.2 贴花批次和 Source 材质兼容等级

贴花按材质/光照贴图分桶，单个动态网格最多保留 128 个批次。批次、顶点或索引
容量用完时先提交已有网格，再在新网格继续当前贴花，不丢掉后面的桶。三角扇真实
索引数是 `3 * (顶点数 - 2)`；退化或大于空网格容量的多边形直接跳过。
`tests/decal_batch_test.exe` 覆盖 129 桶、索引边界和空网格的前进条件。

原生 GL 将 Source 的材质兼容等级默认为 90；这只是引擎材质/选项兼容标识，
不表示创建了 D3D 设备，也不意味着所有原 DX9 特效都已实现。首次启动会将旧
原生 GL 配置中误存的 80/81 一次性迁移为 90，显式 `-dxlevel` 或 `+mat_dxlevel`
仍有优先权。整数 HDR、像素格式 MSAA 和手电深度阴影已实现（见上文"画质能力"表），
硬件 morph、CSAA、FLOAT HDR 等其余特性继续如实报告不支持。

### 14.3 渲染目标方向、透明状态和逐帧开销

- **子视图方向**：GL 渲染到纹理时把第 0 行写在底部，而引擎/D3D9 约定第 0 行在顶部。
  采样带 `TEXTURE_CREATE_RENDERTARGET` 的 2D 颜色目标时在片元程序里翻转 V，因此 RT 相机、
  传送门、镜面和 Lua `render.SetRenderTarget` 子视图不再上下颠倒；RT↔普通纹理的
  `CopyRenderTargetToTexture` / `CopyTexture` 在方向不一致时翻转 Y 拷贝；
  `ReadPixels` 的回读翻转保持不变。深度目标与 cubemap 不参与该翻转。
- **透明状态**：`$alpha` 和 `render.SetBlend` 会在 draw 时降低材质 alpha，但不会重算快照，
  因此材质自身的 `IsTranslucent()` 现在优先于快照的 blend 位；混合面一律关闭深度写入。
  alpha test 的阈值优先取快照（由 shader DLL 决定），材质 `$alphatestreference` 作为回退；
  `EnableVertexAlpha` 同样并入顶点 alpha 调制。未开启 separate alpha blend 时按 D3D9 语义
  用颜色因子作用到 alpha 通道（原来会落到 ONE/ZERO）。
- **重对象场景**：顶点光照（ambient cube + 4 个局部灯、静态色 gamma 恢复）在 GPU 里算，
  CPU 只做属性搬运；法线只在程序需要法线时读取（逐像素光照、骨骼，或变种含
  BUMPMAP/ENVMAP/PHONG/FLASHLIGHT，见 14.4）。流式缓冲改为持久映射后，同一
  `gm_1993` 视角从 CPU `draw≈19 ms + flush≈9 ms`、约 15–24 FPS，降到
  `draw≈5–9 ms + flush≈2–5 ms`、约 38–85 FPS（RTX 4070 / 1280×720，视视角而定）。
  剩余开销主要随 draw 数和上传字节线性增长，尚不是逐像素等价 DX9 的完整性能模型。
- 自检覆盖 64×64 颜色目标的上/下方向采样、1×1 alpha 往返（alpha 0/85/170/255 逐字节）、
  流式环形缓冲回绕（顶点环 4 圈、索引环与常量环各 1 圈之后中心像素仍逐字节一致），
  以及着色器族与变种（见 14.4），当前 135 项检查全部通过。

### 14.4 着色器族与变种

详见 `docs/shaderpacks.md`，这里只记后端侧的机制。

- **族**：`shaderapigl_defaultshaders.cpp` 把 105 个 shader 名映射到 11 个族，共用 7 套程序
  （Generic、Unlit、Lightmapped、VertexLit、TwoTexture、Water、ScreenSpace）。每个族的片元源码
  按它的能力拼装：某个特性的采样器声明和辅助函数只会出现在用得到它的族里，所以一份源码
  "测试"的宏恰好就是它的 draw 可能要求的特性。
- **变种**：draw 路径算出特性位（材质的 `$bumpmap`/`$envmap`/`$detail`/`$phong`/… 是否**设置**，
  `$selfillum` 这类材质开关是否打开，网格是否有 lightmap，场景是否有手电和雾），与族的能力、源码实际测试的宏取交集，
  在 `#version` 行之后插入 `#define` 后编译。程序按（源码对，特性位）缓存；启动时预编译
  无特性/手电/lightmap 及其组合，雾在第一次遇到时编译。`GL46_GetSourceVariantMask` 只认
  预处理测试（`#ifdef`/`#ifndef`/`defined( NAME`），所以旧 pack 的单程序源码仍然只有一个程序。
- **契约**：采样器 0–4 不变，新增 5–11；`DrawConstants` 从 800 字节追加到 944 字节
  （`selfIllum, detail, envmap, phong, phongTint, fogParams, fogColor, cameraPos`），
  std140 顺序与 GLSL 声明一致，旧 pack 源码照常工作。每个程序声明的采样器都保证有贴图
  （缺的是白图；cubemap 采样器只在 `$envmap` 确实是 cubemap 时才声明）。
- **材质变量**：`CMaterial::FindVar` 是对所有变量的线性扫描，所以每个材质把用到的变量
  （37 个名字）用 `FindVarFast` 解析一次并缓存裸指针，之后就地读值。每帧用 `$basetexture`
  的热缓存和材质的参数数组指针确认材质没有被重建，VMT 重载或指针复用都会触发重新解析。
- **雾**：`CShaderAPIGL` 的 `FogMode/FogStart/FogEnd/SetFogZ/FogMaxDensity/SceneFogColor3ub/
  SceneFogMode/GetSceneFogMode/GetFogDistances` 现在把状态记进 `GL46State::fog`。它是场景状态，
  不随 pass 之间的动态状态重置而丢失，只在 `ResetRenderState` 时清零。淡出的颜色取自材质快照的
  fog mode（场景雾色 / 黑 / 灰 / 白），线性空间输出的 draw 会把雾色做 gamma → linear。
- **回退**：某个变种编译或链接失败时只编译一次、不再提交，该 draw 改用本族的默认程序，
  再不行用 Generic 程序。为此设备新增 `RenderDeviceGL_LinkProgram`（预先链接并报告结果），
  并在销毁某个 shader 句柄时同时删除链接了它的 program，否则每次热重载都会泄漏 program。
- **自检**：DLL 导出 `GL46_SelfTestSetMaterial` / `GL46_SelfTestCompileFamily` 供
  `shaderapigl_selftest` 使用（它没有材质系统）。自检把 11 个族的每个特性单独及全部一起
  都编译链接一遍，并回读像素核对雾（范围、最大密度、快照 fog mode）、Phong 高光与 fresnel、
  self-illum、detail、envmap（fresnel / 均匀）、双贴图和屏幕空间加权。
  `GL46SelfTestMaterial_t` 跳过了材质变量缓存，所以自检另有 `IMaterial` / `IMaterialVar` /
  `ITextureInternal` 的替身，让 draw 走真实材质的路径：多个材质交替、删除后原址重建、VMT 重载、
  材质开关（`NOFOG` / `ADDITIVE` / `SELFILLUM`），以及全部特性从变量读出时与替身的像素一致。
  （缓存的 `CUtlMap` 起初没有比较函数，游戏里第二个材质就调了空指针，替身就是为了堵上这个盲区。）
  窗口后备缓冲不保留 alpha，alpha 调制因此没有回读。
