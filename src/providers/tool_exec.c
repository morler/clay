#include "tool_exec.h"

#include "clay/array.h"
#include "clay/str.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* One in-flight or completed call of the round. */
typedef struct {
  const char *name;
  const char *arguments;
  const ClayTool *tool;
  int started;
  ClayJson *result; /* owned; NULL until the tool ran */
} ToolSlotWork;

typedef struct {
  ToolSlotWork *slots;
  size_t *indices; /* the parallel-safe slots, in source order */
  size_t in_group; /* parallel-safe calls */
  size_t next;     /* next group call to start */
  size_t active;   /* group calls running */
  int aborted;
  pthread_mutex_t lock;
  pthread_cond_t cond;
  int (*should_abort)(void *);
  void *abort_userdata;
} ToolGroup;

static void run_one(ToolGroup *group, size_t index) {
  ToolSlotWork *work = &group->slots[index];
  if (work->started)
    return;
  work->started = 1;
  const ClayTool *tool = work->tool;
  if (!tool || !tool->fn) {
    work->result = clay_json_object();
    return;
  }
  ClayJson *args = clay_json_parse(work->arguments, NULL);
  ClayJson *result = tool->fn(args, tool->userdata);
  clay_json_free(args);
  work->result = result ? result : clay_json_object();
}

static void *worker(void *argument) {
  ToolGroup *group = argument;
  for (;;) {
    pthread_mutex_lock(&group->lock);
    if (group->aborted || group->next >= group->in_group) {
      pthread_mutex_unlock(&group->lock);
      return NULL;
    }
    size_t index = group->indices[group->next++];
    group->active++;
    pthread_mutex_unlock(&group->lock);

    run_one(group, index);

    pthread_mutex_lock(&group->lock);
    group->active--;
    pthread_cond_broadcast(&group->cond);
    pthread_mutex_unlock(&group->lock);
  }
}

static void timed_wait(ToolGroup *group) {
  pthread_mutex_lock(&group->lock);
  for (;;) {
    if (group->active == 0 && group->next >= group->in_group)
      break;
    if (group->should_abort && group->should_abort(group->abort_userdata)) {
      group->aborted = 1;
      break;
    }
    /* A worker that already took its slot keeps running; the coordinator
       only waits for the in-flight ones, then cancels the rest. */
    struct timespec slice;
    clock_gettime(CLOCK_MONOTONIC, &slice);
    slice.tv_nsec += 20000000;
    if (slice.tv_nsec >= 1000000000) {
      slice.tv_nsec -= 1000000000;
      slice.tv_sec++;
    }
    pthread_cond_timedwait(&group->cond, &group->lock, &slice);
  }
  pthread_mutex_unlock(&group->lock);
}

void clay_tool_exec_calls(const ClayToolCall *calls, size_t count,
                          const ClayTool *tools, size_t tool_count,
                          ClayToolCallResult *results,
                          int (*should_abort)(void *), void *userdata) {
  if (!count)
    return;

  ToolSlotWork *slots = calloc(count, sizeof(*slots));
  if (!slots)
    return;
  size_t in_group = 0;
  for (size_t i = 0; i < count; i++) {
    const ClayTool *tool = NULL;
    for (size_t j = 0; j < tool_count; j++)
      if (strcmp(tools[j].name, calls[i].name) == 0) {
        tool = &tools[j];
        break;
      }
    slots[i].name = calls[i].name;
    slots[i].arguments = calls[i].arguments;
    slots[i].tool = tool;
    if (tool && tool->parallel_safe)
      in_group++;
  }

  size_t *indices = calloc(in_group ? in_group : 1, sizeof(*indices));
  if (!indices) {
    free(slots);
    return;
  }
  size_t index_count = 0;
  for (size_t i = 0; i < count; i++)
    if (slots[i].tool && slots[i].tool->parallel_safe)
      indices[index_count++] = i;

  ToolGroup group = {0};
  group.slots = slots;
  group.indices = indices;
  group.in_group = in_group;
  group.should_abort = should_abort;
  group.abort_userdata = userdata;
  pthread_condattr_t attr;
  pthread_condattr_init(&attr);
  pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
  pthread_cond_init(&group.cond, &attr);
  pthread_condattr_destroy(&attr);
  pthread_mutex_init(&group.lock, NULL);

  pthread_t threads[CLAY_TOOL_EXEC_MAX_PARALLEL];
  size_t spawned = 0;
  group.aborted = should_abort && should_abort(userdata);
  size_t workers = in_group < CLAY_TOOL_EXEC_MAX_PARALLEL
                       ? in_group : CLAY_TOOL_EXEC_MAX_PARALLEL;
  for (; !group.aborted && spawned < workers; spawned++)
    if (pthread_create(&threads[spawned], NULL, worker, &group) != 0)
      break;

  if (spawned) {
    timed_wait(&group);
    for (size_t i = 0; i < spawned; i++)
      pthread_join(threads[i], NULL);
  } else if (!group.aborted) {
    for (size_t i = 0; i < in_group; i++) {
      if (should_abort && should_abort(userdata)) {
        group.aborted = 1;
        break;
      }
      run_one(&group, indices[i]);
    }
  }

  /* Serial tail: everything not parallel-safe, in source order. Once the
     abort fired nothing new starts; unfinished calls stay cancelled. */
  if (!group.aborted) {
    for (size_t i = 0; i < count; i++) {
      if (slots[i].tool && slots[i].tool->parallel_safe)
        continue;
      if (should_abort && should_abort(userdata))
        break;
      run_one(&group, i);
    }
  }

  for (size_t i = 0; i < count; i++) {
    results[i].name = slots[i].name;
    results[i].result = slots[i].result; /* NULL when cancelled */
  }
  free(slots);
  free(indices);
  pthread_mutex_destroy(&group.lock);
  pthread_cond_destroy(&group.cond);
}
