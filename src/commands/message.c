#include "context.h"
#include "../providers/tool_exec.h"
#include "clay/config.h"
#include "clay/providers/retry.h"
#include "clay/shell.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define CLAY_SHELL_OUTPUT_LIMIT (64 * 1024) /* shown inline to the model */
#define CLAY_SHELL_CAPTURE_LIMIT                                               \
  (4 * 1024 * 1024) /* captured, for the scratch dump */
#define CLAY_PLAN_STEP_COLUMNS 28
#define CLAY_THINKING_LIMIT (4 * 1024 * 1024)
#define CLAY_ASK_USER_MAX_OPTIONS 6

typedef struct ClayToolGroup ClayToolGroup;

typedef struct {
  ClayCommands *commands;
  int status_visible;
  int ended_after_tool; /* last thing this turn produced was a tool result */
  int started;
  int response_active;
  long error_status;
  int sse_rate_limit;
  ClayTokenUsage usage;
  int has_usage;
  long last_prompt_tokens; /* the last request's prompt, not the turn's sum */
  ClayTask *tool_task;
  /* Parallel-safe calls of the current round: how many have arrived and how
     many have finished, so the group block settles once the round ends. */
  ClayToolGroup *tool_group;
  size_t tool_group_arrived;
  size_t tool_group_finished;
  char *first_parallel_name; /* the round's first parallel call, before the
                                group block forms */
  ClayStr response;
  ClayWrap wrap; /* word wrap for the streamed answer */
  int wrapping;  /* off when stdout is not a terminal */
  ClayStr thinking;
  struct timespec thinking_started;
  double thinking_seconds;
  int thinking_active;
  int thinking_output_started;
  /* Per-request accounting for chats/<id>/requests.jsonl (#93). One
     on_usage_details call is one provider request, so `round` is simply how
     many have been billed so far and `last_usage_at` dates the previous
     one. */
  const char *request_kind;
  int request_round;
  int segment_round; /* completed requests in this segment */
  int nudges_sent;   /* bits for the 16/32/48-round messages */
  size_t tool_calls; /* work calls this turn, for the closing status row */
  int64_t last_usage_at;
} ClayConversationStream;

/* The budget speaks at three points in a segment. Early enough to stop a
   fifty-round exploration, again when half is gone, and once at the soft
   limit. Each message is a user message so the model treats it as an
   instruction, and each carries a marker that compaction and the journal
   strip. */
#define CLAY_EARLY_ROUND_PROMPT                                                \
  CLAY_SOFT_ROUND_MARKER                                                        \
  " 16 of 64 rounds used in this segment. If the job has several parts, "      \
  "write the plan now. Batch independent reads, greps and checks into one "      \
  "message instead of one call per round."

#define CLAY_MID_ROUND_PROMPT                                                  \
  CLAY_SOFT_ROUND_MARKER                                                        \
  " 32 of 64 rounds used in this segment. Stop exploring: work the "           \
  "remaining plan steps, verify what changed, and do not start new "            \
  "investigations."

#define CLAY_SOFT_ROUND_PROMPT                                                  \
  CLAY_SOFT_ROUND_MARKER                                                        \
  " 48 of 64 rounds used in this segment. Stop exploring: check the "          \
  "remaining plan steps, verify what you changed, and finish or report what "   \
  "is left. Put independent calls in the same message."

#define CLAY_AUTO_CONTINUE_PROMPT                                               \
  CLAY_AUTO_CONTINUE_MARKER                                                      \
  " The previous segment reached its 64-round limit mid-task. Continue from "   \
  "exactly where you stopped: do not repeat calls that already ran, batch "     \
  "independent checks, and finish the remaining work. If it cannot be "         \
  "finished in this segment, leave a short status."

#define CLAY_FINAL_SUMMARY_PROMPT                                               \
  CLAY_FINAL_SUMMARY_MARKER                                                      \
  " The round budget is exhausted. Do not call tools. Report in plain text "    \
  "what you changed and verified, what is unfinished, and the exact next "      \
  "step."

void clay_commands_checkpoint(ClayCommands *commands, const char *label) {
  if (!commands->chat)
    return;
  char *checkpoints_dir = clay_chat_checkpoints_dir(commands->chat);
  if (!checkpoints_dir)
    return;
  char *workspace_dir = clay_term_cwd();
  clay_checkpoint_save(checkpoints_dir, workspace_dir, label);
  free(checkpoints_dir);
  free(workspace_dir);
}

/* Runs the user-configured auto-test command after a successful write/edit,
   confirmed once per session (not once per edit). Reuses shell_exec's own
   sandboxed execution - no new mechanism. Adds auto_test_* fields to
   `result` only when the command fails, so a passing edit's tool result
   stays as small as before. */
static void run_auto_test(ClayCommands *commands, ClayJson *result) {
  if (!commands->auto_test_command || !*commands->auto_test_command)
    return;
  if (!clay_json_bool_value(clay_json_object_get(result, "ok")))
    return;

  if (commands->auto_test_choice == CLAY_AUTO_TEST_DENIED)
    return;
  clay_live_block_settle(&commands->plan.block);
  if (commands->auto_test_choice == CLAY_AUTO_TEST_UNASKED) {
    clay_subagent_terminal_pause(commands);
    ClayStr question;
    clay_str_init(&question);
    clay_str_printf(
        &question,
        "Run the configured auto-test command after edits this session? $ %s",
        commands->auto_test_command);
    int allow = clay_app_confirm(commands->app, question.data, 1);
    clay_str_free(&question);
    commands->auto_test_choice =
        allow ? CLAY_AUTO_TEST_ALLOWED : CLAY_AUTO_TEST_DENIED;
    clay_subagent_terminal_resume(commands);
  }
  if (commands->auto_test_choice != CLAY_AUTO_TEST_ALLOWED)
    return;

  ClayTask *task =
      clay_app_task_start(commands->app, "$ %s", commands->auto_test_command);
  ClayStr output;
  clay_str_init(&output);
  char *workspace_dir = clay_term_cwd();
  char *scratch_dir = clay_chat_scratch_dir(commands->chat);
  ClaySandboxConfig sandbox = {
      .mode = commands->sandbox_mode,
      .shared = commands->sandbox_namespaces,
      .workspace_dir = workspace_dir,
      .scratch_dir = scratch_dir,
  };
  ClayExecResult exec = {0};
  int rc = clay_sandbox_exec(&sandbox, commands->auto_test_command, &output,
                             CLAY_SHELL_OUTPUT_LIMIT, NULL, &exec);
  int exit_code = exec.exit_code;
  free(workspace_dir);
  free(scratch_dir);

  clay_subagent_terminal_pause(commands);
  if (rc == 0 && exit_code == 0) {
    clay_app_task_success(commands->app, task, "passed");
  } else {
    clay_app_task_fail(commands->app, task, "exit %d", exit_code);
    clay_json_object_set(result, "auto_test_failed", clay_json_bool(1));
    clay_json_object_set(result, "auto_test_command",
                         clay_json_string(commands->auto_test_command));
    clay_json_object_set(result, "auto_test_output",
                         clay_json_string(output.data));
  }
  clay_str_free(&output);
  clay_subagent_terminal_resume(commands);
}

static ClayJson *denied_result(void) {
  ClayJson *result = clay_json_object();
  clay_json_object_set(result, "ok", clay_json_bool(0));
  clay_json_object_set(result, "error", clay_json_string("denied by the user"));
  return result;
}

static ClayJson *plan_blocked_result(const char *why) {
  ClayJson *result = clay_json_object();
  clay_json_object_set(result, "ok", clay_json_bool(0));
  ClayStr error;
  clay_str_init(&error);
  clay_str_printf(&error,
                  "blocked: clay is in Plan mode - %s. Describe the change "
                  "instead, or ask the user to "
                  "run /plan to switch to Act mode.",
                  why);
  clay_json_object_set(result, "error", clay_json_string(error.data));
  clay_str_free(&error);
  return result;
}

static ClayJson *read_tool_gated(const ClayJson *arguments, void *userdata) {
  const char *path =
      clay_json_string_value(clay_json_object_get(arguments, "path"));
  if (path && *path &&
      !clay_permissions_check(userdata, CLAY_PERMISSION_READ, "Read", path))
    return denied_result();
  return clay_fs_tool_read(arguments, userdata);
}

static ClayJson *glob_tool_gated(const ClayJson *arguments, void *userdata) {
  const char *pattern =
      clay_json_string_value(clay_json_object_get(arguments, "pattern"));
  if (pattern && *pattern &&
      !clay_permissions_check(userdata, CLAY_PERMISSION_READ,
                              "List files matching", pattern))
    return denied_result();
  return clay_fs_tool_glob(arguments, userdata);
}

static ClayJson *grep_tool_gated(const ClayJson *arguments, void *userdata) {
  const char *pattern =
      clay_json_string_value(clay_json_object_get(arguments, "pattern"));
  if (pattern && *pattern &&
      !clay_permissions_check(userdata, CLAY_PERMISSION_READ, "Search for",
                              pattern))
    return denied_result();
  return clay_fs_tool_grep(arguments, userdata);
}

static ClayJson *write_tool_checkpointed(const ClayJson *arguments,
                                         void *userdata) {
  ClayCommands *commands = userdata;
  pthread_mutex_lock(&commands->tool_lock);
  if (commands->mode == CLAY_MODE_PLAN) {
    pthread_mutex_unlock(&commands->tool_lock);
    return plan_blocked_result("writing files is disabled");
  }
  const char *path =
      clay_json_string_value(clay_json_object_get(arguments, "path"));
  if (path && *path &&
      !clay_permissions_check(userdata, CLAY_PERMISSION_EDIT, "Write", path)) {
    pthread_mutex_unlock(&commands->tool_lock);
    return denied_result();
  }
  ClayStr label;
  clay_str_init(&label);
  clay_str_printf(&label, "write: %s", path && *path ? path : "?");
  clay_commands_checkpoint(userdata, label.data);
  clay_commands_undo_prepare(userdata, path);
  clay_str_free(&label);
  ClayJson *result = clay_fs_tool_write(arguments, userdata);
  if (clay_json_bool_value(clay_json_object_get(result, "ok")))
    clay_commands_undo_commit(userdata);
  else
    clay_commands_undo_discard(userdata);
  run_auto_test(userdata, result);
  pthread_mutex_unlock(&commands->tool_lock);
  return result;
}

static ClayJson *edit_tool_checkpointed(const ClayJson *arguments,
                                        void *userdata) {
  ClayCommands *commands = userdata;
  pthread_mutex_lock(&commands->tool_lock);
  if (commands->mode == CLAY_MODE_PLAN) {
    pthread_mutex_unlock(&commands->tool_lock);
    return plan_blocked_result("editing files is disabled");
  }
  const char *path =
      clay_json_string_value(clay_json_object_get(arguments, "path"));
  if (path && *path &&
      !clay_permissions_check(userdata, CLAY_PERMISSION_EDIT, "Edit", path)) {
    pthread_mutex_unlock(&commands->tool_lock);
    return denied_result();
  }
  ClayStr label;
  clay_str_init(&label);
  clay_str_printf(&label, "edit: %s", path && *path ? path : "?");
  clay_commands_checkpoint(userdata, label.data);
  clay_commands_undo_prepare(userdata, path);
  clay_str_free(&label);
  ClayJson *result = clay_fs_tool_edit(arguments, userdata);
  if (clay_json_bool_value(clay_json_object_get(result, "ok")))
    clay_commands_undo_commit(userdata);
  else
    clay_commands_undo_discard(userdata);
  run_auto_test(userdata, result);
  pthread_mutex_unlock(&commands->tool_lock);
  return result;
}

typedef struct {
  ClayCommands *commands;
} ShellAuthorization;

static int blank_command(const char *text) {
  while (*text) {
    if (*text != ' ' && *text != '\t' && *text != '\n' && *text != '\r')
      return 0;
    text++;
  }
  return 1;
}

/* Tool results are model input, not terminal output. Remove CSI/OSC escape
   sequences leaked by terminal UI buffering around a fork. */
static void strip_terminal_escapes(ClayStr *text) {
  ClayStr clean;
  clay_str_init(&clean);
  for (size_t i = 0; i < text->len; i++) {
    unsigned char ch = (unsigned char)text->data[i];
    if (ch == 0x1b && i + 1 < text->len) {
      if (text->data[++i] == '[') {
        while (i + 1 < text->len) {
          unsigned char end = (unsigned char)text->data[++i];
          if (end >= 0x40 && end <= 0x7e) break;
        }
      } else if (text->data[i] == ']') {
        while (i + 1 < text->len) {
          unsigned char end = (unsigned char)text->data[++i];
          if (end == '\a' || (end == '\\' && i > 0 && text->data[i - 1] == 0x1b)) break;
        }
      }
      continue;
    }
    if (ch >= 0x20 || ch == '\n' || ch == '\t' || ch == '\r')
      clay_str_push_char(&clean, (char)ch);
  }
  clay_str_free(text);
  *text = clean;
}

static int authorize_shell_command(char *const argv[], void *user_data) {
  ShellAuthorization *authorization = user_data;
  ClayCommands *commands = authorization->commands;
  ClayStr detail;
  clay_str_init(&detail);
  for (size_t i = 0; argv[i]; i++)
    clay_str_printf(&detail, "%s%s", i ? " " : "", argv[i]);
  /* A shell AST tells us command boundaries, not the side effects of an
     arbitrary executable. Plan mode therefore permits only the curated
     read-only set; anything else needs Act mode and an explicit permission. */
  if (commands->mode == CLAY_MODE_PLAN &&
      !clay_permissions_is_safe_command(detail.data)) {
    clay_str_free(&detail);
    return 0;
  }
  ClayPermissionCategory category = clay_permissions_is_safe_command(detail.data)
                                       ? CLAY_PERMISSION_EXEC_SAFE
                                       : CLAY_PERMISSION_EXEC_ALL;
  int allowed = clay_permissions_check(commands, category, "Run", detail.data);
  clay_str_free(&detail);
  return allowed;
}

/* A command's output is read for its tail: a build's last lines, a test
   run's summary, the error at the end. When it fails, the head is where the
   invocation and the first error are, so a failure keeps both ends. Pure and
   byte-based, with one test of its own. */
void clay_commands_clip_output(const char *text, size_t limit, int keep_tail,
                               ClayStr *out) {
  clay_str_init(out);
  if (!text) return;
  size_t length = strlen(text);
  if (length <= limit) {
    clay_str_push_n(out, text, length);
    return;
  }
  if (!keep_tail) {
    /* Success: the summary or the last error is what the caller needs. */
    clay_str_printf(out, "... (%zu bytes total, showing the last %zu) ...\n",
                    length, limit);
    clay_str_push_n(out, text + (length - limit), limit);
    return;
  }
  size_t head = limit / 2, tail = limit - head;
  clay_str_push_n(out, text, head);
  clay_str_printf(out, "\n... (%zu bytes total, showing the first %zu and the "
                       "last %zu) ...\n",
                  length, head, tail);
  clay_str_push_n(out, text + (length - tail), tail);
}

static ClayJson *blank_command_result(void) {
  ClayJson *result = clay_json_object();
  clay_json_object_set(result, "ok", clay_json_bool(0));
  clay_json_object_set(result, "error",
                       clay_json_string("command is required"));
  return result;
}

/* Resolve a shell_exec cwd to two forms: an absolute host path for
   unleashed/Windows execution, and the sandbox-internal path (relative to
   /workspace, or "/scratch"). Returns 0 on success. Rejects absolute host
   paths, '..' escapes, symlinks out of the workspace, and paths that are not
   directories. The user-facing cwd is always relative to the workspace, with
   the reserved name "scratch" for the session scratch directory. */
static int resolve_shell_cwd(ClayCommands *commands, const char *cwd,
                             char **host_out, char **sandbox_out,
                             const char **error_out) {
  *host_out = NULL;
  *sandbox_out = NULL;
  *error_out = NULL;
  if (!cwd || !*cwd) return 0;
  char *workspace = clay_term_cwd();
  char *scratch = clay_chat_scratch_dir(commands->chat);
  int rc = -1;

  if (strcmp(cwd, "scratch") == 0 || strcmp(cwd, "/scratch") == 0) {
    if (scratch) {
      *host_out = strdup(scratch);
      *sandbox_out = strdup("/scratch");
      rc = 0;
    } else {
      *error_out = "scratch directory is unavailable";
    }
  } else if (cwd[0] == '/') {
    *error_out = "cwd must be a path inside the workspace (or \"scratch\")";
  } else {
    ClayStr resolved;
    if (clay_fs_resolve_workspace_path(workspace, cwd, &resolved) == 0) {
      struct stat st;
      if (stat(resolved.data, &st) == 0 && S_ISDIR(st.st_mode)) {
        *host_out = strdup(resolved.data);
        *sandbox_out = strdup(cwd);
        rc = 0;
      } else {
        *error_out = "cwd is not an existing directory in the workspace";
      }
      clay_str_free(&resolved);
    } else {
      *error_out = "cwd must stay inside the workspace";
    }
  }

  free(workspace);
  free(scratch);
  if (rc != 0) {
    free(*host_out);
    free(*sandbox_out);
    *host_out = NULL;
    *sandbox_out = NULL;
  }
  return rc;
}

/* Authorize, checkpoint and run one invocation. `output` accumulates the
   combined output; each call appends its own segment. Returns 0 when the
   command ran and exited cleanly, and fills `denied`/`blocked` when the tool
   must stop before running it. */
typedef enum {
  SHELL_STEP_RAN,        /* ran; see exit_code */
  SHELL_STEP_DENIED,
  SHELL_STEP_PLAN_BLOCKED,
  SHELL_STEP_FAILED_START,
} ShellStepStatus;

typedef struct {
  ShellStepStatus status;
  int exit_code;
  int timed_out;
  ClayStr *segment;      /* appended here, caller owns */
  ClayJson *denial;      /* owned denial/plan-blocked result, or NULL */
} ShellStep;

static ShellStep run_shell_step(ClayCommands *commands, const char *invocation,
                                int timeout_seconds, const char *host_cwd,
                                const char *sandbox_cwd, ClayStr *output) {
  ShellStep step = {SHELL_STEP_RAN, -1, 0, output, NULL};
  int integrated_shell = commands->use_integrated_shell &&
                         commands->sandbox_mode == CLAY_SANDBOX_MODE_SANDBOX;
#ifdef _WIN32
  integrated_shell = commands->use_integrated_shell;
#endif
  if (integrated_shell) {
    ShellAuthorization authorization = {commands};
    if (clay_shell_authorize(invocation, authorize_shell_command,
                             &authorization) != 0) {
      step.status = SHELL_STEP_DENIED;
      step.denial = denied_result();
      return step;
    }
  }
  if (!integrated_shell && commands->mode == CLAY_MODE_PLAN &&
      clay_permissions_is_mutating_command(invocation)) {
    step.status = SHELL_STEP_PLAN_BLOCKED;
    step.denial = plan_blocked_result("this command would mutate the workspace");
    return step;
  }
  if (!integrated_shell) {
    ClayPermissionCategory exec_category =
        clay_permissions_is_safe_command(invocation)
            ? CLAY_PERMISSION_EXEC_SAFE
            : CLAY_PERMISSION_EXEC_ALL;
    if (!clay_permissions_check(commands, exec_category, "Run", invocation)) {
      step.status = SHELL_STEP_DENIED;
      step.denial = denied_result();
      return step;
    }
  }
  clay_commands_checkpoint(commands, invocation);

  char *workspace_dir = clay_term_cwd();
  char *scratch_dir = clay_chat_scratch_dir(commands->chat);
  size_t readonly_mount_count = 0;
  char **readonly_mounts = clay_config_sandbox_readonly_mounts(&readonly_mount_count);
  ClaySandboxConfig sandbox = {
      .mode = commands->sandbox_mode,
      .shared = commands->sandbox_namespaces,
      .workspace_dir = workspace_dir,
      .scratch_dir = scratch_dir,
      .use_integrated_shell = integrated_shell,
      .readonly_mounts = (const char *const *)readonly_mounts,
      .readonly_mount_count = readonly_mount_count,
      .cwd = sandbox_cwd,
  };
  ClayExecOptions options = {0};
  options.timeout_seconds = timeout_seconds;
  options.cwd = host_cwd;
  ClayExecResult exec = {0};
  ClayStr segment;
  clay_str_init(&segment);
  int rc = clay_sandbox_exec(&sandbox, invocation, &segment,
                             CLAY_SHELL_CAPTURE_LIMIT, &options, &exec);
  step.exit_code = exec.exit_code;
  step.timed_out = exec.timed_out;
  if (rc != 0) step.status = SHELL_STEP_FAILED_START;
  strip_terminal_escapes(&segment);
  clay_str_push_n(output, segment.data, segment.len);
  clay_str_free(&segment);
  free(workspace_dir);
  free(scratch_dir);
  for (size_t i = 0; i < readonly_mount_count; i++) free(readonly_mounts[i]);
  free(readonly_mounts);
  return step;
}

static ClayJson *shell_exec_tool(const ClayJson *arguments, void *userdata) {
  ClayCommands *commands = userdata;
  /* A command can change anything; parallel subagents take turns. */
  pthread_mutex_lock(&commands->tool_lock);
  ClayJson *commands_arg = clay_json_object_get(arguments, "commands");
  const char *command =
      clay_json_string_value(clay_json_object_get(arguments, "command"));
  const char *args =
      clay_json_string_value(clay_json_object_get(arguments, "args"));
  int batch = commands_arg && clay_json_type(commands_arg) == CLAY_JSON_ARRAY;
  ClayJson *result = clay_json_object();

  if (batch && (*command || *args)) {
    clay_json_object_set(result, "ok", clay_json_bool(0));
    clay_json_object_set(result, "error",
                         clay_json_string("commands cannot be combined with command/args"));
    pthread_mutex_unlock(&commands->tool_lock);
    return result;
  }
  size_t batch_count = batch ? clay_json_array_count(commands_arg) : 0;
  if (!batch && (!*command || blank_command(command))) {
    clay_json_free(result);
    result = blank_command_result();
    pthread_mutex_unlock(&commands->tool_lock);
    return result;
  }
  if (batch && batch_count == 0) {
    clay_json_object_set(result, "ok", clay_json_bool(0));
    clay_json_object_set(result, "error",
                         clay_json_string("commands must not be empty"));
    pthread_mutex_unlock(&commands->tool_lock);
    return result;
  }

  const char *cwd_arg =
      clay_json_string_value(clay_json_object_get(arguments, "cwd"));
  char *host_cwd = NULL, *sandbox_cwd = NULL;
  const char *cwd_error = NULL;
  if (resolve_shell_cwd(commands, cwd_arg, &host_cwd, &sandbox_cwd,
                        &cwd_error) != 0) {
    clay_json_object_set(result, "ok", clay_json_bool(0));
    clay_json_object_set(result, "error", clay_json_string(cwd_error));
    pthread_mutex_unlock(&commands->tool_lock);
    return result;
  }

  int timeout_seconds =
      (int)clay_json_number_value(clay_json_object_get(arguments, "timeout_seconds"));
  int continue_on_error =
      clay_json_bool_value(clay_json_object_get(arguments, "continue_on_error"));
  ClayStr output;
  clay_str_init(&output);
  ClayStr commands_label;
  clay_str_init(&commands_label);
  ClayJson *invocations = clay_json_array();
  if (batch) {
    for (size_t i = 0; i < batch_count; i++) {
      const char *text =
          clay_json_string_value(clay_json_array_get(commands_arg, i));
      if (!text || !*text || blank_command(text)) {
        clay_json_free(invocations);
        clay_str_free(&output);
        clay_str_free(&commands_label);
        free(host_cwd);
        free(sandbox_cwd);
        clay_json_object_set(result, "ok", clay_json_bool(0));
        clay_json_object_set(result, "error",
                             clay_json_string("each command must be a non-empty string"));
        pthread_mutex_unlock(&commands->tool_lock);
        return result;
      }
      clay_json_array_push(invocations, clay_json_string(text));
      if (i) clay_str_push(&commands_label, "\n---\n");
      clay_str_push(&commands_label, text);
    }
  } else {
    ClayStr invocation;
    clay_str_init(&invocation);
    clay_str_push(&invocation, command);
    if (*args) clay_str_printf(&invocation, " %s", args);
    clay_json_array_push(invocations, clay_json_string(invocation.data));
    clay_str_push(&commands_label, invocation.data);
    clay_str_free(&invocation);
  }

  int ok = 1;
  int any_timed_out = 0;
  int failed_start = 0;
  int exit_code = 0;
  const char *error = NULL;
  ClayJson *per_command = clay_json_array();
  size_t ran = 0;
  for (size_t i = 0; i < batch_count || (!batch && i == 0); i++) {
    const char *invocation =
        clay_json_string_value(clay_json_array_get(invocations, i));
    ClayStr segment;
    clay_str_init(&segment);
    ShellStep step = run_shell_step(commands, invocation, timeout_seconds,
                                    host_cwd, sandbox_cwd, &segment);
    /* run_shell_step appends into `segment`; move it into the combined buffer
       with an explicit segment header so results stay readable. */
    ClayStr prefixed;
    clay_str_init(&prefixed);
    if (batch) clay_str_printf(&prefixed, "[%zu] %s\n", i + 1, invocation);
    clay_str_push_n(&prefixed, segment.data, segment.len);
    clay_str_push_n(&output, prefixed.data, prefixed.len);
    clay_str_free(&prefixed);
    clay_str_free(&segment);

    ClayJson *entry = clay_json_object();
    clay_json_object_set(entry, "command", clay_json_string(invocation));
    clay_json_object_set(entry, "exit_code", clay_json_number(step.exit_code));
    if (step.status == SHELL_STEP_DENIED || step.status == SHELL_STEP_PLAN_BLOCKED) {
      /* Preserve the established denial/plan-block result for the model. */
      error = clay_json_string_value(clay_json_object_get(step.denial, "error"));
      ok = 0;
      clay_str_free(&segment);
      clay_str_free(&prefixed);
      clay_str_free(&output);
      clay_str_free(&commands_label);
      clay_json_free(invocations);
      free(host_cwd);
      free(sandbox_cwd);
      if (batch) {
        clay_json_free(entry);
        clay_json_array_push(per_command, step.denial);
        clay_json_object_set(result, "command", clay_json_string(commands_label.data));
        clay_json_object_set(result, "ok", clay_json_bool(0));
        clay_json_object_set(result, "error", clay_json_string(error));
        clay_json_object_set(result, "results", per_command);
        clay_json_object_set(result, "output", clay_json_string(""));
        clay_json_object_set(result, "output_truncated", clay_json_bool(0));
        clay_json_object_set(result, "commands_run", clay_json_number(ran));
        pthread_mutex_unlock(&commands->tool_lock);
        return result;
      }
      clay_json_free(entry);
      clay_json_free(result);
      clay_json_free(per_command);
      pthread_mutex_unlock(&commands->tool_lock);
      return step.denial;
    }
    if (step.status == SHELL_STEP_FAILED_START) {
      error = "failed to start command";
      failed_start = 1;
      clay_json_object_set(entry, "error", clay_json_string(error));
    }
    if (step.timed_out) {
      any_timed_out = 1;
      error = "timed out and was killed; raise timeout_seconds for a slow one-shot command, or use task_run";
      clay_json_object_set(entry, "error", clay_json_string(error));
    }
    if (step.exit_code != 0 || step.status == SHELL_STEP_FAILED_START) ok = 0;
    ran++;
    exit_code = step.exit_code;
    clay_json_array_push(per_command, entry);
    if (!continue_on_error && (step.exit_code != 0 || step.status != SHELL_STEP_RAN)) break;
  }

  clay_json_object_set(result, "command", clay_json_string(commands_label.data));
  clay_json_object_set(result, "ok", clay_json_bool(ok));
  clay_json_object_set(result, "exit_code", clay_json_number(exit_code));
  clay_json_object_set(result, "commands_run", clay_json_number(ran));
  if (batch) clay_json_object_set(result, "results", per_command);
  else clay_json_free(per_command);

  if (output.len > CLAY_SHELL_OUTPUT_LIMIT) {
    char *scratch_path =
        clay_chat_dump_scratch(commands->chat, "shell", output.data);
    ClayStr preview;
    clay_commands_clip_output(output.data, CLAY_SHELL_OUTPUT_LIMIT,
                              !ok, &preview);
    if (scratch_path)
      clay_str_printf(&preview, "\n... (%zu bytes total, full output at %s)",
                      output.len, scratch_path);
    else
      clay_str_push(&preview, "\n... (truncated)");
    clay_json_object_set(result, "output", clay_json_string(preview.data));
    clay_json_object_set(result, "output_truncated", clay_json_bool(1));
    if (scratch_path)
      clay_json_object_set(result, "scratch_path",
                           clay_json_string(scratch_path));
    clay_str_free(&preview);
    free(scratch_path);
  } else {
    clay_json_object_set(result, "output", clay_json_string(output.data));
    clay_json_object_set(result, "output_truncated", clay_json_bool(0));
  }
  if (error) clay_json_object_set(result, "error", clay_json_string(error));
  if (any_timed_out)
    clay_json_object_set(result, "timed_out", clay_json_bool(1));
  if (failed_start && !error)
    clay_json_object_set(result, "error",
                         clay_json_string("failed to start command"));

  clay_str_free(&output);
  clay_str_free(&commands_label);
  clay_json_free(invocations);
  free(host_cwd);
  free(sandbox_cwd);
  pthread_mutex_unlock(&commands->tool_lock);
  return result;
}

static ClayJson *memory_save_tool(const ClayJson *arguments, void *userdata) {
  (void)userdata;
  const char *slug =
      clay_json_string_value(clay_json_object_get(arguments, "slug"));
  const char *type =
      clay_json_string_value(clay_json_object_get(arguments, "type"));
  const char *summary =
      clay_json_string_value(clay_json_object_get(arguments, "summary"));
  const char *content =
      clay_json_string_value(clay_json_object_get(arguments, "content"));
  ClayJson *result = clay_json_object();
  if (!clay_memory_valid_slug(slug)) {
    clay_json_object_set(result, "ok", clay_json_bool(0));
    clay_json_object_set(
        result, "error",
        clay_json_string("slug must be lowercase letters, digits, and hyphens, "
                         "up to 64 chars"));
    return result;
  }
  int rc = clay_memory_write(slug, type, summary, content);
  clay_json_object_set(result, "ok", clay_json_bool(rc == 0));
  if (rc != 0)
    clay_json_object_set(result, "error",
                         clay_json_string("failed to write memory entry"));
  return result;
}

static ClayJson *memory_save_schema(void) {
  ClayJson *slug = clay_json_object();
  clay_json_object_set(slug, "type", clay_json_string("string"));
  clay_json_object_set(
      slug, "description",
      clay_json_string("Short lowercase id (e.g. \"auth-compliance\"). "
                       "Reuse an existing one to overwrite it."));
  ClayJson *type = clay_json_object();
  clay_json_object_set(type, "type", clay_json_string("string"));
  clay_json_object_set(
      type, "description",
      clay_json_string("One word for the kind of memory, e.g. \"decision\", "
                       "\"bug-fix\", \"preference\"."));
  ClayJson *summary = clay_json_object();
  clay_json_object_set(summary, "type", clay_json_string("string"));
  clay_json_object_set(
      summary, "description",
      clay_json_string("One line for the index, enough to judge relevance "
                       "without opening the entry."));
  ClayJson *content = clay_json_object();
  clay_json_object_set(content, "type", clay_json_string("string"));
  clay_json_object_set(
      content, "description",
      clay_json_string(
          "The full memory: what happened, why it matters, anything learned."));
  ClayJson *properties = clay_json_object();
  clay_json_object_set(properties, "slug", slug);
  clay_json_object_set(properties, "type", type);
  clay_json_object_set(properties, "summary", summary);
  clay_json_object_set(properties, "content", content);
  ClayJson *required = clay_json_array();
  clay_json_array_push(required, clay_json_string("slug"));
  clay_json_array_push(required, clay_json_string("summary"));
  clay_json_array_push(required, clay_json_string("content"));
  ClayJson *schema = clay_json_object();
  clay_json_object_set(schema, "type", clay_json_string("object"));
  clay_json_object_set(schema, "properties", properties);
  clay_json_object_set(schema, "required", required);
  clay_json_object_set(schema, "additionalProperties", clay_json_bool(0));
  return schema;
}

static ClayJson *memory_read_tool(const ClayJson *arguments, void *userdata) {
  (void)userdata;
  const char *slug =
      clay_json_string_value(clay_json_object_get(arguments, "slug"));
  ClayJson *result = clay_json_object();
  char *content = clay_memory_read(slug);
  if (!content) {
    clay_json_object_set(result, "ok", clay_json_bool(0));
    clay_json_object_set(result, "error",
                         clay_json_string("no memory entry with that slug"));
    return result;
  }
  clay_json_object_set(result, "ok", clay_json_bool(1));
  clay_json_object_set(result, "content", clay_json_string(content));
  free(content);
  return result;
}

static ClayJson *memory_read_schema(void) {
  ClayJson *slug = clay_json_object();
  clay_json_object_set(slug, "type", clay_json_string("string"));
  clay_json_object_set(
      slug, "description",
      clay_json_string("Slug from the memory index in your system prompt."));
  ClayJson *properties = clay_json_object();
  clay_json_object_set(properties, "slug", slug);
  ClayJson *required = clay_json_array();
  clay_json_array_push(required, clay_json_string("slug"));
  ClayJson *schema = clay_json_object();
  clay_json_object_set(schema, "type", clay_json_string("object"));
  clay_json_object_set(schema, "properties", properties);
  clay_json_object_set(schema, "required", required);
  clay_json_object_set(schema, "additionalProperties", clay_json_bool(0));
  return schema;
}

static ClayJson *remember_tool(const ClayJson *arguments, void *userdata) {
  ClayCommands *commands = userdata;
  const char *content =
      clay_json_string_value(clay_json_object_get(arguments, "content"));
  int rc = clay_chat_set_notes(commands->chat, content);
  ClayJson *result = clay_json_object();
  clay_json_object_set(result, "ok", clay_json_bool(rc == 0));
  if (rc != 0)
    clay_json_object_set(result, "error",
                         clay_json_string("failed to save notes"));
  return result;
}

static ClayJson *remember_schema(void) {
  ClayJson *content = clay_json_object();
  clay_json_object_set(content, "type", clay_json_string("string"));
  clay_json_object_set(
      content, "description",
      clay_json_string(
          "Full replacement for this chat's scratchpad - rewrite everything "
          "still relevant, not "
          "just what changed. Shown alongside this conversation every turn."));
  ClayJson *properties = clay_json_object();
  clay_json_object_set(properties, "content", content);
  ClayJson *required = clay_json_array();
  clay_json_array_push(required, clay_json_string("content"));
  ClayJson *schema = clay_json_object();
  clay_json_object_set(schema, "type", clay_json_string("object"));
  clay_json_object_set(schema, "properties", properties);
  clay_json_object_set(schema, "required", required);
  clay_json_object_set(schema, "additionalProperties", clay_json_bool(0));
  return schema;
}

static ClayJson *skill_tool(const ClayJson *arguments, void *userdata) {
  (void)userdata;
  const char *name =
      clay_json_string_value(clay_json_object_get(arguments, "name"));
  ClayJson *result = clay_json_object();
  char *content = clay_skill_read(name);
  if (!content) {
    clay_json_object_set(result, "ok", clay_json_bool(0));
    clay_json_object_set(result, "error",
                         clay_json_string("no enabled skill with that name"));
    return result;
  }
  clay_json_object_set(result, "ok", clay_json_bool(1));
  clay_json_object_set(result, "content", clay_json_string(content));
  free(content);
  return result;
}

static ClayJson *skill_schema(void) {
  ClayJson *name = clay_json_object();
  clay_json_object_set(name, "type", clay_json_string("string"));
  clay_json_object_set(
      name, "description",
      clay_json_string("Name from the skill index in your system prompt."));
  ClayJson *properties = clay_json_object();
  clay_json_object_set(properties, "name", name);
  ClayJson *required = clay_json_array();
  clay_json_array_push(required, clay_json_string("name"));
  ClayJson *schema = clay_json_object();
  clay_json_object_set(schema, "type", clay_json_string("object"));
  clay_json_object_set(schema, "properties", properties);
  clay_json_object_set(schema, "required", required);
  clay_json_object_set(schema, "additionalProperties", clay_json_bool(0));
  return schema;
}

static ClayJson *ask_user_error(const char *message) {
  ClayJson *result = clay_json_object();
  clay_json_object_set(result, "ok", clay_json_bool(0));
  clay_json_object_set(result, "error", clay_json_string(message));
  return result;
}

/* Asks the user one question through the same picker widget /permissions
   uses, and hands the answer back to the model in the same turn. */
ClayJson *ask_user_tool(const ClayJson *arguments, void *userdata) {
  ClayCommands *commands = userdata;
  const char *question =
      clay_json_string_value(clay_json_object_get(arguments, "question"));
  if (!*question)
    return ask_user_error("question is required");

  const ClayJson *options = clay_json_object_get(arguments, "options");
  size_t count = clay_json_array_count(options);
  if (count > CLAY_ASK_USER_MAX_OPTIONS)
    return ask_user_error(
        "at most 6 options; ask a narrower question instead");

  const ClayJson *allow = clay_json_object_get(arguments, "allow_custom");
  int allow_custom = allow ? clay_json_bool_value(allow) : 1;
  if (count == 0)
    allow_custom = 1;

  ClayChoice choices[CLAY_ASK_USER_MAX_OPTIONS];
  for (size_t i = 0; i < count; i++) {
    const ClayJson *option = clay_json_array_get(options, i);
    const char *label =
        clay_json_string_value(clay_json_object_get(option, "label"));
    const char *desc =
        clay_json_string_value(clay_json_object_get(option, "description"));
    if (!*label)
      return ask_user_error("every option needs a non-empty label");
    choices[i].title = label;
    choices[i].desc = *desc ? desc : NULL;
  }

  if (!clay_term_is_interactive())
    return ask_user_error("this session has no interactive terminal, so the "
                          "user cannot answer: pick the most reasonable "
                          "option, state the assumption you made, and "
                          "continue");

  clay_live_block_settle(&commands->plan.block);
  clay_term_notify("Clay needs an answer", question);
  char *custom = NULL;
  int index = clay_app_choice(commands->app, question, choices, (int)count,
                              allow_custom, &custom);
  const char *answer =
      index >= 0 && index < (int)count ? choices[index].title : custom;
  if (!answer || !*answer) {
    free(custom);
    return ask_user_error("the user dismissed the question without answering");
  }

  ClayJson *result = clay_json_object();
  clay_json_object_set(result, "ok", clay_json_bool(1));
  clay_json_object_set(result, "answer", clay_json_string(answer));
  clay_json_object_set(result, "output", clay_json_string(answer));
  if (index >= 0)
    clay_json_object_set(result, "selected_index", clay_json_number(index));
  free(custom);
  return result;
}

ClayJson *ask_user_schema(void) {
  ClayJson *question = clay_json_object();
  clay_json_object_set(question, "type", clay_json_string("string"));
  clay_json_object_set(
      question, "description",
      clay_json_string("One focused question, in the user's own terms."));

  ClayJson *label = clay_json_object();
  clay_json_object_set(label, "type", clay_json_string("string"));
  clay_json_object_set(label, "description",
                       clay_json_string("The answer itself, a few words."));
  ClayJson *description = clay_json_object();
  clay_json_object_set(description, "type", clay_json_string("string"));
  clay_json_object_set(
      description, "description",
      clay_json_string("Optional one-line note on what picking this means."));
  ClayJson *option_properties = clay_json_object();
  clay_json_object_set(option_properties, "label", label);
  clay_json_object_set(option_properties, "description", description);
  ClayJson *option_required = clay_json_array();
  clay_json_array_push(option_required, clay_json_string("label"));
  ClayJson *option = clay_json_object();
  clay_json_object_set(option, "type", clay_json_string("object"));
  clay_json_object_set(option, "properties", option_properties);
  clay_json_object_set(option, "required", option_required);

  ClayJson *options = clay_json_object();
  clay_json_object_set(options, "type", clay_json_string("array"));
  clay_json_object_set(options, "items", option);
  clay_json_object_set(
      options, "description",
      clay_json_string("Two to four concrete answers."));

  ClayJson *allow_custom = clay_json_object();
  clay_json_object_set(allow_custom, "type", clay_json_string("boolean"));
  clay_json_object_set(
      allow_custom, "description",
      clay_json_string("Offer a \"Type your own...\" row too. Default true; "
                       "set false only when the options are exhaustive."));

  ClayJson *properties = clay_json_object();
  clay_json_object_set(properties, "question", question);
  clay_json_object_set(properties, "options", options);
  clay_json_object_set(properties, "allow_custom", allow_custom);
  ClayJson *required = clay_json_array();
  clay_json_array_push(required, clay_json_string("question"));
  ClayJson *schema = clay_json_object();
  clay_json_object_set(schema, "type", clay_json_string("object"));
  clay_json_object_set(schema, "properties", properties);
  clay_json_object_set(schema, "required", required);
  clay_json_object_set(schema, "additionalProperties", clay_json_bool(0));
  return schema;
}

static int valid_todo_status(const char *status) {
  return strcmp(status, "pending") == 0 || strcmp(status, "in_progress") == 0 ||
         strcmp(status, "completed") == 0 || strcmp(status, "failed") == 0 ||
         strcmp(status, "skipped") == 0;
}

static int todo_is_open(const ClayTodoItem *item) {
  return strcmp(item->status, "pending") == 0 ||
         strcmp(item->status, "in_progress") == 0;
}

static int plan_is_finished(ClayPlan *plan) {
  if (plan->todos.count == 0) return 0;
  for (size_t i = 0; i < plan->todos.count; i++) {
    ClayTodoItem *item = clay_array_get(&plan->todos, i);
    if (todo_is_open(item)) return 0;
  }
  return 1;
}

static int plan_has_step(ClayPlan *plan, const char *content) {
  for (size_t i = 0; i < plan->todos.count; i++) {
    ClayTodoItem *item = clay_array_get(&plan->todos, i);
    if (strcmp(item->content, content) == 0) return 1;
  }
  return 0;
}

static int items_have_open_step(ClayArray *items) {
  for (size_t i = 0; i < items->count; i++) {
    ClayTodoItem *item = clay_array_get(items, i);
    if (todo_is_open(item)) return 1;
  }
  return 0;
}

/* A todowrite call usually resends the same plan with a step moved. A list
   that shares no step with the old one, or that starts work again after the
   old plan finished, is a new plan and gets a fresh heading. */
static int starts_new_plan(ClayPlan *plan, ClayArray *items) {
  if (plan->todos.count == 0) return 1;
  int shares = 0;
  for (size_t i = 0; i < items->count; i++) {
    ClayTodoItem *item = clay_array_get(items, i);
    if (plan_has_step(plan, item->content)) {
      shares = 1;
      break;
    }
  }
  return !shares || (plan_is_finished(plan) && items_have_open_step(items));
}

ClayJson *todowrite_tool(const ClayJson *arguments, void *userdata) {
  ClayPlan *plan = userdata;
  const ClayJson *todos = clay_json_object_get(arguments, "todos");
  ClayJson *result = clay_json_object();
  if (clay_json_type(todos) != CLAY_JSON_ARRAY) {
    clay_json_object_set(result, "ok", clay_json_bool(0));
    clay_json_object_set(result, "error",
                         clay_json_string("todos must be an array"));
    return result;
  }

  ClayArray items;
  clay_array_init(&items, sizeof(ClayTodoItem));
  for (size_t i = 0; i < clay_json_array_count(todos); i++) {
    ClayJson *entry = clay_json_array_get(todos, i);
    const char *content =
        clay_json_string_value(clay_json_object_get(entry, "content"));
    const char *status =
        clay_json_string_value(clay_json_object_get(entry, "status"));
    if (!content || !*content || !status || !valid_todo_status(status)) {
      for (size_t j = 0; j < items.count; j++) {
        ClayTodoItem *item = clay_array_get(&items, j);
        free(item->content);
        free(item->status);
        free(item->detail);
      }
      clay_array_free(&items);
      clay_json_object_set(result, "ok", clay_json_bool(0));
      clay_json_object_set(
          result, "error",
          clay_json_string("each todo needs non-empty content and status "
                           "pending/in_progress/completed/failed/skipped"));
      return result;
    }
    /* Only a step that stays running keeps its recent tool activity. */
    char *detail = NULL;
    if (strcmp(status, "in_progress") == 0) {
      for (size_t j = 0; j < plan->todos.count; j++) {
        const ClayTodoItem *previous = clay_array_get(&plan->todos, j);
        if (previous->detail && strcmp(previous->status, "in_progress") == 0 &&
            strcmp(previous->content, content) == 0) {
          detail = strdup(previous->detail);
          break;
        }
      }
    }
    ClayTodoItem item = {strdup(content), strdup(status), detail};
    clay_array_push_val(&items, &item);
  }

  int new_plan = starts_new_plan(plan, &items);
  const char *title = clay_json_string_value(clay_json_object_get(arguments, "title"));
  if (new_plan) {
    clay_plan_clear(plan);
    /* Nothing in a new plan was drawn yet, even if it reuses a step name. */
    for (size_t i = 0; i < items.count; i++) {
      ClayTodoItem *item = clay_array_get(&items, i);
      free(item->detail);
      item->detail = NULL;
    }
    if (title && *title) plan->title = strdup(title);
  } else {
    clay_plan_clear_steps(plan);
    if (title && *title) {
      free(plan->title);
      plan->title = strdup(title);
    }
  }
  clay_array_free(&plan->todos);
  plan->todos = items;

  ClayStr output;
  clay_str_init(&output);
  for (size_t i = 0; i < plan->todos.count; i++) {
    ClayTodoItem *item = clay_array_get(&plan->todos, i);
    const char *box = strcmp(item->status, "completed") == 0   ? CLAY_ICON_CHECK
                      : strcmp(item->status, "in_progress") == 0
                          ? CLAY_ICON_ARROW
                      : strcmp(item->status, "failed") == 0 ? CLAY_ICON_CROSS
                                                            : CLAY_ICON_DOT;
    clay_str_printf(&output, "[%s] %s\n", box, item->content);
  }
  clay_json_object_set(result, "ok", clay_json_bool(1));
  clay_json_object_set(result, "output", clay_json_string(output.data));
  clay_json_object_set(result, "output_truncated", clay_json_bool(0));
  clay_str_free(&output);
  return result;
}

ClayJson *todowrite_schema(void) {
  ClayJson *title = clay_json_object();
  clay_json_object_set(title, "type", clay_json_string("string"));
  clay_json_object_set(title, "description",
                       clay_json_string("Plan heading."));
  ClayJson *content = clay_json_object();
  clay_json_object_set(content, "type", clay_json_string("string"));
  clay_json_object_set(content, "description",
                       clay_json_string("One task, imperative."));
  ClayJson *status = clay_json_object();
  clay_json_object_set(status, "type", clay_json_string("string"));
  ClayJson *status_enum = clay_json_array();
  clay_json_array_push(status_enum, clay_json_string("pending"));
  clay_json_array_push(status_enum, clay_json_string("in_progress"));
  clay_json_array_push(status_enum, clay_json_string("completed"));
  clay_json_array_push(status_enum, clay_json_string("failed"));
  clay_json_array_push(status_enum, clay_json_string("skipped"));
  clay_json_object_set(status, "enum", status_enum);
  ClayJson *item_properties = clay_json_object();
  clay_json_object_set(item_properties, "content", content);
  clay_json_object_set(item_properties, "status", status);
  ClayJson *item_required = clay_json_array();
  clay_json_array_push(item_required, clay_json_string("content"));
  clay_json_array_push(item_required, clay_json_string("status"));
  ClayJson *item_schema = clay_json_object();
  clay_json_object_set(item_schema, "type", clay_json_string("object"));
  clay_json_object_set(item_schema, "properties", item_properties);
  clay_json_object_set(item_schema, "required", item_required);
  clay_json_object_set(item_schema, "additionalProperties", clay_json_bool(0));

  ClayJson *todos = clay_json_object();
  clay_json_object_set(todos, "type", clay_json_string("array"));
  clay_json_object_set(todos, "items", item_schema);
  clay_json_object_set(
      todos, "description",
      clay_json_string("Resend every task."));
  ClayJson *properties = clay_json_object();
  clay_json_object_set(properties, "title", title);
  clay_json_object_set(properties, "todos", todos);
  ClayJson *required = clay_json_array();
  clay_json_array_push(required, clay_json_string("todos"));
  ClayJson *schema = clay_json_object();
  clay_json_object_set(schema, "type", clay_json_string("object"));
  clay_json_object_set(schema, "properties", properties);
  clay_json_object_set(schema, "required", required);
  clay_json_object_set(schema, "additionalProperties", clay_json_bool(0));
  return schema;
}

static ClayJson *shell_exec_schema(void) {
  ClayJson *command = clay_json_object();
  clay_json_object_set(command, "type", clay_json_string("string"));
  clay_json_object_set(command, "description",
                       clay_json_string("Program or shell command. Exclusive with commands."));
  ClayJson *args = clay_json_object();
  clay_json_object_set(args, "type", clay_json_string("string"));
  clay_json_object_set(
      args, "description",
      clay_json_string("Optional command arguments, including shell quoting."));
  ClayJson *commands = clay_json_object();
  ClayJson *item = clay_json_object();
  clay_json_object_set(item, "type", clay_json_string("string"));
  clay_json_object_set(commands, "type", clay_json_string("array"));
  clay_json_object_set(commands, "items", item);
  clay_json_object_set(
      commands, "description",
      clay_json_string("Commands to run in order; each gets its own output and check. Exclusive with command/args."));
  ClayJson *cwd = clay_json_object();
  clay_json_object_set(cwd, "type", clay_json_string("string"));
  clay_json_object_set(
      cwd, "description",
      clay_json_string("Working directory relative to workspace, or \"scratch\". Stays inside workspace."));
  ClayJson *continue_on_error = clay_json_object();
  clay_json_object_set(continue_on_error, "type", clay_json_string("boolean"));
  clay_json_object_set(
      continue_on_error, "description",
      clay_json_string("With commands: keep running after a failure (default false)."));
  ClayJson *timeout = clay_json_object();
  clay_json_object_set(timeout, "type", clay_json_string("number"));
  clay_json_object_set(
      timeout, "description",
      clay_json_string("Seconds to wait before the command is killed "
                       "(default 120, max 3600)."));
  ClayJson *properties = clay_json_object();
  clay_json_object_set(properties, "command", command);
  clay_json_object_set(properties, "args", args);
  clay_json_object_set(properties, "commands", commands);
  clay_json_object_set(properties, "cwd", cwd);
  clay_json_object_set(properties, "continue_on_error", continue_on_error);
  clay_json_object_set(properties, "timeout_seconds", timeout);
  ClayJson *schema = clay_json_object();
  clay_json_object_set(schema, "type", clay_json_string("object"));
  clay_json_object_set(schema, "properties", properties);
  clay_json_object_set(schema, "additionalProperties", clay_json_bool(0));
  return schema;
}

static void hide_status(ClayConversationStream *stream) {
  if (!stream->status_visible)
    return;
  clay_below_set_editing(0);
  clay_below_finish();
  stream->status_visible = 0;
}

/* How the turn ended, for the closing status row. */
typedef enum {
  CLAY_TURN_DONE,      /* rc == 0 */
  CLAY_TURN_FAILED,    /* provider or network error, or the user aborted */
  CLAY_TURN_PAUSED,    /* ran out of rounds with the job still open */
} ClayTurnOutcome;

static void set_status(ClayPlan *plan, double seconds, size_t tool_calls,
                       ClayTurnOutcome outcome) {
  size_t total = plan->todos.count, done = 0, failed = 0, skipped = 0;
  for (size_t i = 0; i < total; i++) {
    const ClayTodoItem *item = clay_array_get(&plan->todos, i);
    if (strcmp(item->status, "completed") == 0)
      done++;
    else if (strcmp(item->status, "failed") == 0)
      failed++;
    else if (strcmp(item->status, "skipped") == 0)
      skipped++;
  }
  /* A failed step makes the whole turn a failure, like neo's "Finished with
     issues"; a paused turn is unfinished, not failed, and carries no counts.
     The success icon comes from the below module's FINISHED state; the
     failure one is part of the text, since no state draws a cross. */
  int success = outcome == CLAY_TURN_PAUSED ||
                (outcome == CLAY_TURN_DONE && done == total);
  const char *color = success ? CLAY_GREEN : CLAY_RED;
  /* Segments are joined by " · " so no combination leaves a dangling one. */
  ClayStr text;
  clay_str_init(&text);
  int first = 1;
  if (outcome == CLAY_TURN_PAUSED) {
    clay_str_printf(&text, "%sPaused · reply to continue%s", clay_color(color),
                    clay_color(CLAY_RESET));
    first = 0;
  } else {
    if (!success)
      clay_str_printf(&text, "%s%s%s ", clay_color(CLAY_RED), CLAY_ICON_CROSS,
                      clay_color(CLAY_RESET));
    if (total > 0)
      clay_str_printf(&text, "%s%s%s ", clay_color(color),
                      done == total ? "Done" : "Finished with issues",
                      clay_color(CLAY_RESET));
  }
  if (tool_calls > 0) {
    if (!first) clay_str_push(&text, " · ");
    first = 0;
    clay_str_printf(&text, "%s%zu tool%s%s", clay_color(CLAY_GRAY), tool_calls,
                    tool_calls == 1 ? "" : "s", clay_color(CLAY_RESET));
  }
  if (total > 0 && outcome != CLAY_TURN_PAUSED) {
    if (!first) clay_str_push(&text, " · ");
    first = 0;
    clay_str_printf(&text, "%s%zu/%zu%s", clay_color(CLAY_GRAY), done, total,
                    clay_color(CLAY_RESET));
    if (failed) clay_str_printf(&text, " · %zu failed", failed);
    if (skipped) clay_str_printf(&text, " · %zu skipped", skipped);
  }
  if (!first) clay_str_push(&text, " · ");
  clay_str_printf(&text, "%s%.1fs%s", clay_color(color), seconds,
                  clay_color(CLAY_RESET));
  clay_below_set_text("status", text.data);
  clay_below_stop_elapsed("status");
  clay_below_set_state("status",
                       success ? CLAY_BELOW_FINISHED : CLAY_BELOW_NONE);
  clay_below_set_enabled("status", 1);
  clay_str_free(&text);
}

static void collapse_thinking(ClayConversationStream *stream) {
  if (!stream->thinking_output_started)
    return;
  /* Hand the pinned row back before clay_thinking_finish rewrites the block:
     its row math assumes nothing of ours sits underneath. Hidden reasoning
     never took the row, so the status stays pinned. */
  if (stream->status_visible && clay_thinking_visible()) {
    clay_below_status_release();
    stream->status_visible = 0;
  }
  clay_thinking_finish(stream->thinking_seconds);
  if (clay_thinking_visible())
    clay_live_block_advance(&stream->commands->plan.block, 1);
  stream->thinking_output_started = 0;
}

static void show_thinking(ClayConversationStream *stream) {
  clay_below_set_text("status", "");
  clay_below_set_state("status", CLAY_BELOW_LOADING);
  clay_below_set_enabled("status", 1);
  clay_below_start_elapsed("status");
  if (clay_term_is_interactive()) {
    clay_below_set_editing(1);
    clay_below_render_status();
    stream->status_visible = 1;
  }
}

static void finish_thinking(ClayConversationStream *stream) {
  if (!stream->thinking_active) return;
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  stream->thinking_seconds =
      (double)(now.tv_sec - stream->thinking_started.tv_sec) +
      (double)(now.tv_nsec - stream->thinking_started.tv_nsec) / 1e9;
  if (stream->thinking_seconds < 0) stream->thinking_seconds = 0;
  stream->thinking_active = 0;
}

static void on_reasoning(const char *text, void *userdata) {
  if (!text || !*text) return;
  ClayConversationStream *stream = userdata;
  if (clay_thinking_visible() && strpbrk(text, "\x1b\b\v\f"))
    clay_live_block_settle(&stream->commands->plan.block);
  if (!stream->thinking_active) {
    clock_gettime(CLOCK_MONOTONIC, &stream->thinking_started);
    stream->thinking_active = 1;
  }
  size_t len = strlen(text);
  if (stream->thinking.len <= CLAY_THINKING_LIMIT &&
      len <= CLAY_THINKING_LIMIT - stream->thinking.len)
    clay_str_push_n(&stream->thinking, text, len);
  if (!stream->response_active && clay_term_is_interactive()) {
    if (!stream->thinking_output_started) {
      if (stream->status_visible) {
        /* The animator paints wherever the cursor is. Visible reasoning takes
           the row over; hidden reasoning leaves it pinned under the cursor. */
        clay_below_set_editing(0);
        if (clay_thinking_visible()) clay_below_status_insert_above();
      }
      clay_thinking_begin();
      stream->thinking_output_started = 1;
    }
    clay_thinking_write(text);
    /* Reasoning can run for minutes: keep the spinner and the clock moving
       so a stalled provider looks stalled, not finished. */
    clay_below_status_tick();
  }
}

static void persist_thinking(ClayCommands *commands,
                             ClayConversationStream *stream) {
  if (stream->thinking.len > 0)
    clay_chat_set_active_thinking(commands->chat, stream->thinking.data,
                                  stream->thinking_seconds);
}

static void response_write_text(const char *text, void *user_data) {
  (void)user_data;
  clay_response_write(text);
}

/* A new row means the pinned status row has to move down first. */
static void response_break_row(void *user_data) {
  ClayConversationStream *stream = user_data;
  if (stream->status_visible)
    clay_below_status_push_down();
  clay_response_write("\n");
  clay_live_block_advance(&stream->commands->plan.block, 1);
}

static void close_response_for_tool(ClayConversationStream *stream) {
  clay_wrap_flush(&stream->wrap);
  clay_below_set_editing(0);
  if (stream->response_active) {
    clay_response_end();
    if (stream->status_visible)
      clay_below_status_finish_output();
    else
      fputc('\n', stdout);
    clay_live_block_advance(&stream->commands->plan.block, 1);
    clay_wrap_free(&stream->wrap);
    stream->response_active = 0;
    stream->status_visible = 0;
  } else if (stream->status_visible) {
    clay_below_finish();
    stream->status_visible = 0;
  }
}

static void append_label_text(ClayStr *out, const char *text) {
  for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
    if (*p == 0x1b)
      clay_str_push(out, "\\x1b");
    else if (*p == '\t')
      clay_str_push_char(out, ' ');
    else if (*p < 0x20 || *p == 0x7f)
      clay_str_push_char(out, '?');
    else
      clay_str_push_char(out, (char)*p);
  }
}

static void tool_label(ClayStr *out, const char *name, int completed,
                       int success, const char *detail) {
  const char *verb = NULL;
  if (strcmp(name, "shell_exec") == 0) {
    if (completed && !success) {
      if (detail && *detail) {
        clay_str_push(out, "Failed $ ");
        append_label_text(out, detail);
      } else {
        clay_str_push(out, "Failed");
      }
    } else {
      clay_str_push(out, completed ? "Ran $ " : "Running $ ");
      if (detail && *detail) append_label_text(out, detail);
    }
    return;
  }
  if (strcmp(name, "memory_save") == 0)
    verb = completed ? (success ? "Saved memory" : "Failed to save memory")
                     : "Saving memory";
  else if (strcmp(name, "memory_read") == 0)
    verb = completed ? (success ? "Read memory" : "Failed to read memory")
                     : "Reading memory";
  else if (strcmp(name, "remember") == 0)
    verb = completed ? (success ? "Updated notes" : "Failed to update notes")
                     : "Updating notes";
  else if (strcmp(name, "read") == 0)
    verb = completed ? (success ? "Read" : "Failed to read") : "Reading";
  else if (strcmp(name, "write") == 0)
    verb = completed ? (success ? "Wrote" : "Failed to write") : "Writing";
  else if (strcmp(name, "edit") == 0)
    verb = completed ? (success ? "Edited" : "Failed to edit") : "Editing";
  else if (strcmp(name, "glob") == 0)
    verb = completed ? (success ? "Found files" : "Glob failed") : "Globbing";
  else if (strcmp(name, "grep") == 0)
    verb = completed ? (success ? "Searched" : "Search failed") : "Searching";
  else if (strcmp(name, "todowrite") == 0)
    verb = completed ? (success ? "Updated plan" : "Failed to update plan")
                     : "Updating plan";
  else if (strcmp(name, "repo_map") == 0)
    verb = completed ? (success ? "Mapped repo" : "Repo map failed")
                     : "Mapping repo";
  else if (strcmp(name, "ask_user") == 0)
    verb = completed ? (success ? "Asked the user" : "Question unanswered")
                     : "Asking the user";
  else if (strcmp(name, "task_run") == 0)
    verb = completed ? (success ? "Started background task" : "Failed to start")
                     : "Starting background task";
  else if (strcmp(name, "task_output") == 0)
    verb = completed ? (success ? "Read task output" : "No such task")
                     : "Reading task output";
  else if (strcmp(name, "task_stop") == 0)
    verb = completed ? (success ? "Stopped task" : "No such task")
                     : "Stopping task";
  else if (strcmp(name, "task_list") == 0)
    verb = completed ? (success ? "Listed tasks" : "Failed to list tasks")
                     : "Listing tasks";
  else if (strcmp(name, "subagent") == 0)
    verb = completed ? (success ? "Subagent done" : "Subagent failed")
                     : "Delegating";
  else if (strcmp(name, "mcp") == 0)
    verb = completed ? (success ? "Called MCP tool" : "MCP call failed")
                     : "Calling MCP tool";
  else if (strcmp(name, "skill") == 0)
    verb = completed ? (success ? "Loaded skill" : "Could not load skill")
                     : "Loading skill";
  if (verb) {
    clay_str_push(out, verb);
    if (detail && *detail) {
      clay_str_push(out, ": ");
      append_label_text(out, detail);
    }
    return;
  }
  clay_str_push(out, completed ? (success ? "Executed: " : "Failed: ")
                               : "Executing: ");
  append_label_text(out, name);
}

/* Which argument/result field carries the detail worth showing next to a
   tool's status label, if any. */
static const char *tool_detail_key(const char *name) {
  if (strcmp(name, "read") == 0 || strcmp(name, "write") == 0 ||
      strcmp(name, "edit") == 0)
    return "path";
  /* The live row should name the command, not just "shell command". */
  if (strcmp(name, "shell_exec") == 0 || strcmp(name, "task_run") == 0)
    return "command";
  if (strcmp(name, "subagent") == 0)
    return "description";
  if (strcmp(name, "glob") == 0 || strcmp(name, "grep") == 0)
    return "pattern";
  return NULL;
}

static int command_fits_inline(const char *command) {
  ClayStr label;
  clay_str_init(&label);
  clay_str_push(&label, "Ran $ ");
  append_label_text(&label, command);
  size_t width = clay_utf8_width("  ") +
                 clay_utf8_width(label.data) + 8;
  clay_str_free(&label);
  return width < (size_t)clay_term_width();
}

/* Parallel-safe calls of one assistant round, drawn as one live block: a
   header row plus one row per call. Rows are reserved when the group first
   forms and only the matching row changes as a call starts or finishes. */
struct ClayToolGroup {
  ClayLiveBlock block;
  size_t count; /* rows reserved so far, grows to the round's total */
  size_t failed;
  struct {
    char *name;
    int state; /* 0 pending, 1 running, 2 done, 3 failed */
  } rows[CLAY_TOOL_EXEC_MAX_PARALLEL];
};

static void tool_group_render(ClayToolGroup *group) {
  ClayStr *rows = calloc(group->count + 1, sizeof(*rows));
  if (!rows) return;
  for (size_t i = 0; i <= group->count; i++) clay_str_init(&rows[i]);
  clay_str_printf(&rows[0], "  %s%s%s %zu tools in parallel",
                  clay_color(CLAY_GRAY), CLAY_ICON_DOT, clay_color(CLAY_RESET),
                  group->count);
  for (size_t i = 0; i < group->count; i++) {
    const char *icon = CLAY_ICON_DOT;
    const char *icon_color = CLAY_GRAY;
    const char *state_name = group->rows[i].state == 1 ? "Running"
                           : group->rows[i].state == 3 ? "Failed"
                           : "Done";
    if (group->rows[i].state == 3) {
      icon = CLAY_ICON_CROSS;
      icon_color = CLAY_RED;
    } else if (group->rows[i].state == 2) {
      icon = CLAY_ICON_CHECK;
      icon_color = CLAY_GREEN;
    }
    clay_str_printf(&rows[i + 1], "  %s%s%s %s%s%s", clay_color(icon_color),
                    icon, clay_color(CLAY_RESET), clay_color(CLAY_GRAY),
                    state_name, clay_color(CLAY_RESET));
    if (group->rows[i].name) {
      clay_str_printf(&rows[i + 1], "%s: %s", clay_color(CLAY_GRAY),
                      group->rows[i].name);
    }
  }
  clay_live_block_draw(&group->block, rows, group->count + 1);
  for (size_t i = 0; i <= group->count; i++) clay_str_free(&rows[i]);
  free(rows);
}

static void tool_group_add(ClayToolGroup *group) {
  if (group->count >= CLAY_TOOL_EXEC_MAX_PARALLEL) return;
  group->rows[group->count].name = NULL;
  group->rows[group->count].state = 0;
  group->count++;
}

static void tool_group_free(ClayToolGroup *group) {
  if (!group) return;
  clay_live_block_settle(&group->block);
  for (size_t i = 0; i < group->count; i++) free(group->rows[i].name);
  free(group);
}

static void on_tool_group_settle(ClayConversationStream *stream) {
  if (!stream->tool_group) return;
  tool_group_free(stream->tool_group);
  stream->tool_group = NULL;
  stream->tool_group_arrived = 0;
  stream->tool_group_finished = 0;
  /* The group's rows are printed output now; the plan block's drawing ends
     above them, so it settles and redraws from the next row on. */
  clay_live_block_settle(&stream->commands->plan.block);
}

/* The tools registered as parallel-safe, matching the provider's
   classification of the same names. */
static int tool_is_parallel_safe(const char *name) {
  static const char *const parallel[] = {"read", "glob", "grep", "repo_map"};
  for (size_t i = 0; i < sizeof(parallel) / sizeof(*parallel); i++)
    if (strcmp(name, parallel[i]) == 0)
      return 1;
  return 0;
}

static void render_plan(ClayCommands *commands) {
  ClayPlan *plan = &commands->plan;
  const ClayTodoItem *active = NULL;
  size_t active_index = 0;
  size_t done = 0, failed = 0, skipped = 0;
  size_t total = plan->todos.count;
  size_t visible = total;
  size_t capacity = clay_live_block_capacity();
  /* Reuse the first drawing's footprint even if the model adds or drops
     steps. Growing it would require moving replies already printed below. */
  int fixed = plan->block.height &&
              plan->block.width == clay_term_width() &&
              plan->block.height == clay_term_height() && capacity;
  if (fixed) capacity = plan->block.count;
  if (capacity && total >= capacity) visible = capacity - 2;
  size_t count = total ? (fixed ? capacity : 1 + visible + (visible < total)) : 0;
  ClayStr *rows = calloc(count, sizeof(*rows));
  if (count && !rows) {
    clay_live_block_settle(&plan->block);
    return;
  }
  for (size_t i = 0; i < count; i++) clay_str_init(&rows[i]);
  for (size_t i = 0; i < total; i++) {
    ClayTodoItem *item = clay_array_get(&plan->todos, i);
    ClayStepState state = CLAY_STEP_PENDING;
    if (strcmp(item->status, "completed") == 0) {
      state = CLAY_STEP_DONE;
      done++;
    } else if (strcmp(item->status, "failed") == 0) {
      state = CLAY_STEP_FAILED;
      failed++;
    } else if (strcmp(item->status, "skipped") == 0) {
      state = CLAY_STEP_SKIPPED;
      skipped++;
    } else if (strcmp(item->status, "in_progress") == 0) {
      state = CLAY_STEP_ACTIVE;
      if (!active) {
        active = item;
        active_index = i + 1;
      }
    }
    if (i < visible)
      clay_plan_step(&rows[i + 1], state, item->content, item->detail);
  }
  if (count) {
    clay_plan_header(&rows[0], plan->title, done, total, failed, skipped);
    if (visible < total)
      clay_str_printf(&rows[visible + 1], "  … +%zu", total - visible);
  }
  clay_live_block_draw(&plan->block, rows, count);
  for (size_t i = 0; i < count; i++) clay_str_free(&rows[i]);
  free(rows);
  if (!active) {
    clay_below_set_enabled("plan", 0);
    return;
  }
  /* Below retains only a short pointer to the active step. */
  size_t bytes = 0;
  int columns = 0;
  while (active->content[bytes] && columns < CLAY_PLAN_STEP_COLUMNS) {
    size_t len;
    columns += (int)clay_utf8_char_width(active->content + bytes, &len);
    if (columns > CLAY_PLAN_STEP_COLUMNS) break;
    bytes += len;
  }
  ClayStr text;
  clay_str_init(&text);
  clay_str_printf(&text, "%s%zu/%zu%s ", clay_color(CLAY_GRAY), active_index,
                  commands->plan.todos.count, clay_color(CLAY_RESET));
  ClayStr label;
  clay_str_init(&label);
  clay_str_push_n(&label, active->content, bytes);
  append_label_text(&text, label.data);
  clay_str_free(&label);
  if (active->content[bytes])
    clay_str_push(&text, "\xe2\x80\xa6");

  clay_below_set_text("plan", text.data);
  clay_below_set_state("plan", CLAY_BELOW_LOADING);
  clay_below_set_enabled("plan", 1);
  clay_str_free(&text);
}

static void on_tool_call(const char *name, const char *arguments_json,
                         void *userdata) {
  ClayConversationStream *stream = userdata;
  finish_thinking(stream);
  collapse_thinking(stream);
  close_response_for_tool(stream);
  clay_str_clear(&stream->response);
  if (clay_term_is_interactive() && strcmp(name, "subagent") != 0)
    clay_term_raw_disable();
  const char *detail_key = tool_detail_key(name);
  ClayJson *args = detail_key && arguments_json
                       ? clay_json_parse(arguments_json, NULL)
                       : NULL;
  const char *detail =
      args ? clay_json_string_value(clay_json_object_get(args, detail_key))
           : NULL;
  ClayStr label;
  clay_str_init(&label);
  tool_label(&label, name, 0, 0, detail);
  clay_json_free(args);
  if (strcmp(name, "todowrite") == 0) {
    clay_str_free(&label);
    return;
  }
  stream->tool_calls++;
  /* A parallel-safe call joins the round's group block only once the round
     has a second one: a lone read stays a plain receipt row. */
  if (tool_is_parallel_safe(name)) {
    if (stream->tool_group_arrived >= 1) {
      if (!stream->tool_group) {
        stream->tool_group = calloc(1, sizeof(*stream->tool_group));
        if (stream->tool_group) {
          tool_group_add(stream->tool_group);
          tool_group_add(stream->tool_group);
          stream->tool_group->rows[0].name = strdup(stream->first_parallel_name);
          stream->tool_group->rows[0].state = 1;
          free(stream->first_parallel_name);
          stream->first_parallel_name = NULL;
        }
      }
      stream->tool_group_arrived++;
      if (stream->tool_group &&
          stream->tool_group_arrived <= stream->tool_group->count) {
        size_t index = stream->tool_group_arrived - 1;
        free(stream->tool_group->rows[index].name);
        stream->tool_group->rows[index].name = strdup(name);
        stream->tool_group->rows[index].state = 1;
        tool_group_render(stream->tool_group);
      }
      clay_str_free(&label);
      return;
    }
    free(stream->first_parallel_name);
    stream->first_parallel_name = strdup(name);
    stream->tool_group_arrived = 1;
  }
  stream->tool_task = clay_task_start("%s", label.data);
  /* Show what the running step is doing in the transcript block. */
  ClayTodoItem *step = NULL;
  for (size_t i = 0; i < stream->commands->plan.todos.count; i++) {
    ClayTodoItem *item = clay_array_get(&stream->commands->plan.todos, i);
    if (strcmp(item->status, "in_progress") == 0) {
      step = item;
      break;
    }
  }
  if (step) {
    free(step->detail);
    step->detail = strdup(label.data);
    if (stream->commands->plan.rendered &&
        stream->commands->plan.block.count)
      render_plan(stream->commands);
  }
  clay_str_free(&label);
}

static void on_tool_result(const char *name, const ClayJson *result,
                           void *userdata) {
  ClayConversationStream *stream = userdata;
  stream->ended_after_tool = 1;
  int ok = clay_json_bool_value(clay_json_object_get(result, "ok"));
  long exit_code =
      (long)clay_json_number_value(clay_json_object_get(result, "exit_code"));
  const char *command =
      clay_json_string_value(clay_json_object_get(result, "command"));
  const char *detail_key = tool_detail_key(name);
  const char *detail =
      detail_key
          ? clay_json_string_value(clay_json_object_get(result, detail_key))
          : NULL;
  if (strcmp(name, "todowrite") == 0) {
    if (ok)
      render_plan(stream->commands);
    else {
      clay_sayc(CLAY_RED, "Plan rejected: %s",
                clay_json_string_value(clay_json_object_get(result, "error")));
      clay_live_block_settle(&stream->commands->plan.block);
    }
    if (clay_term_is_interactive())
      clay_term_raw_enable();
    show_thinking(stream);
    return;
  }
  /* A parallel-safe call's row in the group block carries its outcome. */
  if (tool_is_parallel_safe(name) && stream->tool_group) {
    stream->tool_group_finished++;
    for (size_t i = 0; i < stream->tool_group->count; i++) {
      if (stream->tool_group->rows[i].state != 1)
        continue;
      stream->tool_group->rows[i].state = ok ? 2 : 3;
      if (!ok) stream->tool_group->failed++;
      break;
    }
    tool_group_render(stream->tool_group);
    if (stream->tool_group_finished >= stream->tool_group_arrived &&
        stream->tool_group_arrived >= 2)
      on_tool_group_settle(stream);
    if (clay_term_is_interactive())
      clay_term_raw_enable();
    show_thinking(stream);
    return;
  }
  if (stream->tool_task) {
    ClayStr label;
    clay_str_init(&label);
    /* A one-line receipt names the command itself, so the body (which is
       model input anyway) can stay hidden. */
    int inline_command = ok && strcmp(name, "shell_exec") == 0 && *command &&
                         command_fits_inline(command);
    if (inline_command) {
      clay_str_push(&label, "Ran $ ");
      append_label_text(&label, command);
    } else
      tool_label(&label, name, 1, ok, detail);
    if (ok) {
      clay_task_receipt(stream->tool_task, label.data);
    } else {
      /* An exit code only means something for a command; everything else
         fails with a message worth reading. */
      const char *error =
          clay_json_string_value(clay_json_object_get(result, "error"));
      if (clay_json_object_get(result, "exit_code"))
        clay_task_fail_with_label(stream->tool_task, label.data, "exit %ld",
                                  exit_code);
      else if (*error) {
        ClayStr single_line;
        clay_str_init(&single_line);
        append_label_text(&single_line, error);
        clay_task_fail_with_label(stream->tool_task, label.data, "- %s",
                                  single_line.data);
        clay_str_free(&single_line);
      } else
        clay_task_fail_with_label(stream->tool_task, label.data, "");
    }
    clay_str_free(&label);
    stream->tool_task = NULL;
  } else
    clay_sayc(ok ? CLAY_GRAY : CLAY_RED, "%s: %s", ok ? "Executed" : "Failed",
              name);
  clay_live_block_advance(&stream->commands->plan.block, 1);
  if (clay_term_is_interactive())
    clay_term_raw_enable();
  show_thinking(stream);
}

static void on_token(const char *text, void *userdata) {
  if (!text || !*text)
    return;
  ClayConversationStream *stream = userdata;
  finish_thinking(stream);
  collapse_thinking(stream);
  clay_str_push(&stream->response, text);
  /* Tabs and terminal controls can move the cursor outside the word wrapper. */
  if (clay_term_width() <= clay_response_prefix_width() + 2 ||
      strpbrk(text, "\t\x1b\b\v\f"))
    clay_live_block_settle(&stream->commands->plan.block);
  stream->ended_after_tool = 0;
  if (!stream->response_active) {
    if (clay_term_is_interactive()) {
      /* Take the row under the answer back - reasoning output gave it up -
         so the end-of-turn separator and prompt land in the right place. */
      clay_below_set_editing(0);
      /* No animator from here on, so drop the spinner but keep the turn's
         clock: the row repaints on every line the answer streams. */
      clay_below_set_state("status", CLAY_BELOW_NONE);
      clay_below_set_enabled("status", 1);
      clay_below_render_status();
      clay_below_status_insert_above();
      /* clay_response_begin opens with a newline, which would otherwise put
         the first line of the answer on the pinned row. */
      clay_below_status_push_down();
      stream->status_visible = 1;
      stream->wrapping = 1;
    }
    clay_response_begin();
    clay_live_block_advance(&stream->commands->plan.block, 1);
    clay_wrap_init(&stream->wrap, clay_response_prefix_width(),
                   response_write_text, response_break_row, stream);
    stream->response_active = 1;
    stream->started = 1;
  }
  /* Piped output keeps the model's own line breaks: wrapping is for a
     terminal the user is watching. */
  if (stream->wrapping)
    clay_wrap_write(&stream->wrap, text);
  else
    clay_response_write(text);
}


static void on_error(long status, const char *body, void *userdata) {
  (void)body;
  ((ClayConversationStream *)userdata)->error_status = status;
}

static void on_http_error(const ClayOpenAIError *error, void *userdata) {
  if (error->from_sse && (error->kind == CLAY_OPENAI_ERROR_RATE_LIMIT ||
                          error->kind == CLAY_OPENAI_ERROR_QUOTA))
    ((ClayConversationStream *)userdata)->sse_rate_limit = 1;
}

/* Called by the provider before each round's request. This is the only point
   where the array being sent is reachable: the turn works on a copy and the
   session's conversation only learns about it at the end. */
static void before_request(ClayJson *messages, void *userdata) {
  ClayConversationStream *stream = userdata;
  ClayCommands *commands = stream->commands;
  if (!commands->chat || !messages) return;
  ClayJson *saved = commands->conversation;
  commands->conversation = messages;
  /* accounted_messages still indexes this array: it grows at the end only,
     and the clone preserved every index the last usage report covered. */
  int collapsed = clay_commands_maybe_compact(commands);
  commands->conversation = saved;
  if (collapsed > 0) {
    finish_thinking(stream);
    collapse_thinking(stream);
    close_response_for_tool(stream);
    clay_live_block_settle(&commands->plan.block);
    clay_sayc(CLAY_GRAY,
              "Compacted %d old tool result%s to stay within the context "
              "budget.",
              collapsed, collapsed == 1 ? "" : "s");
    show_thinking(stream);
  }
  /* One message at each milestone, in the request that follows it. */
  int nudge = 0;
  const char *text = NULL;
  if (stream->segment_round >= CLAY_AGENT_SOFT_ROUNDS) {
    nudge = 4;
    text = CLAY_SOFT_ROUND_PROMPT;
  } else if (stream->segment_round >= (CLAY_AGENT_SOFT_ROUNDS * 2) / 3) {
    nudge = 2;
    text = CLAY_MID_ROUND_PROMPT;
  } else if (stream->segment_round >= CLAY_AGENT_SOFT_ROUNDS / 3) {
    nudge = 1;
    text = CLAY_EARLY_ROUND_PROMPT;
  }
  if (nudge && !(stream->nudges_sent & nudge)) {
    stream->nudges_sent |= nudge;
    clay_json_array_push(messages, clay_openai_message("user", text));
  }
}

static void on_usage_details(const ClayTokenUsage *usage, void *userdata) {
  ClayConversationStream *stream = userdata;
  /* The next request repeats this one plus whatever follows it, so the last
     round is the cost and the sum is only the bill. */
  stream->last_prompt_tokens = usage->input_tokens;
  clay_token_usage_add(&stream->usage, usage);
  stream->has_usage = 1;
  stream->segment_round++;

  ClayCommands *commands = stream->commands;
  int64_t now = clay_provider_retry_now_ms(NULL);
  clay_commands_record_request_usage(
      commands, stream->request_kind, stream->request_round, usage,
      stream->last_usage_at > 0 ? now - stream->last_usage_at : 0);
  stream->request_round++;
  stream->last_usage_at = now;
}

/* Every tool this turn can call, plus the schema objects they borrow. */
static void add_tool(ClayToolSet *set, const char *name, const char *description,
                     ClayJson *schema, ClayToolFn fn, void *userdata) {
  clay_array_push_val(&set->schemas, &schema);
  ClayTool tool = {name, description, schema, fn, userdata, 0};
  clay_array_push_val(&set->tools, &tool);
}

/* Read-only inspection tools: several may run at once without interfering. */
static void add_parallel_tool(ClayToolSet *set, const char *name,
                              const char *description, ClayJson *schema,
                              ClayToolFn fn, void *userdata) {
  clay_array_push_val(&set->schemas, &schema);
  ClayTool tool = {name, description, schema, fn, userdata, 1};
  clay_array_push_val(&set->tools, &tool);
}

static void add_read_tool(ClayToolSet *set, ClayCommands *commands) {
  add_parallel_tool(set, "read",
           "Reads one or more files from the workspace, with line numbers. Pass "
           "every file you need in one call via paths[], each with optional "
           "offset/limit. Prefer this over shell_exec for reading files.",
           clay_fs_tool_read_schema(), read_tool_gated, commands);
}

static void add_glob_tool(ClayToolSet *set, ClayCommands *commands) {
  add_parallel_tool(set, "glob",
           "Lists files in the workspace whose path matches a wildcard pattern.",
           clay_fs_tool_glob_schema(), glob_tool_gated, commands);
}

static void add_grep_tool(ClayToolSet *set, ClayCommands *commands) {
  add_parallel_tool(set, "grep",
           "Searches file contents in the workspace for a regular expression. "
           "Pass several files or directories via paths[] in one call.",
           clay_fs_tool_grep_schema(), grep_tool_gated, commands);
}

static void add_repo_map_tool(ClayToolSet *set, ClayCommands *commands) {
  add_parallel_tool(set, "repo_map",
           "Lists the workspace's top-level definitions (functions, classes, "
           "structs, ...) ranked by how often they are referenced.",
           clay_fs_tool_repo_map_schema(), clay_fs_tool_repo_map, commands);
}

void clay_commands_tools_build(ClayCommands *commands, ClayPlan *plan,
                               ClayToolSet *set, ClayToolSetKind kind) {
  clay_array_init(&set->tools, sizeof(ClayTool));
  clay_array_init(&set->schemas, sizeof(ClayJson *));
  if (kind == CLAY_TOOLS_INSPECT) {
    add_read_tool(set, commands);
    add_glob_tool(set, commands);
    add_grep_tool(set, commands);
    add_repo_map_tool(set, commands);
    return;
  }
  add_tool(set, "shell_exec",
           "Runs a shell command in the current workspace and returns stdout, "
           "stderr, and exit status.",
           shell_exec_schema(), shell_exec_tool, commands);
  add_tool(set, "memory_save",
           "Saves or updates a long-term memory entry that persists across every "
           "future chat.",
           memory_save_schema(), memory_save_tool, commands);
  add_tool(set, "memory_read",
           "Reads one long-term memory entry by its slug from the index in your "
           "system prompt.",
           memory_read_schema(), memory_read_tool, commands);
  add_tool(set, "remember",
           "Replaces this chat's short-term scratchpad, shown alongside the "
           "conversation every turn.",
           remember_schema(), remember_tool, commands);
  add_read_tool(set, commands);
  add_tool(set, "write",
           "Creates or overwrites a file in the workspace with the given content.",
           clay_fs_tool_write_schema(), write_tool_checkpointed, commands);
  add_tool(set, "edit",
           "Replaces exact, unique text matches in one file. Pass several "
           "replacements via edits[] in one call. Prefer this over "
           "shell_exec/sed for edits.",
           clay_fs_tool_edit_schema(), edit_tool_checkpointed, commands);
  add_glob_tool(set, commands);
  add_grep_tool(set, commands);
  add_tool(set, "todowrite",
           "Writes the full task plan, shown to the user as a checklist. Use for "
           "any multi-step task.",
           todowrite_schema(), todowrite_tool, plan);
  add_repo_map_tool(set, commands);
  add_tool(set, "skill",
           "Loads one skill's full instructions by name from the index in your "
           "system prompt. Call it before starting a task a skill covers.",
           skill_schema(), skill_tool, commands);
  add_tool(set, "task_run",
           "Starts a command in the background and returns right away. For "
           "anything that keeps running until you stop it: a dev server, a "
           "watcher, a tail.",
           task_run_schema(), task_run_tool, commands);
  add_tool(set, "task_output",
           "Returns what a background task has printed so far, plus whether it "
           "is still running.",
           task_output_schema(), task_output_tool, commands);
  add_tool(set, "task_stop",
           "Stops a background task and returns its exit status and final "
           "output.",
           task_stop_schema(), task_stop_tool, commands);
  add_tool(set, "task_list",
           "Lists this session's background tasks and their status.",
           task_list_schema(), task_list_tool, commands);

  /* A subagent gets everything except the two tools that only make sense
     for the agent talking to the user. */
  if (kind == CLAY_TOOLS_MAIN) {
    add_tool(set, "ask_user",
             "Asks the user one question in their terminal, with options to "
             "pick from, and returns their answer. Use it when an unknown "
             "would change what you build.",
             ask_user_schema(), ask_user_tool, commands);
    add_tool(set, "subagent",
             "Hands one or more independent branches of a larger job to fresh "
             "agents that start with no conversation history. Use inspect "
             "for independent read-only inquiries, or work for one change "
             "at a time. Returns summaries in task order.",
             subagent_schema(), subagent_tool, commands);
  }
  clay_commands_connect_mcp_servers(commands);
  add_tool(set, "mcp",
           "Lists the connected MCP servers and their tools, or calls one of "
           "their tools by name.",
           mcp_tool_schema(), clay_mcp_gateway_tool, commands);
}

void clay_commands_tools_free(ClayToolSet *set) {
  for (size_t i = 0; i < set->schemas.count; i++)
    clay_json_free(*(ClayJson **)clay_array_get(&set->schemas, i));
  clay_array_free(&set->schemas);
  clay_array_free(&set->tools);
}
static int should_abort(void *userdata) {
  ClayConversationStream *stream = userdata;
  if (clay_term_take_think_toggle()) {
    if (clay_thinking_can_toggle()) {
      clay_live_block_settle(&stream->commands->plan.block);
      clay_thinking_toggle();
    }
    return 0;
  }
  return clay_term_take_escape() || clay_term_take_interrupt();
}

static void save_unrecorded_response(ClayJson *messages, size_t turn_start,
                                     const ClayStr *response) {
  if (!response->len) return;
  size_t saved = 0;
  for (size_t i = turn_start + 1; i < clay_json_array_count(messages); i++) {
    ClayJson *message = clay_json_array_get(messages, i);
    if (strcmp(clay_json_string_value(clay_json_object_get(message, "role")), "assistant"))
      continue;
    const char *text = clay_json_string_value(clay_json_object_get(message, "content"));
    size_t len = strlen(text);
    if (len > response->len - saved || memcmp(response->data + saved, text, len)) {
      saved = 0;
      break;
    }
    saved += len;
  }
  if (saved < response->len)
    clay_json_array_push(messages, clay_openai_message("assistant", response->data + saved));
}

/* The budget messages exist only while the turn runs. Keeping them in the
   journal would make the next turn (or /resume) read a stale "48 of 64". */
static void drop_synthetic_messages(ClayJson *messages) {
  clay_commands_drop_synthetic_messages(messages);
}

static void begin_segment(int final, void *userdata) {
  ClayConversationStream *stream = userdata;
  stream->segment_round = 0;
  /* The closing round has no tools, so it has no next request to nudge. */
  stream->nudges_sent = final ? 7 : 0;
}

static void segment_continued(int segment, int max_segments, void *userdata) {
  ClayConversationStream *stream = userdata;
  finish_thinking(stream);
  collapse_thinking(stream);
  close_response_for_tool(stream);
  clay_live_block_settle(&stream->commands->plan.block);
  clay_sayc(CLAY_GRAY,
            "Round budget reached; continuing automatically (%d/%d).", segment,
            max_segments);
  show_thinking(stream);
}

static long billed_tokens(void *userdata) {
  ClayConversationStream *stream = userdata;
  return stream->usage.input_tokens + stream->usage.output_tokens;
}

/* A turn gets CLAY_AGENT_MAX_SEGMENTS provider runs. When a run spends all
   its rounds, the tool results are still in `messages`, so a synthetic user
   message resumes from there instead of handing the user a half-finished
   turn. The last segment ends with one no-tools request that consumes those
   results and asks for a status. */
static int run_agent_segments(ClayCommands *commands, ClayJson *messages,
                              const ClayToolSet *tools,
                              ClayConversationStream *stream,
                              const ClayOpenAICallbacks *callbacks,
                              int *exhausted, int *forced_summary) {
  ClaySegmentPlan plan = {
      .run = clay_commands_run_completion,
      .max_segments = CLAY_AGENT_MAX_SEGMENTS,
      .max_rounds = CLAY_AGENT_MAX_ROUNDS,
      .max_tokens = CLAY_AGENT_MAX_TURN_TOKENS,
      .max_seconds = CLAY_AGENT_MAX_TURN_SECONDS,
      .auto_continue = CLAY_AUTO_CONTINUE_PROMPT,
      .final_summary = CLAY_FINAL_SUMMARY_PROMPT,
      .begin_segment = begin_segment,
      .continuing = segment_continued,
      .billed_tokens = billed_tokens,
      .userdata = stream,
  };
  return clay_commands_run_segments(commands, messages, tools,
                                    clay_chat_id(commands->chat), callbacks,
                                    &plan, exhausted, forced_summary);
}

int clay_commands_run_message(ClayCommands *commands, const char *input) {
  if (!commands->selected_provider || !commands->selected_model) {
    clay_sayc(
        CLAY_RED,
        "Select a provider and model with /model before sending a message.");
    return 0;
  }
  clay_thinking_forget();
  ClayConnectedProvider *provider =
      clay_commands_find_provider(commands, commands->selected_provider);
  if (!provider) {
    clay_sayc(CLAY_RED, "Selected provider %s is not connected.",
              commands->selected_provider);
    return 0;
  }
  if (!commands->chat) {
    commands->chat = clay_chat_create(commands->system_prompt);
    if (!commands->chat) {
      clay_sayc(CLAY_RED, "Could not create a chat journal.");
      return 0;
    }
    clay_commands_reset_conversation(commands);
  }
  if (clay_chat_begin_turn(commands->chat, input) != 0) {
    clay_sayc(CLAY_RED, "Could not save the chat journal.");
    return 0;
  }
  commands->subagent_usage = (ClayTokenUsage){0};
  if (clay_term_is_interactive())
    fputc('\n', stdout); /* breathing room after the user's prompt */
  clay_turn_header(commands->selected_model);
  int collapsed = clay_commands_maybe_compact(commands);
  if (collapsed > 0) {
    clay_sayc(
        CLAY_GRAY,
        "Compacted %d old tool result%s to stay within the context budget.",
        collapsed, collapsed == 1 ? "" : "s");
  }
  clay_commands_sync_context_blocks(commands);
  ClayJson *messages = clay_json_clone(commands->conversation);
  size_t turn_start = clay_json_array_count(messages);
  clay_json_array_push(messages, clay_openai_message("user", input));
  ClayConversationStream stream = {0};
  stream.commands = commands;
  stream.request_kind = "main";
  clay_str_init(&stream.response);
  clay_str_init(&stream.thinking);
  ClayOpenAICallbacks callbacks = {0};
  callbacks.on_token = on_token;
  callbacks.on_tool_call = on_tool_call;
  callbacks.on_tool_result = on_tool_result;
  callbacks.on_usage_details = on_usage_details;
  callbacks.before_request = before_request;
  callbacks.on_reasoning = on_reasoning;
  callbacks.on_error = on_error;
  callbacks.on_http_error = on_http_error;
  callbacks.should_abort = should_abort;
  callbacks.tool_aborted = should_abort;
  callbacks.userdata = &stream;
  commands->messages_sent++;
  struct timespec started_at;
  clock_gettime(CLOCK_MONOTONIC, &started_at);
  show_thinking(&stream);
  clay_app_set_state(commands->app, CLAY_APP_BUSY);
  ClayToolSet tools;
  clay_commands_tools_build(commands, &commands->plan, &tools, CLAY_TOOLS_MAIN);
  if (clay_term_is_interactive())
    clay_term_raw_enable();
  int exhausted = 0, forced_summary = 0;
  int rc = run_agent_segments(commands, messages, &tools, &stream, &callbacks,
                              &exhausted, &forced_summary);
  if (clay_term_is_interactive())
    clay_term_raw_disable();
  if (stream.tool_task) {
    clay_task_fail(stream.tool_task, "");
  }
  clay_commands_tools_free(&tools);
  on_tool_group_settle(&stream);
  clay_live_block_settle(&commands->plan.block);
  clay_below_set_enabled("plan", 0);
  for (size_t i = 0; i < commands->plan.todos.count; i++) {
    ClayTodoItem *item = clay_array_get(&commands->plan.todos, i);
    free(item->detail);
    item->detail = NULL;
  }
  drop_synthetic_messages(messages);
  struct timespec finished_at;
  clock_gettime(CLOCK_MONOTONIC, &finished_at);
  double seconds = (double)(finished_at.tv_sec - started_at.tv_sec) +
                   (double)(finished_at.tv_nsec - started_at.tv_nsec) / 1e9;
  finish_thinking(&stream);
  collapse_thinking(&stream);
  int had_response = stream.response_active;
  if (had_response) {
    clay_wrap_flush(&stream.wrap);
    clay_response_end();
  }
  if (rc == 1) {
    save_unrecorded_response(messages, turn_start, &stream.response);
    persist_thinking(commands, &stream);
    int save_failed =
        clay_chat_finish_turn(commands->chat, messages, turn_start, "aborted") != 0;
    clay_json_free(messages);
    if (had_response && stream.status_visible) {
      clay_below_status_finish_output();
      stream.status_visible = 0;
    } else {
      hide_status(&stream);
    }
    /* Stop the clock and the spinner, or they keep running under the next
       prompt as if the turn were still going. */
    set_status(&commands->plan, seconds, stream.tool_calls, CLAY_TURN_FAILED);
    clay_sayc(CLAY_YELLOW, "Operation aborted by user.");
    if (save_failed)
      clay_sayc(CLAY_RED, "Could not save the chat journal.");
    clay_str_free(&stream.response);
    clay_wrap_free(&stream.wrap);
    clay_str_free(&stream.thinking);
    clay_app_set_state(commands->app, CLAY_APP_IDLE);
    return 0;
  }
  /* Running out of rounds is an unfinished turn, not a failed one: the tool
     results are real and the user can say "keep going". The state says so,
     so /resume reports a turn that stopped mid-job as one. */
  int save_failed;
  int ok = rc == 0 || rc == CLAY_RUN_OUT_OF_ROUNDS;
  if (ok) {
    persist_thinking(commands, &stream);
    save_failed =
        clay_chat_finish_turn(commands->chat, messages, turn_start,
                              forced_summary ? "incomplete" : "completed") != 0;
    clay_json_free(commands->conversation);
    commands->conversation = messages;
    set_status(&commands->plan, seconds, stream.tool_calls,
               rc == CLAY_RUN_OUT_OF_ROUNDS ? CLAY_TURN_PAUSED
                                            : CLAY_TURN_DONE);
    if (stream.has_usage) {
      commands->last_prompt_tokens = stream.last_prompt_tokens;
      commands->accounted_messages = clay_json_array_count(messages);
      commands->total_input_tokens += stream.usage.input_tokens;
      commands->total_output_tokens += stream.usage.output_tokens;
    }
    const ClayTokenUsage *subagents = &commands->subagent_usage;
    if (stream.has_usage || subagents->input_tokens || subagents->output_tokens ||
        subagents->cached_input_tokens_known) {
      ClayTokenUsage turn_usage = stream.usage;
      clay_token_usage_add(&turn_usage, subagents);
      ClayChatUsage usage = {
          .input_tokens = turn_usage.input_tokens,
          .output_tokens = turn_usage.output_tokens,
          .cached_input_tokens = turn_usage.cached_input_tokens,
          .cached_input_tokens_known = turn_usage.cached_input_tokens_known,
          .total_input_tokens = commands->total_input_tokens,
          .total_output_tokens = commands->total_output_tokens,
          .last_prompt_tokens = commands->last_prompt_tokens};
      clay_chat_set_usage(commands->chat, &usage);
      clay_commands_set_tokens_below_with_cache(
          commands, usage.input_tokens, usage.output_tokens,
          usage.cached_input_tokens, usage.cached_input_tokens_known);
    }
  } else {
    save_unrecorded_response(messages, turn_start, &stream.response);
    persist_thinking(commands, &stream);
    save_failed = clay_chat_finish_turn(commands->chat, messages, turn_start,
                                       stream.error_status > 0 ? "provider_error"
                                                               : "network_error") != 0;
    clay_json_free(messages);
    set_status(&commands->plan, seconds, stream.tool_calls, CLAY_TURN_FAILED);
  }
  /* However the turn ended, say so: a turn that stops mid-job and one that
     dies on a provider error both used to end in silence once any output had
     been streamed. */
  if (rc != 0 || stream.ended_after_tool || save_failed) {
    if (had_response && stream.status_visible) {
      clay_below_status_finish_output();
      stream.status_visible = 0;
    } else {
      hide_status(&stream);
    }
    if (rc == CLAY_RUN_OUT_OF_ROUNDS)
      clay_sayc(CLAY_YELLOW,
                "The job is still open; send another message to continue.");
    else if (rc != 0 && stream.sse_rate_limit)
      clay_sayc(CLAY_RED, "Provider request failed (SSE 429; HTTP %ld).",
                stream.error_status);
    else if (rc != 0 && stream.error_status > 0)
      clay_sayc(CLAY_RED, "Provider request failed (HTTP %ld).",
                stream.error_status);
    else if (rc != 0)
      clay_sayc(CLAY_RED, "Provider request failed.");
    else if (stream.ended_after_tool)
      clay_sayc(CLAY_GRAY,
                "The model ended the turn after its last tool call, without a "
                "closing message.");
    if (save_failed)
      clay_sayc(CLAY_RED, "Could not save the chat journal.");
  }
  if (stream.started && clay_term_is_interactive()) {
    if (stream.status_visible)
      clay_below_status_refresh_below();
    clay_below_status_prepare_prompt();
    clay_str_free(&stream.response);
    clay_wrap_free(&stream.wrap);
    clay_str_free(&stream.thinking);
    clay_app_set_state(commands->app, CLAY_APP_IDLE);
    return 1;
  }
  hide_status(&stream);
  clay_str_free(&stream.response);
  clay_wrap_free(&stream.wrap);
  clay_str_free(&stream.thinking);
  clay_app_set_state(commands->app, CLAY_APP_IDLE);
  return ok;
}
