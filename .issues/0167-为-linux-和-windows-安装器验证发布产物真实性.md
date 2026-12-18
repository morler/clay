---
id: 167
title: 为 Linux 和 Windows 安装器验证发布产物真实性
status: open
priority: high
labels:
    - type:task
    - security
    - area:release
relations:
    depends-on:
        - 166
created: "2026-12-18"
updated: "2026-12-18"
---

## 背景

全量评审基线 42a878d。install.sh:27–35 和 install.ps1:60–68 下载 release 二进制后直接安装；HTTPS 没有提供独立的产物签名验证。Windows 可走全局安装路径。没有证据显示现有资产被篡改。

## 范围与方案

- .github/workflows/release.yml 与安装器：为指定版本的 Linux/Windows 资产生成可验证的签名或构建证明，绑定可信发布者、仓库、版本和资产名。在两个安装器内下载到临时目录并先验证再替换目标。仅校验和文件与二进制一起下载不算独立真实性验证。
- 在 README 说明信任根、依赖和无签名旧版本的处理策略；不静默降级。覆盖 Windows 全局安装路径，保留已有安装范围和 PATH 行为，发布操作另行授权。

## 验收

- [ ] 使用离线资产夹具，测试信任根对应的有效签名产物通过；签名缺失、二进制被改动、签名错误或资产与版本不匹配时拒绝，并保留旧二进制和 PATH。
- [ ] Linux 与 Windows 安装路径分别执行验收；actionlint 与 ShellCheck 通过。若本地无 Windows，补 CI 或记录尚未经验证，不以 Linux 代替。
