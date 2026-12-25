# BloodBar · 血栏

用 [Blood](https://github.com/anomalyco/blood) 重写的 Windows 11 任务栏 / Shell 替代，中文优先。

基于 [fursonek/smooth](https://github.com/fursonek/smooth) 的产品形态与设计，按 GPL-3.0 继续开源。

## 状态

早期骨架（M0）。还没有可用功能。

## 路线

- **M0 骨架**：Blood 工作区、应用入口、许可证。
- **M1 任务栏接管**：C 层隐藏 / 恢复任务栏 + 守护进程；`--try` 模式安全试跑。
- **M2 玻璃栏**：DirectComposition + Direct2D 的点击穿透窗口，每屏一对窗口；一个玻璃岛。
- **M3 交互与视图**：Blood 写视图 / 状态 / 命中测试；中文字符串。
- **M4 功能移植**：Start / 搜索、Alt+Tab、剪贴板与截图、快捷设置、通知区图标、小组件。
- **M5 分发**：安装器、中文文档、发布。

## 架构

- `app/` — Blood 可执行入口。
- 后续：`pkg/core`（纯逻辑，Blood）、`pkg/shell`（视图与状态，Blood）、`native/`（Win32 / COM 的 C 层，供 Blood FFI 调用）。

## 构建

需要 Blood 0.0.23+（本机在 `D:\Blood\bin`）与 Clang 16+。

```sh
blood check
blood test
blood build main -o bloodbar.exe
```

## 许可证

GPL-3.0。见 [LICENSE](LICENSE)。界面文案与架构参考 Smooth（GPL-3.0，作者 fursonek）。
