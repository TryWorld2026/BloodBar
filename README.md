# BloodBar · 血栏

[![CI](https://github.com/TryWorld2026/BloodBar/actions/workflows/ci.yml/badge.svg)](https://github.com/TryWorld2026/BloodBar/actions/workflows/ci.yml)
[![License: GPL-3.0](https://img.shields.io/badge/license-GPL--3.0-blue.svg)](LICENSE)
[![Language: Blood](https://img.shields.io/badge/language-Blood-8a2be2.svg)](https://github.com/anomalyco/blood)

用 [Blood](https://github.com/anomalyco/blood) 重写的 Windows 11 任务栏 / Shell 替代，中文优先。

基于 [fursonek/smooth](https://github.com/fursonek/smooth) 的产品形态与设计，按 GPL-3.0 继续开源。

## 状态

M3 栏与岛已完成：玻璃栏上显示应用图标（真实窗口列表、WinEvent 增量刷新、点击激活/最小化、拖拽排序、前台运行指示、悬停放大与点击回弹）、时钟与中文日期，支持居中/靠左、顶部/底部跟随、自动隐藏（2px 边缘热区、离开收起、全屏不露）与 `config.conf` 配置。多显示器逐屏场景已实现，本机单屏未实机验证。窗口预览与多屏拖拽搬窗从 M4 起。

| 命令 | 说明 |
| --- | --- |
| `bloodbar.exe` | 接管任务栏并显示玻璃栏（隐藏 Shell_TrayWnd，启动守护进程） |
| `bloodbar.exe --no-anim` | 同上，关闭显像动画 |
| `bloodbar.exe --try` | 演练模式：初始化并记录日志，不触碰任务栏 |
| `bloodbar.exe --stop` | 请求运行中的实例退出并恢复任务栏 |
| `bloodbar.exe --restore` | 恢复被隐藏的任务栏（清理残留状态） |
| `bloodbar.exe --strip` | 打印当前血栏条带矩形 |
| `bloodbar.exe --probe` | 输出诊断信息（任务栏可见性、状态文件、条带、工作区、场景窗口） |
| `bloodbar.exe --render bar out.png [--layers all\|rim\|...]` | 离屏渲染玻璃栏 PNG，可单独导出图层（shadow/backdrop/tint/rim/text） |
| `bloodbar.exe --version` | 输出版本 |

安全行为：

- 接管前把原始任务栏状态写入 `%LOCALAPPDATA%\BloodBar\taskbar.txt`（可用 `BLOODBAR_HOME` 覆盖目录）。
- 守护进程脱离进程树等待主进程，主进程正常或异常退出后恢复任务栏；守护进程也被杀时任务栏保持隐藏，`--restore` 可恢复。
- 工作区由隐藏任务栏自带的 AppBar 预留保留（自带 AppBar 在同一边缘会被系统钳制为零高），条带矩形取自原任务栏停靠带。
- M1 只识别顶部/底部水平停靠的任务栏；侧边停靠留待后续里程碑。
- 配置保存在 `%LOCALAPPDATA%\BloodBar\config.conf`（`align=center|start`、`position=follow|top|bottom`、`auto_hide=true|false`、`all_monitors=true|false`、`lang=zh-CN|en`）。

## 路线

完整重写计划（基线 Smooth v0.4.1，M1–M9 与验收）见 [docs/PLAN.md](docs/PLAN.md)。

- **M0 骨架**：Blood 工作区、应用入口、许可证。
- **M1 任务栏接管（已完成）**：隐藏 / 恢复任务栏 + 守护进程；`--try` / `--restore` / `--stop` / `--strip` / `--probe`。
- **M2 合成与玻璃层（已完成，主显示器）**：DirectComposition + Direct2D 点击穿透窗口；玻璃岛；`--render`。多屏随 M3。
- **M3 栏与岛（已完成）**：应用列表与交互、时钟/日期、自动隐藏与边缘热区、配置；多屏逐屏逻辑已实现（单屏机未实测）。
- **M4–M8 功能对等**：窗口预览与拖拽、pill / 主面板 / 剪贴板 / 截图、键盘与搜索、快捷设置与托盘、小组件与数据源。
- **M9 分发**：设置、安装、更新、CI、中文文档与发布。

## 架构

- `app/` — Blood 可执行入口；`app/native/` — Win32 / COM 的 C 层，供 Blood FFI 调用（Blood 要求 `c_sources` 位于包目录内）。
- `pkg/core/` — 纯逻辑（Blood）。
- `pkg/shell/` — 视图模型、命中与输入状态机（Blood）。
- `tools/` — 端到端脚本（`e2e-restore.ps1` 覆盖恢复安全矩阵、离屏渲染与自动隐藏启动状态，42 项）。

## 构建

需要 Blood 0.0.23+（本机在 `D:\Blood\bin`）与 Clang 16+。

```sh
blood check
blood test
blood lint
blood build bloodbar.main -o bloodbar.exe
powershell -ExecutionPolicy Bypass -File tools/e2e-restore.ps1
```

`tools/e2e-restore.ps1` 会真实隐藏本机任务栏，只在桌面会话中运行（CI 只做 `--try` / `--probe` 冒烟）。

## 参与

- 计划与验收：[docs/PLAN.md](docs/PLAN.md)
- 贡献指南：[CONTRIBUTING.md](CONTRIBUTING.md)
- 行为准则：[CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md)
- 安全报告：[SECURITY.md](SECURITY.md)
- 更新日志：[CHANGELOG.md](CHANGELOG.md)

## 许可证

GPL-3.0。见 [LICENSE](LICENSE)。界面文案与架构参考 Smooth（GPL-3.0，作者 fursonek）。
