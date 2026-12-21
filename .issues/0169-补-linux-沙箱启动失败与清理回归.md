---
id: 169
title: 补 Linux 沙箱启动失败与清理回归
status: closed
priority: high
labels:
    - type:task
    - area:test
    - area:sandbox
relations:
    related-to:
        - 15
        - 29
created: "2026-12-18"
updated: "2026-12-21"
closed: "2026-12-21"
change: qkxqtttxnzqvnvvlkqoxkklvtkqtknup
---

## 背景

全量评审基线 42a878d：src/sandbox/linux.c 行覆盖 27.35%、普通构建分支覆盖 22.19%。tests/test_sandbox.c:111–136 已验证若干正常/失败行为，但启动返回 126 时可跳过后续正常路径，且未明确断言失败后的子进程及资源回收。复用既有断言，不复制文件工具竞态矩阵。不是已证实的沙箱逃逸。

## 范围与方案

- 在 tests/test_sandbox.c 与对应 Makefile 目标区分受环境限制和产品异常；补启动失败的子进程与资源收尾，让已有正常用例在支持的 CI 环境中不能被静默跳过。需要故障注入时采用可控本地反馈，不依赖真实外网或攻击 payload。
- 对依赖 user namespace 的场景使用能力探测，明确列出 skip；至少一条 Linux CI 路径实际运行正常启动用例。已有文件竞态测试不重复。

## 验收

- [x] 成功用例断言退出状态和输出；失败用例断言错误可见、命令未执行、测试子进程已回收。
- [x] make test-sandbox、make test、make test-fs-matrix 通过；记录新增命中的关键路径和各 CI runner 的跳过情况。

## 验证记录（2026-12-19）

- Fedora 本机严格运行 `CLAY_TEST_REQUIRE_SANDBOX=1 make test-sandbox` 通过，无跳过。无效工作区触发挂载失败，确认错误可见、命令未执行、无剩余子进程、staging 目录已空；正常路径仍验证退出码及输出。
- 在 scratch 目录链接测试变体，让 `unshare` 返回 `EPERM`。普通模式明确报告跳过，严格模式失败，均符合预期。
- `make test` 和 `make test-fs-matrix` 均通过。
- CI 在 `ubuntu-22.04` 加入严格沙箱测试，不修改 runner 的安全策略；尚未观察到该 job 或现有 `ubuntu-latest` job 的运行结果。`actionlint` 和 `zizmor --offline` 通过。

## 2026-12-21 复核

- 本机 Fedora 严格运行 `CLAY_TEST_REQUIRE_SANDBOX=1 make test-sandbox` 通过，无跳过；`make test-fs-matrix` 通过。
- `actionlint`、ShellCheck、`zizmor --offline` 均通过。
- 远程 CI 尚未观察到：12 月代码仍在本地，origin/main 停在 df9ce40，最近远程 workflow run 为 8 月；这不是实现缺陷，待代码推送后在 CI 验证 Windows/Ubuntu job。
