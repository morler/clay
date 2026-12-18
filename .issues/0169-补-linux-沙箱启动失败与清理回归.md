---
id: 169
title: 补 Linux 沙箱启动失败与清理回归
status: open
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
updated: "2026-12-18"
---

## 背景

全量评审基线 42a878d：src/sandbox/linux.c 行覆盖 27.35%、普通构建分支覆盖 22.19%。tests/test_sandbox.c:111–136 已验证若干正常/失败行为，但启动返回 126 时可跳过后续正常路径，且未明确断言失败后的子进程及资源回收。复用既有断言，不复制文件工具竞态矩阵。不是已证实的沙箱逃逸。

## 范围与方案

- 在 tests/test_sandbox.c 与对应 Makefile 目标区分受环境限制和产品异常；补启动失败的子进程与资源收尾，让已有正常用例在支持的 CI 环境中不能被静默跳过。需要故障注入时采用可控本地反馈，不依赖真实外网或攻击 payload。
- 对依赖 user namespace 的场景使用能力探测，明确列出 skip；至少一条 Linux CI 路径实际运行正常启动用例。已有文件竞态测试不重复。

## 验收

- [ ] 成功用例断言退出状态和输出；失败用例断言错误可见、命令未执行、测试子进程已回收。
- [ ] make test-sandbox、make test、make test-fs-matrix 通过；记录新增命中的关键路径和各 CI runner 的跳过情况。
