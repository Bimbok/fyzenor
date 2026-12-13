# Fyzenor v4.6.0 — Release Notes

Fyzenor 4.6.0 adds a complete XDG **Open With** workflow, read-only archive
navigation, and important process-execution hardening. The release is covered by
unit and isolated end-to-end tests, builds without `-Wall -Wextra` warnings, and
passes AddressSanitizer, UndefinedBehaviorSanitizer, and ThreadSanitizer test runs.

---

## 1. Open With — XDG Desktop Applications (`O`)

Press `O` on a file to choose which compatible desktop application should open
it. The normal `Enter` / `l` opener is unchanged, so the new chooser is available
exactly when you need an alternative viewer, editor, player, or browser.

| Key | Action |
| --- | --- |
| `O` | Open the application chooser |
| `j` / `k`, arrows, `Ctrl+N` / `Ctrl+P` | Move through applications |
| `g` / `G`, `PgUp` / `PgDn` | Jump or page through the list |
| `Enter` | Open once without changing the saved default |
| `d` | Save the selected application as the MIME default and open |
| `Esc` / `q` | Cancel without launching or changing associations |

The current default appears first with a `[default]` marker. Terminal
applications are identified as well.

### Selection behavior

- With no multi-selection, the chooser operates on the focused file.
- A multi-selection is supported when every selected file has the same detected
  MIME type; mixed-type selections are rejected before anything launches.
- Directories are skipped because normal directory navigation already handles
  them.
- Virtual archive members must be extracted before they can be passed to a
  desktop application.

### XDG discovery and defaults

Fyzenor detects file types with `xdg-mime query filetype`, falling back to
`file --brief --mime-type`. It discovers applications through standard XDG
locations and configuration:

- `applications/*.desktop` under `XDG_DATA_HOME` and `XDG_DATA_DIRS`;
- `mimeapps.list` under `XDG_CONFIG_HOME`, `XDG_CONFIG_DIRS`, and XDG data
  directories;
- desktop-specific association files derived from `XDG_CURRENT_DESKTOP`;
- `Default Applications`, `Added Associations`, and `Removed Associations`;
- localized `Name` values, `TryExec`, `Hidden`, `NoDisplay`, exact MIME
  declarations, and `type/*` wildcards.

Higher-priority user entries override system entries with the same desktop-file
ID. The first available default is followed by explicit associations and then
other compatible applications sorted by localized name.

Pressing `d` persists the choice with:

```bash
xdg-mime default APPLICATION.desktop MIME/TYPE
```

This normally updates `~/.config/mimeapps.list`. If persistence fails, Fyzenor
reports the error and still attempts the requested one-time launch.

### Correct desktop `Exec` expansion

Desktop `Exec` values are parsed as argument lists—not treated as unchecked
shell templates. Multi-file behavior follows the application's declared field
codes:

| Field | Expansion | Multi-selection behavior |
| --- | --- | --- |
| `%f` | One local path | Launch once per file |
| `%u` | One `file://` URI | Launch once per file |
| `%F` | All local paths as separate arguments | One launch |
| `%U` | All paths as separate URIs | One launch |
| No file field | Append all local paths | One launch |

`%i`, `%c`, `%k`, `%%`, deprecated field-code removal, and the optional `Path=`
working directory are also supported. Local paths are made absolute before
changing the application's working directory, and URI values are percent-encoded.

Every resulting argument is shell-quoted. Spaces, quotes, backticks, dollar
signs, command substitutions, and other shell metacharacters in filenames remain
literal data rather than executable shell syntax.

### Terminal and graphical applications

- `Terminal=true`: Fyzenor suspends ncurses, runs the application interactively
  in the current terminal, and then restores the interface.
- `Terminal=false`: graphical applications launch detached with stdin, stdout,
  and stderr redirected so they cannot steal keystrokes or corrupt the TUI.
- If no compatible application is registered, `Enter` offers the system opener:
  `xdg-open` on Linux/Unix or `open` on macOS.

The XDG engine lives in the ncurses-independent `src/open_with.{h,cpp}` module;
`fm_overlays.cpp` contains only the chooser UI and launch lifecycle.

---

## 2. Read-Only Archive Browsing

Archives can now be entered and navigated like directories:

- Press `l` on a supported archive to enter it; press `h` to ascend or leave.
- Nested archive directories are synthesized from member paths.
- The status bar displays locations such as `demo.zip::/docs/guides`.
- Text member previews stream through the existing asynchronous preview worker
  without extracting files to disk.
- Press `e` to extract the highlighted member or current selection, and `E` to
  extract the entire archive into the original real directory.
- Archive creation, rename, deletion, and other mutations remain blocked in this
  read-only view.

Supported inputs include zip, tar and compressed tar variants, 7z, rar, and
zip-based packages such as jar and apk, depending on the available archive tools.

Extraction rejects absolute paths, `..` traversal, Windows drive/UNC paths, and
backslash traversal. Directory members include their nested contents. Listing
output is bounded to 8 MB, and archive parsing/navigation is implemented in the
standalone `src/archive_browser.{h,cpp}` module.

Current limits: member previews are text-based, image/video members require
extraction, and archives nested inside archives are not entered.

---

## 3. Process and Shell Hardening

### Macro expansion cannot inject commands

Custom macro `$f` and `$s` substitutions now shell-quote every substituted path
through the shared `expandMacroCommand()` helper. A filename containing quotes,
backticks, or `$()` can no longer escape the intended macro command.

### Real subprocess exit codes

`system()` wait statuses are decoded with `WIFEXITED` / `WEXITSTATUS` and signal
mapping (`128 + signal`). Background tasks, shell commands, and macros now report
meaningful codes—for example, `1` instead of the raw encoded value `256`.

### CI runs the test suite

The CI build now runs:

```bash
ctest --test-dir build --output-on-failure
```

A dedicated ASan/UBSan job builds and runs the unit tests with sanitizers
enabled, preventing a successful compile from silently shipping with failing
regression tests.

---

## 4. Verification

This release includes regression coverage for:

- desktop-entry parsing and localized application names;
- XDG association priority, removed entries, and user-over-system overrides;
- wildcard MIME declarations and `TryExec` / `Hidden` / `NoDisplay` behavior;
- `%f`, `%F`, `%u`, `%U`, icon/name/desktop fields, and malformed `Exec` input;
- absolute path handling and application working directories;
- macro escaping and decoded subprocess exit statuses;
- archive parsing, nested prefixes, extraction commands, and traversal rejection.

Isolated end-to-end tests used temporary XDG directories and recorder
applications to verify single- versus multi-file launches, terminal applications,
default persistence, and hostile filenames without modifying the host desktop
configuration.

Verification completed for this release:

- warning-free C++17 builds;
- CTest and direct `fyzenor_tests` runs;
- AddressSanitizer + UndefinedBehaviorSanitizer;
- ThreadSanitizer;
- documentation lint and production build.

---

## 5. Dependencies and Compatibility

There are no new mandatory build dependencies and no configuration migration is
required.

For the complete Open With experience, install the optional runtime tools:

- `xdg-utils` (`xdg-mime`, `xdg-open`);
- `file` as the MIME-detection fallback.

Without registered XDG applications, the chooser retains the system-opener
fallback. Existing keybindings and the normal `Enter` opener are unchanged.

---

## Upgrade

```bash
curl -fsSL https://raw.githubusercontent.com/Bimbok/fyzenor/main/install.sh | bash
```

Or build from source:

```bash
git pull
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
./install.sh
```

Verify the installed version with:

```bash
fyzenor --version
# Fyzenor version 4.6.0
```
