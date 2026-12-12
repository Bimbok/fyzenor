# Fyzenor v4.5.0 — Release Notes

Fyzenor 4.5.0 is a workflow-focused release: non-destructive file editing,
zoxide-style directory jumping, a much faster image preview pipeline, and live
git status in the browser. All features are covered by the CTest suite and are
verified under AddressSanitizer/UBSan with zero compiler warnings.

---

## 1. Undo / Redo for File Operations (`u` / `R`)

A bounded (50 operation), thread-safe, in-memory history for the mutations you
perform most often:

| Operation | Undo (`u`) | Redo (`R`) |
| --- | --- | --- |
| Single rename | Rename back | Rename forward |
| Bulk rename | Revert in reverse order, swaps included | Replay in original order |
| Move (cut + paste) | Move back to source | Move again |
| Copy (paste) | Duplicate is **moved to Trash**, never deleted | Re-copy from source |

- Redo is on `R` because `U` remains Visual Disk Usage.
- Overwrite (`[r]eplace`) pastes are never recorded as undoable copies, so undo
  cannot trash a path that held your original file.
- Two-phase renames (`src → temp → dest`) reverse cyclic bulk renames safely,
  and destinations occupied by unrelated files are skipped, never clobbered.
- Only successfully reverted entries move to the redo stack; any new operation
  clears redo. Permanent deletion is intentionally not undoable.
- `u` still falls back to the original trash-restore undo when the history is
  empty.

## 2. Frecency Jump Overlay (`Z`)

Zoxide-style **frequency × recency** directory jumping with an interactive
type-to-filter overlay (`Enter` jump, `Esc` close, arrows/`Ctrl+N`/`Ctrl+P`
select, UTF-8-aware editing).

- **Shared backend:** uses the `zoxide` CLI when installed (`zoxide add` on
  directory change, one `zoxide query --list --score` per overlay open), so
  history is shared with shell `z` / `zi` and with Yazi, which uses the same key.
- **Local fallback:** an identical built-in store at
  `~/.local/share/fyzenor/frecency` when zoxide is not installed. The binary
  `db.zo` is never parsed or written directly.
- Same scoring (rank ×4 <1h, ×2 <1d, ×0.5 <1w, ×0.25 older), in-order keyword
  matching, aging above total rank 10000, 90-day pruning, atomic saves, and
  merge-on-save for concurrent instances.
- Disable with `frecency = false` in `config.toml`.

## 3. Faster Image Previews

- Look-ahead prefetch of up to **3 media files on each side of the cursor**,
  re-armed from both the explicit request path and the cache-hit path so it never
  stalls. Explicit requests always preempt prefetch.
- **3 parallel grid workers**, and grid cache eviction is now oldest-first rather
  than clearing the entire map.
- ffmpeg tuning: `-threads 1`, `-c:v png -compression_level 1`, and
  `-skip_frame nokey` with fast seek for video posters.
- Dimensions come from the built-in PNG/JPEG/GIF/BMP/WEBP header parser — **no
  more ffprobe subprocess per image**.
- PNGs that already fit the preview box are sent to the terminal directly, with
  no re-encode and no cache file.
- Preview subprocesses are detached from the TTY (`-nostdin`, `</dev/null`), so
  background tools cannot swallow queued keystrokes.

## 4. Git Status Integration

- Per-file badges in the listing: **`M`** modified (yellow), **`+`** staged
  (green), **`?`** untracked (cyan), **`!`** conflict (red). Directories
  aggregate changes beneath them.
- Current **branch with ahead/behind counts** in the status bar.
- Computed on a dedicated worker thread using immutable snapshots, so rendering
  never blocks on git. The status command is scoped to the displayed directory
  and resolves the repository toplevel to map paths correctly, including
  subdirectories.
- Toggle with `git_status = true` in `config.toml`.

## 5. Rendering Fix

Git badges preserve the row's attributes and background, so the selection/hover
bar stays continuous across the icon, name, badge, gap, and date columns.

---

## Upgrade

```bash
curl -fsSL https://raw.githubusercontent.com/Bimbok/fyzenor/main/install.sh | bash
```

or, from source:

```bash
git pull
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
./install.sh
```
