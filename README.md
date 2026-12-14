<div align="center">

<img src="banner.png" alt="Fyzenor Banner" width="100%" />

# Fyzenor

**A fast, modular C++17 terminal file manager featuring synchronized Kitty Graphics previews, 2D media grid inspection, embedded Lua scripting, and native Neovim integration.**

[![Version](https://img.shields.io/badge/Version-4.6.0-blue?style=for-the-badge)](https://github.com/Bimbok/fyzenor/releases)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?style=for-the-badge&logo=cplusplus)](https://isocpp.org/)
[![License](https://img.shields.io/badge/License-MIT-green?style=for-the-badge)](LICENSE)
[![Documentation](https://img.shields.io/badge/Docs-fyzenor.vercel.app-0ea5e9?style=for-the-badge)](https://fyzenor.vercel.app/)

[Full Documentation](https://fyzenor.vercel.app/) | [Installation](#installation) | [Shell Auto-CD](#usage--shell-wrapper) | [Neovim Plugin](#neovim-integration-fyzenornvim) | [Keybindings](#essential-controls)

</div>

---

## Documentation Hub

Exhaustive reference guides, TOML configuration schemas, Lua API specifications, interactive terminal simulators, Neovim setup details, and architecture diagrams now live on the official documentation site:

**[https://fyzenor.vercel.app/](https://fyzenor.vercel.app/)**

---

## Preview

<p align="center">
  <img src="Sample/1.png" width="49%" alt="Main 3-Pane Interface" />
  <img src="Sample/2.png" width="49%" alt="Kitty Graphics Media Preview" />
</p>
<p align="center">
  <img src="Sample/3.png" width="49%" alt="Visual Disk Usage Analyzer" />
  <img src="Sample/4.png" width="49%" alt="2D Grid View & Media Inspector" />
</p>

---

## Highlights

- **2D Grid View & Media Inspector (`V`)**: Responsive multi-column media grid (`cardW = 20`) with a live Media & File Details Inspector footer displaying zero-dependency image dimensions (`PNG`, `JPEG`, `GIF`, `BMP`, `WEBP`), aspect ratios, item counts, breadcrumb paths, and directory overviews.
- **Zero-Flicker Previews**: Asynchronous Kitty Graphics Protocol image/video previews (`Kitty`, `Ghostty`, `WezTerm`, `Konsole`) with DEC Mode 2026 synchronized frames, `bat` syntax highlighting, archive inspection, and media metadata inspection.
- **Full-Screen Preview (`F` / `F7`)**: Expand the selected file into a full-terminal viewer with smooth scrolling, paging, optional line numbers, and UTF-8/ANSI-aware wrapping. Reuses the async text, directory, archive-member, PDF, and media preview pipelines, regenerates full-size media thumbnails, and restores the side preview on exit.
- **Native Neovim Plugin (`fyzenor.nvim`)**: Floating modal file picker, optional `netrw` directory hijacking, multi-file buffer/split/tab opening, quickfix export, live grep, and automatic `cwd` sync (`Q` quits without changing directory).
- **Shell Auto-CD Integration (`--shell-init`)**: Native wrapper generators for **Bash**, **Zsh**, **Fish**, and **Nushell** allowing `fy` / `fyzenor` to `cd` into your final browsed directory on `q` exit (or stay put with `Q`).
- **Embedded Lua Plugin Engine**: Extend Fyzenor without recompiling C++ using Lua `5.4+` / `5.5` scripts in `~/.config/fyzenor/plugins/`.
- **Non-Blocking Operations & Task Controls**: Background copy, move, delete, zip, extract, and directory sizing with pause/resume controls (`w`), delta copy resumption, Freedesktop per-partition trash (`d` / `T` / `u`), visual `ncdu`-style disk usage (`U`), and dual-pane mode (`F2`).
- **Frecency Directory Jump (`Z`)**: Zoxide-style ranked directory jumping (`frequency × recency`) with an interactive type-to-filter overlay. Shares your shell's **zoxide** database when `zoxide` is installed, and falls back to an identical built-in store (`~/.local/share/fyzenor/frecency`) when it is not.
- **Undo / Redo (`u` / `R`)**: Reverse and replay renames, bulk renames, moves, and pastes. Copy undo trashes the duplicate instead of deleting it, and overwrite-pastes are never treated as undoable copies.
- **Read-Only Archive Browsing**: Open `.zip`, `.tar`, `.tar.gz/.xz/.bz2/.zst`, `.7z`, `.rar`, and `.jar`/`.apk` archives like directories (`l` to enter, `h` to leave). Navigate nested folders, stream member previews (`unzip -p`/`bsdtar -xOf`), and extract the current member (`e`), the selection, or the whole archive (`E`) — with zip-slip/traversal protection on every extraction.
- **XDG Open With (`O`)**: Choose any compatible desktop application for the focused file or a same-type multi-selection. Reads standard desktop entries and MIME associations, marks the current default, opens once with `Enter`, or saves a new default with `d`. Supports `%f`/`%F` paths, `%u`/`%U` URIs, terminal applications, safe argument quoting, and a system-opener fallback.
- **Git Status Integration**: Per-file badges in the listing (`M` modified, `+` staged, `?` untracked, `!` conflict — directories aggregate changes beneath them) plus the current branch with ahead/behind counts in the status bar, computed asynchronously off the UI thread (`git_status` in `config.toml`).
- **Modular C++17 Core**: Clean split architecture backed by `fyzenor_core`, POSIX process-group cancellation for `ripgrep` search, `inotify` live reload, and automated CTest unit coverage.

Full details for every feature are available at **[fyzenor.vercel.app](https://fyzenor.vercel.app/)**.

---

## Installation

### Automated Installer (Linux / macOS / Termux)

```bash
curl -fsSL https://raw.githubusercontent.com/Bimbok/fyzenor/main/install.sh | bash
```

The installer checks system dependencies, compiles with CMake (`fyzenor_core` + `fyzenor`), runs the unit test suite (`ctest`), installs the `fyzenor` and `fm` binaries, and generates starter configs under `~/.config/fyzenor/`.

### Manual Build from Source

Prerequisites: a C++17 compiler (`g++`/`clang++`), `cmake`, `libncursesw5-dev` (or `ncurses`), and `lua` (`5.4` or `5.5` development headers). Optional runtime tools: `ffmpeg`, `bat`, `ripgrep`, `zip`, `lazygit`, `zoxide`, `xdg-utils` + `file` (Open With), and `xclip`/`wl-copy`.

```bash
git clone https://github.com/Bimbok/fyzenor.git
cd fyzenor
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
./install.sh
```

### Uninstall

```bash
./uninstall.sh          # Remove binaries, man page, and desktop entry
./uninstall.sh --purge  # Also remove ~/.config/fyzenor and ~/.cache/fyzenor
```

---

## Usage & Shell Wrapper

```bash
fyzenor [directory]              # Launch TUI at directory (defaults to CWD)
fyzenor --version                # Print version information
fyzenor --shell-init <shell>     # Output auto-cd wrapper (bash|zsh|fish|nu)
```

To automatically change your shell's working directory when exiting with `q` (use `Q` to quit without changing directories), add the initializer for your shell:

```bash
# Bash (~/.bashrc) or Zsh (~/.zshrc)
eval "$(fyzenor --shell-init bash)" # or zsh
```

```fish
# Fish (~/.config/fish/config.fish)
fyzenor --shell-init fish | source
```

```nu
# Nushell (~/.config/nushell/config.nu)
fyzenor --shell-init nu | save -f ~/.cache/fyzenor-init.nu
source ~/.cache/fyzenor-init.nu
```

---

## Neovim Integration (`fyzenor.nvim`)

Fyzenor ships directly as a Neovim plugin from the `main` branch. Example setup with `lazy.nvim`:

```lua
{
  "Bimbok/fyzenor",
  event = "VeryLazy",
  opts = {
    open_for_directories = true,
    change_neovim_cwd_on_close = false,
  },
  keys = {
    { "<leader>e", "<cmd>Fyzenor<cr>", desc = "Open Fyzenor (current file)" },
    { "<leader>E", "<cmd>Fyzenor cwd<cr>", desc = "Open Fyzenor (Neovim CWD)" },
  },
}
```

See the [Neovim Integration Guide](https://fyzenor.vercel.app/) for full `opts`, commands (`:Fyzenor`, `:FyzenorToggle`, `:FyzenorCwd`), floating keymaps (`<C-v>`, `<C-x>`, `<C-t>`, `<C-q>`, `<C-f>`), and Lua API usage.

---

## Essential Controls

| Key | Action |
| :--- | :--- |
| `j` / `k` or `Down` / `Up` | Move cursor |
| `h` / `l` or `Enter` | Parent directory / Open file or folder |
| `O` | Open With compatible application (`Enter`: once, `d`: save default + open) |
| `V` | Toggle 2D Grid & Media Inspector view |
| `F` / `F7` | Full-screen preview (`j/k`: scroll, `n`: line numbers, `w`: wrap) |
| `F2` / `Tab` | Toggle Dual-Pane mode / Switch active pane |
| `Space` / `v` | Select items for batch actions |
| `y` / `x` / `p` | Copy / Cut / Paste |
| `n` / `r` / `d` / `D` | Create / Rename / Move to Trash / Permanent Delete |
| `l` on archive / `h` | Enter archive / leave (or go up inside it) |
| `e` / `E` (archive view) | Extract member or selection / extract entire archive |
| `u` / `R` | Undo / Redo file operations (rename, bulk rename, move, paste) |
| `/` / `Ctrl+F` | Filter current directory / Content search (`ripgrep`) |
| `Z` | Frecency jump to a frequently / recently used directory |
| `U` / `w` / `T` | Visual Disk Usage / Task Queue / Trash Manager |
| `q` / `Q` | Quit (`q` syncs shell CWD if wrapped; `Q` exits without changing CWD) |

Explore the complete interactive keyboard map at **[fyzenor.vercel.app](https://fyzenor.vercel.app/)**.

---

## Configuration & Plugins

Fyzenor reads user configuration from `~/.config/fyzenor/`:

- `config.toml` — UI layout, preview behavior, Kitty graphics flags, sorting, and performance tuning
- `theme.toml` — Colors, borders, icons, and optional Matugen integration
- `keys.toml` — Custom key macros with path placeholders (`$f`, `$s`)
- `plugins/` — User and community Lua plugins

All schemas and examples are documented in full at **[fyzenor.vercel.app](https://fyzenor.vercel.app/)**.

---

## Contributing & License

Contributions, bug reports, and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md) and [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).

Maintainer: **[Bimbok](https://github.com/Bimbok)** | Licensed under the **[MIT License](LICENSE)**.
