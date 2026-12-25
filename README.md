# BloodBar · 血栏

[![CI](https://github.com/TryWorld2026/BloodBar/actions/workflows/ci.yml/badge.svg)](https://github.com/TryWorld2026/BloodBar/actions/workflows/ci.yml)
[![License: GPL-3.0](https://img.shields.io/badge/license-GPL--3.0-blue.svg)](LICENSE)
[![Language: Blood](https://img.shields.io/badge/language-Blood-8a2be2.svg)](https://github.com/anomalyco/blood)

用 [Blood](https://github.com/anomalyco/blood) 重写的 Windows 11 任务栏 / Shell 替代，中文优先。

基于 [fursonek/smooth](https://github.com/fursonek/smooth) 的产品形态与设计，按 GPL-3.0 继续开源。

## 状态

早期骨架（M0）。还没有可用功能。

## 路线

完整重写计划（基线 Smooth v0.4.1，M1–M9 与验收）见 [docs/PLAN.md](docs/PLAN.md)。

- **M0 骨架**：Blood 工作区、应用入口、许可证。
- **M1 任务栏接管**：隐藏 / 恢复任务栏 + 守护进程；`--try` / `--restore`。
- **M2 合成与玻璃层**：DirectComposition + Direct2D 点击穿透窗口，每屏一对窗口；玻璃岛；`--render`。
- **M3–M8 功能对等**：栏与岛、窗口预览与拖拽、pill / 主面板 / 剪贴板 / 截图、键盘与搜索、快捷设置与托盘、小组件与数据源。
- **M9 分发**：设置、安装、更新、CI、中文文档与发布。

## 架构

- `app/` — Blood 可执行入口。
- `pkg/core/` — 纯逻辑（Blood）。
- `pkg/shell/` — 视图模型与状态（Blood）。
- `native/` — Win32 / COM 的 C 层，供 Blood FFI 调用。

## 构建

需要 Blood 0.0.23+（本机在 `D:\Blood\bin`）与 Clang 16+。

```sh
blood check
blood test
blood build main -o bloodbar.exe
```

## 参与

- 计划与验收：[docs/PLAN.md](docs/PLAN.md)
- 贡献指南：[CONTRIBUTING.md](CONTRIBUTING.md)
- 行为准则：[CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md)
- 安全报告：[SECURITY.md](SECURITY.md)
- 更新日志：[CHANGELOG.md](CHANGELOG.md)

## 许可证

GPL-3.0。见 [LICENSE](LICENSE)。界面文案与架构参考 Smooth（GPL-3.0，作者 fursonek）。
