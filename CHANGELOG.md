# 更新日志

格式参考 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)，版本遵循 [Semantic Versioning](https://semver.org/lang/zh-CN/)。

## [Unreleased]

### Added

- M0：Blood 工作区骨架、`app` 入口、`--version` 输出、GPL-3.0 许可证、重写计划 `docs/PLAN.md`。
- M1：任务栏接管安全闭环——隐藏/恢复 `Shell_TrayWnd`、脱离进程树的 `--guard` 守护、`taskbar.txt` 残留恢复、`--try` / `--stop` / `--restore` / `--strip` / `--probe`、条带共享内存、顶部/底部停靠识别。
- M2：DirectComposition + Direct2D 玻璃栏（壁纸模糊底、阴影、渐变描边、DirectWrite 文案、弹簧显像）、点击穿透窗口对、device lost 重建、`--no-anim`、`--render bar out.png [--layers ...]` 离屏渲染与分层导出。
- M3：栏与岛——`core`（配置 `config.conf`、中英 i18n、日期、布局、持久化）与 `shell`（命中、输入状态机、悬停/按压/拖拽/回弹）；native 应用列表（EnumWindows + WinEvent 增量刷新、图标直读与缓存、点击激活/最小化、按稳定窗口 id 排序拖拽）；时钟与中文日期分钟滴答；多屏逐屏场景、顶部/底部/居中/靠左、自动隐藏（边缘热区、离开收起、全屏不露）；`--render` 时钟岛。
- `tools/e2e-restore.ps1` 恢复安全矩阵、渲染/场景与自动隐藏断言（42 项）。

### Changed

- 构建入口改为 `blood build bloodbar.main -o bloodbar.exe`；C 层迁入 `app/native/` 以满足 Blood `c_sources` 的包内约束。

### Fixed

- 配置读取：修正 `Fs.exists(p) ?? false == false` 的运算符优先级导致 `config.conf` 永远回退默认值的问题（先绑定再比较）。
- 栏应用排序：顺序改为按稳定窗口 id 同步，激活/拖动后窗口枚举顺序变化不再把拖好的顺序打回去。
