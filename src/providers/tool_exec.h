#ifndef CLAY_PROVIDERS_TOOL_EXEC_H
#define CLAY_PROVIDERS_TOOL_EXEC_H

#include "clay/json.h"
#include "clay/providers/openai.h"

/* Scheduling for one assistant message's tool calls. Parallel-safe calls
   (tools[].parallel_safe) run concurrently, up to CLAY_TOOL_EXEC_MAX_PARALLEL
   at a time; everything else runs serially in source order. The caller
   builds the assistant message and the tool result messages; this only runs
   the tools. */

#define CLAY_TOOL_EXEC_MAX_PARALLEL 4

/* One assistant tool call, in source order. */
typedef struct {
  const char *name;
  const char *arguments; /* raw arguments JSON, borrowed */
  int parallel_safe;     /* from the registered tool */
} ClayToolCall;

/* One executed call's outcome, in source order. `result` is owned; NULL when
   the call was cancelled before it started. */
typedef struct {
  const char *name;
  ClayJson *result; /* owned; NULL when cancelled */
} ClayToolCallResult;

/* Runs every call: parallel-safe ones concurrently (bounded), the rest
   serially in source order. `results` holds one entry per call, in source
   order; a cancelled call's result is NULL. The caller frees every result
   with clay_json_free. `should_abort` (may be NULL) is polled by the
   coordinator; once it fires, queued calls are cancelled. */
void clay_tool_exec_calls(const ClayToolCall *calls, size_t count,
                          const ClayTool *tools, size_t tool_count,
                          ClayToolCallResult *results,
                          int (*should_abort)(void *), void *userdata);

#endif /* CLAY_PROVIDERS_TOOL_EXEC_H */
