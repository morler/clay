#include "../src/commands/context.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void plan_write(ClayCommands *commands, const ClayOpenAICallbacks *cb,
                       const char *json) {
    cb->on_tool_call("todowrite", json, cb->userdata);
    ClayJson *args = clay_json_parse(json, NULL);
    ClayJson *result = todowrite_tool(args, &commands->plan);
    assert(clay_json_bool_value(clay_json_object_get(result, "ok")));
    cb->on_tool_result("todowrite", result, cb->userdata);
    clay_json_free(result);
    clay_json_free(args);
}

static int completion(ClayScope *scope, const ClayOpenAICallbacks *cb, void *data) {
    (void)scope;
    ClayCommands *commands = data;
    if (getenv("CLAY_PTY_TALL")) {
        plan_write(commands, cb, "{\"todos\":["
                                 "{\"content\":\"First step with a long description\",\"status\":\"completed\"},"
                                 "{\"content\":\"Second\",\"status\":\"failed\"},"
                                 "{\"content\":\"Third\",\"status\":\"skipped\"},"
                                 "{\"content\":\"Fourth\",\"status\":\"pending\"},"
                                 "{\"content\":\"Fifth\",\"status\":\"pending\"},"
                                 "{\"content\":\"Sixth\",\"status\":\"pending\"}]}");
        return 0;
    }
    plan_write(commands, cb, "{\"title\":\"Release checklist\",\"todos\":["
                             "{\"content\":\"Build\",\"status\":\"in_progress\"},"
                             "{\"content\":\"Deploy\",\"status\":\"pending\"},"
                             "{\"content\":\"Notify\",\"status\":\"pending\"}]}");
    plan_write(commands, cb, "{\"todos\":["
                             "{\"content\":\"Build\",\"status\":\"in_progress\"},"
                             "{\"content\":\"Deploy\",\"status\":\"pending\"},"
                             "{\"content\":\"Notify\",\"status\":\"pending\"},"
                             "{\"content\":\"Announce\",\"status\":\"pending\"}]}");
    cb->on_tool_call("read", "{\"path\":\"fixture.txt\"}", cb->userdata);
    ClayTodoItem *step = clay_array_get(&commands->plan.todos, 0);
    assert(step->detail && strstr(step->detail, "fixture.txt"));
    clay_term_sleep_ms(100); /* exercise a spinner frame before the receipt */
    ClayJson *result = clay_json_parse("{\"ok\":true,\"path\":\"fixture.txt\"}", NULL);
    cb->on_tool_result("read", result, cb->userdata);
    clay_json_free(result);
    cb->on_reasoning("checking the plan", cb->userdata);
    cb->on_token("Intermediate answer\nSecond response line", cb->userdata);
    plan_write(commands, cb, "{\"todos\":["
                             "{\"content\":\"Build\",\"status\":\"completed\"},"
                             "{\"content\":\"Deploy\",\"status\":\"in_progress\"},"
                             "{\"content\":\"Notify\",\"status\":\"pending\"}]}");
    assert(!((ClayTodoItem *)clay_array_get(&commands->plan.todos, 0))->detail);
    plan_write(commands, cb, "{\"todos\":["
                             "{\"content\":\"Build\",\"status\":\"completed\"},"
                             "{\"content\":\"Deploy\",\"status\":\"failed\"},"
                             "{\"content\":\"Notify\",\"status\":\"skipped\"}]}");
    if (getenv("CLAY_PTY_ABORT")) return 1;
    cb->on_token("Final answer intact", cb->userdata);
    return 0;
}

int main(void) {
    assert(setenv("OPENAI_API_KEY", "offline-key", 1) == 0);
    assert(setenv("CLAY_PROVIDER", "openai", 1) == 0);
    assert(setenv("CLAY_MODEL", "test-model", 1) == 0);
    clay_term_init();
    clay_term_set_color_enabled(0);
    ClayApp *app = clay_app_create();
    ClayCommands *commands = clay_commands_create(app);
    assert(commands && commands->selected_model);
    clay_thinking_set_visible(1);
    commands->mcp_connect_attempted = 1;
    commands->completion_test_hook = completion;
    commands->completion_test_userdata = commands;
    int ok = clay_commands_run_message(commands, "Test live plan rendering");
    assert(ok == !getenv("CLAY_PTY_ABORT"));
    assert(commands->plan.block.count == 0);
    clay_commands_destroy(commands);
    clay_app_destroy(app);
    puts("AFTER TURN");
    return 0;
}
