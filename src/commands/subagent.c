#include "context.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CLAY_SUBAGENT_SUMMARY_LIMIT (16 * 1024)
#define CLAY_SUBAGENT_MAX_PARALLEL 4

/* Added on top of the main system prompt, which already carries the tools,
   the sandbox rules, the project's conventions, and how to plan. Only what
   is different about being a subagent goes here: the main prompt tells the
   agent it can ask the user and delegate, and neither is true in here. */
#define CLAY_SUBAGENT_PROMPT_SUFFIX                                           \
  "\n\nYou are a subagent with no parent conversation history. Use the "       \
  "task below as your brief. You cannot ask the user or delegate. "           \
  "Inspect means read-only investigation. In work mode, change only your "    \
  "assigned files and test one change at a time; your checklist is private. " \
  "Return a plain-text report: what you found or changed, where, what you "    \
  "verified, and what remains. State any assumptions."

/* The suffix measures with the prompt; the budget test adds it to a subagent's
   fixed cost. Rebuilt on every run, never edited at runtime. */
const char *clay_subagent_prompt_suffix(void) {
  return CLAY_SUBAGENT_PROMPT_SUFFIX;
}

/* A branch that spends its first segment's rounds gets one more, then one
   no-tools round: the same shape as the main turn, so a long branch reports
   instead of dying at 32. */
#define CLAY_SUBAGENT_CONTINUE_PROMPT                                           \
  CLAY_AUTO_CONTINUE_MARKER                                                     \
  " The previous segment reached its round limit mid-task. Continue from "      \
  "exactly where you stopped: do not repeat calls that already ran, batch "     \
  "independent checks, finish the remaining work, and end with your summary "   \
  "for the agent that called you."

#define CLAY_SUBAGENT_FINAL_PROMPT                                              \
  CLAY_FINAL_SUMMARY_MARKER                                                     \
  " The round budget is exhausted. Do not call tools. Report in plain text "    \
  "what you changed and verified, what is unfinished, and the exact next step "  \
  "for the agent that called you."

/* Per-run budget, so a subagent folds its own old tool results instead of
   reading the parent's counters or touching the parent's history. */
typedef struct {
  long last_prompt_tokens;
  size_t accounted_messages;
  size_t request_messages;
  ClayArray saved_results;
} SubagentBudget;

typedef struct ClaySubagentBatch ClaySubagentBatch;

typedef struct {
  ClaySubagentBatch *batch;
  const char *description; /* borrowed from the call's arguments */
  const char *prompt;
  ClayPlan plan;   /* its own checklist, private to this run */
  ClayStr summary; /* whatever it said after its last tool call */
  ClayStr activity; /* latest tool name, guarded by the batch lock */
  int tool_calls;
  int finished;
  int exhausted; /* some segment spent its whole round budget */
  int partial;   /* the report came from the forced closing round */
  int rc;
  double seconds;
  ClayTokenUsage usage;
  int request_round;
  SubagentBudget budget;
  const char *mode; /* borrowed from the call's arguments: work or inspect */
  char *transcript;
  pthread_t thread;
} ClaySubagentRun;

struct ClaySubagentBatch {
  ClayCommands *commands;
  pthread_mutex_t lock; /* guards what the waiting thread reads mid-flight */
  size_t count;
  int cancelled;
  int interactive;
  unsigned int terminal_pauses;
  ClayLiveBlock block;
  struct timespec started;
  ClaySubagentRun runs[CLAY_SUBAGENT_MAX_PARALLEL];
};

static void on_token(const char *text, void *userdata) {
  ClaySubagentRun *run = userdata;
  clay_str_push(&run->summary, text);
}

static void on_tool_call(const char *name, const char *arguments_json,
                         void *userdata) {
  (void)arguments_json;
  ClaySubagentRun *run = userdata;
  /* Text before a tool call is the model narrating, not its report: only
     what it says after the last call is the summary. */
  clay_str_clear(&run->summary);
  pthread_mutex_lock(&run->batch->lock);
  run->tool_calls++;
  clay_str_clear(&run->activity);
  clay_str_push(&run->activity, name);
  pthread_mutex_unlock(&run->batch->lock);
}

static void before_request(ClayJson *messages, void *userdata) {
  ClaySubagentRun *run = userdata;
  clay_commands_compact_subagent_history(messages, run->budget.last_prompt_tokens,
                                         run->budget.accounted_messages,
                                         &run->budget.saved_results);
  run->budget.request_messages = clay_json_array_count(messages);
}

static void on_usage_details(const ClayTokenUsage *usage, void *userdata) {
  ClaySubagentRun *run = userdata;
  run->budget.last_prompt_tokens = usage->input_tokens;
  run->budget.accounted_messages = run->budget.request_messages;
  clay_token_usage_add(&run->usage, usage);
  clay_commands_record_request_usage(run->batch->commands, "subagent",
                                     run->request_round++, usage, 0);
}

static void poll_cancel(ClaySubagentBatch *batch) {
  if (batch->terminal_pauses) return;
  if (batch->interactive && clay_term_take_think_toggle() &&
      clay_thinking_can_toggle()) {
    clay_live_block_settle(&batch->block);
    clay_task_render_pause();
    clay_thinking_toggle();
    clay_task_render_resume();
  }
  int escape = batch->interactive && clay_term_take_escape();
  if (batch->interactive) clay_term_take_pending_escape();
  int interrupt = clay_term_take_interrupt();
  if (escape || interrupt)
    batch->cancelled = 1;
}

static int should_abort(void *userdata) {
  ClaySubagentRun *run = userdata;
  ClaySubagentBatch *batch = run->batch;
  pthread_mutex_lock(&batch->lock);
  poll_cancel(batch);
  int cancelled = batch->cancelled;
  pthread_mutex_unlock(&batch->lock);
  return cancelled;
}

/* Says why a branch has no complete report. `ok` stays reserved for a branch
   that ran to its own closing message; an exhausted branch reports partial
   work and a transcript the caller can continue from. */
static void set_run_error(ClayJson *entry, const ClaySubagentRun *run) {
  ClayStr message;
  clay_str_init(&message);
  if (run->rc == 1) {
    clay_str_push(&message, "the user cancelled the run");
  } else if (run->partial) {
    if (run->summary.len > 0)
      clay_str_printf(&message,
                      "the %d-round budget was spent; the summary covers "
                      "partial work only",
                      CLAY_SUBAGENT_MAX_ROUNDS * CLAY_SUBAGENT_MAX_SEGMENTS);
    else if (run->transcript)
      clay_str_printf(&message,
                      "the round budget was spent before the branch "
                      "reported; its transcript is at %s",
                      run->transcript);
    else
      clay_str_push(&message,
                    "the round budget was spent before the branch reported");
  } else if (run->rc == 0) {
    clay_str_push(&message, "no summary came back; do this branch yourself "
                            "or split it further");
  } else {
    clay_str_push(&message, "the run failed before reporting; see its "
                            "transcript");
  }
  clay_json_object_set(entry, "error", clay_json_string(message.data));
  clay_str_free(&message);
}

static ClayJson *subagent_error(const char *message) {
  ClayJson *result = clay_json_object();
  clay_json_object_set(result, "ok", clay_json_bool(0));
  clay_json_object_set(result, "error", clay_json_string(message));
  return result;
}

/* Keeps the whole run under <chat>/subagents/<id>.json: the prompt it was
   given, every message it exchanged, and what it reported back. */
static char *save_transcript(ClayCommands *commands, const ClaySubagentRun *run,
                             const ClayJson *messages, const ClayToolSet *tools) {
  char *id = clay_uuid_v4();
  if (!id)
    return NULL;
  char *path = clay_chat_subagent_path(commands->chat, id);
  free(id);
  if (!path)
    return NULL;
  ClayJson *root = clay_json_object();
  clay_json_object_set(root, "description", clay_json_string(run->description));
  clay_json_object_set(root, "mode", clay_json_string(run->mode));
  clay_json_object_set(root, "prompt", clay_json_string(run->prompt));
  ClayJson *names = clay_json_array();
  for (size_t i = 0; i < tools->tools.count; i++) {
    const ClayTool *tool = &((const ClayTool *)tools->tools.data)[i];
    clay_json_array_push(names, clay_json_string(tool->name));
  }
  clay_json_object_set(root, "tools", names);
  clay_json_object_set(root, "model",
                       clay_json_string(commands->selected_model
                                            ? commands->selected_model
                                            : ""));
  clay_json_object_set(root, "seconds", clay_json_number(run->seconds));
  clay_json_object_set(root, "tool_calls", clay_json_number(run->tool_calls));
  clay_json_object_set(root, "summary", clay_json_string(run->summary.data));
  clay_json_object_set(root, "rounds_spent",
                       clay_json_number(CLAY_SUBAGENT_MAX_ROUNDS *
                                        CLAY_SUBAGENT_MAX_SEGMENTS));
  clay_json_object_set(root, "exhausted", clay_json_bool(run->exhausted));
  clay_json_object_set(root, "partial", clay_json_bool(run->partial));
  clay_json_object_set(root, "messages", clay_json_clone(messages));
  ClayStr text;
  clay_str_init(&text);
  clay_json_stringify(root, &text);
  clay_json_free(root);
  int written = clay_term_write_file_atomic(path, text.data, text.len);
  clay_str_free(&text);
  if (written != 0) {
    free(path);
    return NULL;
  }
  return path;
}

static long billed_tokens(void *userdata) {
  const ClaySubagentRun *run = userdata;
  return run->usage.input_tokens + run->usage.output_tokens;
}

static void *run_subagent(void *argument) {
  ClaySubagentRun *run = argument;
  ClayCommands *commands = run->batch->commands;

  ClayStr system;
  clay_str_init(&system);
  clay_str_push(&system, clay_chat_system_prompt(commands->chat));
  clay_str_push(&system, CLAY_SUBAGENT_PROMPT_SUFFIX);
  ClayJson *messages = clay_json_array();
  clay_json_array_push(messages, clay_openai_message("system", system.data));
  clay_json_array_push(messages, clay_openai_message("user", run->prompt));
  clay_str_free(&system);

  ClayOpenAICallbacks callbacks = {0};
  callbacks.on_token = on_token;
  callbacks.on_tool_call = on_tool_call;
  callbacks.on_usage_details = on_usage_details;
  callbacks.before_request = before_request;
  callbacks.should_abort = should_abort;
  callbacks.tool_aborted = should_abort;
  callbacks.userdata = run;
  clay_array_init(&run->budget.saved_results, sizeof(ClayCompactedToolResult));

  ClayToolSet tools;
  clay_commands_tools_build(commands, &run->plan, &tools,
                            strcmp(run->mode, "inspect") == 0
                                ? CLAY_TOOLS_INSPECT : CLAY_TOOLS_WORK);
  struct timespec started;
  clock_gettime(CLOCK_MONOTONIC, &started);
  /* Shares the chat's cache key: the prefix is the same system prompt, so
     the provider can reuse the same cached prefix. */
  ClaySegmentPlan plan = {
      .run = clay_commands_run_completion,
      .max_segments = CLAY_SUBAGENT_MAX_SEGMENTS,
      .max_rounds = CLAY_SUBAGENT_MAX_ROUNDS,
      .max_tokens = CLAY_SUBAGENT_MAX_TURN_TOKENS,
      .max_seconds = CLAY_SUBAGENT_MAX_TURN_SECONDS,
      .auto_continue = CLAY_SUBAGENT_CONTINUE_PROMPT,
      .final_summary = CLAY_SUBAGENT_FINAL_PROMPT,
      .billed_tokens = billed_tokens,
      .userdata = run,
  };
  int forced_summary = 0;
  int rc = clay_commands_run_segments(commands, messages, &tools,
                                      clay_chat_id(commands->chat), &callbacks,
                                      &plan, &run->exhausted, &forced_summary);
  run->partial = forced_summary;
  struct timespec finished;
  clock_gettime(CLOCK_MONOTONIC, &finished);

  run->rc = rc;
  run->seconds = (double)(finished.tv_sec - started.tv_sec) +
                 (double)(finished.tv_nsec - started.tv_nsec) / 1e9;
  for (size_t i = 0; i < run->budget.saved_results.count; i++) {
    ClayCompactedToolResult *original = clay_array_get(&run->budget.saved_results, i);
    clay_json_object_set(original->message, "content", original->content);
  }
  clay_array_free(&run->budget.saved_results);
  run->transcript = save_transcript(commands, run, messages, &tools);
  clay_commands_tools_free(&tools);
  clay_json_free(messages);
  clay_plan_clear(&run->plan);
  clay_array_free(&run->plan.todos);

  pthread_mutex_lock(&run->batch->lock);
  run->finished = 1;
  pthread_mutex_unlock(&run->batch->lock);
  return NULL;
}

/* The batch lock protects both the drawing and the terminal handoff. */
void clay_subagent_terminal_pause(ClayCommands *commands) {
  ClaySubagentBatch *batch = commands->subagent_batch;
  if (!batch || !batch->interactive) return;
  pthread_mutex_lock(&batch->lock);
  batch->terminal_pauses++;
  clay_live_block_settle(&batch->block);
  pthread_mutex_unlock(&batch->lock);
}

void clay_subagent_terminal_resume(ClayCommands *commands) {
  ClaySubagentBatch *batch = commands->subagent_batch;
  if (!batch || !batch->interactive) return;
  pthread_mutex_lock(&batch->lock);
  if (--batch->terminal_pauses == 0)
    clay_term_raw_enable();
  pthread_mutex_unlock(&batch->lock);
}

static int run_ok(const ClaySubagentRun *run) {
  return run->rc == 0 && !run->partial && run->summary.len > 0;
}

static void append_single_line(ClayStr *out, const char *text) {
  for (const unsigned char *p = (const unsigned char *)text; *p; p++)
    clay_str_push_char(out, *p < 0x20 || *p == 0x7f ? ' ' : (char)*p);
}

static void report_progress(ClaySubagentBatch *batch, int done) {
  if (batch->terminal_pauses) return;
  if (!done && clay_live_block_capacity() < batch->count) {
    clay_live_block_settle(&batch->block);
    return;
  }
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  double elapsed = (double)(now.tv_sec - batch->started.tv_sec) +
                   (double)(now.tv_nsec - batch->started.tv_nsec) / 1e9;
  ClayStr rows[CLAY_SUBAGENT_MAX_PARALLEL];
  for (size_t i = 0; i < batch->count; i++) {
    const ClaySubagentRun *run = &batch->runs[i];
    const char *icon = CLAY_ICON_ACTIVE;
    const char *color = CLAY_YELLOW;
    if (run->finished) {
      if (run->rc == 1) {
        icon = "-";
        color = CLAY_GRAY;
      } else if (run_ok(run)) {
        icon = CLAY_ICON_CHECK;
        color = CLAY_GREEN;
      } else {
        icon = CLAY_ICON_CROSS;
        color = CLAY_RED;
      }
    }
    clay_str_init(&rows[i]);
    clay_str_printf(&rows[i], "  %s%s%s ",
                    batch->interactive ? clay_color(color) : "", icon,
                    batch->interactive ? clay_color(CLAY_RESET) : "");
    append_single_line(&rows[i], run->description);
    clay_str_push(&rows[i], " · ");
    if (run->activity.len)
      append_single_line(&rows[i], run->activity.data);
    else if (run->finished)
      clay_str_push(&rows[i], run->rc == 1 ? "Cancelled" : "No tool calls");
    else
      clay_str_push(&rows[i], "Thinking");
    clay_str_printf(&rows[i], " (%.1fs)", run->finished ? run->seconds : elapsed);
  }
  clay_live_block_draw(&batch->block, rows, batch->count);
  for (size_t i = 0; i < batch->count; i++) clay_str_free(&rows[i]);
}

ClayJson *subagent_tool(const ClayJson *arguments, void *userdata) {
  ClayCommands *commands = userdata;
  const ClayJson *tasks = clay_json_object_get(arguments, "tasks");
  size_t count = clay_json_array_count(tasks);
  if (count == 0)
    return subagent_error("tasks must be a non-empty array");
  if (count > CLAY_SUBAGENT_MAX_PARALLEL)
    return subagent_error("at most 4 branches at once; send the rest in the "
                          "next call");
  for (size_t i = 0; i < count; i++) {
    const ClayJson *task = clay_json_array_get(tasks, i);
    if (!*clay_json_string_value(clay_json_object_get(task, "description")))
      return subagent_error("every task needs a description");
    if (!*clay_json_string_value(clay_json_object_get(task, "prompt")))
      return subagent_error("every task needs a prompt");
    const ClayJson *mode = clay_json_object_get(task, "mode");
    if (mode) {
      if (clay_json_type(mode) != CLAY_JSON_STRING)
        return subagent_error("mode must be the string \"work\" or \"inspect\"");
      const char *value = clay_json_string_value(mode);
      if (strcmp(value, "work") && strcmp(value, "inspect"))
        return subagent_error("mode must be \"work\" or \"inspect\"");
    }
  }
  if (commands->mode == CLAY_MODE_PLAN)
    return subagent_error(
        "blocked: clay is in Plan mode - a subagent would change files. "
        "Describe the plan instead, or ask the user to run /plan to switch "
        "to Act mode.");
  if (!commands->chat)
    return subagent_error("no active chat to record the runs in");

  ClaySubagentBatch *batch = calloc(1, sizeof(*batch));
  if (!batch) return subagent_error("could not allocate the subagent batch");
  batch->commands = commands;
  batch->count = count;
  batch->interactive = clay_term_is_interactive();
  pthread_mutex_init(&batch->lock, NULL);
  for (size_t i = 0; i < count; i++) {
    const ClayJson *task = clay_json_array_get(tasks, i);
    ClaySubagentRun *run = &batch->runs[i];
    run->batch = batch;
    run->description =
        clay_json_string_value(clay_json_object_get(task, "description"));
    run->prompt = clay_json_string_value(clay_json_object_get(task, "prompt"));
    const ClayJson *mode = clay_json_object_get(task, "mode");
    run->mode = mode ? clay_json_string_value(mode) : "work";
    clay_str_init(&run->summary);
    clay_str_init(&run->activity);
    clay_array_init(&run->plan.todos, sizeof(ClayTodoItem));
  }

  /* Workers can open prompts and expand reasoning, changing the cursor by
     an unknown number of rows. Forget the drawing before handing it off. */
  clay_live_block_settle(&commands->plan.block);
  if (batch->interactive) clay_term_raw_enable();
  commands->subagent_batch = batch;
  clock_gettime(CLOCK_MONOTONIC, &batch->started);

  /* All of them start at once: the wall clock is dominated by the model
     thinking, so branches that touch different files overlap almost
     perfectly. Their file writes serialize on the session's tool lock. */
  size_t started = 0;
  for (size_t i = 0; i < count; i++) {
    if (pthread_create(&batch->runs[i].thread, NULL, run_subagent,
                       &batch->runs[i]) != 0)
      break;
    started++;
  }
  for (size_t i = started; i < count; i++) {
    batch->runs[i].finished = 1;
    batch->runs[i].rc = -1;
    clay_array_free(&batch->runs[i].plan.todos);
  }

  for (;;) {
    size_t done = 0;
    pthread_mutex_lock(&batch->lock);
    for (size_t i = 0; i < count; i++)
      if (batch->runs[i].finished)
        done++;
    /* Stop polling at the first observation that all workers finished. */
    if (done < count)
      poll_cancel(batch);
    report_progress(batch, done == count);
    pthread_mutex_unlock(&batch->lock);
    if (done == count)
      break;
    clay_term_sleep_ms(100);
  }
  for (size_t i = 0; i < started; i++)
    pthread_join(batch->runs[i].thread, NULL);
  commands->subagent_batch = NULL;
  clay_live_block_settle(&batch->block);

  ClayJson *result = clay_json_object();
  ClayJson *results = clay_json_array();
  ClayStr output;
  clay_str_init(&output);
  size_t succeeded = 0;
  size_t reported = 0;
  size_t summary_bytes = 0;
  for (size_t i = 0; i < count; i++) {
    const ClaySubagentRun *run = &batch->runs[i];
    if (run->summary.len > 0) {
      reported++;
      summary_bytes += run->summary.len;
    }
    if (run_ok(run))
      succeeded++;
  }
  size_t share = summary_bytes > CLAY_SUBAGENT_SUMMARY_LIMIT
                     ? CLAY_SUBAGENT_SUMMARY_LIMIT / reported
                     : CLAY_SUBAGENT_SUMMARY_LIMIT;
  ClayTokenUsage usage = {0};
  for (size_t i = 0; i < count; i++) {
    ClaySubagentRun *run = &batch->runs[i];
    int ok = run_ok(run);
    clay_token_usage_add(&usage, &run->usage);
    ClayJson *entry = clay_json_object();
    clay_json_object_set(entry, "description",
                         clay_json_string(run->description));
    clay_json_object_set(entry, "mode", clay_json_string(run->mode));
    clay_json_object_set(entry, "ok", clay_json_bool(ok));
    clay_json_object_set(entry, "tool_calls",
                         clay_json_number(run->tool_calls));
    clay_json_object_set(entry, "seconds", clay_json_number(run->seconds));
    if (run->exhausted) {
      clay_json_object_set(entry, "exhausted", clay_json_bool(1));
      clay_json_object_set(entry, "rounds",
                           clay_json_number(CLAY_SUBAGENT_MAX_ROUNDS *
                                            CLAY_SUBAGENT_MAX_SEGMENTS));
    }
    if (!ok)
      set_run_error(entry, run);
    if (run->transcript)
      clay_json_object_set(entry, "transcript",
                           clay_json_string(run->transcript));
    clay_json_array_push(results, entry);
    clay_str_printf(&output, "%s[%s] ", output.len ? "\n\n" : "",
                    run->description);
    if (run->summary.len == 0) {
      if (run->rc == 1)
        clay_str_push(&output, "(cancelled)");
      else if (run->partial)
        clay_str_push(&output, "(round budget spent; see transcript)");
      else
        clay_str_push(&output, "(no summary came back)");
    } else if (run->summary.len <= share) {
      clay_str_push_n(&output, run->summary.data, run->summary.len);
    } else {
      size_t end = share;
      while (end && ((unsigned char)run->summary.data[end] & 0xc0) == 0x80)
        end--;
      clay_str_push_n(&output, run->summary.data, end);
      clay_str_push(&output, " […]");
    }
    clay_str_free(&run->summary);
    clay_str_free(&run->activity);
    free(run->transcript);
  }
  clay_commands_add_subagent_usage(commands, &usage);
  clay_json_object_set(result, "ok", clay_json_bool(succeeded == count));
  clay_json_object_set(result, "results", results);
  clay_json_object_set(result, "output", clay_json_string(output.data));
  if (succeeded != count)
    clay_json_object_set(
        result, "error",
        clay_json_string("not every branch finished; see results"));
  clay_str_free(&output);
  pthread_mutex_destroy(&batch->lock);
  free(batch);
  return result;
}

ClayJson *subagent_schema(void) {
  ClayJson *description = clay_json_object();
  clay_json_object_set(description, "type", clay_json_string("string"));
  clay_json_object_set(
      description, "description",
      clay_json_string("A few words naming this branch, shown to the user "
                       "while it runs."));
  ClayJson *prompt = clay_json_object();
  clay_json_object_set(prompt, "type", clay_json_string("string"));
  clay_json_object_set(
      prompt, "description",
      clay_json_string(
          "The full brief: what to build, which files are this branch's, any "
          "contract it must honour, and what its summary should answer. It "
          "cannot ask you anything once it starts."));
  ClayJson *mode = clay_json_object();
  clay_json_object_set(mode, "type", clay_json_string("string"));
  ClayJson *mode_enum = clay_json_array();
  clay_json_array_push(mode_enum, clay_json_string("work"));
  clay_json_array_push(mode_enum, clay_json_string("inspect"));
  clay_json_object_set(mode, "enum", mode_enum);
  clay_json_object_set(
      mode, "description",
      clay_json_string(
          "\"work\" (default) makes one change at a time; \"inspect\" is "
          "an independent read-only investigation with read, grep, glob and "
          "repo_map only."));
  ClayJson *task_properties = clay_json_object();
  clay_json_object_set(task_properties, "description", description);
  clay_json_object_set(task_properties, "prompt", prompt);
  clay_json_object_set(task_properties, "mode", mode);
  ClayJson *task_required = clay_json_array();
  clay_json_array_push(task_required, clay_json_string("description"));
  clay_json_array_push(task_required, clay_json_string("prompt"));
  ClayJson *task = clay_json_object();
  clay_json_object_set(task, "type", clay_json_string("object"));
  clay_json_object_set(task, "properties", task_properties);
  clay_json_object_set(task, "required", task_required);

  ClayJson *tasks = clay_json_object();
  clay_json_object_set(tasks, "type", clay_json_string("array"));
  clay_json_object_set(tasks, "items", task);
  clay_json_object_set(
      tasks, "description",
      clay_json_string("One entry per branch, up to four. All start at once "
                       "and this returns when the last one is done."));

  ClayJson *properties = clay_json_object();
  clay_json_object_set(properties, "tasks", tasks);
  ClayJson *required = clay_json_array();
  clay_json_array_push(required, clay_json_string("tasks"));
  ClayJson *schema = clay_json_object();
  clay_json_object_set(schema, "type", clay_json_string("object"));
  clay_json_object_set(schema, "properties", properties);
  clay_json_object_set(schema, "required", required);
  clay_json_object_set(schema, "additionalProperties", clay_json_bool(0));
  return schema;
}
