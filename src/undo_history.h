#ifndef UNDO_HISTORY_H
#define UNDO_HISTORY_H

#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace fs = std::filesystem;

// Operations that can be undone/redone. Permanent deletion is intentionally
// excluded: it cannot be reversed. Trashing keeps its own dedicated undo path.
enum class UndoOpType {
  RENAME, // src was renamed to dest (single or bulk)
  MOVE,   // src was moved to dest (cut + paste, possibly across filesystems)
  COPY    // src was copied to a NEW path dest (paste without overwrite)
};

struct UndoEntry {
  fs::path src;
  fs::path dest;
};

struct UndoOperation {
  UndoOpType type = UndoOpType::RENAME;
  std::string label;
  std::vector<UndoEntry> entries;
};

// A bounded, thread-safe undo/redo stack for file operations.
//
// Recording may happen on background worker threads (async paste tasks) while
// undo()/redo() are invoked from the UI thread, so all stack access is locked.
// The actual filesystem work is performed synchronously by the caller of
// undo()/redo() (always the UI thread).
class UndoHistory {
public:
  // Used to revert a COPY: the duplicate is moved to trash instead of being
  // permanently deleted, so undo itself never destroys data.
  using TrashFn = std::function<bool(const fs::path&)>;

  struct Result {
    bool attempted = false;
    int succeeded = 0;
    int failed = 0;
    std::string label;
    std::string message;
  };

  static constexpr size_t MAX_OPERATIONS = 50;

  explicit UndoHistory(TrashFn trashFn = nullptr);

  void setTrashFn(TrashFn fn);

  // Records a completed operation. Clears the redo stack, as a new operation
  // invalidates any previously undone future. Empty entry lists are ignored.
  void record(UndoOpType type, const std::string& label, std::vector<UndoEntry> entries);

  bool canUndo() const;
  bool canRedo() const;
  size_t undoCount() const;
  size_t redoCount() const;
  std::string nextUndoLabel() const;
  std::string nextRedoLabel() const;
  void clear();

  Result undo();
  Result redo();

  // Filesystem helpers (exposed for unit tests).
  static bool pathExists(const fs::path& p);
  static bool movePath(const fs::path& from, const fs::path& to);
  static bool copyPath(const fs::path& from, const fs::path& to);

private:
  Result apply(UndoOperation op, bool isUndo);
  Result applyCopy(const UndoOperation& op, bool isUndo, std::vector<bool>& ok);
  Result applyMove(const UndoOperation& op, bool isUndo, std::vector<bool>& ok);

  mutable std::mutex mutex_;
  std::deque<UndoOperation> undoStack_;
  std::deque<UndoOperation> redoStack_;
  TrashFn trashFn_;
};

#endif // UNDO_HISTORY_H
