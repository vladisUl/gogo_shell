# GOGO Shell

**English** | [Русский](README_ru.md)

**GOGO is a Linux shell command generator** based on the local language model Dale 0.8B 1.0.0 Q4_K_M.

The program converts natural-language text requests into shell commands, allowing you to execute them directly or display them in the terminal without executing them.

Russian and English are supported.

## Quick start

Target platforms: Linux ARM64 and x86-64. The installer uses the official llama.cpp b12810 CPU libraries for Ubuntu.

| Architecture | Required glibc for standard installation |
| --- | --- |
| x86-64 | 2.35 or newer (Ubuntu 22.04 build) |
| ARM64 | 2.39 or newer (Ubuntu 24.04 build) |

These are conservative installer requirements based on the official build environments, not measured minimum ELF symbol versions. Other system libraries must also be compatible. Check your version with `getconf GNU_LIBC_VERSION`. The installer checks glibc before downloading anything.

On Ubuntu/Debian, install the required dependencies:

```sh
sudo apt-get update
sudo apt-get install -y build-essential git curl ca-certificates pkg-config libjson-c-dev libreadline-dev libgomp1
```

Then install as a regular user:

```sh
git clone https://github.com/vladisUl/gogo_shell.git
cd gogo_shell
./install.sh && export PATH="$HOME/.local/bin:$PATH"
```

If `~/.local/bin` is missing from PATH, the installer configures Bash startup files automatically. The `export` in the installation command activates PATH in the current shell immediately. GOGO itself does not require root privileges. The installer does not overwrite an existing installation or an unrelated executable.

The total download size is about 550 MB: the Dale model (529 MB), one official binary archive for the target architecture (19 MB for ARM64 or 23 MB for x86-64), and the corresponding C header files. The archive and model are verified against their published SHA-256 checksums. Only the required shared libraries and model are retained; llama-cli and llama-server are not installed. An existing llama.cpp installation is not used by default.

The installer verifies the model's SHA-256 checksum and creates a symbolic link. The original model file must remain accessible. You can also set `GOGO_MODEL=/absolute/path/to/model.gguf` when running `gogo start`. When overriding the model path at runtime, the checksum is not verified; a compatible Dale model must be used.

### Installation on older Linux systems

If your system does not meet the glibc requirement (for example, Debian 12 on ARM64), build llama.cpp **b12810** yourself on the target system. Use shared CPU libraries from that exact revision. GOGO does not provide separate legacy binaries. The following commands are a starting point for a native build; the local toolchain must support this llama.cpp version. Run them from the GOGO repository directory after installing the prerequisites above:

```sh
sudo apt-get install -y cmake
git clone --depth 1 --branch b12810 https://github.com/ggml-org/llama.cpp.git "$HOME/llama-b12810-src"
cmake -S "$HOME/llama-b12810-src" -B "$HOME/llama-b12810-src/build" \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
  -DGGML_BACKEND_DL=ON -DGGML_NATIVE=ON -DGGML_CPU_ALL_VARIANTS=OFF \
  -DLLAMA_BUILD_COMMON=OFF -DLLAMA_BUILD_TESTS=OFF \
  -DLLAMA_BUILD_EXAMPLES=OFF -DLLAMA_BUILD_TOOLS=OFF \
  -DLLAMA_BUILD_SERVER=OFF -DLLAMA_BUILD_APP=OFF -DLLAMA_BUILD_MTMD=OFF
cmake --build "$HOME/llama-b12810-src/build" --parallel 2
GOGO_LLAMA_SRC="$HOME/llama-b12810-src" ./install.sh && export PATH="$HOME/.local/bin:$PATH"
```

The installer checks the source revision, copies the local shared libraries and headers, and skips the official binary archive and its glibc requirement. The Dale model is installed as usual. Local builds are the user's responsibility. Do not upgrade or replace system glibc manually.

## Usage

```sh
gogo start
gogo status
gogo -c show free disk space
gogo show free disk space
gogo show system uptime
gogo stop
```

| Command | Action |
| --- | --- |
| `gogo start` | Load the model into memory and start the resident process |
| `gogo status` | Check whether the resident process is responding |
| `gogo stop` | Unload the model from memory and terminate the resident process |
| `gogo <request>` | Display and immediately execute the generated command |
| `gogo -c <request>` | Generate and edit the command; Enter to execute, Ctrl+C to cancel |
| `gogo --help`, `gogo -h` | Display help |
| `gogo --version` | Display the program version |

There is no automatic startup or systemd service. Each request is independent. The generated command is executed in the client's current working directory, not the daemon's. It does not change the working directory or environment of the parent shell.

The model was trained for English and Spanish. Russian-language requests also work.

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

Native C API, a single resident inference process, and local IPC with UID verification. No TCP ports, external inference server, Python, or shell-script wrappers at runtime. Bash is invoked only to execute a generated command. The system prompt and request format follow Dale Contract v2. The context and sampler state are reset between requests.

### Fixed inference parameters

| Parameter | Value |
| --- | --- |
| Model | Dale 0.8B 1.0.0 Q4_K_M |
| llama.cpp | b12810 / ca123ba76311290ec6ab041dd2058fed8d9f03d2 |
| Backend | CPU, mmap |
| Threads | Up to 8 |
| Context | 2048 tokens |
| Batch / ubatch | 128 / 128 |
| Maximum generated tokens | 200 |
| Sampling | Greedy, no thinking |
| Extra buffer types / CPU_REPACK | Disabled |

### Measurement results on Radxa Dragon Q8B (SC8280XP, ARM64)

Original native prototype, eight threads, identical inference settings except for REPACK:

| Parameter | REPACK ON | REPACK OFF |
| --- | ---: | ---: |
| Resident memory after requests | 1157.7 MiB | 665.9 MiB |
| Average total processing time for one short request (three runs) | 1.264 s | 1.562 s |
| Swap | 0 | 0 |

The optimized configuration saves about 492 MiB of resident memory. These measurements are for a single short request (`show available RAM`, in Russian), not a general benchmark. They do not measure the correctness of generated commands. Process termination and the absence of listening TCP ports were also verified on the original Q8B prototype.

## Installation layout

```text
~/.local/bin/gogo -> ~/.local/share/gogo/bin/gogo
~/.local/share/gogo/
  bin/gogo
  lib/                  # pinned llama.cpp libraries and CPU backends
  models/               # downloaded GGUF or a link to an existing model
  licenses/             # third-party licenses
  VERSIONS
  gogo.log              # created on startup
```

The executable uses a relative RPATH and resolves the model and backend directories via `/proc/self/exe`. A separate llama.cpp installation is not required. An older manually installed GOGO instance may use the same socket for the given UID. Before testing the new version, stop the old instance and use `command -v gogo` to check which executable will be launched.

To uninstall:

```sh
gogo stop
./uninstall.sh
```

The script removes only the user installation it manages and its own launcher symlink. If an external model was used, its original file is preserved. If the daemon is running, the script refuses to uninstall until it is stopped.

## Updating an existing installation

In the repository directory, run the following (stop the daemon if it is running):

```sh
gogo stop
git pull --ff-only
sudo apt-get install -y libreadline-dev
./update.sh
gogo start
```

The script rebuilds and replaces only the executable in the standard user installation. The model and libraries are not downloaded again. To test the client without the model, stop the daemon and run `python3 tests/test_cli.py ~/.local/bin/gogo` (optional tests; Python is not required to run GOGO).

## Troubleshooting

- `gogo: command not found`: add `~/.local/bin` to PATH or run `~/.local/bin/gogo` directly.
- Startup failure: check `~/.local/share/gogo/gogo.log`.
- Missing library or `GLIBC_*`/`GLIBCXX_*` version error: the official libraries require compatible system libraries. Use a newer compatible Linux distribution or build llama.cpp as described above; do not replace the system glibc manually.
- If the SHA-256 checksum does not match, installation stops. Do not disable this check.
- If `gogo start` reports an existing instance, run `gogo status` and stop the old instance before restarting.

## Source code and dependencies

- `src/gogo.c`: daemon management, IPC, JSON validation, and command execution.
- `src/llm.c`, `src/llm.h`: reusable native inference module.
- `Makefile`: compiles only GOGO; the installer provides pinned header files and shared libraries.
- `install.sh`, `uninstall.sh`: used only for installation and removal; not involved in inference.

Third-party dependencies: [llama.cpp b12810](https://github.com/ggml-org/llama.cpp/releases/tag/b12810) (MIT), [Dale 0.8B GGUF by Manuel García](https://huggingface.co/manuelgscom/dale-0.8b-GGUF) (Apache-2.0), json-c (MIT), and GNU Readline (system library). GOGO is an independent project. Model weights and prebuilt binary dependencies are not included in the repository.

GOGO source code is distributed under the MIT license. Third-party components retain their own licenses.
