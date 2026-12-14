#ifndef FILE_MANAGER_H
#define FILE_MANAGER_H

#include "utils.h"
#include "file_entry.h"
#include "async_task.h"
#include "plugin_manager.h"
#include "undo_history.h"
#include "frecency.h"
#include "git_status.h"
#include "archive_browser.h"
#include "open_with.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <ncurses.h>
#include <set>
#include <string>
#include <sys/types.h>
#include <thread>
#include <unordered_map>
#include <vector>

struct SizeJob {
  fs::path path;
  int viewId;
};

struct SizeResult {
  fs::path path;
  uintmax_t size;
  int viewId;
};

class FileManager {
  friend class PluginManager;

public:
  enum ViewMode {
    VIEW_COLUMNS = 0,
    VIEW_GRID = 1
  };

private:
  struct Tab {
    fs::path currentPath;
    size_t selectedIndex = 0;
    size_t scrollOffset = 0;
    size_t gridScrollRow = 0;
    ViewMode viewMode = ViewMode::VIEW_COLUMNS;
    bool isSearching = false;
    bool isTrashMode = false;
    bool isDiskUsageMode = false;
    std::set<fs::path> multiSelection;
    std::vector<FileEntry> currentFiles;
    std::vector<fs::path> backHistory;
    std::vector<fs::path> forwardHistory;
  };
  std::vector<Tab> tabs;
  size_t activeTabIndex = 0;

  bool isDualPaneMode = false;
  size_t leftTabIndex = 0;
  size_t rightTabIndex = 1;
  bool focusLeftPane = true;
  int dualPaneSplitOffset = 0;
  bool hidePreview = false;
  bool hideParent = false;
  bool hidePinned = false;
  ViewMode viewMode = ViewMode::VIEW_COLUMNS;
  size_t gridScrollRow = 0;

public:
  struct GridLayout {
    int usableW = 0;
    int usableH = 0;
    int cardW = 20;
    int cardH = 7;
    int gapX = 1;
    int gapY = 0;
    int numCols = 1;
    int totalGridW = 0;
    int startX = 1;
    int visibleRows = 1;
    int totalGridH = 0;
    int remainingH = 0;
    bool showInspector = false;
    int inspH = 0;
    int startY = 1;
  };

  static GridLayout computeGridLayout(int winW, int winH);

  struct LayoutPlan {
    int termW = 80;
    int termH = 24;
    int paneH = 22;
    bool dualPane = false;
    bool showPinned = false;
    bool showParent = false;
    bool showCurrent = true;
    bool showPreview = false;
    int wPinned = 0, hPinned = 0, yPinned = 1;
    int wParent = 0, hParent = 0, yParent = 1;
    int wCurrent = 80, xCurrent = 0;
    int wPreview = 0, xPreview = 0;
  };

  static LayoutPlan computeLayoutPlan(int termW, int termH, bool dualPane, bool isGrid,
                                      bool hidePinnedOpt, bool hideParentOpt, bool hidePreviewOpt,
                                      bool focusPinnedOpt, bool hasParentFiles, int& dualSplitOffset,
                                      double parentRatio, double currentRatio,
                                      size_t activeTabIdx = 0, size_t leftTabIdx = 0);

  struct HelpLayout {
    int w = 48;
    int h = 16;
    int startX = 0;
    int startY = 0;
    bool twoCol = false;
    int midCol = 0;
    int firstItemRow = 5;
    int footerDividerRow = -1;
    int displayRows = 1;
    int keyFieldW = 14;
    bool showArrow = true;
  };

  static HelpLayout computeHelpLayout(int termW, int termH);

  static bool isCodeFile(const std::string& ext, const std::string& filename = "");

  int getGridNumCols() const;

private:
  // WARNING: The following TUI state fields (currentPath, currentFiles, parentFiles, selectedIndex)
  // are NOT thread-safe and must ONLY be read/written by the main UI thread.
  // Background worker threads (e.g. size/preview workers) must NEVER access these fields
  // directly. They must instead receive deep copies of paths inside their job structs.
  fs::path currentPath;
  std::vector<FileEntry> currentFiles;
  std::vector<FileEntry> parentFiles;
  std::set<fs::path> multiSelection;
  std::vector<fs::path> pinnedPaths;
  size_t pinnedIndex = 0;
  bool focusPinned = false;
  size_t selectedIndex;
  size_t scrollOffset;
  std::unordered_map<int, std::string> customMacros;
  std::string chooserFile = "";
  std::string cwdFile = "";
  bool shouldExit = false;

  WINDOW *winPinned, *winParent, *winCurrent, *winPreview;
  int width, height;

  Clipboard clipboard;
  UndoHistory undoHistory;
  FrecencyStore frecencyStore;
  fs::path lastFrecencyPath;
  std::string statusMessage;
  std::chrono::steady_clock::time_point statusTime;
  bool showHidden = false;
  SortMode sortMode = SortMode::NAME;
  bool isSearching = false;
  bool isTrashMode = false;
  bool isDiskUsageMode = false;
  SortMode savedSortModeBeforeDiskUsage = SortMode::NAME;
  fs::path preTrashPath;
  std::vector<fs::path> lastTrashedFiles;

  // Async Preview State
  std::mutex previewMutex;
  std::atomic<bool> imageReady{false};
  std::string cachedBase64;
  int cachedImgW = 0, cachedImgH = 0;
  std::vector<std::string> cachedTextLines;
  PreviewType pendingDirectRenderType = PreviewType::NONE;
  struct ImageCacheEntry {
    std::string b64;
    int w, h;
  };
  std::unordered_map<std::string, ImageCacheEntry> sessionImageCache;
  std::vector<std::string> sessionImageCacheKeys;
  std::string cachedPath;
  std::string requestedPath;
  std::atomic<long long> requestID{0};
  bool lastWasDirectRender = false;
  std::string lastDrawnPath = "";
  int previewScrollOffset = 0;
  int previewDirTotalEntries = 0;
  int previewTotalLines = 0;
  std::string lastPreviewScrolledPath = "";
  PluginManager pluginManager;
  std::thread::id mainThreadId;
  std::mutex statusMutex;

  struct PreviewJob {
    std::string path;
    PreviewType type;
    int previewHeight;
    int previewWidth;
    long long reqId;
    // Optional command used instead of the normal file-based text preview
    // (e.g. streaming a member out of an archive).
    std::string overrideCmd;
    // Full-screen viewers perform their own wrapping; side previews retain
    // the existing producer-side wrapping/truncation behavior.
    bool fullScreen = false;
  };
  std::unique_ptr<PreviewJob> nextPreviewJob;
  // Low-priority look-ahead jobs for images around the cursor, so the next
  // preview is usually already decoded before the user moves to it.
  std::deque<PreviewJob> prefetchQueue;
  std::string lookAheadPath;
  void queueImageLookAhead(int previewHeight, int previewWidth);
  std::condition_variable previewCv;
  std::thread previewWorker;

  // 2D Grid Visual Thumbnails State
  struct GridThumbnail {
    std::string b64Data;
    std::vector<std::string> lines;
    bool isReady = false;
    bool isFailed = false;
  };
  struct GridKittyItem {
    std::string b64;
    int termY;
    int termX;
    int cols;
    int rows;
    uint32_t imageId;

    bool operator==(const GridKittyItem& o) const {
      return termY == o.termY && termX == o.termX &&
             cols == o.cols && rows == o.rows &&
             imageId == o.imageId && b64 == o.b64;
    }
    bool operator!=(const GridKittyItem& o) const {
      return !(*this == o);
    }
  };
  std::vector<GridKittyItem> visibleGridKittyItems;
  std::vector<GridKittyItem> lastDrawnGridKittyItems;
  std::unordered_map<std::string, GridThumbnail> gridThumbnailMap;
  std::mutex gridThumbnailMutex;
  std::deque<std::string> gridThumbnailQueue;
  std::deque<std::string> gridThumbnailLru;
  std::set<std::string> gridThumbnailPending;
  std::condition_variable gridThumbnailCv;
  std::vector<std::thread> gridThumbnailWorkers;
  std::atomic<bool> stopGridThumbnailWorker{false};
  std::atomic<bool> gridThumbnailReady{false};

  std::thread searchThread;
  pid_t searchChildPid = -1;
  std::mutex searchMutex;
  std::atomic<long long> searchRequestID{0};
  std::atomic<bool> searchReady{false};

  std::vector<FileEntry> pendingSearchResults;
  std::string pendingSearchStatus;
  bool hasPendingSearchResults = false;
  std::mutex searchResultMutex;

  // Async Size & Directory Item Count Cache State
  std::unordered_map<std::string, uintmax_t> dirSizeCache;
  std::unordered_map<std::string, uintmax_t> dirItemCountCache;
  std::mutex cacheMutex;
  std::thread sizeWorker;
  std::atomic<bool> stopWorker{false};
  std::atomic<int> currentViewId{0};
  std::deque<SizeJob> sizeQueue;
  std::deque<SizeResult> resultQueue;
  std::mutex queueMutex;
  std::condition_variable queueCv;
  std::mutex resultMutex;

  // Auto-Update (Inotify) State
  int inotifyFd = -1;
  std::map<int, fs::path> watchDescriptors;
  std::mutex inotifyMutex;
  std::thread inotifyThread;
  std::atomic<bool> stopInotify{false};
  std::atomic<bool> inotifyTriggered{false};
  std::atomic<bool> devicesTriggered{false};

  // Read-only archive browsing state (virtual directory inside an archive)
  bool isArchiveMode = false;
  fs::path archiveFile;
  fs::path archiveRealDir;
  std::string archivePrefix;
  std::vector<ArchiveMember> archiveAllMembers;

  bool enterArchive(const fs::path& archive);
  void exitArchive();
  void archiveEnterChild(const ArchiveMember& member);
  void archiveGoUp();
  void reloadArchiveListing();
  void handleArchiveExtract(bool wholeArchive = false);
  void drawArchivePreview();
  bool blockInArchive();

  // Async Git Status State (worker produces snapshots, UI only reads them)
  std::thread gitWorker;
  std::atomic<bool> stopGitWorker{false};
  std::mutex gitJobMutex;
  std::condition_variable gitCv;
  std::string gitJobDir;
  std::atomic<long long> gitJobId{0};
  bool gitJobPending = false;
  std::mutex gitResultMutex;
  std::shared_ptr<GitRepoStatus> gitStatusSnapshot;
  std::string gitStatusDir;
  std::atomic<bool> gitStatusDirty{false};

  void requestGitStatus();
  void processGitStatusWorker();
  std::shared_ptr<GitRepoStatus> currentGitStatus(std::string* outDir = nullptr);

  // Async Background Tasks State
  std::vector<std::shared_ptr<AsyncTask>> activeTasks;
  std::vector<std::string> taskHistoryLogs;
  std::mutex taskMutex;
  int nextTaskId = 1;

  // Directory Cursor & Selection Memory (Yazi-like cursor persistence)
  struct DirCursorState {
    fs::path selectedPath;
    size_t selectedIndex = 0;
    size_t scrollOffset = 0;
    size_t gridScrollRow = 0;
  };
  std::unordered_map<std::string, DirCursorState> dirCursorHistory;

  void saveCurrentDirCursor();

  void restoreDirCursor(const fs::path& preferredTarget = "");

  uint64_t getDirectorySize(const fs::path& dir);

  void changeDirectory(const fs::path& target, bool recordHistory = true,
                       const fs::path& preferredSelect = "");

  void handleGoBack();

  void handleGoForward();

  void drawHistoryOverlay();

  void drawFrecencyOverlay();

  void drawPermissionsOverlay();

  bool isDescendant(const fs::path& child, const fs::path& parent);

  bool copyFileWithProgress(const fs::path& src, const fs::path& dest,
                            std::shared_ptr<AsyncTask> task, uint64_t& bytesCopied,
                            uint64_t totalBytes);

  void finishAsyncTask(std::shared_ptr<AsyncTask> task, const std::string& statusMsg,
                       bool logHistory = true);

  // copyUndoJobs is only used for copies (isCut == false): it lists the jobs whose
  // destination did NOT exist before pasting, so undoing them can safely trash the
  // duplicate without touching a pre-existing file. Ignored for moves.
  void startPasteTask(const std::vector<std::pair<fs::path, fs::path>>& jobs, bool isCut,
                      const std::vector<std::pair<fs::path, fs::path>>& copyUndoJobs = {});

  void startDeleteTask(const std::vector<fs::path>& targets);

  void startTrashTask(const std::vector<fs::path>& targets);

  void startShellBackgroundTask(const std::string& type, const std::string& description,
                                const std::string& pidPrefix, const std::string& startStatus,
                                const fs::path& destPath, const fs::path& workDir,
                                const std::string& cmd);

  void toggleTaskPause(std::shared_ptr<AsyncTask> task);

  void cancelTask(std::shared_ptr<AsyncTask> task);

  int get_or_create_color_pair(short fg, short bg);

  void wprintw_ansi(WINDOW* win, int y, int x, const std::string& line, int maxW);

public:
  bool isMainThread() const;

  FileManager(const std::string& startPath = "", const std::string& chooserFilePath = "",
              const std::string& cwdFilePath = "");

  void clearDirectRender();

  // Launches a search command in its own process group so cancelSearch() can terminate it safely.
  FILE* spawnSearchPipe(const std::string& cmd, long long reqId, pid_t& outPid);

  void cancelSearch();

  void touchSessionImageCacheLocked(const std::string& path);
  void insertSessionImageCacheLocked(const std::string& path, const std::string& b64, int w, int h);
  bool readPreviewCommandOutput(const std::string& cmd, long long reqId,
                                std::vector<std::string>& lines, int maxLines = 300);
  pid_t readTaskPid(const std::shared_ptr<AsyncTask>& task, const std::string& pidPrefix) const;

  ~FileManager();

  // --- Auto-Update (Inotify) Functions ---
  void initInotify();

  void inotifyWorker();

  void updateInotifyWatches();

  // --- Directory Item Count Cache (Bounded, skips slow virtual mounts) ---
  uintmax_t getCachedDirItemCount(const fs::path& dirPath);
  uintmax_t resolveEntrySize(const FileEntry& entry, bool* outIsCalculating = nullptr);

  // --- Async Size Worker Function ---
  void processSizeQueue();

  // --- Pin Management ---
  std::string getPinFile();
  void loadPins();
  void loadCustomMacros();

  void executeMacro(const std::string& rawCmd);
  void savePins();
  void handlePin();
  void handleUnpin();
  void jumpToPin();

  const char* getIcon(const FileEntry& f);

  // Unified Sorting Logic: Folders Top -> Size/Date/Name
  void sortList(std::vector<FileEntry>& list);

  void loadDirectory(const fs::path& path, std::vector<FileEntry>& target);

  void adjustLeftPane();

  void loadParent();

  void suspendTerminal();

  void resumeTerminal();

  void updateLayout();

  void toggleViewMode();

  // --- Async Preview Logic (Image & Bat Text) ---
  void startAsyncPreview(const std::string& path, PreviewType type, int previewHeight,
                         int previewWidth, const std::string& overrideCmd = "",
                         bool fullScreen = false);

  void processPreviewWorker();

  // Shared by explicit previews and look-ahead prefetching. Produces a
  // letterboxed PNG thumbnail, returning its base64 payload and dimensions.
  bool generateImageThumbnail(const std::string& path, int targetW, int targetH,
                              std::string& outB64, int& outW, int& outH);

  void processGridThumbnailWorker();

  int getPreviewContentStartLine();

  void sendKittyGraphics(const std::string& b64Data, int termY, int termX, int cols, int rows,
                         uint32_t imageId = 1);

  void drawGridKittyThumbnails();

  void drawFromCache(PreviewType type);

  void drawCachedTextPreview();
  // ----------------------------

  void setStatus(const std::string& msg);

  void drawStatusToast();

  std::string getSystemClipboardText();

  FileStyle getPromptFileStyle(const std::string& input);

  std::pair<std::string, int> getPromptTypeIconAndColor(const std::string& input);

  std::string getPromptTypeIcon(const std::string& input);

  std::string promptInput(const std::string& prompt, const std::string& defaultVal = "",
                          bool dynamicTypeIcon = false, const std::string& staticIcon = "");

  void toggleSelection(bool advance = true);

  void selectAll();

  void clearSelection();

  void toggleSort();

  void toggleDiskUsageMode();

  void startAsyncSearch(const std::string& cmd, const std::string& statusPrefix,
                        const std::string& emptyMessage, const std::string& spawnErrorMsg,
                        std::function<bool(const fs::path&)> filterFn);

  void handleSearch();

  std::vector<fs::path> getTargetPaths() const;
  void yankTargets(bool isCut);
  void handleCopy();
  void handleCut();

  bool pathExists(const fs::path& p) const;

  fs::path getNonConflictingPath(const fs::path& base);

  void handlePaste();

  void handlePasteSymlink();

  void handleShellCommand();

  void handleRename();
  void handleCreate();

  void handleNewFile();
  void handleNewFolder();
  void handleZip();

  void handleExtract();

  void handleCopyPath();

  void handleDragOut();

  void handlePastedData(const std::string& data);

  void handleDelete();

  struct TrashInfo {
    std::string originalPath;
    std::string deletionDate;
  };

  TrashInfo getTrashInfo(const fs::path& trashFile);

  fs::path getTrashFilesPath();

  fs::path getMountPoint(const fs::path& path);

  std::vector<fs::path> getAllTrashFilesPaths();

  bool moveToTrash(const fs::path& path);

  fs::path findTrashedFile(const fs::path& origPath);

  void handleUndoTrash();

  // General file-operation history (rename / move / paste). Falls back to the
  // legacy trash undo when no operation has been recorded.
  void handleUndo();
  void handleRedo();

  void handleMoveToTrash();

  void handleRestoreFromTrash();

  void handleEmptyTrash();

  void toggleTrashMode();

  void syncProcessWorkingDir(const fs::path& p);

  bool ensureValidCurrentPath();

  void reloadAll();
  void toggleHidden();

  void toggleDualPaneMode();

  // --- Drawing ---
  void drawRoundedBox(WINDOW* win);

  void drawPinned();

  void drawParent();

  void drawTabs();

  void createTab();

  void closeTab();

  void switchTab(size_t index);

  void onTabSwitched();

  void loadInactiveTabDirectoryIfNeeded(size_t inactiveIdx);

  void drawPane(WINDOW* win, const fs::path& panePath, const std::vector<FileEntry>& paneFiles,
                size_t paneSelectedIndex, size_t& paneScrollOffset,
                const std::set<fs::path>& paneMultiSelection, bool paneIsSearching,
                bool paneIsTrashMode, bool hasFocus, bool paneIsDiskUsageMode = false);

  void drawGridCard(WINDOW* win, const FileEntry& file, int cx, int cy, int cardW,
                    bool isSelected, bool isMultiSelected);

  void drawGridDirectoryWatermark(WINDOW* win, const fs::path& panePath,
                                  const std::vector<FileEntry>& paneFiles, const GridLayout& gl,
                                  size_t fileRows, int mx, int my);

  void drawGridInspector(WINDOW* win, const std::vector<FileEntry>& paneFiles,
                         size_t safeSelectedIndex, const std::set<fs::path>& paneMultiSelection,
                         const GridLayout& gl, size_t paneGridScrollRow, int mx, int my,
                         bool hasFocus);

  void drawGridPane(WINDOW* win, const fs::path& panePath, const std::vector<FileEntry>& paneFiles,
                    size_t paneSelectedIndex, size_t& paneGridScrollRow,
                    const std::set<fs::path>& paneMultiSelection, bool paneIsSearching,
                    bool paneIsTrashMode, bool hasFocus, bool paneIsDiskUsageMode = false);

  void drawCurrent();

  struct DeviceInfo {
    std::string name;
    std::string unixDevice;     // e.g. /dev/nvme0n1p3 or /dev/bus/usb/003/009
    std::string activationRoot; // e.g. mtp://SAMSUNG_SAMSUNG_Android_RZCW91FV5WA/
    std::string type;           // "MTP" or "Block"
    bool isMounted = false;
    std::string mountPath; // e.g. /run/user/1000/gvfs/mtp:host=... or /media/...
    bool canMount = false;
    bool canUnmount = false;
  };

  std::string resolveMtpPath(uid_t uid, const std::string& host);

  std::vector<DeviceInfo> detectDevices();

  void runGioMountCommand(const std::string& startMsg, const std::string& okMsg,
                          const std::string& failPrefix, const std::string& cmd);

  void mountDevice(const DeviceInfo& dev);

  void unmountDevice(const DeviceInfo& dev);

  void drawDevicesOverlay();

  struct FileDetails {
    std::string name;
    std::string absolutePath;
    std::string type;
    bool isSymlink = false;
    std::string symlinkTarget;
    uintmax_t size;
    bool isDir = false;
    std::string permissionsSymbolic;
    std::string permissionsOctal;
    std::string ownerName;
    std::string groupName;
    uid_t uid;
    gid_t gid;
    std::string accessTime;
    std::string modifyTime;
    std::string statusChangeTime;
  };

  FileDetails getFileDetails(const fs::path& p);

  void showFileDetails();

  void handleFuzzyFind();

  void drawHelpOverlay();

  void drawTasksOverlay();

  void drawOpenWithOverlay();

  void drawPreview();

  void drawFullScreenPreview();

  void flushScreen();

  void openFile();

  void goUp();

  void handleRefresh();

  void run();
};

#endif // FILE_MANAGER_H
