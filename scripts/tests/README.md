# Player 绑定测试

将 `opgm_player_bindings_test.lua` 放到游戏的 `garrysmod/lua/` 下。进一张临时测试地图，出生后站在平地上，装备一件武器，准星避开近处物体。推荐单人场景，服务端探针会在只找到一名真人玩家时运行行为测试。

    lua_openscript opgm_player_bindings_test.lua
    lua_openscript_cl opgm_player_bindings_test.lua

第一条执行服务端测试，第二条执行客户端测试。查看控制台里两份 `[OPGM Player/...]` 的 `RESULT`，以及各项的 `PASS`、`FAIL` 或 `SKIP`。脚本检查 Lua 环境里的方法注册、返回值和参数边界，并在测试临时状态后恢复原值。日志仅包含断言结果。

默认启动分支为 `dev`。分别用默认启动参数和 `-branch public` 启动游戏，重跑服务端测试。前者应出现 `PASS RunConsoleCommand registered`，后者应出现 `PASS RunConsoleCommand excluded`。客户端两种分支都应显示 `excluded`。

部分方法需要额外的游戏场景。测试脚本只检查这些方法的注册，以下行为可在临时地图中单独验证。

| 方法 | 手动验证 |
| --- | --- |
| `Ban`、`Kick` | 用专用测试服和可断开的测试账号确认行为。在单人模式验证本地主机保护。 |
| `RunConsoleCommand` | 自动测试检查注册是否与分支和 Lua 环境一致。使用 `dev` 启动，在测试客户端通过插件注册一个只打印收到的参数、且显式带有 `FCVAR_SERVER_CAN_EXECUTE` 的命令。分别传入普通参数和带空格的单个参数，确认只有指定客户端收到调用。客户端只接受符合过滤规则且带有该标志的已注册目标，控制台别名和封锁名单上的命令都应被拒绝。 |
| `StartSprinting`、`StopSprinting` | 在实际移动且有冲刺条件时，比较预测帧与服务端的状态，留意输入可在后续帧覆盖脚本调用。 |
| `DetonateTripmines` | 放置测试玩家拥有的绊雷，调用后观察是否只引爆对应玩家的绊雷。 |
| `DropNamedWeapon`、`PickupWeapon`、`SetActiveWeapon` | 用临时武器验证丢弃、拾取、重复拾取、仅取弹药及当前武器变化。自动测试还检查未知武器类及已持有武器的安全返回。 |
| `GetPreferredCarryAngles` | 对可拾取道具返回自定义角度，比较查询值与实际拾取角度。 |
| `Say`、`Lock`、`UnLock`、`SetActivity`、`StopZooming` | 分别查看聊天广播、移动与视角、动画和退出缩放。测试锁定后调用 `UnLock`。 |
| `AllowImmediateDecalPainting`、`SprayDecal` | 用已加载的喷漆素材，在临时地图的实体或墙面验证实际喷涂和冷却。 |
| `TraceHullAttack` | 默认只测无目标分支。实际命中和伤害在专用测试 NPC 上验证。 |
| `IsWorldClicking`、`DisableWorldClicking` | 打开启用了 `Panel:SetWorldClicker(true)` 的面板，保持视角不动并让光标对准不同道具。让服务器在输入处理时读取玩家的 `IsWorldClicking()`、`GetAimVector()`、`GetEyeTrace().Entity`，确认瞄准方向和命中随光标变化。禁用 world clicking 后重复操作，确认状态为假、瞄准回到视角。 |
| `SetFlashlightColor` | 自动测试会检查 RGBA 读回和白色重置。实际光照可对墙打开手电筒并设置颜色，观察照明变化。 |

# Entity 绑定测试

把 `opgm_entity_bindings_test.lua` 放在游戏的 `garrysmod/lua/` 目录，进测试地图后执行：

```text
lua_openscript opgm_entity_bindings_test.lua
lua_openscript_cl opgm_entity_bindings_test.lua
```

控制台会按 Lua 环境输出 `[OPGM Entity/...]` 结果。脚本使用临时不可见道具执行安全检查，并在结束时移除它。真实行为可在单独的测试地图验证：

- 使用有碰撞模型的临时道具验证静态或凸体物理。给已有效的道具传错误的凸体数据，确认旧物理物件仍有效。
- 在实体滞后补偿测试中使用专用双客户端服，让第二个客户端观察一个移动道具。只在受控代码内开启和关闭玩家滞后补偿，对比道具查询位置是否先回溯再恢复。单人模式仅适合检查注册状态。
- 在空旷区域，用临时布娃娃设置一个 Lua builder，在回调中略微调整一个有效物理骨骼的世界角度并提交 `RagdollUpdatePhysics`。随后将 builder 清空，确认骨骼恢复物理驱动。该测试不要求 Kinect。
