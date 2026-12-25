# BloodBar 重写计划

基线：**Smooth v0.4.1**（`fursonek/smooth`，tag `v0.4.1`，commit `be7aef921b107c618b62210fbd76c1c06670ed2e`）。
许可：GPL-3.0（沿用）。所有从 Smooth 移植的行为与文案保留来源说明。

## 1. 完成标准

以 Smooth v0.4.1 的对外行为为准，逐项对等，外加三条不变式：

1. **任务栏必恢复**：任何退出路径（正常、强杀、崩溃、Explorer 重启、断电重启）后任务栏都能回来。
2. **空闲不干活**：无事时阻塞在消息循环；动画交给合成器，不在 Blood 层逐帧轮询。
3. **中文优先**：默认 `zh-CN`，保留 `en`。波兰语不再提供（刻意差异）。

刻意差异（不影响对等）：

- 数据目录 `%LOCALAPPDATA%\BloodBar`，环境变量 `BLOODBAR_HOME` / `BLOODBAR_SCREEN` / `BLOODBAR_TEST`，CLI 由 `Smooth` 前缀改 `BloodBar` / `bloodbar.exe`。
- 不兼容旧 Smooth 的 `config.toml` 字段名；提供一次性导入（可选，放 M9）。
- 不做 macOS / Linux。

## 2. 架构与分工

```
BloodBar/
  workspace.blood
  app/                 Blood 入口：CLI、装配、单实例、消息循环接线
  pkg/core/            Blood，纯逻辑（无 Windows）：config、i18n、date、layout、search、calc、
                       quickadd、ics、feeds、stash、tasks、toast、usage、agents 规则、release、removal
  pkg/shell/           Blood，纯逻辑：state、topic、视图模型、hit test、动画目标、acts、overlay 决定、
                       pick/search 管线
  app/native/          Blood 要求 c_sources 位于包目录内，C 层放在入口包下
    include/bloodbar_native.h   C ABI 单一头文件（bb_* 前缀，不透明句柄，UTF-16）
    src/                Win32/COM：taskbar、guard、tray、keys、clipboard、audio、media、net、power、
                        privacy、stats、apps、files、image、notify、wallpaper、wins、sqlite 只读；
                        DirectComposition + Direct2D(WARP) + DirectWrite + DWM：窗口对、玻璃、
                        property set 动画、实时缩略图
  resources/            清单、图标、字体
  tools/                构建、安装、e2e 脚本
  docs/                 DESIGN / PLAN
  tests/               Blood 测试与渲染图/安全恢复矩阵
```

边界规则：

- **Blood 决定一切**：状态、布局、命中、文案、何时重绘、动画终点。C 层只执行，不持有业务状态。
- **C 层是唯一碰 Win32/WinRT/COM 的地方**。Blood 只看到 `extern service native`。
- 动画：Blood 计算目标值与 spring 参数 → 调 `bb_*_animate(...)` → 合成器跑表达式；打断时由 Blood 读回当前值和速度（单一数据源，避免漂移）。
- 视图：Blood 视图函数产出 **绘制列表**（矩形、文本 run、图标、路径、玻璃岛 5 参数、缩略图句柄）；C 层 `bb_paint_*` 把列表落到 composition visual / D2D surface。绘制列表可在 `blood test` 里断言，`--render` 出 PNG。
- 线程：消息只在主线程；慢活（搜索全盘、媒体、统计、sqlite 等待）走线程，完成后 post 消息回主线程，由主线程写事件。

## 3. 里程碑

每个里程碑都交付可运行 exe + 验收记录；验收不通过不进入下一项。

### M1 任务栏接管安全闭环（已完成 2026-12-25）

- Blood：`app` CLI（`--version`、`--help`、`--restore`、`--try`、`--stop`、`--strip`、`--probe`；`--guard` 内部入口）、`pkg/core` 参数解析与测试。
- C：`taskbar`（`taskbar.txt`、隐藏/恢复 Shell_TrayWnd、TaskbarCreated 重隐藏、条带共享内存）、`guard`（同 exe `--guard --wait-pid` 脱离进程树、等主进程退出后恢复）、崩溃/日志 `crash.txt`。
- 实现记录：工作区保留沿用隐藏任务栏自身的 AppBar 预留；自行注册 AppBar 会被系统钳制为零高（`ABM_SETPOS` 返回 `0,48,2560,48`），因此不重复注册，条带矩形取原任务栏停靠带并支持顶部/底部水平停靠。
- 验收：`tools/e2e-restore.ps1` 29 项全绿（正常退出、强杀主进程、杀进程树、杀守护后 `--restore`、运行中 `--restore`、`--try` 不触碰）；真机验证工作区在被接管期间保持不变（`0,48,2560,1600`）。杀 Explorer 再拉起、删 `taskbar.txt` 的自动化用例与 M2 窗口一起补。
- 后续补齐：自动隐藏、侧边停靠、多显示器条带。

### M2 合成与玻璃渲染层（主线完成 2026-12-25）

- C++ 路线定型：COM 重助手用 C++17（`app/native/src/compose.cpp`，`Cm<T>` 智能指针、`#include <initguid.h>` 须在 D2D 头前），其余平台层保持 C；`package.blood` 链接 D3D11/D2D1/DComp/DWrite/WIC/DWM/OLE 库。
- 已实现：showing + input 一对窗口（showing 为 `WS_EX_TRANSPARENT|NOACTIVATE|TOOLWINDOW|NOREDIRECTIONBITMAP|TOPMOST`，input 为不可见 layered + 区域裁剪）；DirectComposition swap chain + D2D 渲染目标 + DirectWrite；device lost 自动重建（`scene_rebuild`）；玻璃模型 `pkg/core/glass.blood`（backdrop live/wallpaper/solid、blur、tint、rim、shadow、radius、inset）；`--render bar out.png [--layers ...]` 离屏合成（壁纸模糊底带 `TranscodedWallpaper` 回退与 PBGRA 转换，输出 5 层可单独导出）；无动画模式 `--no-anim`（spring 直接给 1）。
- Blood：`pkg/shell/anim.blood` 弹簧显像（k=180 c=26 dt=16ms，由 Blood 帧驱动并通过 `IDCompositionEffectGroup::SetOpacity` 交给合成器提交）；`app/main.blood` 场景接线。
- 验收：真机显示玻璃栏（`scene acrylic=1`、`scene started 2560x48 at 0,0`）；点击穿透窗口属性与隐藏任务栏下 probe `bar_visible=1` 通过；`--render bar` 两次 md5 一致（含壁纸，`b9d34110…`），`--layers rim` 只出 1 层；`tools/e2e-restore.ps1` 36 项全绿（新增渲染与场景断言）。
- 留待后续：多显示器逐屏窗口（随 M3 多屏一起做）、DComp 表达式动画（当前由 Blood 60fps 驱动，行为等价，后续可替换）、DWM 缩略图（M4）、`CreateBitmapFromDxgiSurface` 离屏路径因 D2D target 不回读改用 D3D staging 读回（已在 render 路径解决）。

### M3 栏与岛（主线完成 2026-12-25）

- Blood：`core`（config、i18n zh-CN/en、date、layout、store）、`shell`（state、topic、视图模型、hit test、输入状态机）、bar 岛（应用、日期与时钟）、图标直读文件、拖拽排序、悬停放大点击回弹、运行指示、多显示器/顶部底部/居中、自动隐藏与边缘热区（2px 探测、30ms 弹出、80 units 离开、全屏不露）。
- 验收：`blood test` 覆盖 core/shell；`--try` 真机中文栏；拖拽/点击/热区/多屏对照 Smooth 通过。
- 完成情况：`blood test` 38 项通过（core/shell）；真机验证应用列表增减、点击激活、拖拽排序跨激活保持、时长/日期滴答、自动隐藏显示/收起；`tools/e2e-restore.ps1` 42 项通过（含 M3 场景启动与自动隐藏启动隐藏断言）。本机单显示器，多屏逐屏相关路径仅逻辑实现、未实机验证。`config.conf` 读取曾因 `??` 与 `==` 优先级恒回退默认值，已修复并真机验证 auto_hide 生效。

### M4 窗口预览与拖拽搬窗

- 运行窗口实时预览（DWM）、注意状态变琥珀、拖拽预览卡片跨屏移动真实窗口（最大化先还原，posted 消息落位）。
- 验收：预览随窗口内容刷新；拖拽到另一屏窗口跟随；全屏应用下无热区。

### M5 pill、主面板、暂存、剪贴板、截图

- pill：媒体与波形、计时器、下一事件、通知、音量、麦克风/摄像头占用、登录码。
- home panel：播放器/进度、计时器与专注、stash（60 图 / 150 其他，拖入拖出）、待办、通知、日历（"明天下午 3 点看牙医"）。
- Win+V 剪贴板历史（文本/链接/颜色/文件/图片、搜索、方向键、Enter 粘贴回原处、固定）；截图飞入 pill + 细看 + 涂鸦 + 历史；拖拽 take 线程；画板。
- 验收：逐条对照 Smooth README；粘贴回原应用；截图入历史。

### M6 键盘、Alt+Tab、Start/搜索

- 低级键盘钩子独立线程状态机、Win 键 Start、启动程序后焦点交还（`expect`）、Alt+Tab 切换器（实时预览、输入过滤、数字键跳转、Delete 关闭、不进系统 Alt+Tab）、IME、UIA 名称。
- Start/搜索：应用、Steam 游戏、设置、文件、算式、定时器、yt lo-fi、`gh rust`、网页搜索；右键 pin/管理员运行/文件位置/卸载；Quick add 与 ICS/feed 解析。
- 验收：键盘交还与 Ctrl+C 正常；切换器可用；搜索源与 Smooth 一致。

### M7 快捷设置、托盘、系统集成

- 托盘图标代理（`Shell_TrayWnd` 同名窗口在前，解析请求并原样转发）；快捷设置：Wi-Fi、蓝牙、音量输出、每应用音量、亮度（含外接）、电源模式、夜间模式、取色器、通知区图标；壁纸主题、深浅色。
- 验收：托盘图标不丢且响应点击；各开关生效；`--strip` 条带矩形正确。

### M8 小组件与数据源

- 天气、CPU/内存/磁盘/网络、AI 额度（T3 Code / Claude Code / Codex / 自定义文件或地址；一个账户多源合并；过期规则）、Agents（T3 `statev2.sqlite` 只读单查询 + WAL 变化才查 + 通知 + 点击开线程）、GitHub 活动、屏幕使用时间、通知历史（`wpndatabase.db` 只读）、卸载映射。
- 验收：数据源全部只读；额度/过期规则对照 Smooth；通知图标正确；卸载映射不误删。

### M9 设置、安装、更新、发布

- 设置界面（每项可交还 Windows）、欢迎页、`--install`、`--handover` 更新握手（下载 `bloodbar.new.exe` + SHA-256 + 版本验证 + 20s 确认 + 回滚）、`--render` 全视图回归、安全恢复 e2e 矩阵、CI（GitHub Actions Windows，锁定 Blood `0.0.23`）、中文 README/截图/发布 v0.1.0。
- 验收：安装/更新/回滚演练；e2e 矩阵全绿；`--render` 视图全部可出图；发布页可用。

## 4. 测试与验收

- **Blood 单测**：`pkg/core`、`pkg/shell` 每个 `blood test` 通过；覆盖配置、日期、i18n、布局、搜索、stash、额度规则、hit test、显示/隐藏决策。
- **渲染回归**：`--render` 输出 `bar / home / menu / quick / settings / start / switcher / update / welcome / widgets` 与 `layers`，人工对照 + 归档。
- **安全恢复矩阵**（`tools/e2e-restore.ps1`）：正常退出、Task Manager 结束、强杀进程树、守护被杀后 `--restore`、运行中 `--restore`、`--try` 不触碰；断言任务栏可见、状态文件清理、无残留守护进程。重启 Explorer、残留 `taskbar.txt` 后 `--restore`、断电残留待 M2 补。
- **原生探针**：`--probe` 输出显示器、DComp/D2D、DWM、音频、网络、托盘能力，便于排查。
- **手工对照表**：每个里程碑按 Smooth README 功能逐项打勾，记录差异。

## 5. 上游映射

| Smooth（Rust） | BloodBar |
| --- | --- |
| `crates/motion`、`shapes` | `pkg/core`（springs、颜色、几何）或复用 Blood `motion` 包（先评估） |
| `crates/core` | `pkg/core`（纯 Blood） |
| `crates/shell`（views/state/input/uia/overlay…） | `pkg/shell`（视图模型 + 绘制列表）+ `app` 装配 |
| `crates/compose` | `app/native/src`（compose）+ `pkg/shell` 绘制列表 |
| `crates/platform` | `app/native/src`（platform）+ `pkg/core` 数据解析 |
| `crates/shell/guard.rs`、`taskbar.rs` | `app/native/src/guard.c`、`app/native/src/taskbar.c` |

## 6. 风险与对策

- **Blood 0.0.23 pre-alpha**：在 `workspace.blood` / CI 锁版本；升级单独做一次并跑全量测试；编译器问题可绕 C 层或改开源编译器。
- **C/C++ 混合编译**：先验证 `c_sources` 对 `.cpp` 的支持；不支持则纯 C COM vtable 或预编译 obj。
- **COM 引用计数与 ABI**：C 层只用 `bb_*` 不透明句柄；每条错误路径释放；`--probe` + 真机反复开关验证。
- **任务栏锁死风险**：M1 先做安全闭环并覆盖 e2e 矩阵，任何功能开发只在恢复机制通过之后。
- **DirectComposition 玻璃/缩略图在 WARP 下性能**：单岛起测，记录 CPU/GPU；缩略图按需创建，窗口离开即销毁。
- **上游节奏快（一天一版本）**：基线固定 v0.4.1；之后按需挑功能，不追每日提交。
