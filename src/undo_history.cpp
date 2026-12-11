#include "undo_history.h"

#include <system_error>
#include <unordered_set>
#include <unistd.h>

namespace {

std::string resultPrefix(bool isUndo) {
  return isUndo ? "Undone: " : "Redone: ";
}

// Generates a unique sibling path used as a temporary staging location during
// two-phase renames. Staying in the same directory keeps the rename atomic and
// on the same filesystem.
fs::path makeTempPath(const fs::path& base, size_t index) {
  static unsigned long counter = 0;
  return base.parent_path() / (".fy_undo_" + std::to_string(getpid()) + "_" +
                               std::to_string(index) + "_" + std::to_string(++counter));
}

} // namespace

UndoHistory::UndoHistory(TrashFn trashFn) : trashFn_(std::move(trashFn)) {}

void UndoHistory::setTrashFn(TrashFn fn) {
  std::lock_guard<std::mutex> lock(mutex_);
  trashFn_ = std::move(fn);
}

bool UndoHistory::pathExists(const fs::path& p) {
  std::error_code ec;
  // symlink_status so that broken symlinks still count as existing.
  return fs::symlink_status(p, ec).type() != fs::file_type::not_found && !ec;
}

bool UndoHistory::copyPath(const fs::path& from, const fs::path& to) {
  std::error_code ec;
  if (to.has_parent_path()) {
    fs::create_directories(to.parent_path(), ec);
    ec.clear();
  }

  auto st = fs::symlink_status(from, ec);
  if (ec || st.type() == fs::file_type::not_found) {
    return false;
  }

  if (fs::is_symlink(st)) {
    fs::path target = fs::read_symlink(from, ec);
    if (ec)
      return false;
    fs::create_symlink(target, to, ec);
    return !ec;
  }

  if (fs::is_directory(st)) {
    fs::create_directories(to, ec);
    if (ec)
      return false;
    for (const auto& child : fs::recursive_directory_iterator(
             from, fs::directory_options::skip_permission_denied, ec)) {
      if (ec)
        break;
      fs::path rel = child.path().lexically_relative(from);
      fs::path childDest = to / rel;
      std::error_code childEc;
      auto childSt = child.symlink_status(childEc);
      if (childEc)
        continue;
      if (fs::is_symlink(childSt)) {
        fs::path linkTarget = fs::read_symlink(child.path(), childEc);
        if (childEc)
          continue;
        if (childDest.has_parent_path())
          fs::create_directories(childDest.parent_path(), childEc);
        childEc.clear();
        fs::create_symlink(linkTarget, childDest, childEc);
      } else if (fs::is_directory(childSt)) {
        fs::create_directories(childDest, childEc);
      } else if (fs::is_regular_file(childSt)) {
        if (childDest.has_parent_path())
          fs::create_directories(childDest.parent_path(), childEc);
        childEc.clear();
        fs::copy_file(child.path(), childDest, fs::copy_options::overwrite_existing, childEc);
      }
    }
    return true;
  }

  if (fs::is_regular_file(st)) {
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    return !ec;
  }
  return false;
}

bool UndoHistory::movePath(const fs::path& from, const fs::path& to) {
  if (!pathExists(from))
    return false;
  if (from == to)
    return true;

  std::error_code ec;
  if (to.has_parent_path()) {
    fs::create_directories(to.parent_path(), ec);
    ec.clear();
  }

  fs::rename(from, to, ec);
  if (!ec)
    return true;

  // Cross-device move (or other rename failure): fall back to copy + delete.
  if (!copyPath(from, to))
    return false;
  fs::remove_all(from, ec);
  return !ec;
}

void UndoHistory::record(UndoOpType type, const std::string& label,
                         std::vector<UndoEntry> entries) {
  std::vector<UndoEntry> cleaned;
  cleaned.reserve(entries.size());
  for (auto& e : entries) {
    if (e.src.empty() || e.dest.empty() || e.src == e.dest)
      continue;
    cleaned.push_back(std::move(e));
  }
  if (cleaned.empty())
    return;

  std::lock_guard<std::mutex> lock(mutex_);
  if (undoStack_.size() >= MAX_OPERATIONS)
    undoStack_.pop_front();
  undoStack_.push_back({type, label, std::move(cleaned)});
  redoStack_.clear();
}

bool UndoHistory::canUndo() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return !undoStack_.empty();
}

bool UndoHistory::canRedo() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return !redoStack_.empty();
}

size_t UndoHistory::undoCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return undoStack_.size();
}

size_t UndoHistory::redoCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return redoStack_.size();
}

std::string UndoHistory::nextUndoLabel() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return undoStack_.empty() ? "" : undoStack_.back().label;
}

std::string UndoHistory::nextRedoLabel() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return redoStack_.empty() ? "" : redoStack_.back().label;
}

void UndoHistory::clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  undoStack_.clear();
  redoStack_.clear();
}

UndoHistory::Result UndoHistory::undo() {
  UndoOperation op;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (undoStack_.empty()) {
      Result r;
      r.message = "Nothing to undo";
      return r;
    }
    op = undoStack_.back();
    undoStack_.pop_back();
  }

  Result res = apply(op, true);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    // Re-queue fully failed operations so the history is not silently lost.
    if (res.attempted && res.succeeded == 0) {
      undoStack_.push_back(op);
    }
  }
  return res;
}

UndoHistory::Result UndoHistory::redo() {
  UndoOperation op;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (redoStack_.empty()) {
      Result r;
      r.message = "Nothing to redo";
      return r;
    }
    op = redoStack_.back();
    redoStack_.pop_back();
  }

  Result res = apply(op, false);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (res.attempted && res.succeeded == 0) {
      redoStack_.push_back(op);
    }
  }
  return res;
}

UndoHistory::Result UndoHistory::applyCopy(const UndoOperation& op, bool isUndo,
                                           std::vector<bool>& ok) {
  Result res;
  res.attempted = true;
  res.label = op.label;

  const size_t n = op.entries.size();
  for (size_t step = 0; step < n; ++step) {
    // Undo reverts in reverse order, redo replays in original order.
    size_t i = isUndo ? (n - 1 - step) : step;
    const fs::path& src = op.entries[i].src;
    const fs::path& dest = op.entries[i].dest;

    bool success = false;
    if (isUndo) {
      // Reverting a copy means discarding the duplicate we created. Only ever
      // trash it, never permanently delete, and only if it is still there.
      if (!pathExists(dest)) {
        success = false;
      } else if (trashFn_) {
        success = trashFn_(dest);
      }
    } else {
      if (pathExists(src) && !pathExists(dest)) {
        success = copyPath(src, dest);
      }
    }

    if (success) {
      ok[i] = true;
      res.succeeded++;
    } else {
      res.failed++;
    }
  }
  return res;
}

UndoHistory::Result UndoHistory::applyMove(const UndoOperation& op, bool isUndo,
                                           std::vector<bool>& ok) {
  Result res;
  res.attempted = true;
  res.label = op.label;

  const size_t n = op.entries.size();
  std::vector<fs::path> from(n), to(n), tmp(n);
  std::unordered_set<std::string> fromSet;
  for (size_t i = 0; i < n; ++i) {
    from[i] = isUndo ? op.entries[i].dest : op.entries[i].src;
    to[i] = isUndo ? op.entries[i].src : op.entries[i].dest;
    fromSet.insert(from[i].string());
  }

  // Two-phase rename (src -> unique temp -> dest) so that swaps and cycles
  // produced by bulk rename can be reversed without clobbering siblings.
  std::vector<bool> staged(n, false);
  for (size_t i = 0; i < n; ++i) {
    if (!pathExists(from[i])) {
      res.failed++;
      continue;
    }
    if (pathExists(to[i]) && !fromSet.count(to[i].string())) {
      // Destination is occupied by an unrelated path: never overwrite it.
      res.failed++;
      continue;
    }
    tmp[i] = makeTempPath(from[i], i);
    if (movePath(from[i], tmp[i])) {
      staged[i] = true;
    } else {
      res.failed++;
    }
  }

  for (size_t i = 0; i < n; ++i) {
    if (!staged[i])
      continue;
    if (pathExists(to[i])) {
      // The path that should have been vacated in phase 1 is still occupied.
      movePath(tmp[i], from[i]);
      res.failed++;
      continue;
    }
    if (movePath(tmp[i], to[i])) {
      ok[i] = true;
      res.succeeded++;
    } else {
      movePath(tmp[i], from[i]); // best-effort rollback
      res.failed++;
    }
  }
  return res;
}

UndoHistory::Result UndoHistory::apply(UndoOperation op, bool isUndo) {
  std::vector<bool> ok(op.entries.size(), false);
  Result res = (op.type == UndoOpType::COPY) ? applyCopy(op, isUndo, ok)
                                             : applyMove(op, isUndo, ok);

  // Only the entries that actually changed are moved to the opposite stack, so
  // redo/undo replays exactly what happened instead of repeating failures.
  UndoOperation remainder;
  remainder.type = op.type;
  remainder.label = op.label;
  for (size_t i = 0; i < op.entries.size(); ++i) {
    if (ok[i])
      remainder.entries.push_back(op.entries[i]);
  }

  if (!remainder.entries.empty()) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto& target = isUndo ? redoStack_ : undoStack_;
    if (target.size() >= MAX_OPERATIONS)
      target.pop_front();
    target.push_back(std::move(remainder));
  }

  res.message = resultPrefix(isUndo) + op.label;
  if (res.failed > 0) {
    res.message += " (" + std::to_string(res.succeeded) + " ok, " + std::to_string(res.failed) +
                   " failed)";
  } else if (res.succeeded == 0) {
    res.message = isUndo ? "Undo failed" : "Redo failed";
  }
  return res;
}
