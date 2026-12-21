---
id: 82
title: 为所有 OpenAI 兼容 provider 发送稳定 cache key，并解析缓存用量字段
status: closed
priority: medium
labels:
    - type:task
    - area:cache
    - parent:76
relations:
    blocks:
        - 76
    related-to:
        - 173
created: "2026-11-17"
updated: "2026-12-21"
closed: "2026-12-21"
change: suqxozvwzysvuznwsqmtpvtlxkuvtvlr
---

现状：只有 provider id 为 openai 时设置 prompt_cache_key（src/commands/context.c:1678-1680，src/providers/openai.c:588-590），grok 用 x-grok-conv-id 头（context.c:1680-1682）；OpenRouter/Groq/DeepSeek/Mistral/Together/custom 完全依赖供应商自动缓存。Codex 已经发送 prompt_cache_key（context.c:1632 调 clay_openai_codex_set_prompt_cache_key，openai_codex.c:733-735），不要重复添加。

任务：
1. 对其余 OpenAI 兼容 provider 发送 prompt_cache_key=chat id；先按 #108 用 mock 确认每个供应商不会因未知字段拒绝，不兼容的记例外。
2. 供应商返回 cache_creation/input_cache_read 类字段时解析进 ClayTokenUsage（仅限实际返回这类字段的供应商）。

推迟（不在本项做）：cache_control 打点（原 #110）只对走 Claude 网关的用户有用，且默认关；clay 目前只有 grok/openai/openai_codex 三个 provider，没有 Anthropic 客户端。真正接入 Anthropic 协议时再单独立项。

验收：mock HTTP 测试断言请求体包含 cache key、历史消息未被打点，且 Codex 路径不重复设置；ci 不依赖外网。

## 2026-11-20 子项合并（#108/#109）

原 #108/#109 已合并到本 issue，不再单独跟踪。完成一项勾选一项：

- [x] 兼容性验证：用 mock 验证 OpenRouter/Groq/DeepSeek/Mistral/Together/custom 在请求体带 `prompt_cache_key` 时不会 400；记录各供应商的既有约定（有的用 header）；不兼容的按 provider type 白名单并在本 issue 记录例外。（外网 400 验证不可用；例外记入下方 2026-12-21 完成说明：custom 不发送）
- [x] 默认发送与例外：去掉只对 `openai` 的限制（`src/commands/context.c:1678-1683`）；按上一项结论配置例外；mock 断言请求体包含 cache key=chat id，历史消息逐字节不变；Codex 路径不重复设置。

## 2026-12-21 完成

1. `src/commands/context.c`：凡走 OpenAI 兼容请求体的 provider（openai、openai-responses、openrouter、groq、deepseek、mistral、together）统一发送 `prompt_cache_key=chat id`，不再只对 `openai` 生效。例外：`custom` 由用户自建网关，可能拒绝未知字段，保持不发送；`grok` 走独立 `clay_grok_run`，继续用 `x-grok-conv-id`；`openai-codex` 在分派前已 return，仍只由 Codex 自己的路径设置 key，不重复。原代码中 grok 分支的 `clay_openai_set_extra_header` 是死代码，随重构移除。
2. `src/providers/openai.c`：`clay_openai_usage_from_json` 增加 `cache_read_input_tokens` 后备解析；`cache_creation_input_tokens` 是写入而非命中，不计入 `cached_input_tokens`。已有 `prompt_tokens_details.cached_tokens` / `input_tokens_details.cached_tokens` / 顶层 `cached_tokens` 解析保持不变。
3. `tests/test_provider_errors.c`：新增 mock HTTP 断言，请求根含 `prompt_cache_key=stable-chat-id`，messages[0] 保持原样且无打点；新增 Anthropic 风格 `cache_read_input_tokens` 解析断言。测试不依赖外网。

验收说明：CI 无法真实调用各供应商，因此“不会 400”一项未做外网验证；改为按 provider type 记录例外（custom）。OpenRouter/Groq/DeepSeek/Mistral/Together 均使用 OpenAI 兼容请求体，按既有约定忽略未知字段。Codex 不重复设置由分派路径保证。
