#define _GNU_SOURCE

#include "clay/sandbox.h"
#include "clay/str.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int run(ClaySandboxMode mode, const char *workspace, const char *scratch, const char *command, ClayStr *output,
               int *exit_code) {
    ClaySandboxConfig config = {.mode = mode, .workspace_dir = workspace, .scratch_dir = scratch};
    ClayExecResult exec = {0};
    clay_str_clear(output);
    int rc = clay_sandbox_exec(&config, command, output, 64 * 1024, NULL, &exec);
    *exit_code = exec.exit_code;
    return rc;
}

static void collect(const char *data, size_t len, void *userdata) {
    clay_str_push_n(userdata, data, len);
}

static void test_binary_capture(ClaySandboxMode mode, const char *workspace, const char *scratch) {
    ClaySandboxConfig config = {.mode = mode, .workspace_dir = workspace, .scratch_dir = scratch};
    ClayStr output, streamed;
    clay_str_init(&output);
    clay_str_init(&streamed);
    ClayExecResult result = {0};
    ClayExecOptions options = {.on_output = collect, .user_data = &streamed, .preserve_output_nul = 1};
    assert(clay_sandbox_exec(&config, "printf 'a\\000b'", &output, 2, &options, &result) == 0);
    assert(result.exit_code == 0 && result.output_truncated);
    assert(output.len == 2 && memcmp(output.data, "a\0", 2) == 0);
    assert(streamed.len == 3 && memcmp(streamed.data, "a\0b", 3) == 0);
    clay_str_clear(&output);
    clay_str_clear(&streamed);
    assert(clay_sandbox_exec(&config, "printf 'a\\000b'", &output, 10, &options, &result) == 0);
    assert(result.exit_code == 0 && !result.output_truncated);
    assert(output.len == 3 && memcmp(output.data, "a\0b", 3) == 0);
    assert(streamed.len == 3 && memcmp(streamed.data, "a\0b", 3) == 0);
    clay_str_clear(&output);
    clay_str_clear(&streamed);
    options.preserve_output_nul = 0;
    assert(clay_sandbox_exec(&config, "printf 'a\\000b'", &output, 10, &options, &result) == 0);
    assert(result.exit_code == 0 && !result.output_truncated);
    assert(output.len == 3 && memcmp(output.data, "a?b", 3) == 0);
    assert(streamed.len == 3 && memcmp(streamed.data, "a?b", 3) == 0);
    clay_str_free(&output);
    clay_str_free(&streamed);
}

/* Probe the host separately so a product launch error cannot trigger a skip. */
static int namespace_probe(void) {
    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        int rc = unshare(CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWPID |
                         CLONE_NEWIPC | CLONE_NEWUTS | CLONE_NEWNET);
        _exit(rc == 0 ? 0 : errno);
    }
    int status;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status));
    return WEXITSTATUS(status);
}

static void assert_no_children(void) {
    assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
}

/* shell_exec cwd: the sandbox must chdir before running the command. */
static void test_cwd(ClaySandboxMode mode, const char *workspace, const char *scratch) {
    ClayStr output;
    clay_str_init(&output);
    ClayExecResult exec;
    ClaySandboxConfig config = {
        .mode = mode, .workspace_dir = workspace, .scratch_dir = scratch,
    };
    char sub[512];
    snprintf(sub, sizeof(sub), "%s/sub", workspace);
    assert(mkdir(sub, 0700) == 0);

    /* Unleashed uses the host path; sandboxed uses the workspace alias. */
    ClayExecOptions options = {0};
    options.cwd = sub;
    config.cwd = "sub";
    assert(clay_sandbox_exec(&config, "pwd", &output, 4096, &options, &exec) == 0);
    assert(exec.exit_code == 0);
    if (mode == CLAY_SANDBOX_MODE_UNLEASHED)
        assert(strstr(output.data, "/sub") != NULL);
    else
        assert(strcmp(output.data, "/workspace/sub\n") == 0 ||
               strcmp(output.data, "/workspace/sub") == 0);

    clay_str_clear(&output);
    options.cwd = scratch;
    config.cwd = "/scratch";
    assert(clay_sandbox_exec(&config, "pwd", &output, 4096, &options, &exec) == 0);
    assert(exec.exit_code == 0);
    if (mode == CLAY_SANDBOX_MODE_UNLEASHED)
        assert(strcmp(output.data, scratch) == 0 ||
               strcmp(output.data, "/scratch") == 0);
    else
        assert(strcmp(output.data, "/scratch\n") == 0 ||
               strcmp(output.data, "/scratch") == 0);

    clay_str_free(&output);
    rmdir(sub);
}

int main(void) {
    const char *strict = getenv("CLAY_TEST_REQUIRE_SANDBOX");
    int probe_error = namespace_probe();
    int restricted = probe_error == EPERM || probe_error == EACCES || probe_error == ENOSPC;
    if (probe_error && (!restricted || (strict && strcmp(strict, "1") == 0))) {
        fprintf(stderr, "FAIL: sandbox namespace probe: %s\n", strerror(probe_error));
        return 1;
    }

    char home[] = "/tmp/clay_test_sandbox_home_XXXXXX";
    assert(mkdtemp(home) && setenv("HOME", home, 1) == 0);

    char workspace_template[] = "/tmp/clay_test_workspace_XXXXXX";
    char scratch_template[] = "/tmp/clay_test_scratch_XXXXXX";
    char *workspace = mkdtemp(workspace_template);
    char *scratch = mkdtemp(scratch_template);
    assert(workspace && scratch);
    test_binary_capture(CLAY_SANDBOX_MODE_UNLEASHED, workspace, scratch);
    test_cwd(CLAY_SANDBOX_MODE_UNLEASHED, workspace, scratch);
    if (!restricted) test_cwd(CLAY_SANDBOX_MODE_SANDBOX, workspace, scratch);

    ClayStr output;
    clay_str_init(&output);
    int exit_code = -1;

    char path[] = "/tmp/clay_input_XXXXXX";
    int input = mkstemp(path);
    assert(input >= 0 && write(input, "input-ok\n", 9) == 9);
    close(input);
    input = open(path, O_RDONLY | O_CLOEXEC);
    assert(input >= 0);
    unlink(path);
    ClaySandboxConfig config = {.mode = CLAY_SANDBOX_MODE_UNLEASHED,
                                .workspace_dir = workspace, .scratch_dir = scratch};
    ClayExecResult exec;
    assert(clay_sandbox_exec_input(&config, "cat", &output, 65536, NULL, &exec, input) == 0);
    assert(exec.exit_code == 0 && strcmp(output.data, "input-ok\n") == 0);
    assert(fcntl(input, F_GETFD) & FD_CLOEXEC);
    assert(lseek(input, 0, SEEK_SET) == 0);
    clay_str_clear(&output);
    assert(clay_term_shell_exec_input("cat", &output, 65536, NULL, &exec, input) == 0);
    assert(exec.exit_code == 0 && strcmp(output.data, "input-ok\n") == 0);
    int saved = dup(STDIN_FILENO);
    assert(saved >= 0 && dup2(input, STDIN_FILENO) == STDIN_FILENO);
    assert(fcntl(STDIN_FILENO, F_SETFD, FD_CLOEXEC) == 0);
    assert(lseek(input, 0, SEEK_SET) == 0);
    clay_str_clear(&output);
    assert(clay_term_shell_exec_input("cat", &output, 65536, NULL, &exec, 0) == 0);
    assert(exec.exit_code == 0 && strcmp(output.data, "input-ok\n") == 0);
    assert(fcntl(STDIN_FILENO, F_GETFD) & FD_CLOEXEC);
    clay_str_clear(&output);
    assert(clay_sandbox_exec(&config, "cat", &output, 65536, NULL, &exec) == 0);
    assert(exec.exit_code != 0);
    assert(fcntl(STDIN_FILENO, F_SETFD, 0) == 0);
    assert(lseek(input, 0, SEEK_SET) == 0);
    clay_str_clear(&output);
    assert(clay_sandbox_exec(&config, "cat", &output, 65536, NULL, &exec) == 0);
    assert(exec.exit_code == 0 && strcmp(output.data, "input-ok\n") == 0);
    assert(dup2(saved, STDIN_FILENO) == STDIN_FILENO);
    close(saved);
    int invalid = dup(input);
    assert(invalid >= 0);
    close(invalid);
    clay_str_clear(&output);
    assert(clay_sandbox_exec_input(&config, "echo must-not-run", &output, 65536, NULL, &exec, invalid) == -1);
    assert(output.len == 0);
    assert(lseek(input, 0, SEEK_SET) == 0);
    config.mode = CLAY_SANDBOX_MODE_SANDBOX;
    ClayStr missing, staging;
    clay_str_init(&missing);
    clay_str_init(&staging);
    clay_str_printf(&missing, "%s/missing", workspace);
    clay_str_printf(&staging, "%s/.clay/sandbox", home);
    config.workspace_dir = missing.data;
    clay_str_clear(&output);
    assert(clay_sandbox_exec_input(&config, "echo must-not-run", &output, 65536, NULL, &exec, input) == 0);
    assert(exec.exit_code == 126 && strstr(output.data, "must-not-run") == NULL);
    assert_no_children();
    if (restricted) {
        assert(strstr(output.data, "clay: sandbox unshare failed"));
    } else {
        assert(strstr(output.data, "clay: sandbox workspace/scratch mount failed"));
        /* Failure occurred after the staging directory was created. */
        assert(rmdir(staging.data) == 0);
    }
    clay_str_free(&missing);
    config.workspace_dir = workspace;
    puts("PASS: sandbox startup failure reports an error and reaps the child");

    if (restricted) {
        printf("SKIP: sandbox startup and command tests: namespace probe: %s\n", strerror(probe_error));
        goto cleanup;
    }

    clay_str_clear(&output);
    assert(clay_sandbox_exec_input(&config, "cat; echo sandbox-ran", &output, 65536, NULL, &exec, input) == 0);
    assert(exec.exit_code == 0);
    assert(strstr(output.data, "input-ok\n") && strstr(output.data, "sandbox-ran"));
    assert_no_children();

    assert(run(CLAY_SANDBOX_MODE_SANDBOX, workspace, scratch,
               "echo hi > /workspace/marker && cat /workspace/marker", &output, &exit_code) == 0);
    assert(exit_code == 0);
    assert(strstr(output.data, "hi") != NULL);
    test_binary_capture(CLAY_SANDBOX_MODE_SANDBOX, workspace, scratch);

    ClayStr marker_path;
    clay_str_init(&marker_path);
    clay_str_printf(&marker_path, "%s/marker", workspace);
    FILE *marker = fopen(marker_path.data, "r");
    assert(marker != NULL);
    fclose(marker);
    assert(unlink(marker_path.data) == 0);
    clay_str_free(&marker_path);

    const char *scratch_name = strrchr(scratch, '/');
    scratch_name = scratch_name ? scratch_name + 1 : scratch;
    ClayStr scratch_command;
    clay_str_init(&scratch_command);
    clay_str_printf(&scratch_command,
                    "echo scratch-ok > /scratch/note && test -f /tmp/%s/note && cat /tmp/%s/note && "
                    "test \"$TMPDIR\" = /tmp/%s",
                    scratch_name, scratch_name, scratch_name);
    assert(run(CLAY_SANDBOX_MODE_SANDBOX, workspace, scratch, scratch_command.data, &output, &exit_code) == 0);
    clay_str_free(&scratch_command);
    assert(exit_code == 0);
    assert(strstr(output.data, "scratch-ok") != NULL);

    assert(run(CLAY_SANDBOX_MODE_SANDBOX, workspace, scratch,
               "test ! -e /home && test \"$HOME\" = /scratch && test -z \"$OPENAI_API_KEY\"", &output, &exit_code) == 0);
    assert(exit_code == 0);

    assert(run(CLAY_SANDBOX_MODE_SANDBOX, workspace, scratch,
               "test \"$(ulimit -u)\" -le 64 && test \"$(ulimit -v)\" -le 1048576", &output, &exit_code) == 0);
    assert(exit_code == 0);

    assert(run(CLAY_SANDBOX_MODE_UNLEASHED, workspace, scratch, "echo unleashed-ok", &output, &exit_code) == 0);
    assert(exit_code == 0);
    assert(strstr(output.data, "unleashed-ok") != NULL);

    assert_no_children();
    assert(rmdir(staging.data) == 0);
    ClayStr scratch_note, clay_dir;
    clay_str_init(&scratch_note);
    clay_str_init(&clay_dir);
    clay_str_printf(&scratch_note, "%s/note", scratch);
    clay_str_printf(&clay_dir, "%s/.clay", home);
    assert(unlink(scratch_note.data) == 0);
    assert(rmdir(clay_dir.data) == 0);
    clay_str_free(&scratch_note);
    clay_str_free(&clay_dir);
    puts("PASS: sandbox startup, command output and staging cleanup");

cleanup:
    close(input);
    assert(rmdir(workspace) == 0 && rmdir(scratch) == 0 && rmdir(home) == 0);
    clay_str_free(&staging);
    clay_str_free(&output);
    printf("sandbox tests passed\n");
    return 0;
}
