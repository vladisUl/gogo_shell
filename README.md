# GOGO Shell

**English** | [Русский](README_ru.md)

A lightweight, fully local Linux shell assistant written in C that translates natural language into executable commands using an embedded language model.

**GOGO is a command generator, not a sandbox or a verified system administrator.** By default it immediately executes the generated Bash command with your current permissions. A valid-looking command can be wrong or destructive. Use `-c` to review and edit or `--dry-run` to display without execution, use an ordinary user account, and do not give it untrusted instructions. In WSL, commands can also affect accessible Windows files.

## Quick start

Supported target platforms: Linux ARM64 and x86-64, including WSL2. The installer uses the official Ubuntu CPU runtime from llama.cpp b12810; compatibility with other Linux distributions depends on their glibc and runtime libraries. ARM64 native inference was tested on Radxa Dragon Q8B. The packaged installer and x86-64/WSL2 are pending acceptance testing.

On Ubuntu/Debian and Ubuntu in WSL, install prerequisites:

```sh
sudo apt-get update
sudo apt-get install -y build-essential git curl ca-certificates pkg-config libjson-c-dev libreadline-dev libgomp1
```

Then install as your ordinary user:

```sh
git clone https://github.com/vladisUl/gogo_shell.git
cd gogo_shell
./install.sh
export PATH="$HOME/.local/bin:$PATH"
```

The PATH command applies to the current shell; add it to your shell startup file if needed. No sudo is needed for GOGO itself. The installer refuses to overwrite an existing installation or unrelated launcher.

Approximately 550 MB is downloaded: the Dale model (529 MB), one official architecture-specific binary archive (19 MB on ARM64 or 23 MB on x86-64), and matching C headers. The archive and model are verified using their published SHA-256 checksums. Only the required shared libraries and model are retained; llama-cli and llama-server are not installed. An existing llama.cpp installation is ignored.

Already have the exact model? Reuse it without another copy:

```sh
./install.sh --model /absolute/path/dale-0.8b-1.0.0-Q4_K_M.gguf
```

The installer checks its SHA-256 and creates a symbolic link. Keep the original model accessible. Advanced users can also set `GOGO_MODEL=/absolute/path/to/model.gguf` when invoking `gogo start`; this runtime override is not checksum-verified and must use the compatible Dale model.

## Usage

```sh
gogo start
gogo status
gogo -c show free disk space
gogo --dry-run show free disk space
gogo show free disk space
gogo show system uptime
gogo stop
```

Example output (the command is yellow on interactive terminals):

```text
$ gogo show free RAM
Shell command: free -h
               total        used        free      shared  buff/cache   available
...
```

| Command | Behavior |
| --- | --- |
| `gogo start` | Explicitly load the model into a local resident process |
| `gogo status` | Check whether the resident process responds |
| `gogo stop` | Unload the model and terminate the resident process |
| `gogo --dry-run <request>` | Display the generated command without executing it |
| `gogo <request>` | Display and immediately execute the generated command |
| `gogo -c <request>` | Generate an editable command; Enter runs, Ctrl+C cancels |
| `gogo --help`, `gogo -h` | Display help |
| `gogo --version` | Display version |

### Interactive command mode `-c`

```text
$ gogo -c show free disk space
> df -h
```

GNU Readline pre-fills the generated command for editing. Enter executes the edited command; Ctrl+C or an empty line cancels. Parent-shell commands such as `cd`, `export`, `source` and `alias` are printed with `Copy this command into your shell:` instead of executed. This check runs after editing and recognizes ordinary literal command words; it is not a full Bash parser, can miss complex or indirect commands, and may conservatively print ambiguous commands for copying. Execution uses a child Bash and cannot change the parent shell environment or history. `-c` requires an interactive terminal. It is not a sandbox. Its separate model prompt retains the existing JSON contract.

No automatic startup or systemd service. Every request is independent. The executable command runs in the caller's working directory, not the daemon's directory. It does not change the parent shell's working directory or environment.

The model is trained for English and Spanish. Russian requests also worked in local experiments, but language and command accuracy are not guaranteed. The `unsure`/`refuse` responses and invalid or incomplete JSON are never executed. Correct JSON does not establish that the generated command is safe or appropriate. The default execution mode does not request confirmation.

## Architecture

```text
gogo client -- local AF_UNIX socket --> gogo daemon
                                       |
                                       +-- llm.c / llm.h
                                           |
                                           +-- libllama / GGML CPU backend
                                           +-- Dale 0.8B GGUF
            <-- generated JSON -----------+
    |
    +-- display / edit / copy command, exec /bin/bash -c when requested
```

Native C API, a single resident inference process, UID-checked local IPC, no TCP ports, no external inference server, no Python, no shell-script runtime wrapper. Bash is invoked only to execute a generated shell command. The model's system prompt and request format follow Dale Contract v2. The context and sampler are cleared between requests.

### Pinned inference configuration

| Setting | Value |
| --- | --- |
| Model | Dale 0.8B 1.0.0 Q4_K_M |
| llama.cpp | b12810 / ca123ba76311290ec6ab041dd2058fed8d9f03d2 |
| Backend | CPU, mmap |
| Threads | Up to 8 |
| Context | 2048 tokens |
| Batch / ubatch | 128 / 128 |
| Max generated tokens | 200 |
| Sampling | Greedy, no thinking |
| Extra buffer types / CPU_REPACK | Disabled |

### Measured on Radxa Dragon Q8B (SC8280XP, ARM64)

Original native prototype, eight threads, same inference settings except REPACK:

| Metric | REPACK on | REPACK off |
| --- | ---: | ---: |
| Resident memory after requests | 1157.7 MiB | 665.9 MiB |
| Mean wall time for one short request (three runs) | 1.264 s | 1.562 s |
| Swap | 0 | 0 |

The optimized configuration saves about 492 MiB of resident memory. These are measurements of one short request (`show free RAM` in Russian), not a general benchmark. They do not measure shell-command correctness. Shutdown and absence of listening TCP ports were also checked on the original Q8B prototype.

## Installation layout

```text
~/.local/bin/gogo -> ~/.local/share/gogo/bin/gogo
~/.local/share/gogo/
  bin/gogo
  lib/                  # pinned llama.cpp shared libraries and CPU variants
  models/               # downloaded GGUF or a link to the existing model
  licenses/             # upstream license files
  VERSIONS
  gogo.log              # created on start
```

The executable uses a relative RPATH and resolves its model/backend directory from `/proc/self/exe`. It does not depend on a separately installed llama.cpp. An older manually installed GOGO can share the same per-UID socket, so stop it before testing this version and check `command -v gogo` for the intended launcher.

To uninstall:

```sh
gogo stop
./uninstall.sh
```

The script removes only the managed user installation and its own launcher. If you reused an external model, the original is preserved. If the daemon is running, the script refuses to uninstall until it is stopped.

## Updating an existing installation

From the repository directory (stop the daemon if running):

```sh
gogo stop
git pull --ff-only
sudo apt-get install -y libreadline-dev
./update.sh
gogo start
```

The updater rebuilds and replaces only the executable in the managed user installation. It does not download the model or runtime libraries again. To test the client without the model, stop the daemon and run `python3 tests/test_cli.py ~/.local/bin/gogo` (optional tests; Python is not a runtime dependency).

## Troubleshooting

- `gogo: command not found`: add `~/.local/bin` to PATH, or use `~/.local/bin/gogo` explicitly.
- Start failure: inspect `~/.local/share/gogo/gogo.log`.
- Missing library or `GLIBC_*`/`GLIBCXX_*` version error: the official runtime requires compatible system libraries. Use a newer compatible Linux distribution; do not replace system glibc manually.
- If a SHA-256 check fails, installation stops. Do not bypass the check.
- If `gogo start` reports an existing instance, run `gogo status` and stop the old instance before restarting.

## Source and dependencies

- `src/gogo.c`: daemon lifecycle, IPC, JSON validation and command execution.
- `src/llm.c`, `src/llm.h`: reusable native inference module.
- `Makefile`: builds only GOGO; the installer supplies the pinned headers and shared libraries.
- `install.sh`, `uninstall.sh`: installation only; neither is involved in runtime inference.

Upstream dependencies: [llama.cpp b12810](https://github.com/ggml-org/llama.cpp/releases/tag/b12810) (MIT), [Dale 0.8B GGUF by Manuel García](https://huggingface.co/manuelgscom/dale-0.8b-GGUF) (Apache-2.0), json-c (MIT), and GNU Readline (system library). GOGO is an independent project. Model weights and prebuilt dependencies are not committed to this repository.

GOGO source: MIT license. Upstream components retain their own licenses.
