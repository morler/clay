---
id: 166
title: 收紧 GitHub Actions 发布权限并固定依赖
status: closed
priority: high
labels:
    - type:task
    - security
    - area:ci
relations:
    blocks:
        - 167
    related-to:
        - 9
created: "2026-12-18"
updated: "2026-12-19"
closed: "2026-12-19"
---

## 背景

全量评审基线 42a878d。离线 zizmor 报告 release 工作流顶层 contents: write、9 处未固定的 Action 引用、5 处 checkout 凭据持久化。这些是配置问题，不是凭据已泄露的证据。实际发布命令在 release job 内。

## 范围与方案

- .github/workflows/release.yml:8、:63：构建 job 使用只读权限；仅 release job 声明 contents: write。
- .github/workflows/ci.yml、.github/workflows/release.yml：固定所有外部 Action 到经核对的完整提交 SHA，注明对应上游版本；checkout 无需把令牌写入 Git 配置的地方设 persist-credentials: false。保留发布步骤显式使用的 GH_TOKEN 和原有触发条件。

## 验收

- [x] 权限按 job 检查：Linux/Windows 构建只读，只有 release job 能创建 release。
- [x] 9 个引用均固定为完整 SHA；5 个 checkout 均无须持久化凭据，或对必要例外记录理由。
- [x] actionlint 通过，zizmor --offline 不再报告上述三类问题或仅剩有证据的例外。核对产物路径和发布命令，验收不实际打 tag 或发布。

## 验证记录（2026-12-19）

- 使用上游仓库的 `git ls-remote` 核对移动大版本标签与对应具体版本的提交一致。
- `actionlint`、`zizmor --offline .github/workflows`、`git diff --check` 均通过；严格扫描和基线对照确认权限过宽、依赖未固定、凭据持久化三类告警全部消失，其余告警未增加。
- 独立只读评审无阻断项。未实际运行 GitHub Actions、打标签或发布。
