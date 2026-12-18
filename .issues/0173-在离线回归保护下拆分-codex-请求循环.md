---
id: 173
title: 在离线回归保护下拆分 Codex 请求循环
status: open
priority: medium
labels:
    - type:task
    - area:test
    - area:provider
relations:
    related-to:
        - 36
        - 37
        - 60
        - 82
created: "2026-12-18"
updated: "2026-12-18"
---

## 背景

Supercov 质量快照 q_fda44af5a6c55f07 给 src/providers/openai_codex.c 4.96/10。src/providers/openai_codex.c:897 的运行循环维护 HTTP 请求、限流许可、认证刷新、取消、工具调用和轮次。此处是维护性信号，未证明运行行为异常。

## 范围与方案

- 使用实际离线 fixtures/mock 对照现有重试、刷新、取消和工具副作用测试；补明确缺口后，只提取一个可独立命名的职责（例如单次请求的构造和资源生命周期），保持重试分支、许可释放顺序和对外退出语义。
- 涉及 src/providers/openai_codex.c 与对应 tests/；不变更认证协议、缓存键或 provider 公共接口。#36/#37/#60 已有语义必须保留；#82 不是前置依赖。

## 验收

- [ ] 离线测试固定重试不重复工具副作用、取消路径和错误上报；已有 Codex mock、make test、make test-tsan 通过，无真实 provider 请求。
- [ ] 重构前后结果一致，错误分支资源释放和认证刷新时序有对应测试或审查证据，不以文件大小或模型分数为验收。
