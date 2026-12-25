# 贡献指南

BloodBar 的目标是：用 Blood 重写一个功能对等的 Windows 11 中文任务栏 / Shell 替代。计划与验收标准见 [docs/PLAN.md](docs/PLAN.md)。

## 开发环境

- Windows 11 x64
- [Blood](https://github.com/anomalyco/blood) **0.0.23**（版本锁定，升级另开 PR 并跑全量测试）
- Clang 16+（llvm-mingw 或 MSVC Build Tools + Windows SDK）

```powershell
blood check
blood test
blood build main -o bloodbar.exe
```

## 代码边界

- `pkg/core`、`pkg/shell`、`app`：Blood。纯逻辑，不直接碰 Win32。能脱离 Windows 决定的事都放这里，并有测试。
- `native/`：C/C++。唯一允许调用 Win32 / COM / DirectComposition 的地方。对外只暴露 `native/include/bloodbar_native.h` 里的 `bb_*` C ABI。
- 新增跨层调用先改头文件与 Blood 侧声明，再写实现。
- 不向其他进程注入、挂钩，不改系统文件。

### Blood 0.0.23 注意点

- `let mut` 已移除，只用 `let`。
- 编译本工作区入口必须在根目录执行 `blood build main -o bloodbar.exe`。
- 锁版本：不要随意升级 `BLOOD_VERSION`，见 `.github/workflows/ci.yml`。

## 提交规范

Conventional Commits：

```
feat(shell): add bar island drag reorder
fix(platform): restore taskbar when explorer restarts
docs: update M3 acceptance notes
```

## 安全底线

任何触碰任务栏的功能必须满足：

1. 先写 `taskbar.txt`，再改动任务栏。
2. 退出 / 崩溃 / Explorer 重启后都能恢复；`bloodbar.exe --restore` 可手动恢复。
3. PR 里说明验证过的恢复场景（正常退出、强杀主进程、杀进程树、重启 Explorer）。

## 许可证

贡献即同意以 GPL-3.0 发布（见 [LICENSE](LICENSE)）。从 Smooth 或其他项目移植代码/文案时保留来源注释与许可证信息。

## 行为准则

参与项目即同意遵守 [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md)。
