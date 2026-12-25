# 安全策略

## 报告漏洞

不要在公开 issue 中披露安全漏洞。请通过 GitHub 私密漏洞报告提交：

https://github.com/TryWorld2026/BloodBar/security/advisories/new

请尽量包含：复现步骤、影响范围、版本（`bloodbar.exe --version`）、Windows 版本，以及必要的日志或截图。

## 范围

BloodBar 是一个替换 Windows 任务栏的 Shell 替代，安全底线：

- 不向其他进程注入代码或安装进程内钩子，不修改系统文件。
- 任何退出路径都必须恢复原任务栏（`--restore` 为手动兜底）。
- 对数据源（T3 Code、Codex、Claude Code、`wpndatabase.db`、通知数据库等）只读。
- 自动更新只接受官方 GitHub Release、校验 SHA-256 与版本，失败回滚。

## 支持版本

仅最新发布版本接受安全修复。
