# GBM — Gradle Build Manager

A single-file, zero-dependency Win32 console tool for building Android Gradle projects, installing APKs, opening build outputs, and syncing with Git—from an interactive TUI or a one-line CLI command.

Built in plain C++98 + Win32 APIs so it compiles into a small standalone `.exe` and runs on anything from Windows XP up (Vista+ APIs are loaded dynamically).

## Features

- **Interactive TUI** with off-screen diff rendering (flicker-free), live **type-to-filter** on the project list, and quick toggles for Clean, Install, Open, Commit, and Push.
- **Direct CLI mode** with fuzzy, case-insensitive project matching and bundled short flags (`gbm myapp -dci`).
- **Command links & `Win+R` support**: Add `gbm` to your user `PATH` and create short aliases (e.g. `bt` → `bt -d` builds debug from anywhere).
- **Product flavor detection** from `app/build.gradle(.kts)` (comment- and string-safe) with exact token matching when locating `.apk` / `.aab` outputs.
- **Per-project remembered state**: Remembers the last preset and flavor per project so `--last` and menu defaults stay accurate when switching projects.
- **Built-in Git workflow**: Per-project repo URL & branch config, automatic Android `.gitignore` creation on `git init`, commit, and push—validated *before* running Gradle.
- **Pre-flight checks**: Verifies `git.exe`, repo URL/origin (for `-p`), and `adb.exe` (for `-i`) before spending time building.
- **Gradle flag pass-through**: Forward extra flags like `--offline` or `--stacktrace` after `--`.
- **Clean `Ctrl+C` handling**: Terminates the full Gradle process tree cleanly with no lingering `Terminate batch job (Y/N)?` prompt.

## Quick Start

### 1. Build from source

**MSVC (Visual Studio)** — run the included script from this folder:
```bat
build.bat
```
If `gbm.rc` is present, `build.bat` automatically compiles and embeds `gbm.ico` into `GBM.exe`.
The build script can also build an x86 version. A prebuilt **`GBM_x86.exe`** is available to download from the project’s GitHub Releases.

**MinGW (g++)**:
```bat
g++ -O2 -s -static gbm.cpp -o gbm.exe
```

### 2. Install onto `PATH` (optional)

```bat
GBM.exe --setup
```
Adds `%USERPROFILE%\.config\gbm\bin` to your user `PATH` and registers `App Paths` so `gbm` works from new terminals and `Win+R`.

Create a short alias for a project:
```bat
gbm --link bt MyBigTodoApp
bt -dci
```

## Usage

```text
gbm                         Interactive TUI (pick project, flavor, build)
gbm <appname> [flags]       Direct mode (fuzzy, case-insensitive name)
<alias> [flags]             Run via a linked alias
```

### Build Flags

| Flag | Description |
| :--- | :--- |
| `-d`, `--debug` | Build debug APK |
| `-r`, `--release` | Build release APK |
| `-b`, `--aab` | Build release AAB bundle |
| `-c`, `--clean` | Clean first (clean only if no build flag is set) |
| `-i`, `--install` | Run `adb install -r` on the resulting APK |
| `-o`, `--open` | Open the output folder in Explorer and select the artifact |
| `-l`, `--last` | Repeat the last project, preset, and flavor |
| `-f`, `--flavor <name>` | Target a specific `productFlavor` |
| `--dry-run` | Print the Gradle command without running it |
| `-- <gradle args>` | Pass extra flags directly to Gradle |

### Git Flags

Repo URL and branch are saved per project in `config.ini`.

| Flag | Description |
| :--- | :--- |
| `-g`, `--commit` | Run `git add -A` and commit (after build, if building) |
| `-p`, `--push` | Push to the project's configured repo (`-gp` commits and pushes) |
| `-m`, `--message <msg>` | Commit message (defaults to `GBM: <project> - <date time>`) |
| `--repo <url>` | Set the project's remote repo URL |
| `--branch <name>` | Set the project's target branch |
| `--git-status` | Show `git status -sb` for the project |

### Command Links & Setup

| Flag | Description |
| :--- | :--- |
| `--setup` | Add `gbm` to your user `PATH` and register `Win+R` |
| `--link <name> [project]` | Create a short command link (optionally pinned to a project) |
| `--unlink <name>` | Remove a command link |
| `--update-links` | Re-point all links to the current `gbm.exe` (after moving/rebuilding) |
| `--links` | List installed links and their type/status |
| `--uninstall` | Remove all links and the `PATH` entry |
| `--settings` | Open the interactive settings menu |
| `--list` | List detected Android projects |
| `--root <dir>` | Set and save the projects root directory |
| `-h`, `--help` | Show CLI help |

## Examples

```bat
:: Build debug, clean first, and install via adb
gbm myapp -dci

:: Build release with extra Gradle flags
gbm myapp -r -- --offline --stacktrace

:: Configure a Git remote once, then build, commit, and push
gbm myapp --repo https://github.com/me/myapp.git --branch main
gbm myapp -r -gp -m "release 1.2"

:: Repeat the last build for the last used project
gbm -l
```

## Configuration

- **Default projects root:** `%USERPROFILE%\AndroidStudioProjects` (override with `GBM_ROOT` env var or `--root <dir>`)
- **Config file:** `%USERPROFILE%\.config\gbm\config.ini`
- **Command links folder:** `%USERPROFILE%\.config\gbm\bin`

## Project Files

- `gbm.cpp` — Complete single-file source
- `gbm.ico` — Multi-resolution application icon (`16×16` to `256×256`)
- `gbm.rc` — Windows resource file embedding `gbm.ico`
- `build.bat` — Automatic Visual Studio build script (`cl.exe` + `rc.exe`)
