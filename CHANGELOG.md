# 更新日志

格式参考 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)，版本遵循 [Semantic Versioning](https://semver.org/lang/zh-CN/)。

## [Unreleased]

### Added

- M0：Blood 工作区骨架、`app` 入口、`--version` 输出、GPL-3.0 许可证、重写计划 `docs/PLAN.md`。
- M1：任务栏接管安全闭环——隐藏/恢复 `Shell_TrayWnd`、脱离进程树的 `--guard` 守护、`taskbar.txt` 残留恢复、`--try` / `--stop` / `--restore` / `--strip` / `--probe`、条带共享内存、顶部/底部停靠识别。
- M2：DirectComposition + Direct2D 玻璃栏（壁纸模糊底、阴影、渐变描边、DirectWrite 文案、弹簧显像）、点击穿透窗口对、device lost 重建、`--no-anim`、`--render bar out.png [--layers ...]` 离屏渲染与分层导出。
- `tools/e2e-restore.ps1` 恢复安全矩阵与渲染/场景断言（36 项）。

### Changed

- 构建入口改为 `blood build bloodbar.main -o bloodbar.exe`；C 层迁入 `app/native/` 以满足 Blood `c_sources` 的包内约束。
