"""Offline command-routing and /exec regressions against the real Linux CLI."""

import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

OUTPUT_LIMIT = 64 * 1024


def run(binary, workspace, env, *args, commands=""):
    return subprocess.run(
        [binary, *args],
        input=commands,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        encoding="utf-8",
        cwd=workspace,
        env=env,
        timeout=30,
        check=False,
    )


def exec_session(binary, workspace, env, mode, command):
    config = Path(env["HOME"]) / ".clay" / "config.json"
    config.write_text(json.dumps({"sandbox_mode": mode, "use_integrated_shell": True}), encoding="utf-8")
    result = run(binary, workspace, env, commands=f"/exec {command}\n/exit\n")
    assert result.returncode == 0, (command, result.returncode, result.stdout[-1000:])
    assert "Goodbye." in result.stdout, result.stdout[-1000:]
    return result.stdout


def check_sandbox(binary, workspace, env):
    # Clay's help builtin prints text that external shells do not print.
    output = exec_session(binary, workspace, env, "sandbox", "help")
    denial = re.search(r"clay: sandbox unshare failed: (Operation not permitted|Permission denied)", output)
    if "exit 126" in output and denial:
        print(f"SKIP: sandboxed integrated Shell: namespace creation denied ({denial[1]})")
        return
    assert "exit 0" in output and "shell: clay parser; builtins run in-process" in output, output
    print("PASS: sandboxed integrated Shell help builtin")


def main():
    binary = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="clay-cli-") as tmp:
        root = Path(tmp)
        home, workspace = root / "home", root / "workspace"
        (home / ".clay").mkdir(parents=True)
        workspace.mkdir()
        # Do not inherit real provider credentials, proxy settings or config.
        # Only command sessions run; no provider request is needed.
        env = {
            "HOME": str(home),
            "PATH": os.defpath,
            "LC_ALL": "C",
            "NO_COLOR": "1",
            "OPENAI_API_KEY": "clay-test-not-a-secret",
            "OPENAI_BASE_URL": "http://127.0.0.1:1/v1",
            "OPENAI_MODEL": "clay-test",
        }

        for command, expected in (("true", 0), ("false", 1)):
            direct = run(binary, workspace, env, "shell", command)
            assert direct.returncode == expected, (command, direct.returncode, direct.stdout)
            output = exec_session(binary, workspace, env, "unleashed", command)
            assert re.search(rf"\bexit {expected}\b", output), output
        output = exec_session(binary, workspace, env, "unleashed", "echo cli-route-marker")
        assert "cli-route-marker" in output.splitlines(), output
        print("PASS: shell and /exec routing, output and command status")

        (workspace / "payload.txt").write_bytes(b"x" * OUTPUT_LIMIT + b"CLAY_OUTPUT_TAIL\n")
        output = exec_session(binary, workspace, env, "unleashed", "cat payload.txt")
        assert any(line.endswith("(output truncated)") for line in output.splitlines()), output[-1000:]
        assert "CLAY_OUTPUT_TAIL" not in output, output[-1000:]
        kept = [len(line) for line in output.splitlines() if line.startswith("xxxx")]
        assert kept == [OUTPUT_LIMIT], kept
        print("PASS: /exec retains exactly 64 KiB and reports truncation")

        check_sandbox(binary, workspace, env)


if __name__ == "__main__":
    main()
