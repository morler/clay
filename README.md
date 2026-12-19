<div align="center">

# clay

### The focused AI coding agent for your terminal.

Bring your own model. Stay in your flow. Ship better work.

[![Release](https://img.shields.io/github/v/release/sammwyy/clay?style=flat-square&color=orange&label=release&sort=semver)](https://github.com/sammwyy/clay/releases/latest)
![Language](https://img.shields.io/badge/language-C11-blue?style=flat-square)
![Platform](https://img.shields.io/badge/platform-Linux%20%7C%20Windows-informational?style=flat-square)
![Size](https://img.shields.io/badge/binary-~90%20KB%20compressed-success?style=flat-square)

</div>

```text
◆ Clay  v0.0.4
  /help for commands  ·  Ctrl+O reasoning

› review this project and find the rough edges

◆ Agent (your-model)
  I’ll inspect the structure and trace the main flows first.

  ~/your-project · your-model    ↑ 842 ↓ 126 · ✓ 1.2s
```

Clay is a compact coding-agent harness built for people who prefer to stay in the terminal. It connects to the models you already use, works directly on your files, keeps a paper trail of what it changed, and remembers what matters between sessions.

No giant framework to learn. No crowded dashboard. A single self-contained binary, no third-party dependency besides libcurl for HTTPS.

## What is here today

| | |
| --- | --- |
| **Your models, your choice** | Connect OpenAI, OpenAI Codex (ChatGPT Plus/Pro), Grok, OpenRouter, Groq, DeepSeek, Mistral, Together AI, or any OpenAI-compatible endpoint. Browse each provider's models without leaving the terminal. |
| **Dedicated file tools** | `read`, `write`, `edit`, `glob`, `grep` operate directly on the workspace — `read`/`grep` take several targets in one call, `edit` takes several replacements in one file and still requires an exact, unique text match (no fuzzy diffing), and every path is checked against escaping the workspace root. |
| **Sandboxed by default** | On Linux, shell commands run with an isolated filesystem, a private network, and resource limits — `/workspace` is your project and `/scratch`/`/tmp` is conversation scratch space. The session's sandboxed commands share one network namespace, so a dev server started by `task_run` answers a `curl` from the next command, while nothing on your machine can route to it. Opt out with `/sandbox`. |
| **Four modes, one shortcut** | Shift+Tab cycles **Sandbox (Ask)** → **Sandbox (Auto)** → **Unleashed (Ask)** → **Unleashed (Auto)**. The first half picks where commands run; the second picks whether approvals follow `/permissions` (Ask) or are skipped entirely (Auto). The live status shows both, Ask in pink and Auto in red. |
| **Permissions & Plan mode** | `/permissions` sets which tool categories (read, edit, safe commands, all commands) run without asking; anything else prompts once, with an "always this session" option. `/plan` goes further and refuses writes/edits and mutating shell commands outright, so you can discuss an approach before anything changes. |
| **Checkpoints, not just trust** | Every `write`/`edit`/`shell_exec` call snapshots the workspace into a real git repo behind the scenes first (no libgit2 — `git` is shelled out). `/checkpoints` lists them and restores any point, even if your project isn't a git repo itself. `/undo` quickly reverses the last successful file edit without restoring the whole workspace. |
| **Memory that lasts** | Long-term memory (`/memory`) survives across every chat; a short-term scratchpad rides along with the active conversation as it grows. |
| **Context that doesn't run away** | Old tool output is collapsed to short previews automatically once a request nears the token budget — no extra model call. `/compact` goes further: it asks the model itself to write a summary (with tool output stripped first) and replaces the conversation with it. |
| **Already knows the room** | An `AGENTS.md`/`CLAY.md` in the workspace is folded into the system prompt automatically; so is `~/.clay/AGENTS.md`, the instructions that follow you into every repo. The OS, working directory, git branch, and a top-level file listing ride along too, so the model doesn't spend a turn on `pwd`/`ls`/`git branch`. |
| **Asks instead of guessing** | When an unknown would change what gets built, the model calls `ask_user` and you answer in a picker without leaving the turn — pick one of its options or type your own. Non-interactive runs (`-p`, piped stdin) get a refusal instead of a hang. |
| **Output you can read** | Answers and reasoning word-wrap inside the block indent, tool lines are clipped to one row, and a failed tool names the reason on that same line. The status line leads with the turn's spinner and elapsed time, then the model, tokens, and mode. |
| **Background tasks** | `task_run` starts a dev server, watcher, or tail in the background and returns straight away; `task_output` reads what it has printed, `task_list` shows what is alive, and `task_stop` ends it. So the model can boot a server, curl it, read the log, and shut it down inside one turn. |
| **No command hangs the session** | `shell_exec` kills a command after 120 seconds (`timeout_seconds` raises it, up to an hour) and returns everything it printed first, marked `timed_out`, instead of blocking the run forever. |
| **Delegation, when it earns it** | For a job with several real parts the model writes a `todowrite` plan, then forks the independent branches to `subagent` — up to four at once, each a fresh agent with the same tools, none of the conversation, and its own private checklist. They run in parallel (two 45s branches finish in 46s), their writes and approvals serialize so they cannot collide, and each returns a summary that feeds whatever comes next. Every run is kept whole under `~/.clay/chats/<chat>/subagents/<run>.json`. Simple tasks skip all of it. |
| **A visible plan** | `todowrite` keeps a live checklist for multi-step work - each update prints only the steps that moved, and the one in flight shows in the status row with a spinner and a `2/3` counter; `repo_map` gives a ranked overview of top-level definitions, using a built-in heuristic on Linux or `ctags` when available and a heuristic otherwise on other platforms. |
| **A budget that finishes** | One assistant message is one round, and independent calls share it. At 16, 32 and 48 rounds the model gets a short message to stop exploring and converge; if a 64-round segment is still spent, Clay resumes once from the last tool result and closes with one no-tools request that reports what changed, what was verified and what is left, instead of stopping mid-job. The budget messages are not kept in the journal. |
| **Quiet, scannable work** | A running call is described in the live status row (`Running $ make test`, `Reading: src/a.c`); once it finishes the transcript keeps one gray receipt line (`· Ran $ make test (1.2s)`) instead of reprinting the output the model already read. A failed call keeps the same single line and names the command or target plus the reason (`✗ Failed $ false exit 1`), without dumping output. A turn closes with `3 tools · 12.3s` in the status row. |
| **Bring your own tools** | `/mcp add <name> <command> [args...]` connects any Model Context Protocol server over stdio, and the `mcp` tool reaches all of them: `action=list` shows each server's tools and their argument schemas, `action=call` invokes one. One fixed tool instead of one per discovered tool, so the tool list — and the prompt prefix a provider caches — does not change when a server connects. stdio transport only: no SSE/HTTP, no OAuth. |
| **Skills, loaded on demand** | `/skill install <path>` registers any `SKILL.md`-based skill directory in place (no copying) — including ones written for other agents that use the same convention. Only each skill's name and one-line description sit in the system prompt; the model loads the full instructions itself, through a `skill` tool call, the moment a task actually needs them. |
| **Tests run themselves** | `/autotest <command>` runs your test or lint command after a successful edit (confirmed once per session) and hands any failure straight back to the model. |
| **Provider-aware token caching** | Normalizes input, output, and cached-input usage when the provider reports it; the live status shows `(cache: N%)`, while unknown cache support stays distinct from a real zero. |
| **Persistent reasoning and usage** | Reasoning is hidden by default, so a minute of thinking never floods the scroll; `Ctrl+O` expands the full text, and `"show_reasoning": true` in `~/.clay/config.json` streams it live on one self-rewriting row instead. Logs and token totals are stored with the chat journal and restored by `/resume`. |
| **A focused interface** | Streaming output, grouped tool activity, modular live status, reasoning controls, token counts, and instant cancellation stay out of the way of the prompt. |
| **HTTPS on Windows** | The Windows build uses libcurl with the native Windows certificate store, so HTTPS requests work without shipping a separate CA bundle. |

## Get to your first task

Grab a prebuilt binary from the [latest release](https://github.com/sammwyy/clay/releases/latest), or build from source and start in a safe playground:

```sh
make run
```

Then, inside Clay:

```text
/connect
/model
> help me understand this codebase
```

That is the whole loop. Connect a provider, choose a model, and describe the outcome you want.

### Install the latest release

On Linux, download and install the latest binary under
`~/.local/bin`:

```sh
curl -fsSL https://raw.githubusercontent.com/sammwyy/clay/main/install.sh | sh
```

On Windows, run the PowerShell installer and choose whether to install Clay
for the current user or all users:

```powershell
irm https://raw.githubusercontent.com/sammwyy/clay/main/install.ps1 | iex
```

Per-user installs go under `%USERPROFILE%\.clay\bin`; all-user installs go
under `Program Files\Clay`. The selected user or machine `PATH` is updated
automatically. To elevate from a non-administrator session, save
`install.ps1` locally and run it with `-AllUsers` instead of piping it to
`iex`. Run the saved script only from a directory that untrusted users
cannot modify.

Both installers require a current [GitHub CLI](https://cli.github.com/)
(`gh`); Linux also requires `curl`. Put a trusted copy of `gh` on your
`PATH` before installing, including in an elevated Windows session. No
GitHub login is required. The installers download the binary and its
`.sigstore.json` build proof. GitHub CLI verifies the proof against its
Sigstore trust roots and checks the `sammwyy/clay` release workflow and
selected tag; the installer also checks the signed asset name. Verification
uses the repository name recorded at signing time and does not detect a
later repository rename or name reuse. A missing or invalid proof (including old unsigned releases) stops the install
without changing the existing binary or `PATH`. To use an unsigned version,
build from the corresponding source instead.

To work in a real project instead:

```sh
make build
./bin/clay --cwd /path/to/your/project
```

For CI and scripting, send one prompt and exit without opening the interactive
prompt or attempting an OAuth login:

```sh
OPENAI_API_KEY=... OPENAI_MODEL=gpt-4o-mini \
  ./bin/clay --prompt "Run the test suite and summarize failures"
# -p is an alias for --prompt
```

`clay skill install/remove/enable/disable/list` manages skills directly,
without starting the agent - no provider, no HTTP, no chat:

```sh
clay skill install https://github.com/example/some-skill.git
clay skill install ./local-skill-dir
clay skill disable some-skill
clay skill              # list installed skills
```

It's the same code as the interactive `/skill` command; see "Extensibility"
below for what each subcommand does.

The environment is an in-memory override; API keys are not written to
`~/.clay`. `CLAY_PROVIDER` and `CLAY_MODEL` can be used for explicit provider
and model selection. Provider-specific credentials are:

| Provider | Variables |
| --- | --- |
| OpenAI | `OPENAI_API_KEY`, optional `OPENAI_BASE_URL`, `OPENAI_MODEL` |
| OpenAI Responses | `OPENAI_RESPONSES_API_KEY`, `OPENAI_RESPONSES_MODEL` |
| OpenRouter | `OPENROUTER_API_KEY`, optional `OPENROUTER_BASE_URL`, `OPENROUTER_MODEL` |
| Groq | `GROQ_API_KEY`, optional `GROQ_BASE_URL`, `GROQ_MODEL` |
| DeepSeek | `DEEPSEEK_API_KEY`, optional `DEEPSEEK_BASE_URL`, `DEEPSEEK_MODEL` |
| Mistral | `MISTRAL_API_KEY`, optional `MISTRAL_BASE_URL`, `MISTRAL_MODEL` |
| Together AI | `TOGETHER_API_KEY`, optional `TOGETHER_BASE_URL`, `TOGETHER_MODEL` |
| xAI/Grok API | `XAI_API_KEY` (or `GROK_API_KEY`), `GROK_MODEL` |
| Custom OpenAI-compatible | `CLAY_PROVIDER=custom`, `CLAY_API_KEY`, `CLAY_BASE_URL`, `CUSTOM_MODEL` |

When there is no saved provider selection, Clay infers the provider from the
credential variable. Provider URLs may use HTTP or HTTPS. A saved OpenAI Codex
session can be used by `-p` as-is; headless Codex sessions may provide
`OPENAI_CODEX_ACCESS_TOKEN`, `OPENAI_CODEX_REFRESH_TOKEN`,
`OPENAI_CODEX_ACCOUNT_ID`, optional `OPENAI_CODEX_ID_TOKEN` and
`OPENAI_CODEX_EXPIRES_AT` instead.

## Designed around the terminal

**A model picker that respects your time.** Connected providers become tabs. Clay retrieves a provider's models when you open it, then keeps that list available for the rest of the session.

**Reasoning when you need it.** Use `/effort` to match the model's reasoning level to the job: quick answers for small tasks, deeper thought for harder ones.

**Your workspace is part of the conversation.** When the model needs evidence, it reads, searches, and edits files directly instead of guessing — `shell_exec` is still there for everything else (builds, tests, git, other programs).

### File access and Linux race boundaries

Paths are normalized against the current workspace and checked for symlink components, including links pointing back inside it. Linux file operations also use descriptors to reduce common symlink-swap races. The model assumes a trusted local user and workspace with possible accidental or concurrent changes. These checks are not a security boundary against a malicious local process and do not promise zero races; do not rely on them to confine an adversary controlling workspace entries, mounts or process state.

- **Anchors and traversal.** A root descriptor pins the current working directory when opened, not at session start or the initial path check. Linux read opens a root per call; write/edit and undo helpers open one per read, write or unlink. Glob opens its own traversal root. repo_map uses one root for both file-list walks and reads, but reopens listed paths from that root; glob similarly reopens queued paths from its traversal root. On the openat2 path, each re-resolution enforces RESOLVE_BENEATH and rejects symlinks and magic links relative to that same pinned root. This prevents a path replacement with an escaping symlink from being followed, but a replacement by another ordinary in-root file can be observed instead of the enumerated file. The iterative walker keeps descriptors bounded independently of tree depth; it does not retain an enumeration-to-read handle chain. Checks precede these opens; separate stages are not a workspace snapshot. Linux reads try openat2 with RESOLVE_BENEATH and no symlinks or magic links, falling back only on ENOSYS, EINVAL or E2BIG to component-by-component openat with O_NOFOLLOW. Other errors, including EPERM from seccomp, fail closed; a seccomp filter can nevertheless synthesize a fallback errno. Writes and unlinks walk parents with openat and O_NOFOLLOW. Opened files are checked as regular files; walks skip symlinks. Operations may fail rather than proceed.
- **Remaining races.** An opened directory remains accessible through its descriptor if moved outside the workspace; the component fallback can continue through such a directory. The root itself can be moved after opening. Concurrent replacements and changes to opened file contents can affect results. Mount crossings are not prohibited. Hard links are not detected: a workspace hard link may expose the same inode as a file elsewhere. No inode provenance or consistent recursive snapshot is guaranteed.
- **Writes and undo.** Linux writes sync a temporary file in the opened parent. If the destination was absent when checked, creation uses Linux renameat2(RENAME_NOREPLACE) and fails if another entry appears; if the kernel or filesystem does not support it, creation fails rather than falling back to hard links. This makes new files unavailable on such environments, including when blocked by a syscall filter. Failed writes attempt to remove the uncommitted temporary file, retrying EINTR; persistent cleanup errors can leave a named file containing written data, and cleanup is best effort. Otherwise it renames over the destination. The final symlink is not followed for writing, but a concurrent replacement can be overwritten; rename is not compare-and-swap. Replacing a hard-linked name creates a new inode rather than changing its other links. Existing owner, group and permission bits are copied where possible; POSIX access ACLs are rejected, and other metadata and directory durability are not guaranteed. edit reads and writes separately, so concurrent changes can be lost. /undo stores before and after content snapshots (up to 4 MiB each, 16 entries), and refuses when current existence or bytes differ from the after snapshot or cannot be read. This is optimistic, not an atomic conflict check: a change after comparison can be overwritten or unlinked; identical bytes can hide intervening changes, and snapshot capture itself can race. Undo may be unavailable if snapshots cannot be captured.
- **Modes and exclusions.** File tools run in Clay independently of the shell sandbox and Ask/Auto approval settings; Plan mode blocks writes/edits and /undo, not external changes. Linux repo_map uses its heuristic scanner rather than ctags; lists and reads can observe different states. Linux grep no longer hands a directory path to external `grep -r`: it enumerates regular files from a pinned root descriptor and passes each pinned file descriptor to grep on stdin, so a checked path is never reopened. That costs one grep process per matched candidate and is bounded by a 4096-file candidate cap, a shared 120-second deadline and the 4 MiB capture limit; very large trees are therefore slower than a single recursive grep. The forced openat2 fallback can still continue through an intermediate directory moved outside the workspace, and hard links or mount crossings are still outside the contract. Sandbox gives each grep process a separate filesystem boundary; Unleashed does not. Arbitrary shell commands, checkpoints and other tools are outside this descriptor contract. Non-Linux file operations use path-based checks and opens, not the Linux race mitigation; Windows grep is unavailable. Ask/Auto changes approval, not confinement. Provider replacement and logout wait for active completions and model fetches to drain before freeing credentials.
- **Verification.** `make test-fs-matrix` runs workspace_fd, fs-tools, undo and repo-map tests in both the normal build and a forced `CLAY_NO_OPENAT2` build, and enables the grep swap assertions in each. `make test-tsan` builds the subagent and provider refresh tests with clang `-fsanitize=thread -O1 -g` in separate directories. The fallback build intentionally skips openat2-specific cases; sandbox-dependent cases run only where the host permits them. Skips are recorded separately and are not counted as passes.

**Isolated by default, unleashed when you want.** On Linux, `shell_exec` runs in its own user/mount/pid/network namespaces: `/workspace` maps to your project, `/scratch` and `/tmp` are a per-conversation scratch dir, host paths and inherited environment variables are unavailable, and CPU, memory, process, file-size, and wall-clock limits apply. `/sandbox` switches to Unleashed (no sandbox). Windows runs Unleashed only, for now.

**Explicit consent, not endless prompts.** Reads, edits, and a curated set of safe commands (`ls`, `cat`, `git status`, ...) are approved by default; anything else — arbitrary shell commands, mainly — asks the first time and can be remembered for the rest of the session via `/permissions`. `/plan` is the stricter mode: no writes, no edits, and a blocklist keeps `rm`/`mv`/`cp` and mutating `git` subcommands from running at all, regardless of what `/permissions` allows.

**Remembers on purpose, not by accident.** The agent saves a long-term memory entry after real decisions and bug fixes, and reads one back up in a future chat — you stay in control with `/memory`, which browses, reads, or deletes any entry.

**Cancel without losing your place.** Press `Esc` or `Ctrl-C` while Clay is generating. The generation stops, the chat is preserved, and you are back at the prompt.

**Keep background work in hand.** `/tasks` lists the commands still running in the background; select one and confirm to stop it.

**Caching without provider logic in the harness.** Clay keeps the stable system
prompt and conversation in the chat journal, then lets each provider adapter
opt into its own cache mechanism. OpenAI and Codex use a stable per-chat prompt
cache key; Grok uses the chat id for stable routing; generic OpenAI-compatible
endpoints receive normal requests unless they explicitly report cache usage.
The status line exposes only normalized usage, so `(cache: N%)` appears when
the provider actually reports cached input tokens.

**Reasoning that stays out of the way.** Supported providers stream reasoning
before the normal assistant response. By default none of it is drawn: the
answer follows the turn header directly. `Ctrl+O` expands the latest saved
reasoning log, and the reasoning text and its duration are serialized in the
chat JSON and restored with `/resume`, alongside input, output, and
cached-token usage. To watch it stream on one self-rewriting row with a
closing `Reasoning finished in Ns` line, set `"show_reasoning": true` in
`~/.clay/config.json`.

**A modular status line.** The workspace/model block, token counts, cache
percentage, sandbox mode, and elapsed time are live modules that can be
enabled, disabled, reordered, and updated independently. The display groups
them with consistent separators while keeping the prompt and streamed output
separate.

## Command center

### Providers & models

| Command | What it does |
| --- | --- |
| `/connect [openai\|openai-responses\|openai-codex\|grok\|openrouter\|groq\|deepseek\|mistral\|together\|custom]` (`/login`, `/provider`, `/providers`) | Connect a provider. OpenAI Responses uses an API key, and OpenAI Codex uses ChatGPT Plus/Pro OAuth. Groq, DeepSeek, Mistral, and Together AI use their OpenAI-compatible APIs with preset base URLs. |
| `/logout` | Choose a connected provider and remove its saved session. |
| `/model [id]` (`/models`) | Browse models by provider, or set an id directly. |
| `/effort` | Set the model reasoning effort when supported. Max is sent explicitly; support depends on the provider and model. |

For max, OpenRouter, OpenAI Responses, and Codex receive reasoning.effort, and other OpenAI-compatible providers (including custom and Grok) receive reasoning_effort. Unsupported values may be rejected by the service; Clay does not downgrade them. OpenRouter maps both max and xhigh to approximately 95% of the reasoning token budget; actual behavior depends on the model. See [OpenRouter reasoning tokens](https://openrouter.ai/docs/guides/best-practices/reasoning-tokens).

Set `"max_output_tokens": 8192` in `~/.clay/config.json` to cap output tokens
per request to the official OpenAI Chat Completions or Responses API. Omit
the setting or use `0` to use the provider default. Responses requires a cap
of at least 16 tokens. Codex OAuth and other providers use their default
output limits.

Set `"context_window": 128000` in the same file to lower the configured cap
when the request nears the selected model's context window. Clay estimates
input size and reserves 256 tokens, subject to the API's minimum output
limit. Automatic compaction uses the separate
`context_token_budget` setting in the same file. Omit it to fold old tool
results at 128,000 input tokens, set it to `0` to disable automatic
compaction, or set a positive integer as the threshold.

**Local token budget (`tpm`, optional).** Add `"tpm": <tokens per minute>` to a provider file under `~/.clay/providers/` to cap that provider's endpoint and model in Clay. Unset (or 0) means no local budget. Before each request Clay reserves half the serialised request bytes plus 4096 tokens and waits for room in a 60-second window; when the provider reports usage, that replaces the reservation even if it is higher. Without usage the reservation stands until it leaves the window. A request larger than the budget is refused at once. This is Clay's own estimate, not the provider's quota: Clay cannot read remaining quota, does not assume cached-token billing rules, and does not coordinate with other Clay processes.

**429 responses.** Clay retries an explicit HTTP or SSE 429 up to twice (three attempts), backing off about one and two seconds plus jitter. A single valid `Retry-After` of at most 30 seconds raises the wait; a wait above 30 seconds, more than 60 seconds in total, cancellation, or a discarded, duplicated, or invalid header stops the retry and keeps the original error. Permanent quota errors (`insufficient_quota`, `billing_hard_limit_reached`) are not retried, and Clay stops replaying once text, a tool call, or an error callback has been delivered.

**Rate-limit scope.** Requests from the main session and subagents share a per-process scope keyed by the provider connection generation, endpoint, and selected model. One request per scope is in flight at a time; at most eight callers wait, and waiting is cancellable and capped at ten minutes. A 429 cools that scope and doubles admission spacing from one second up to 30 seconds; each success halves it back to zero. A missing `Retry-After` uses the one-second cooldown, while a duplicated, invalid, or discarded one uses the strict 30-second cap. Waiting is not FIFO. Scope state is process-local: separate `clay` processes do not coordinate.

**Headers, errors, and platform limits.** Clay keeps `Retry-After` and a small allowlist of `X-RateLimit-*`/`RateLimit-*` headers, but only a single valid `Retry-After` drives retries; the others are reported, not converted into exact RPM or remaining quota. After the final failure the original status, a bounded raw error body, the retained headers, and the SSE/HTTP distinction are passed through unchanged. Providers, accounts, and subscriptions set their own limits and capacities, and Clay does not call any admin or usage API: such APIs may need privileges, be rate-limited themselves, differ between platforms, or not exist. Clay promises no exact quota, general quota-query command, or cross-process coordination.

### Safety & control

| Command | What it does |
| --- | --- |
| `/sandbox` | Switch between restricted Sandbox and Unleashed execution. |
| `/permissions` | Toggle auto-approval for read / edit / safe-command / all-command tool calls. |
| `/plan` | Toggle Plan mode (blocks writes/edits and mutating shell commands) vs. Act mode. |
| `/checkpoints` | Browse and restore this chat's workspace checkpoints. |
| `/undo` | Undo the last successful `write` or `edit` without restoring a full checkpoint. |
| `/exec <command>` | Run a shell command through the sandbox directly, without going through the model. |

### Extensibility

| Command | What it does |
| --- | --- |
| `/mcp` | List configured MCP servers, or `/mcp add <name> <command> [args...]` / `/mcp remove <name>`. |
| `/skill` | List installed skills, or `/skill install <path-or-git-url> [name]` / `/skill remove <name>` / `/skill enable\|disable <name>`. A git URL is cloned into `~/.clay/skills/sources/` (`git pull`s on reinstall). |
| `/autotest [<command>\|clear]` | Set (or clear) the command that runs after a successful edit. |

### Conversation

| Command | What it does |
| --- | --- |
| `/compact` | Replace the conversation with an LLM-written summary. |
| `/memory [slug]` | Browse long-term memory, or read one entry directly. `/memory forget <slug>` deletes it. |
| `/new` | Start fresh. Your next message creates a new chat. |
| `/clear` | Alias for `/new`. |
| `/resume` | Return to any saved conversation. |
| `/history [n]` | Review recent messages from the active chat. |

### General

| Command | What it does |
| --- | --- |
| `/help` | See every available command. |
| `/exit` | Close Clay. |

The repository also includes shell completions in `completions/` and a man
page in `man/clay.1`. Run `make completions man-pages` to validate those
distribution files.

### Keyboard shortcuts

| Shortcut | Action |
| --- | --- |
| `Ctrl-C` with text | Clear the current input. |
| `Ctrl-C` on an empty prompt | Exit Clay cleanly. |
| `Ctrl-L` | Clear the terminal and redraw the current prompt. |
| `Ctrl-R` | Search backward through prompt history; press again for older matches. |
| `Ctrl-O` | Expand the latest completed reasoning log (reasoning is hidden by default). |
| `Esc` or `Ctrl-C` while generating | Cancel the active response. |
| `Esc`, then `Esc` again | Clear the current input. |

## Roadmap

- [ ] Reusable skills
- [ ] Smoother use of multiple providers in one conversation
- [x] Memory across chats
- [ ] A Windows sandbox (Unleashed only today)
- [x] Command intent detection (Plan mode blocks `rm`/`mv`/`cp` and mutating `git` subcommands before they run)
- [ ] Image support
- [ ] Audio support

## Build from source

Clay needs `make`, a C compiler, and libcurl. `ctags` is optional — `repo_map` uses a built-in heuristic on Linux; on other platforms it uses `ctags` when available and falls back to the heuristic otherwise.

```sh
make build
./bin/clay --help
```

For a smaller Linux release binary without LTO, use the separate release
profile. It enables `-Os`, section garbage collection, linker stripping, and
keeps libcurl dynamically linked:

```sh
make release
./bin-release/clay --help
```

For maximum executable compression, strip first and pack with UPX:

```sh
make compress-release
```

The regular `make compress` target applies the same strip-before-UPX sequence
to `bin/clay`. UPX is optional and only affects on-disk size; it can increase
startup time and trigger false positives in some antivirus products.

Run the local unit-test suite (the network-backed OpenAI test remains an
explicit integration target):

```sh
make test
```

## For contributors

Install [Lefthook](https://lefthook.dev/) and run `lefthook install` from the
repository root. The pre-commit hook checks staged whitespace and runs the
unit and PTY tests; the pre-push hook runs the Linux file-tool matrix and
ThreadSanitizer checks (Clang required).

- [Architecture](ARCHITECTURE.md)
- [Code style](CODESTYLE.md)
- `scripts/repeat_report.py` reads saved chats and reports how often one turn
  calls the same tool with the same arguments. Before adding anything that
  blocks repeated calls, run it: a breaker with no repeats to stop only
  costs turns.
- `scripts/round_report.py` reports how many rounds a turn takes and where they
  go: round percentiles, turns that hit 48 and 64, turns over 64 requests,
  calls per assistant message, the tool mix, multi-target `paths`/`edits`
  adoption, `cd` prefixed shell calls, and messages that run
  `issues`/`git`/`make`. Run it after changing prompts or tools to see whether
  the round cost moved; `--json` is for scripts and `--self-test` checks the
  arithmetic on a synthetic fixture.

