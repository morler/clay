#include "../src/commands/context.h"

#include "clay/json.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static ClayJson *call(ClayCommands *commands, const char *json_args) {
    ClayJson *args = clay_json_parse(json_args, NULL);
    ClayJson *result = todowrite_tool(args, &commands->plan);
    clay_json_free(args);
    return result;
}

static int ok(ClayJson *result) {
    return clay_json_bool_value(clay_json_object_get(result, "ok"));
}

int main(void) {
    ClayCommands commands;
    memset(&commands, 0, sizeof(commands));
    clay_array_init(&commands.plan.todos, sizeof(ClayTodoItem));

    ClayJson *result =
        call(&commands, "{\"todos\":[{\"content\":\"Write tests\",\"status\":\"in_progress\"},"
                        "{\"content\":\"Ship it\",\"status\":\"pending\"}]}");
    assert(ok(result));
    const char *output = clay_json_string_value(clay_json_object_get(result, "output"));
    assert(strstr(output, "Write tests"));
    assert(strstr(output, "Ship it"));
    clay_json_free(result);
    assert(commands.plan.todos.count == 2);
    ClayTodoItem *first = clay_array_get(&commands.plan.todos, 0);
    assert(strcmp(first->content, "Write tests") == 0);
    assert(strcmp(first->status, "in_progress") == 0);

    /* Replacing with a shorter list drops the old entries, not appends. */
    result = call(&commands, "{\"todos\":[{\"content\":\"Ship it\",\"status\":\"completed\"}]}");
    assert(ok(result));
    clay_json_free(result);
    assert(commands.plan.todos.count == 1);
    ClayTodoItem *only = clay_array_get(&commands.plan.todos, 0);
    assert(strcmp(only->status, "completed") == 0);

    /* An invalid status is rejected and leaves the previous plan intact. */
    result = call(&commands, "{\"todos\":[{\"content\":\"x\",\"status\":\"done\"}]}");
    assert(!ok(result));
    clay_json_free(result);
    assert(commands.plan.todos.count == 1);

    /* Empty content is rejected. */
    result = call(&commands, "{\"todos\":[{\"content\":\"\",\"status\":\"pending\"}]}");
    assert(!ok(result));
    clay_json_free(result);

    /* failed and skipped are real states, not unknown ones. */
    result = call(&commands, "{\"title\":\"Ship the workflow view\",\"todos\":["
                             "{\"content\":\"Ship it\",\"status\":\"failed\"},"
                             "{\"content\":\"Write tests\",\"status\":\"skipped\"}]}");
    assert(ok(result));
    clay_json_free(result);
    assert(commands.plan.todos.count == 2);
    assert(strcmp(commands.plan.title, "Ship the workflow view") == 0);
    ClayTodoItem *failed = clay_array_get(&commands.plan.todos, 0);
    assert(strcmp(failed->status, "failed") == 0);

    /* The same running step keeps its activity; terminal steps do not. */
    result = call(&commands, "{\"title\":\"Ship the workflow view\",\"todos\":["
                             "{\"content\":\"Ship it\",\"status\":\"in_progress\"}]}");
    assert(ok(result));
    clay_json_free(result);
    ClayTodoItem *running = clay_array_get(&commands.plan.todos, 0);
    running->detail = strdup("Running make test");
    result = call(&commands, "{\"todos\":[{\"content\":\"Ship it\",\"status\":\"in_progress\"}]}");
    assert(ok(result));
    clay_json_free(result);
    running = clay_array_get(&commands.plan.todos, 0);
    assert(running->detail && strcmp(running->detail, "Running make test") == 0);
    result = call(&commands, "{\"todos\":[{\"content\":\"Ship it\",\"status\":\"completed\"}]}");
    assert(ok(result));
    clay_json_free(result);
    assert(!((ClayTodoItem *)clay_array_get(&commands.plan.todos, 0))->detail);
    assert(commands.plan.title &&
           strcmp(commands.plan.title, "Ship the workflow view") == 0);

    /* A new plan after the old one finished gets a fresh heading. */
    result = call(&commands, "{\"title\":\"Next job\",\"todos\":["
                             "{\"content\":\"Start over\",\"status\":\"in_progress\"}]}");
    assert(ok(result));
    clay_json_free(result);
    assert(commands.plan.title && strcmp(commands.plan.title, "Next job") == 0);

    /* Not an array at all. */
    result = call(&commands, "{\"todos\":\"nope\"}");
    assert(!ok(result));
    clay_json_free(result);

    clay_plan_clear(&commands.plan);
    clay_array_free(&commands.plan.todos);

    printf("todowrite tests passed\n");
    return 0;
}
