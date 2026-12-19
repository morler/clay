CC      ?= cc
STD     := -std=gnu11
WARN    := -Wall -Wextra
OPT     := -O2
STRIP   ?= strip
STRIP_WIN ?= x86_64-w64-mingw32-strip

# CURL_LINK=dynamic (default) or =static. Static needs a real libcurl.a
# plus its own static deps (openssl, zlib, ...), which Fedora's repos
# don't fully provide for either target as of this writing.
CURL_LINK ?= dynamic
ifeq ($(CURL_LINK),static)
CURL_CFLAGS  := -DCURL_STATICLIB
CURL_LDFLAGS := -Wl,-Bstatic -lcurl -Wl,-Bdynamic
else
CURL_CFLAGS  :=
CURL_LDFLAGS := -lcurl
endif

CFLAGS  ?= $(STD) $(WARN) $(OPT) -Iinclude -MMD -MP $(CURL_CFLAGS)
LDFLAGS ?= -lpthread $(CURL_LDFLAGS)

BUILD_DIR := build
BIN_DIR   := bin
TARGET    := $(BIN_DIR)/clay

# Test files live in tests/ and have their own main().
SRC      := $(shell find src -name '*.c')
# src/sandbox/ has one file per OS - each target only builds its own.
SRC_NIX  := $(filter-out src/sandbox/win32.c,$(SRC))
SRC_WIN  := $(filter-out src/sandbox/linux.c,$(SRC))
OBJ      := $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SRC_NIX))
DEP      := $(OBJ:.o=.d)

# Size-oriented release build. It deliberately disables LTO so it remains
# portable across toolchains while still removing unreachable sections.
BUILD_DIR_RELEASE := build-release
BIN_DIR_RELEASE   := bin-release
TARGET_RELEASE    := $(BIN_DIR_RELEASE)/clay
OBJ_RELEASE       := $(patsubst src/%.c,$(BUILD_DIR_RELEASE)/%.o,$(SRC_NIX))
DEP_RELEASE       := $(OBJ_RELEASE:.o=.d)
RELEASE_CFLAGS    := $(STD) $(WARN) -Os -fno-lto -ffunction-sections -fdata-sections -Iinclude -MMD -MP $(CURL_CFLAGS)
RELEASE_LDFLAGS   := -fno-lto -Wl,--gc-sections -Wl,--as-needed -s -lpthread $(CURL_LDFLAGS)

TEST_SRC    := tests/test_openai.c
TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(TEST_SRC))
TEST_TARGET := $(BIN_DIR)/test_openai
# Everything test_openai.c needs except clay's own main().
LIB_OBJ     := $(filter-out $(BUILD_DIR)/main.o,$(OBJ))

CLI_TEST_SRC    := tests/test_cli.c
CLI_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(CLI_TEST_SRC))
CLI_TEST_TARGET := $(BIN_DIR)/test_cli

COMMAND_TEST_SRC    := tests/test_command.c
COMMAND_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(COMMAND_TEST_SRC))
COMMAND_TEST_TARGET := $(BIN_DIR)/test_command

MESSAGE_TEST_SRC    := tests/test_message.c
MESSAGE_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(MESSAGE_TEST_SRC))
MESSAGE_TEST_TARGET := $(BIN_DIR)/test_message

CHAT_TEST_SRC    := tests/test_chat.c
CHAT_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(CHAT_TEST_SRC))
CHAT_TEST_TARGET := $(BIN_DIR)/test_chat

UUID_TEST_SRC    := tests/test_uuid.c
UUID_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(UUID_TEST_SRC))
UUID_TEST_TARGET := $(BIN_DIR)/test_uuid

MEMORY_TEST_SRC    := tests/test_memory.c
MEMORY_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(MEMORY_TEST_SRC))
MEMORY_TEST_TARGET := $(BIN_DIR)/test_memory

SANDBOX_TEST_SRC    := tests/test_sandbox.c
SANDBOX_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(SANDBOX_TEST_SRC))
SANDBOX_TEST_TARGET := $(BIN_DIR)/test_sandbox

FS_TOOLS_TEST_SRC    := tests/test_fs_tools.c
FS_TOOLS_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(FS_TOOLS_TEST_SRC))
FS_TOOLS_TEST_TARGET := $(BIN_DIR)/test_fs_tools

CHECKPOINT_TEST_SRC    := tests/test_checkpoint.c
CHECKPOINT_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(CHECKPOINT_TEST_SRC))
CHECKPOINT_TEST_TARGET := $(BIN_DIR)/test_checkpoint

PERMISSIONS_TEST_SRC    := tests/test_permissions.c
PERMISSIONS_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(PERMISSIONS_TEST_SRC))
PERMISSIONS_TEST_TARGET := $(BIN_DIR)/test_permissions

CONTEXT_COMPACT_TEST_SRC    := tests/test_context_compact.c
CONTEXT_COMPACT_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(CONTEXT_COMPACT_TEST_SRC))
CONTEXT_COMPACT_TEST_TARGET := $(BIN_DIR)/test_context_compact

PROJECT_INSTRUCTIONS_TEST_SRC    := tests/test_project_instructions.c
PROJECT_INSTRUCTIONS_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(PROJECT_INSTRUCTIONS_TEST_SRC))
PROJECT_INSTRUCTIONS_TEST_TARGET := $(BIN_DIR)/test_project_instructions

TODOWRITE_TEST_SRC    := tests/test_todowrite.c
TODOWRITE_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(TODOWRITE_TEST_SRC))
TODOWRITE_TEST_TARGET := $(BIN_DIR)/test_todowrite

ASK_USER_TEST_SRC    := tests/test_ask_user.c
ASK_USER_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(ASK_USER_TEST_SRC))
ASK_USER_TEST_TARGET := $(BIN_DIR)/test_ask_user

TASKS_TEST_SRC    := tests/test_tasks.c
TASKS_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(TASKS_TEST_SRC))
TASKS_TEST_TARGET := $(BIN_DIR)/test_tasks

MODES_TEST_SRC    := tests/test_modes.c
MODES_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(MODES_TEST_SRC))
MODES_TEST_TARGET := $(BIN_DIR)/test_modes

SUBAGENT_TEST_SRC    := tests/test_subagent.c
SUBAGENT_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(SUBAGENT_TEST_SRC))
SUBAGENT_TEST_TARGET := $(BIN_DIR)/test_subagent

PROCESS_TEST_SRC    := tests/test_process.c
PROCESS_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(PROCESS_TEST_SRC))
PROCESS_TEST_TARGET := $(BIN_DIR)/test_process

MCP_TEST_SRC    := tests/test_mcp.c
MCP_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(MCP_TEST_SRC))
MCP_TEST_TARGET := $(BIN_DIR)/test_mcp

REPO_MAP_TEST_SRC    := tests/test_repo_map.c
REPO_MAP_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(REPO_MAP_TEST_SRC))
REPO_MAP_TEST_TARGET := $(BIN_DIR)/test_repo_map

ENV_BLOCK_TEST_SRC    := tests/test_environment_block.c
ENV_BLOCK_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(ENV_BLOCK_TEST_SRC))
ENV_BLOCK_TEST_TARGET := $(BIN_DIR)/test_environment_block

COMPACT_TEST_SRC    := tests/test_compact.c
COMPACT_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(COMPACT_TEST_SRC))
COMPACT_TEST_TARGET := $(BIN_DIR)/test_compact

CODEX_TEST_SRC    := tests/test_openai_codex.c
CODEX_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(CODEX_TEST_SRC))
CODEX_TEST_TARGET := $(BIN_DIR)/test_openai_codex

GROK_TEST_SRC    := tests/test_grok.c
GROK_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(GROK_TEST_SRC))
GROK_TEST_TARGET := $(BIN_DIR)/test_grok

UNDO_TEST_SRC    := tests/test_undo.c
UNDO_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(UNDO_TEST_SRC))
UNDO_TEST_TARGET := $(BIN_DIR)/test_undo

STORAGE_TEST_SRC    := tests/test_storage.c
STORAGE_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(STORAGE_TEST_SRC))
STORAGE_TEST_TARGET := $(BIN_DIR)/test_storage

SKILL_TEST_SRC    := tests/test_skill.c
SKILL_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(SKILL_TEST_SRC))
SKILL_TEST_TARGET := $(BIN_DIR)/test_skill

REQUEST_LOG_TEST_SRC    := tests/test_request_log.c
REQUEST_LOG_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(REQUEST_LOG_TEST_SRC))
REQUEST_LOG_TEST_TARGET := $(BIN_DIR)/test_request_log

TOKEN_BENCH_SRC    := tests/test_token_bench.c
TOKEN_BENCH_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(TOKEN_BENCH_SRC))
TOKEN_BENCH_TARGET := $(BIN_DIR)/test_token_bench

TOKEN_BUDGET_TEST_SRC    := tests/test_token_budget.c
TOKEN_BUDGET_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(TOKEN_BUDGET_TEST_SRC))
TOKEN_BUDGET_TEST_TARGET := $(BIN_DIR)/test_token_budget

USAGE_TEST_SRC    := tests/test_usage_command.c
USAGE_TEST_OBJ    := $(patsubst tests/%.c,$(BUILD_DIR)/tests/%.o,$(USAGE_TEST_SRC))
USAGE_TEST_TARGET := $(BIN_DIR)/test_usage_command

WORKSPACE_FD_TEST_OBJ := $(BUILD_DIR)/tests/test_workspace_fd.o

TEST_OBJ_ALL := $(WORKSPACE_FD_TEST_OBJ) $(CLI_TEST_OBJ) $(COMMAND_TEST_OBJ) $(MESSAGE_TEST_OBJ) $(CHAT_TEST_OBJ) \
	$(UUID_TEST_OBJ) $(MEMORY_TEST_OBJ) $(SANDBOX_TEST_OBJ) \
	$(FS_TOOLS_TEST_OBJ) $(CHECKPOINT_TEST_OBJ) $(PERMISSIONS_TEST_OBJ) \
	$(CONTEXT_COMPACT_TEST_OBJ) $(PROJECT_INSTRUCTIONS_TEST_OBJ) \
	$(TODOWRITE_TEST_OBJ) $(ASK_USER_TEST_OBJ) $(TASKS_TEST_OBJ) $(MODES_TEST_OBJ) $(SUBAGENT_TEST_OBJ) $(PROCESS_TEST_OBJ) $(MCP_TEST_OBJ) \
	$(REPO_MAP_TEST_OBJ) $(ENV_BLOCK_TEST_OBJ) $(COMPACT_TEST_OBJ) \
	$(CODEX_TEST_OBJ) $(GROK_TEST_OBJ) $(UNDO_TEST_OBJ) \
	$(STORAGE_TEST_OBJ) $(SKILL_TEST_OBJ) $(REQUEST_LOG_TEST_OBJ) $(USAGE_TEST_OBJ) $(TOKEN_BUDGET_TEST_OBJ) $(TOKEN_BENCH_OBJ) $(TEST_OBJ)
UTF8_TEST_NAMES := test_prompt_utf8 test_term_width test_wrap_utf8
UTF8_TEST_OBJ := $(addprefix $(BUILD_DIR)/tests/,$(addsuffix .o,$(UTF8_TEST_NAMES)))
TEST_DEP := $(BUILD_DIR)/tests/test_openai_codex_prefix.d $(BUILD_DIR)/tests/test_openai_codex_refresh.d $(BUILD_DIR)/tests/test_grok_refresh.d $(BUILD_DIR)/tests/workspace_fd_test_impl.d $(TEST_OBJ_ALL:.o=.d) $(UTF8_TEST_OBJ:.o=.d) $(BUILD_DIR)/tests/test_prompt_pty_driver.d $(BUILD_DIR)/tests/test_subagent_pty_driver.d $(BUILD_DIR)/tests/test_http.d $(BUILD_DIR)/tests/test_retry_e2e.d $(BUILD_DIR)/tests/test_provider_errors.d $(BUILD_DIR)/tests/test_reasoning.d $(BUILD_DIR)/tests/test_reasoning_codex.d
TEST_DEP += $(BUILD_DIR)/tests/test_output_limit.d $(BUILD_DIR)/tests/test_plan_pty_driver.d

# Windows cross-build via mingw-w64. With CURL_LINK=dynamic, clay.exe needs
# libcurl-4.dll and its own dependency DLLs alongside it.
CC_WIN      ?= x86_64-w64-mingw32-gcc
CFLAGS_WIN  := $(STD) $(WARN) $(OPT) -Iinclude -MMD -MP $(CURL_CFLAGS)
LDFLAGS_WIN := -lpthread -lws2_32 -lshell32 -ladvapi32 $(CURL_LDFLAGS)

BUILD_DIR_WIN := build-win
BIN_DIR_WIN   := bin-win
TARGET_WIN    := $(BIN_DIR_WIN)/clay.exe

OBJ_WIN := $(patsubst src/%.c,$(BUILD_DIR_WIN)/%.o,$(SRC_WIN))
DEP_WIN := $(OBJ_WIN:.o=.d)

UNIT_TEST_TARGETS := $(BIN_DIR)/test_openai_codex_prefix $(BIN_DIR)/test_openai_codex_refresh $(BIN_DIR)/test_grok_refresh $(BIN_DIR)/test_retry_e2e $(BIN_DIR)/test_provider_retry $(BIN_DIR)/test_provider_errors $(BIN_DIR)/test_http $(BIN_DIR)/test_reasoning $(BIN_DIR)/test_reasoning_codex $(BIN_DIR)/test_workspace_fd $(CLI_TEST_TARGET) $(COMMAND_TEST_TARGET) $(MESSAGE_TEST_TARGET) $(CHAT_TEST_TARGET) \
	$(UUID_TEST_TARGET) $(MEMORY_TEST_TARGET) $(SANDBOX_TEST_TARGET) \
	$(FS_TOOLS_TEST_TARGET) $(CHECKPOINT_TEST_TARGET) $(PERMISSIONS_TEST_TARGET) \
	$(CONTEXT_COMPACT_TEST_TARGET) $(PROJECT_INSTRUCTIONS_TEST_TARGET) \
	$(TODOWRITE_TEST_TARGET) $(ASK_USER_TEST_TARGET) $(TASKS_TEST_TARGET) $(MODES_TEST_TARGET) $(SUBAGENT_TEST_TARGET) $(PROCESS_TEST_TARGET) $(MCP_TEST_TARGET) \
	$(REPO_MAP_TEST_TARGET) $(ENV_BLOCK_TEST_TARGET) $(COMPACT_TEST_TARGET) \
	$(CODEX_TEST_TARGET) $(GROK_TEST_TARGET) $(UNDO_TEST_TARGET) $(STORAGE_TEST_TARGET) \
	$(SKILL_TEST_TARGET) $(REQUEST_LOG_TEST_TARGET) $(USAGE_TEST_TARGET) $(TOKEN_BUDGET_TEST_TARGET) $(TOKEN_BENCH_TARGET) $(BIN_DIR)/test_output_limit $(addprefix $(BIN_DIR)/,$(UTF8_TEST_NAMES))

.PHONY: test-fs-matrix test-tsan test-pty test-workspace-fd test-fs-fallback all build release build-win build_win test test-openai test-openai-codex test-grok test-cli test-command test-message test-chat test-uuid test-memory test-sandbox test-fs-tools test-checkpoint test-permissions test-context-compact test-project-instructions test-todowrite test-ask-user test-tasks test-modes test-subagent test-process test-mcp test-repo-map test-environment-block test-compact test-undo test-storage test-skill test-request-log test-usage test-token-budget test-token-bench test-tokens completions man-pages run compress compress-release compress-win clean debug

all: build

build: $(TARGET)

release: $(TARGET_RELEASE)

$(TARGET_RELEASE): $(OBJ_RELEASE) | $(BIN_DIR_RELEASE)
	$(CC) $(OBJ_RELEASE) -o $@ $(RELEASE_LDFLAGS)

$(BUILD_DIR_RELEASE)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(RELEASE_CFLAGS) -c $< -o $@

$(TARGET): $(OBJ) | $(BIN_DIR)
	$(CC) $(OBJ) -o $@ $(LDFLAGS)

test: $(UNIT_TEST_TARGETS)
	@set -e; for test_binary in $^; do ./$$test_binary; done

$(BIN_DIR)/test_output_limit: $(LIB_OBJ) $(BUILD_DIR)/tests/test_output_limit.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS) -Wl,--wrap=clay_http_request

$(BIN_DIR)/test_retry_e2e: $(LIB_OBJ) $(BUILD_DIR)/tests/test_retry_e2e.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS) -Wl,--wrap=clay_provider_retry_now_ms -Wl,--wrap=clay_provider_retry_sleep_ms -Wl,--wrap=clay_provider_retry_jitter

$(BIN_DIR)/test_provider_errors: $(LIB_OBJ) $(BUILD_DIR)/tests/test_provider_errors.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS) -Wl,--wrap=clay_http_request -Wl,--wrap=clay_provider_retry_now_ms -Wl,--wrap=clay_provider_retry_sleep_ms -Wl,--wrap=clay_provider_retry_jitter

$(BIN_DIR)/test_http: $(BUILD_DIR)/tests/test_http.o $(BUILD_DIR)/mm/str.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)

test-pty: $(TARGET) $(BIN_DIR)/test_prompt_pty_driver $(BIN_DIR)/test_subagent_pty_driver $(BIN_DIR)/test_plan_pty_driver
	python3 tests/test_prompt_pty.py $(BIN_DIR)/test_prompt_pty_driver
	python3 tests/test_subagent_pty.py $(BIN_DIR)/test_subagent_pty_driver
	python3 tests/test_plan_pty.py $(BIN_DIR)/test_plan_pty_driver
	python3 tests/test_cli_process.py $(TARGET)

$(BIN_DIR)/test_plan_pty_driver: $(LIB_OBJ) $(BUILD_DIR)/tests/test_plan_pty_driver.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)

$(BIN_DIR)/test_subagent_pty_driver: $(LIB_OBJ) $(BUILD_DIR)/tests/test_subagent_pty_driver.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)

$(BIN_DIR)/test_prompt_pty_driver: $(LIB_OBJ) $(BUILD_DIR)/tests/test_prompt_pty_driver.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)

$(BIN_DIR)/test_prompt_utf8: $(filter-out $(BUILD_DIR)/render/prompt.o,$(LIB_OBJ)) $(BUILD_DIR)/tests/test_prompt_utf8.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)

$(BIN_DIR)/test_term_width: $(LIB_OBJ) $(BUILD_DIR)/tests/test_term_width.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)

$(BIN_DIR)/test_wrap_utf8: $(LIB_OBJ) $(BUILD_DIR)/tests/test_wrap_utf8.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS) -Wl,--wrap=clay_term_width

test-workspace-fd: $(BIN_DIR)/test_workspace_fd
	@./$<

$(BUILD_DIR)/tests/workspace_fd_test_impl.o: src/commands/workspace_fd.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DCLAY_WORKSPACE_FD_TEST -c $< -o $@

$(BIN_DIR)/test_workspace_fd: $(BUILD_DIR)/tests/workspace_fd_test_impl.o $(WORKSPACE_FD_TEST_OBJ) | $(BIN_DIR)
	$(CC) $^ -o $@

FS_FALLBACK_BUILD_DIR := build-fs-fallback
FS_FALLBACK_BIN_DIR := bin-fs-fallback
TSAN_BUILD_DIR := build-tsan
TSAN_BIN_DIR := bin-tsan
TSAN_CFLAGS := $(STD) $(WARN) -O1 -g -fsanitize=thread -fno-omit-frame-pointer -Iinclude -MMD -MP $(CURL_CFLAGS)
TSAN_LDFLAGS := -fsanitize=thread -lpthread $(CURL_LDFLAGS)

test-fs-fallback:
	$(MAKE) BUILD_DIR=$(FS_FALLBACK_BUILD_DIR) BIN_DIR=$(FS_FALLBACK_BIN_DIR) CFLAGS="$(CFLAGS) -DCLAY_NO_OPENAT2" test-workspace-fd test-fs-tools test-undo test-repo-map

test-fs-matrix: test-workspace-fd $(FS_TOOLS_TEST_TARGET) test-undo test-repo-map
	CLAY_ASSERT_GREP_RACE_SAFETY=1 ./$(FS_TOOLS_TEST_TARGET)
	$(MAKE) test-fs-fallback
	CLAY_ASSERT_GREP_RACE_SAFETY=1 ./$(FS_FALLBACK_BIN_DIR)/test_fs_tools

test-tsan:
	TSAN_OPTIONS=halt_on_error=1 $(MAKE) CC=clang BUILD_DIR=$(TSAN_BUILD_DIR) BIN_DIR=$(TSAN_BIN_DIR) CFLAGS="$(TSAN_CFLAGS)" LDFLAGS="$(TSAN_LDFLAGS)" test-subagent test-openai-codex test-grok

test-openai: $(TEST_TARGET)
	@./$<

test-openai-codex: $(CODEX_TEST_TARGET) $(BIN_DIR)/test_openai_codex_prefix $(BIN_DIR)/test_openai_codex_refresh
	@./$(CODEX_TEST_TARGET)
	@./$(BIN_DIR)/test_openai_codex_prefix
	@./$(BIN_DIR)/test_openai_codex_refresh

test-grok: $(GROK_TEST_TARGET) $(BIN_DIR)/test_grok_refresh
	@./$(GROK_TEST_TARGET)
	@./$(BIN_DIR)/test_grok_refresh

$(CODEX_TEST_TARGET): $(LIB_OBJ) $(CODEX_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(CODEX_TEST_OBJ) -o $@ $(LDFLAGS)

$(GROK_TEST_TARGET): $(LIB_OBJ) $(GROK_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(GROK_TEST_OBJ) -o $@ $(LDFLAGS)

test-undo: $(UNDO_TEST_TARGET)
	@./$<

$(UNDO_TEST_TARGET): $(LIB_OBJ) $(UNDO_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(UNDO_TEST_OBJ) -o $@ $(LDFLAGS)

test-storage: $(STORAGE_TEST_TARGET)
	@./$<

$(STORAGE_TEST_TARGET): $(LIB_OBJ) $(STORAGE_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(STORAGE_TEST_OBJ) -o $@ $(LDFLAGS)

$(TEST_TARGET): $(LIB_OBJ) $(TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(TEST_OBJ) -o $@ $(LDFLAGS)

test-cli: $(CLI_TEST_TARGET)
	@./$<

$(CLI_TEST_TARGET): $(LIB_OBJ) $(CLI_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(CLI_TEST_OBJ) -o $@ $(LDFLAGS)

test-command: $(COMMAND_TEST_TARGET)
	@./$<

$(COMMAND_TEST_TARGET): $(LIB_OBJ) $(COMMAND_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(COMMAND_TEST_OBJ) -o $@ $(LDFLAGS)

test-message: $(MESSAGE_TEST_TARGET)
	@./$<

$(MESSAGE_TEST_TARGET): $(filter-out $(BUILD_DIR)/commands/message.o,$(LIB_OBJ)) $(MESSAGE_TEST_OBJ) | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)

test-chat: $(CHAT_TEST_TARGET)
	@./$<

$(CHAT_TEST_TARGET): $(LIB_OBJ) $(CHAT_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(CHAT_TEST_OBJ) -o $@ $(LDFLAGS)

test-uuid: $(UUID_TEST_TARGET)
	@./$<

$(UUID_TEST_TARGET): $(LIB_OBJ) $(UUID_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(UUID_TEST_OBJ) -o $@ $(LDFLAGS)

test-memory: $(MEMORY_TEST_TARGET)
	@./$<

$(MEMORY_TEST_TARGET): $(LIB_OBJ) $(MEMORY_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(MEMORY_TEST_OBJ) -o $@ $(LDFLAGS)

test-skill: $(SKILL_TEST_TARGET)
	@./$<

$(SKILL_TEST_TARGET): $(LIB_OBJ) $(SKILL_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(SKILL_TEST_OBJ) -o $@ $(LDFLAGS)

test-request-log: $(REQUEST_LOG_TEST_TARGET)
	@./$<

$(REQUEST_LOG_TEST_TARGET): $(LIB_OBJ) $(REQUEST_LOG_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(REQUEST_LOG_TEST_OBJ) -o $@ $(LDFLAGS)

test-usage: $(USAGE_TEST_TARGET)
	@./$<

$(USAGE_TEST_TARGET): $(LIB_OBJ) $(USAGE_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(USAGE_TEST_OBJ) -o $@ $(LDFLAGS)

test-token-budget: $(TOKEN_BUDGET_TEST_TARGET)
	@./$<

# The fixed cost of every request plus one realistic turn, offline.
test-tokens: test-token-budget $(TOKEN_BENCH_TARGET)
	@./$(TOKEN_BENCH_TARGET)

$(TOKEN_BUDGET_TEST_TARGET): $(LIB_OBJ) $(TOKEN_BUDGET_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(TOKEN_BUDGET_TEST_OBJ) -o $@ $(LDFLAGS)

$(TOKEN_BENCH_TARGET): $(LIB_OBJ) $(TOKEN_BENCH_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(TOKEN_BENCH_OBJ) -o $@ $(LDFLAGS)

test-sandbox: $(SANDBOX_TEST_TARGET)
	@./$<

$(SANDBOX_TEST_TARGET): $(LIB_OBJ) $(SANDBOX_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(SANDBOX_TEST_OBJ) -o $@ $(LDFLAGS)

test-fs-tools: $(FS_TOOLS_TEST_TARGET)
	@./$<

ifeq ($(shell uname -s),Linux)
FS_TOOLS_TEST_WRAP := -Wl,--wrap=fstat -Wl,--wrap=clay_sandbox_exec_input
endif
$(FS_TOOLS_TEST_TARGET): $(LIB_OBJ) $(FS_TOOLS_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(FS_TOOLS_TEST_OBJ) -o $@ $(LDFLAGS) $(FS_TOOLS_TEST_WRAP) $(if $(filter Linux,$(shell uname -s)),-Xlinker --wrap=readdir)

test-checkpoint: $(CHECKPOINT_TEST_TARGET)
	@./$<

$(CHECKPOINT_TEST_TARGET): $(LIB_OBJ) $(CHECKPOINT_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(CHECKPOINT_TEST_OBJ) -o $@ $(LDFLAGS)

test-permissions: $(PERMISSIONS_TEST_TARGET)
	@./$<

$(PERMISSIONS_TEST_TARGET): $(LIB_OBJ) $(PERMISSIONS_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(PERMISSIONS_TEST_OBJ) -o $@ $(LDFLAGS)

test-context-compact: $(CONTEXT_COMPACT_TEST_TARGET)
	@./$<

$(CONTEXT_COMPACT_TEST_TARGET): $(LIB_OBJ) $(CONTEXT_COMPACT_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(CONTEXT_COMPACT_TEST_OBJ) -o $@ $(LDFLAGS)

test-project-instructions: $(PROJECT_INSTRUCTIONS_TEST_TARGET)
	@./$<

$(PROJECT_INSTRUCTIONS_TEST_TARGET): $(LIB_OBJ) $(PROJECT_INSTRUCTIONS_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(PROJECT_INSTRUCTIONS_TEST_OBJ) -o $@ $(LDFLAGS)

test-todowrite: $(TODOWRITE_TEST_TARGET)
	@./$<

$(TODOWRITE_TEST_TARGET): $(LIB_OBJ) $(TODOWRITE_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(TODOWRITE_TEST_OBJ) -o $@ $(LDFLAGS)

test-ask-user: $(ASK_USER_TEST_TARGET)
	@./$<

$(ASK_USER_TEST_TARGET): $(LIB_OBJ) $(ASK_USER_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(ASK_USER_TEST_OBJ) -o $@ $(LDFLAGS)

test-tasks: $(TASKS_TEST_TARGET)
	@./$<

$(TASKS_TEST_TARGET): $(LIB_OBJ) $(TASKS_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(TASKS_TEST_OBJ) -o $@ $(LDFLAGS)

test-modes: $(MODES_TEST_TARGET)
	@./$<

$(MODES_TEST_TARGET): $(LIB_OBJ) $(MODES_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(MODES_TEST_OBJ) -o $@ $(LDFLAGS)

test-subagent: $(SUBAGENT_TEST_TARGET)
	@./$<

$(SUBAGENT_TEST_TARGET): $(LIB_OBJ) $(SUBAGENT_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(SUBAGENT_TEST_OBJ) -o $@ $(LDFLAGS) -Wl,--wrap=clay_http_request -Wl,--wrap=clay_openai_codex_create

test-process: $(PROCESS_TEST_TARGET)
	@./$<

$(PROCESS_TEST_TARGET): $(LIB_OBJ) $(PROCESS_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(PROCESS_TEST_OBJ) -o $@ $(LDFLAGS)

test-mcp: $(MCP_TEST_TARGET)
	@./$<

$(MCP_TEST_TARGET): $(LIB_OBJ) $(MCP_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(MCP_TEST_OBJ) -o $@ $(LDFLAGS)

test-repo-map: $(REPO_MAP_TEST_TARGET)
	@./$<

$(REPO_MAP_TEST_TARGET): $(LIB_OBJ) $(REPO_MAP_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(REPO_MAP_TEST_OBJ) -o $@ $(LDFLAGS) $(if $(filter Linux,$(shell uname -s)),-Xlinker --wrap=clay_workspace_fd_read -Xlinker --wrap=clay_workspace_fd_open)

test-environment-block: $(ENV_BLOCK_TEST_TARGET)
	@./$<

$(ENV_BLOCK_TEST_TARGET): $(LIB_OBJ) $(ENV_BLOCK_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(ENV_BLOCK_TEST_OBJ) -o $@ $(LDFLAGS)

test-compact: $(COMPACT_TEST_TARGET)
	@./$<

$(COMPACT_TEST_TARGET): $(LIB_OBJ) $(COMPACT_TEST_OBJ) | $(BIN_DIR)
	$(CC) $(LIB_OBJ) $(COMPACT_TEST_OBJ) -o $@ $(LDFLAGS)

$(BUILD_DIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/tests/%.o: tests/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BIN_DIR):
	mkdir -p $@

$(BIN_DIR_RELEASE):
	mkdir -p $@

COMPLETION_FILES := completions/clay.bash completions/clay.zsh completions/clay.fish

completions: $(COMPLETION_FILES)

man-pages: man/clay.1

build-win: $(TARGET_WIN)
build_win: build-win

$(TARGET_WIN): $(OBJ_WIN) | $(BIN_DIR_WIN)
	$(CC_WIN) $(OBJ_WIN) -o $@ $(LDFLAGS_WIN)

$(BUILD_DIR_WIN)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC_WIN) $(CFLAGS_WIN) -c $< -o $@

$(BIN_DIR_WIN):
	mkdir -p $@

run: build
	@mkdir -p .playground
	@./$(TARGET) --cwd .playground

compress: build
	@upx -d $(TARGET) >/dev/null 2>&1 || true
	$(STRIP) --strip-unneeded $(TARGET)
	upx --best --lzma $(TARGET)

compress-release: release
	@upx -d $(TARGET_RELEASE) >/dev/null 2>&1 || true
	$(STRIP) --strip-unneeded $(TARGET_RELEASE)
	upx --best --lzma $(TARGET_RELEASE)

compress-win: build-win
	@upx -d $(TARGET_WIN) >/dev/null 2>&1 || true
	$(STRIP_WIN) --strip-unneeded $(TARGET_WIN)
	upx --best --lzma $(TARGET_WIN)

debug: CFLAGS += -g -O0 -DDEBUG
debug: clean build

clean:
	rm -rf $(BUILD_DIR) $(BIN_DIR) $(BUILD_DIR_WIN) $(BIN_DIR_WIN) $(BUILD_DIR_RELEASE) $(BIN_DIR_RELEASE) build-fs-fallback bin-fs-fallback $(TSAN_BUILD_DIR) $(TSAN_BIN_DIR)

-include $(DEP)
-include $(DEP_WIN)
-include $(DEP_RELEASE)
-include $(TEST_DEP)

$(BIN_DIR)/test_reasoning: $(filter-out $(BUILD_DIR)/providers/openai.o $(BUILD_DIR)/providers/grok.o,$(LIB_OBJ)) $(BUILD_DIR)/tests/test_reasoning.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)

$(BIN_DIR)/test_reasoning_codex: $(filter-out $(BUILD_DIR)/providers/openai_codex.o,$(LIB_OBJ)) $(BUILD_DIR)/tests/test_reasoning_codex.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)
$(BIN_DIR)/test_provider_retry: $(BUILD_DIR)/tests/test_provider_retry.o $(BUILD_DIR)/providers/retry.o $(BUILD_DIR)/http.o $(BUILD_DIR)/mm/str.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)

$(BIN_DIR)/test_openai_codex_prefix: $(filter-out $(BUILD_DIR)/providers/openai_codex.o,$(LIB_OBJ)) $(BUILD_DIR)/tests/test_openai_codex_prefix.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)

$(BIN_DIR)/test_openai_codex_refresh: $(filter-out $(BUILD_DIR)/providers/openai_codex.o,$(LIB_OBJ)) $(BUILD_DIR)/tests/test_openai_codex_refresh.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)

$(BIN_DIR)/test_grok_refresh: $(filter-out $(BUILD_DIR)/providers/openai.o $(BUILD_DIR)/providers/grok.o,$(LIB_OBJ)) $(BUILD_DIR)/tests/test_grok_refresh.o | $(BIN_DIR)
	$(CC) $^ -o $@ $(LDFLAGS)
