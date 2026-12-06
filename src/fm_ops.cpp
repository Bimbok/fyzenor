#include "file_manager.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <grp.h>
#include <iostream>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sstream>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_set>

bool FileManager::isDescendant(const fs::path& child, const fs::path& parent) {
  try {
    fs::path absParent = fs::absolute(parent).lexically_normal();
    fs::path absChild = fs::absolute(child).lexically_normal();
    auto rel = absChild.lexically_relative(absParent);
    if (!rel.empty() && rel.string() != "." && rel.string().substr(0, 2) != "..") {
      return true;
    }
  } catch (...) {
  }
  return false;
}

bool FileManager::copyFileWithProgress(const fs::path& src, const fs::path& dest,
                          std::shared_ptr<AsyncTask> task, uint64_t& bytesCopied,
                          uint64_t totalBytes) {
  try {
    if (fs::is_symlink(fs::symlink_status(dest))) {
      fs::remove(dest);
    }
  } catch (...) {
  }

  std::ifstream in(src, std::ios::binary);
  if (!in)
    return false;

  uintmax_t destSize = 0;
  bool appendMode = false;
  try {
    if (fs::exists(dest) && fs::is_regular_file(dest)) {
      destSize = fs::file_size(dest);
      uintmax_t srcSize = fs::file_size(src);
      if (destSize == srcSize) {
        bytesCopied += srcSize;
        task->bytesProcessed = bytesCopied;
        if (totalBytes > 0) {
          int prog = (int)((bytesCopied * 100) / totalBytes);
          task->progress = prog > 100 ? 100 : prog;
        }
        return true; // already copied completely!
      } else if (destSize < srcSize && destSize > 0) {
        appendMode = true;
      }
    }
  } catch (...) {
  }

  std::ofstream out;
  if (appendMode) {
    in.seekg(destSize);
    if (in.good()) {
      out.open(dest, std::ios::binary | std::ios::in | std::ios::out);
      if (out) {
        out.seekp(destSize);
        if (out.good()) {
          bytesCopied += destSize;
          task->bytesProcessed = bytesCopied;
          if (totalBytes > 0) {
            int prog = (int)((bytesCopied * 100) / totalBytes);
            task->progress = prog > 100 ? 100 : prog;
          }
        } else {
          out.close();
          appendMode = false;
        }
      } else {
        appendMode = false;
      }
    } else {
      appendMode = false;
    }
  }

  if (!appendMode) {
    in.seekg(0);
    out.close();
    out.clear();
    out.open(dest, std::ios::binary);
  }

  if (!out)
    return false;

  char buffer[65536];
  while (in.read(buffer, sizeof(buffer)) || in.gcount() > 0) {
    task->checkPause();
    if (task->isCancelled.load()) {
      return false;
    }
    out.write(buffer, in.gcount());
    if (out.fail()) {
      return false;
    }
    bytesCopied += in.gcount();
    task->bytesProcessed = bytesCopied;
    if (totalBytes > 0) {
      int prog = (int)((bytesCopied * 100) / totalBytes);
      task->progress = prog > 100 ? 100 : prog;
    } else {
      task->progress = 100;
    }
  }
  if (in.bad() || (in.fail() && !in.eof())) {
    return false;
  }
  return true;
}

void FileManager::startPasteTask(const std::vector<std::pair<fs::path, fs::path>>& jobs, bool isCut) {
  auto task = std::make_shared<AsyncTask>();
  {
    std::lock_guard<std::mutex> lock(taskMutex);
    task->id = nextTaskId++;
    task->type = isCut ? "Move" : "Copy";
    task->description = (jobs.size() > 1) ? "Copying " + std::to_string(jobs.size()) +
                                                " items to " + currentPath.filename().string()
                                          : "Copying " + jobs[0].first.filename().string() +
                                                " to " + currentPath.filename().string();
    activeTasks.push_back(task);
  }

  std::string typeStr = isCut ? "Moving" : "Copying";
  setStatus(typeStr + " task started in background");

  std::weak_ptr<AsyncTask> weakTask = task;
  task->workerThread = std::thread([this, weakTask, jobs, isCut]() {
    auto task = weakTask.lock();
    if (!task)
      return;

    uint64_t totalBytes = 0;
    for (const auto& job : jobs) {
      try {
        if (fs::is_directory(job.first)) {
          totalBytes += getDirectorySize(job.first);
        } else if (fs::is_regular_file(job.first)) {
          totalBytes += fs::file_size(job.first);
        }
      } catch (...) {
      }
    }
    task->totalBytes = totalBytes;

    uint64_t bytesCopied = 0;
    int successCount = 0;
    int failCount = 0;

    for (const auto& job : jobs) {
      task->checkPause();
      if (task->isCancelled.load()) {
        failCount = jobs.size() - successCount;
        break;
      }
      fs::path src = job.first;
      fs::path dest = job.second;
      bool jobOk = false;
      try {
        if (fs::is_directory(src)) {
          fs::create_directories(dest);
          bool dirCopiedFully = true;
          std::vector<fs::path> filesToKeep;
          try {
            for (const auto& entry : fs::recursive_directory_iterator(
                     src, fs::directory_options::skip_permission_denied)) {
              task->checkPause();
              if (task->isCancelled.load()) {
                dirCopiedFully = false;
                break;
              }
              fs::path rel = fs::relative(entry.path(), src);
              fs::path d = dest / rel;
              if (fs::is_directory(entry.status())) {
                fs::create_directories(d);
              } else if (fs::is_regular_file(entry.status())) {
                bool ok = copyFileWithProgress(entry.path(), d, task, bytesCopied, totalBytes);
                if (ok) {
                  if (isCut)
                    filesToKeep.push_back(entry.path());
                } else {
                  dirCopiedFully = false;
                }
              }
            }
          } catch (...) {
            dirCopiedFully = false;
          }
          if (isCut) {
            if (dirCopiedFully) {
              fs::remove_all(src);
              jobOk = true;
            } else {
              for (const auto& p : filesToKeep) {
                try {
                  fs::remove(p);
                } catch (...) {
                }
              }
            }
          } else {
            if (dirCopiedFully) {
              jobOk = true;
            }
          }
        } else {
          bool ok = copyFileWithProgress(src, dest, task, bytesCopied, totalBytes);
          if (ok) {
            if (isCut) {
              try {
                fs::remove(src);
              } catch (...) {
              }
            }
            jobOk = true;
          }
        }
        if (jobOk) {
          successCount++;
        } else {
          failCount++;
        }
      } catch (...) {
        failCount++;
      }
    }

    task->progress = 100;
    std::string statusMsg;
    if (task->isCancelled.load()) {
      statusMsg = "Cancelled";
    } else if (failCount > 0) {
      statusMsg = "Finished with errors (pasted " + std::to_string(successCount) +
                  " items, " + std::to_string(failCount) + " failed)";
    } else {
      statusMsg = "Finished (pasted " + std::to_string(successCount) + " items)";
    }
    finishAsyncTask(task, statusMsg);
  });
}

void FileManager::finishAsyncTask(std::shared_ptr<AsyncTask> task, const std::string& statusMsg,
                                  bool logHistory) {
  if (!task)
    return;
  task->progress = 100;
  std::string logMsg = "[" + task->type + "] " + task->description + " - " + statusMsg;
  {
    std::lock_guard<std::mutex> lock(taskMutex);
    task->statusMessage = statusMsg;
    if (logHistory) {
      taskHistoryLogs.push_back(logMsg);
    }
  }
  task->isFinished = true;
}

void FileManager::startDeleteTask(const std::vector<fs::path>& targets) {
  if (targets.empty())
    return;
  auto task = std::make_shared<AsyncTask>();
  {
    std::lock_guard<std::mutex> lock(taskMutex);
    task->id = nextTaskId++;
    task->type = "Delete";
    task->description = (targets.size() > 1)
                            ? "Deleting " + std::to_string(targets.size()) + " items"
                            : "Deleting " + targets[0].filename().string();
    activeTasks.push_back(task);
  }

  setStatus("Deletion task started in background");

  std::weak_ptr<AsyncTask> weakTask = task;
  task->workerThread = std::thread([this, weakTask, targets]() {
    auto task = weakTask.lock();
    if (!task)
      return;

    int totalItems = targets.size();
    int processed = 0;

    for (const auto& p : targets) {
      task->checkPause();
      if (task->isCancelled.load())
        break;
      try {
        fs::remove_all(p);
      } catch (...) {
      }
      processed++;
      task->progress = (processed * 100) / totalItems;
    }

    std::string statusMsg = task->isCancelled.load()
                                ? "Cancelled"
                                : ("Finished (deleted " + std::to_string(totalItems) + " items)");
    finishAsyncTask(task, statusMsg);
  });
}

void FileManager::startTrashTask(const std::vector<fs::path>& targets) {
  if (targets.empty())
    return;
  auto task = std::make_shared<AsyncTask>();
  {
    std::lock_guard<std::mutex> lock(taskMutex);
    task->id = nextTaskId++;
    task->type = "Trash";
    task->description = (targets.size() > 1)
                            ? "Trashing " + std::to_string(targets.size()) + " items"
                            : "Trashing " + targets[0].filename().string();
    activeTasks.push_back(task);
  }

  setStatus("Trash task started in background");

  std::weak_ptr<AsyncTask> weakTask = task;
  task->workerThread = std::thread([this, weakTask, targets]() {
    auto task = weakTask.lock();
    if (!task)
      return;

    int totalItems = targets.size();
    int processed = 0;
    int successCount = 0;
    std::vector<fs::path> failedTargets;
    std::vector<fs::path> trashedFilesTemp;

    for (const auto& p : targets) {
      task->checkPause();
      if (task->isCancelled.load())
        break;

      if (moveToTrash(p)) {
        successCount++;
        fs::path trashed = findTrashedFile(p);
        if (!trashed.empty()) {
          trashedFilesTemp.push_back(trashed);
        }
      } else {
        failedTargets.push_back(p);
      }

      processed++;
      task->progress = (processed * 100) / totalItems;
    }

    {
      std::lock_guard<std::mutex> lock(taskMutex);
      lastTrashedFiles = trashedFilesTemp;
    }

    std::string statusMsg;
    if (task->isCancelled.load()) {
      statusMsg = "Cancelled";
    } else if (!failedTargets.empty()) {
      statusMsg = "Finished with errors (trashed " + std::to_string(successCount) +
                  " items, " + std::to_string(failedTargets.size()) + " failed)";
    } else {
      statusMsg = "Finished (trashed " + std::to_string(totalItems) + " items)";
    }
    finishAsyncTask(task, statusMsg);
  });
}

void FileManager::startShellBackgroundTask(const std::string& type, const std::string& description,
                                           const std::string& pidPrefix,
                                           const std::string& startStatus,
                                           const fs::path& destPath, const fs::path& workDir,
                                           const std::string& cmd) {
  auto task = std::make_shared<AsyncTask>();
  {
    std::lock_guard<std::mutex> lock(taskMutex);
    task->id = nextTaskId++;
    task->type = type;
    task->description = description;
    task->destPath = destPath;
    activeTasks.push_back(task);
  }

  setStatus(startStatus);

  std::string pidFile = getSecureTaskPidPath(task->id, pidPrefix);
  task->pidFile = pidFile;
  std::string wrappedCmd = "cd " + escapeShellArg(workDir.string()) + " && (" + cmd +
                           " & echo $! > " + escapeShellArg(pidFile) +
                           "; wait $!) > /dev/null 2>&1";

  std::weak_ptr<AsyncTask> weakTask = task;
  task->workerThread = std::thread([this, weakTask, wrappedCmd, pidFile]() {
    auto task = weakTask.lock();
    if (!task)
      return;

    int res = system(wrappedCmd.c_str());

    try {
      fs::remove(pidFile);
    } catch (...) {
    }

    std::string statusMsg;
    if (task->isCancelled.load()) {
      statusMsg = "Cancelled";
    } else {
      statusMsg =
          (res == 0) ? "Finished successfully" : "Failed with exit code " + std::to_string(res);
    }
    finishAsyncTask(task, statusMsg);
  });
}

void FileManager::toggleTaskPause(std::shared_ptr<AsyncTask> task) {
  if (!task || task->isFinished)
    return;

  bool currentlyPaused = task->isPaused;
  task->isPaused = !currentlyPaused;

  if (task->type == "Zip" || task->type == "Extract") {
    std::string pidFile =
        task->pidFile.empty()
            ? getSecureTaskPidPath(task->id, (task->type == "Zip") ? "zip" : "extract")
            : task->pidFile;
    try {
      if (fs::exists(pidFile)) {
        std::ifstream f(pidFile);
        pid_t pid = 0;
        if ((f >> pid) && pid > 1) {
          if (task->isPaused) {
            kill(pid, SIGSTOP);
          } else {
            kill(pid, SIGCONT);
          }
        }
      }
    } catch (...) {
    }
  }

  if (!task->isPaused) {
    std::lock_guard<std::mutex> lock(task->pauseMutex);
    task->pauseCv.notify_all();
  }

  task->statusMessage = task->isPaused ? "Paused" : "Running";
}

void FileManager::cancelTask(std::shared_ptr<AsyncTask> task) {
  if (!task || task->isFinished)
    return;
  task->isCancelled = true;

  if (task->isPaused) {
    task->isPaused = false;
    if (task->type == "Zip" || task->type == "Extract") {
      std::string pidFile =
          task->pidFile.empty()
              ? getSecureTaskPidPath(task->id, (task->type == "Zip") ? "zip" : "extract")
              : task->pidFile;
      try {
        if (fs::exists(pidFile)) {
          std::ifstream f(pidFile);
          pid_t pid = 0;
          if ((f >> pid) && pid > 1) {
            kill(pid, SIGCONT);
          }
        }
      } catch (...) {
      }
    }

    {
      std::lock_guard<std::mutex> lock(task->pauseMutex);
      task->pauseCv.notify_all();
    }
  }

  if (task->type == "Zip" || task->type == "Extract") {
    std::string pidFile =
        task->pidFile.empty()
            ? getSecureTaskPidPath(task->id, (task->type == "Zip") ? "zip" : "extract")
            : task->pidFile;
    try {
      if (fs::exists(pidFile)) {
        std::ifstream f(pidFile);
        pid_t pid = 0;
        if ((f >> pid) && pid > 1) {
          kill(pid, SIGKILL);
        }
        f.close();
      }
    } catch (...) {
    }
    try {
      fs::remove(pidFile);
    } catch (...) {
    }

    if (task->type == "Zip" && !task->destPath.empty()) {
      try {
        fs::remove(task->destPath);
      } catch (...) {
      }
    }
  }
}

std::vector<fs::path> FileManager::getTargetPaths() const {
  std::vector<fs::path> targets;
  if (!multiSelection.empty()) {
    targets.assign(multiSelection.begin(), multiSelection.end());
  } else if (!currentFiles.empty() && selectedIndex < currentFiles.size()) {
    targets.push_back(currentFiles[selectedIndex].path);
  }
  return targets;
}

void FileManager::yankTargets(bool isCut) {
  std::vector<fs::path> targets = getTargetPaths();
  if (targets.empty())
    return;
  clipboard.paths = std::move(targets);
  clipboard.isCut = isCut;
  setStatus(isCut ? "Cut items" : "Yanked items");
  multiSelection.clear();
}

void FileManager::handleCopy() {
  yankTargets(false);
}

void FileManager::handleCut() {
  yankTargets(true);
}

bool FileManager::pathExists(const fs::path& p) const {
  std::error_code ec;
  return fs::symlink_status(p, ec).type() != fs::file_type::not_found;
}

fs::path FileManager::getNonConflictingPath(const fs::path& base) {
  if (!pathExists(base))
    return base;
  fs::path parent = base.parent_path();
  std::string stem = base.stem().string();
  std::string ext = base.extension().string();
  int counter = 1;
  while (true) {
    fs::path newPath = parent / (stem + "_" + std::to_string(counter) + ext);
    if (!pathExists(newPath))
      return newPath;
    counter++;
  }
}

void FileManager::handlePaste() {
  if (clipboard.paths.empty()) {
    setStatus("Clipboard empty");
    return;
  }

  std::vector<std::pair<fs::path, fs::path>> jobs;

  for (const auto& src : clipboard.paths) {
    fs::path dest = currentPath / src.filename();
    if (fs::is_directory(src) && isDescendant(dest, src)) {
      setStatus("Error: Cannot copy directory into itself");
      continue;
    }
    if (pathExists(dest)) {
      if (clipboard.isCut && src == dest) {
        continue;
      }
      std::string filename = src.filename().string();
      if (filename.length() > 30) {
        filename = utf8_safe_truncate(filename, 27);
      }
      std::string promptStr = "'" + filename + "' exists. [r]eplace, [k]eep both, [c]ancel";
      std::string ans = promptInput(promptStr);
      char choice = 'c';
      if (!ans.empty()) {
        choice = std::tolower(ans[0]);
      }

      if (choice == 'r') {
        if (src == dest) {
          jobs.push_back({src, dest});
          continue;
        }
        std::error_code sec;
        auto st = fs::symlink_status(dest, sec);
        if (fs::is_symlink(st) || (fs::is_directory(src) != fs::is_directory(dest, sec))) {
          fs::remove_all(dest, sec);
        }
        jobs.push_back({src, dest});
      } else if (choice == 'k') {
        jobs.push_back({src, getNonConflictingPath(dest)});
      } else {
        continue;
      }
    } else {
      jobs.push_back({src, dest});
    }
  }

  if (jobs.empty())
    return;

  startPasteTask(jobs, clipboard.isCut);

  if (clipboard.isCut) {
    clipboard.paths.clear();
  }
}

void FileManager::handlePasteSymlink() {
  if (clipboard.paths.empty()) {
    setStatus("Clipboard empty");
    return;
  }

  std::vector<std::pair<fs::path, fs::path>> jobs;

  for (const auto& src : clipboard.paths) {
    fs::path dest = currentPath / src.filename();
    if (pathExists(dest)) {
      std::string filename = src.filename().string();
      if (filename.length() > 30) {
        filename = utf8_safe_truncate(filename, 27);
      }
      std::string promptStr = "'" + filename + "' exists. [r]eplace, [k]eep both, [c]ancel";
      std::string ans = promptInput(promptStr);
      char choice = 'c';
      if (!ans.empty()) {
        choice = std::tolower(ans[0]);
      }

      if (choice == 'r') {
        std::error_code rec;
        fs::remove_all(dest, rec);
        if (rec) {
          setStatus("Error: Failed to replace " + dest.filename().string());
          continue;
        }
        jobs.push_back({src, dest});
      } else if (choice == 'k') {
        jobs.push_back({src, getNonConflictingPath(dest)});
      } else {
        continue;
      }
    } else {
      jobs.push_back({src, dest});
    }
  }

  if (jobs.empty())
    return;

  int successCount = 0;
  int failCount = 0;
  for (const auto& job : jobs) {
    fs::path src = job.first;
    fs::path dest = job.second;
    try {
      fs::path src_abs = fs::absolute(src);
      if (fs::is_directory(src_abs)) {
        fs::create_directory_symlink(src_abs, dest);
      } else {
        fs::create_symlink(src_abs, dest);
      }
      successCount++;
    } catch (...) {
      failCount++;
    }
  }

  if (failCount > 0) {
    setStatus("Symlinked " + std::to_string(successCount) + " items (" +
              std::to_string(failCount) + " failed)");
  } else {
    setStatus("Created " + std::to_string(successCount) + " symlinks");
  }

  reloadAll();
}

void FileManager::handleShellCommand() {
  std::string cmd = promptInput("Shell");
  if (cmd.empty())
    return;

  bool runInBackground = false;
  std::string trimmed = cmd;
  while (!trimmed.empty() && std::isspace(trimmed.back())) {
    trimmed.pop_back();
  }
  if (!trimmed.empty() && trimmed.back() == '&') {
    trimmed.pop_back();
    while (!trimmed.empty() && std::isspace(trimmed.back())) {
      trimmed.pop_back();
    }
    runInBackground = true;
  }

  std::string currentFileEscaped = "";
  if (!currentFiles.empty() && selectedIndex < currentFiles.size()) {
    currentFileEscaped = escapeShellArg(currentFiles[selectedIndex].path.string());
  }

  std::string allSelectedEscaped = "";
  if (!multiSelection.empty()) {
    for (const auto& p : multiSelection) {
      if (!allSelectedEscaped.empty()) {
        allSelectedEscaped += " ";
      }
      allSelectedEscaped += escapeShellArg(p.string());
    }
  } else {
    allSelectedEscaped = currentFileEscaped;
  }

  std::string finalCmd = "";
  for (size_t i = 0; i < trimmed.length(); ++i) {
    if (i + 1 < trimmed.length() && trimmed[i] == '$' && trimmed[i + 1] == 'f') {
      finalCmd += currentFileEscaped;
      i++;
    } else if (i + 1 < trimmed.length() && trimmed[i] == '$' && trimmed[i + 1] == 's') {
      finalCmd += allSelectedEscaped;
      i++;
    } else {
      finalCmd += trimmed[i];
    }
  }

  if (runInBackground) {
    auto task = std::make_shared<AsyncTask>();
    {
      std::lock_guard<std::mutex> lock(taskMutex);
      task->id = nextTaskId++;
      task->type = "Shell";
      task->description = "cmd: " + trimmed;
      activeTasks.push_back(task);
    }

    setStatus("Shell task started in background");
    fs::path commandDir = currentPath;
    std::weak_ptr<AsyncTask> weakTask = task;
    task->workerThread = std::thread([this, weakTask, finalCmd, commandDir]() {
      auto task = weakTask.lock();
      if (!task)
        return;

      std::string runCmd =
          "cd " + escapeShellArg(commandDir.string()) + " && (" + finalCmd + ") > /dev/null 2>&1";
      int res = system(runCmd.c_str());

      std::string statusMsg =
          (res == 0) ? "Success" : ("Failed (exit code " + std::to_string(res) + ")");
      finishAsyncTask(task, statusMsg, false);
    });
  } else {
    suspendTerminal();

    std::cout << "\033[H\033[J";
    std::cout << "Executing: " << finalCmd << "\n\n";

    std::string runCmd = "cd " + escapeShellArg(currentPath.string()) + " && " + finalCmd;
    int res = system(runCmd.c_str());

    std::cout << "\nCommand exited with code: " << res << "\n";
    std::cout << "Press Enter to return to Fyzenor...";
    std::string dummy;
    std::getline(std::cin, dummy);

    resumeTerminal();
    reloadAll();
  }
}

void FileManager::handleRename() {
  if (currentFiles.empty())
    return;

  if (!multiSelection.empty()) {
    // Perform bulk rename!
    std::vector<fs::path> selectedPaths;
    for (const auto& p : multiSelection) {
      selectedPaths.push_back(p);
    }

    std::sort(selectedPaths.begin(), selectedPaths.end(),
              [](const fs::path& a, const fs::path& b) {
                return a.filename().string() < b.filename().string();
              });

    fs::path tempFile = fs::path(getSecureRuntimeDir()) / "bulk_rename.txt";
    unlink(tempFile.c_str());
    std::ofstream out(tempFile);
    if (!out.is_open()) {
      setStatus("Error: Failed to create temp file for rename");
      return;
    }
    for (const auto& p : selectedPaths) {
      out << p.filename().string() << "\n";
    }
    out.close();

    suspendTerminal();

    std::string cmd = getPreferredEditor() + " " + escapeShellArg(tempFile.string());
    int res = system(cmd.c_str());
    (void)res;

    resumeTerminal();

    std::ifstream in(tempFile);
    if (!in.is_open()) {
      setStatus("Error: Failed to read temp file after editing");
      return;
    }

    std::vector<std::string> newNames;
    std::string line;
    while (std::getline(in, line)) {
      while (!line.empty() &&
             (line.back() == '\r' || line.back() == '\n' || std::isspace(line.back()))) {
        line.pop_back();
      }
      if (!line.empty()) {
        newNames.push_back(line);
      }
    }
    in.close();
    try {
      fs::remove(tempFile);
    } catch (...) {
    }

    if (newNames.size() != selectedPaths.size()) {
      setStatus("Bulk rename aborted: Line count mismatch (" + std::to_string(newNames.size()) +
                " vs " + std::to_string(selectedPaths.size()) + ")");
      return;
    }

    int successCount = 0;
    int failCount = 0;

    struct BulkRenameOp {
      fs::path src;
      fs::path dest;
      fs::path tmp;
    };

    std::vector<BulkRenameOp> ops;
    std::unordered_set<std::string> srcSet;
    std::unordered_set<std::string> destSet;

    for (size_t idx = 0; idx < selectedPaths.size(); ++idx) {
      fs::path src = selectedPaths[idx];
      std::string newName = newNames[idx];
      if (newName.empty() || newName == src.filename().string()) {
        continue;
      }
      srcSet.insert(src.string());
    }

    for (size_t idx = 0; idx < selectedPaths.size(); ++idx) {
      fs::path src = selectedPaths[idx];
      std::string newName = newNames[idx];
      if (newName.empty() || newName == src.filename().string()) {
        continue;
      }
      fs::path dest = src.parent_path() / newName;

      // Destination collision within the same batch
      if (destSet.count(dest.string())) {
        failCount++;
        continue;
      }

      // If dest already exists on disk and is NOT one of the files being renamed in this batch
      if (!srcSet.count(dest.string()) && pathExists(dest)) {
        failCount++;
        continue;
      }

      destSet.insert(dest.string());
      fs::path tmp =
          src.parent_path() /
          (".fy_bulk_" + std::to_string(getpid()) + "_" + std::to_string(idx) + "_" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
      ops.push_back({src, dest, tmp});
    }

    // Phase 1: Rename src to unique temp
    std::vector<BulkRenameOp> movedToTmp;
    for (auto& op : ops) {
      std::error_code ec;
      fs::rename(op.src, op.tmp, ec);
      if (ec) {
        failCount++;
      } else {
        movedToTmp.push_back(op);
      }
    }

    // Phase 2: Rename temp to dest
    for (auto& op : movedToTmp) {
      std::error_code ec;
      fs::rename(op.tmp, op.dest, ec);
      if (!ec) {
        successCount++;
      } else {
        // Attempt rollback
        std::error_code rbEc;
        fs::rename(op.tmp, op.src, rbEc);
        failCount++;
      }
    }

    multiSelection.clear();
    reloadAll();

    if (failCount > 0) {
      setStatus("Renamed " + std::to_string(successCount) + " files (" +
                std::to_string(failCount) + " failed)");
    } else {
      setStatus("Bulk renamed " + std::to_string(successCount) + " files");
    }
    return;
  }

  const auto& file = currentFiles[selectedIndex];
  std::string renameIcon = file.is_directory ? "\xee\x97\xbf" : "\xef\x85\x9b";
  std::string newName = promptInput("Rename:", file.name, !file.is_directory, renameIcon);
  if (newName.empty() || newName == file.name)
    return;

  fs::path target = currentPath / newName;
  if (target != file.path && pathExists(target)) {
    setStatus(file.is_directory ? "Error: Folder already exists!"
                                : "Error: File already exists!");
    return;
  }

  try {
    fs::rename(file.path, target);
    setStatus("Renamed");
    reloadAll();
  } catch (...) {
    setStatus("Rename Failed");
  }
}

void FileManager::handleCreate() {
  std::string input = promptInput("Create:", "", true);
  if (input.empty())
    return;

  auto first = input.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return;
  auto last = input.find_last_not_of(" \t\r\n");
  input = input.substr(first, last - first + 1);
  if (input.empty())
    return;

  bool isDir = false;
  if (input.back() == '/' || input.back() == '\\') {
    isDir = true;
    while (!input.empty() && (input.back() == '/' || input.back() == '\\')) {
      input.pop_back();
    }
  }

  if (input.empty()) {
    setStatus("Error: Invalid name");
    return;
  }

  fs::path target = currentPath / input;
  if (fs::exists(target)) {
    setStatus(isDir ? "Error: Folder already exists!" : "Error: File already exists!");
    return;
  }

  try {
    if (isDir) {
      fs::create_directories(target);
      if (!fs::exists(target)) {
        setStatus("Error: Failed to create folder");
        return;
      }
      setStatus("Created folder: " + target.filename().string());
    } else {
      if (target.has_parent_path()) {
        fs::create_directories(target.parent_path());
      }
      std::ofstream ofs(target);
      if (!ofs) {
        setStatus("Error: Permission denied or failed to create file");
        return;
      }
      ofs.close();
      setStatus("Created file: " + target.filename().string());
    }

    reloadAll();

    // Automatically focus on the newly created file or directory
    fs::path topLevel = currentPath / (*fs::path(input).begin());
    for (size_t i = 0; i < currentFiles.size(); ++i) {
      if (currentFiles[i].path == target || currentFiles[i].path == topLevel ||
          currentFiles[i].name == target.filename().string() ||
          currentFiles[i].name == topLevel.filename().string()) {
        selectedIndex = i;
        int visibleH = height - 4;
        if (visibleH > 0) {
          if (selectedIndex < scrollOffset) {
            scrollOffset = selectedIndex;
          } else if (selectedIndex >= scrollOffset + visibleH) {
            scrollOffset = selectedIndex - visibleH + 1;
          }
        }
        break;
      }
    }
  } catch (const std::exception& e) {
    setStatus(std::string("Error creating item: ") + e.what());
  } catch (...) {
    setStatus("Error: Failed to create item");
  }
}

void FileManager::handleNewFile() {
  handleCreate();
}

void FileManager::handleNewFolder() {
  handleCreate();
}

void FileManager::handleZip() {
  if (!isCommandAvailable("zip")) {
    setStatus("Error: 'zip' utility is not installed/available");
    return;
  }
  std::vector<fs::path> targets = getTargetPaths();
  if (targets.empty())
    return;
  std::string name = promptInput("Zip Name:", "", false, "󰿺");
  if (name.empty())
    return;
  std::string zipFileName = name;
  if (zipFileName.length() < 4 || zipFileName.substr(zipFileName.length() - 4) != ".zip") {
    zipFileName += ".zip";
  }
  fs::path targetZip = currentPath / zipFileName;
  if (fs::exists(targetZip)) {
    setStatus("Error: Zip file already exists!");
    return;
  }
  std::string cmd = "zip -r -q " + escapeShellArg(zipFileName);
  for (const auto& p : targets)
    cmd += " " + escapeShellArg(p.filename().string());

  startShellBackgroundTask("Zip", "Creating " + zipFileName, "zip",
                           "Zip task started in background", currentPath / zipFileName, currentPath,
                           cmd);
  multiSelection.clear();
}

void FileManager::handleExtract() {
  if (currentFiles.empty() || selectedIndex >= currentFiles.size())
    return;
  const auto& file = currentFiles[selectedIndex];
  if (file.is_directory) {
    setStatus("Error: Cannot extract a directory!");
    return;
  }

  std::string extractCmd;
  std::string requiredTool;
  auto getExtractCommand = [&requiredTool](const fs::path& archivePath,
                                           const fs::path& destDir,
                                           std::string& cmd) -> bool {
    std::string ext = archivePath.extension().string();
    std::string pathStr = archivePath.string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

    bool isTarGz = (pathStr.length() > 7 && pathStr.substr(pathStr.length() - 7) == ".tar.gz") ||
                   (pathStr.length() > 4 && pathStr.substr(pathStr.length() - 4) == ".tgz");
    bool isTarBz2 =
        (pathStr.length() > 8 && pathStr.substr(pathStr.length() - 8) == ".tar.bz2") ||
        (pathStr.length() > 5 && pathStr.substr(pathStr.length() - 5) == ".tbz2");
    bool isTarXz = (pathStr.length() > 7 && pathStr.substr(pathStr.length() - 7) == ".tar.xz") ||
                   (pathStr.length() > 4 && pathStr.substr(pathStr.length() - 4) == ".txz");

    if (ext == ".zip") {
      requiredTool = "unzip";
      cmd = "unzip -q " + escapeShellArg(archivePath.string()) + " -d " +
            escapeShellArg(destDir.string());
      return true;
    } else if (ext == ".tar" || isTarGz || isTarBz2 || isTarXz) {
      requiredTool = "tar";
      cmd = "tar -xf " + escapeShellArg(archivePath.string()) + " -C " +
            escapeShellArg(destDir.string());
      return true;
    } else if (ext == ".7z") {
      requiredTool = "7z";
      cmd = "7z x -y " + escapeShellArg(archivePath.string()) + " -o" +
            escapeShellArg(destDir.string());
      return true;
    } else if (ext == ".rar") {
      requiredTool = "unrar";
      cmd = "unrar x -y " + escapeShellArg(archivePath.string()) + " " +
            escapeShellArg(destDir.string());
      return true;
    }
    return false;
  };

  if (!getExtractCommand(file.path, currentPath, extractCmd)) {
    setStatus("Error: Unsupported archive format!");
    return;
  }

  if (!isCommandAvailable(requiredTool)) {
    setStatus("Error: '" + requiredTool + "' utility is not installed/available");
    return;
  }

  std::string confirm = promptInput("Extract " + file.name + " here? (y/n)");
  if (confirm == "y" || confirm == "Y") {
    startShellBackgroundTask("Extract", "Extracting " + file.name, "extract",
                             "Extraction task started in background", currentPath, currentPath,
                             extractCmd);
  }
}

void FileManager::handleCopyPath() {
  if (currentFiles.empty() || selectedIndex >= currentFiles.size())
    return;
  std::string path = fs::absolute(currentFiles[selectedIndex].path).string();
  std::string cmd = "echo -n " + escapeShellArg(path) +
                    " | (wl-copy 2>/dev/null || xclip -selection clipboard "
                    "2>/dev/null || pbcopy 2>/dev/null)";
  int res = system(cmd.c_str());
  (void)res;
  setStatus("Copied path");
}

void FileManager::handleDragOut() {
  if (currentFiles.empty())
    return;

  std::string tool = "";
  if (isCommandAvailable("ripdrag")) {
    tool = "ripdrag";
  } else if (isCommandAvailable("dragon-drag-and-drop")) {
    tool = "dragon-drag-and-drop";
  } else if (isCommandAvailable("dragon")) {
    tool = "dragon";
  }

  std::vector<fs::path> targets = getTargetPaths();
  if (targets.empty())
    return;

  if (tool.empty()) {
#ifdef __APPLE__
    std::string revealCmd = "open -R";
    for (const auto& p : targets) {
      revealCmd += " " + escapeShellArg(fs::absolute(p).string());
    }
    revealCmd += " >/dev/null 2>&1";
    int res = std::system(revealCmd.c_str());
    (void)res;
    setStatus("Revealed item(s) in Finder");
    return;
#else
    setStatus("Error: 'ripdrag' or 'dragon' is not installed");
    return;
#endif
  }

  std::string cmd = tool + " -x";
  for (const auto& p : targets) {
    cmd += " " + escapeShellArg(fs::absolute(p).string());
  }
  cmd += " >/dev/null 2>&1";

  setStatus("Drag initiated. Drag the file from the pop-up window.");

  std::thread([cmd]() {
    int res = system(cmd.c_str());
    (void)res;
  }).detach();
}

void FileManager::handlePastedData(const std::string& data) {
  std::vector<fs::path> paths = parsePastedPaths(data);
  if (paths.empty()) {
    return;
  }

  int h = 7;
  int w = 60;
  int startY = (height - h) / 2;
  int startX = (width - w) / 2;
  WINDOW* promptWin = newwin(h, w, startY, startX);
  if (!promptWin)
    return;

  keypad(promptWin, TRUE);
  wattron(promptWin, COLOR_PAIR(6) | A_BOLD);
  drawRoundedBox(promptWin);
  wattroff(promptWin, COLOR_PAIR(6) | A_BOLD);

  wattron(promptWin, COLOR_PAIR(1) | A_BOLD);
  mvwprintw(promptWin, 1, 2, "󰗘 Dropped File(s) Detected");
  wattroff(promptWin, COLOR_PAIR(1) | A_BOLD);

  std::string countStr =
      (paths.size() > 1) ? std::to_string(paths.size()) + " items" : paths[0].filename().string();
  if (countStr.length() > (size_t)(w - 15)) {
    countStr = countStr.substr(0, w - 18) + "...";
  }
  mvwprintw(promptWin, 3, 2, "Source: %s", countStr.c_str());
  mvwprintw(promptWin, 5, 2, "[c] Copy here  [m] Move here  [Esc] Cancel");

  wrefresh(promptWin);

  int choice = 0;
  while (true) {
    int ch = wgetch(promptWin);
    if (ch == 'c' || ch == 'C') {
      choice = 'c';
      break;
    } else if (ch == 'm' || ch == 'M') {
      choice = 'm';
      break;
    } else if (ch == 27) { // Esc
      choice = 'e';
      break;
    }
  }
  delwin(promptWin);

  if (choice == 'c' || choice == 'm') {
    std::vector<std::pair<fs::path, fs::path>> jobs;
    for (const auto& p : paths) {
      jobs.push_back({p, currentPath / p.filename()});
    }
    startPasteTask(jobs, choice == 'm');
  }
  reloadAll();
}

void FileManager::handleDelete() {
  std::vector<fs::path> targets = getTargetPaths();
  if (targets.empty())
    return;
  std::string countStr = (targets.size() > 1) ? std::to_string(targets.size()) + " items"
                                              : targets[0].filename().string();

  std::string confirmMsg = isTrashMode ? "Permanently delete " + countStr + " from Trash? (y/n)"
                                       : "Delete " + countStr + " permanently? (y/n)";
  std::string confirm = promptInput(confirmMsg);
  if (confirm != "y" && confirm != "Y")
    return;

  if (isTrashMode) {
    for (const auto& p : targets) {
      fs::path infoFile = getTrashInfoFilePath(p);
      try {
        if (!infoFile.empty() && fs::exists(infoFile)) {
          fs::remove(infoFile);
        }
      } catch (...) {
      }
    }
  }

  startDeleteTask(targets);
  multiSelection.clear();
}

fs::path FileManager::getTrashInfoFilePath(const fs::path& trashedFile) const {
#ifdef __APPLE__
  fs::path infoDir = fs::path(getCacheDir()) / "trashinfo";
  return infoDir / (trashedFile.filename().string() + ".trashinfo");
#else
  return trashedFile.parent_path().parent_path() / "info" /
         (trashedFile.filename().string() + ".trashinfo");
#endif
}

FileManager::TrashInfo FileManager::getTrashInfo(const fs::path& trashFile) {
  TrashInfo info;
  try {
    fs::path infoFile = getTrashInfoFilePath(trashFile);
    if (!infoFile.empty() && fs::exists(infoFile)) {
      std::ifstream f(infoFile);
      std::string line;
      while (std::getline(f, line)) {
        if (line.rfind("Path=", 0) == 0) {
          info.originalPath = line.substr(5);
        } else if (line.rfind("DeletionDate=", 0) == 0) {
          info.deletionDate = line.substr(13);
          size_t tPos = info.deletionDate.find('T');
          if (tPos != std::string::npos) {
            info.deletionDate[tPos] = ' ';
          }
        }
      }
    }
  } catch (...) {
  }
  return info;
}

fs::path FileManager::getTrashFilesPath() {
  const char* home = std::getenv("HOME");
  if (home) {
#ifdef __APPLE__
    return fs::path(home) / ".Trash";
#else
    return fs::path(home) / ".local/share/Trash/files";
#endif
  }
  return "";
}

fs::path FileManager::getMountPoint(const fs::path& path) {
  try {
    fs::path absPath = fs::absolute(path);
    struct stat st;
    if (stat(absPath.c_str(), &st) != 0) {
      return "/";
    }
    dev_t devId = st.st_dev;

    fs::path current = absPath;
    while (current.has_parent_path() && current != current.parent_path()) {
      fs::path parent = current.parent_path();
      struct stat pst;
      if (stat(parent.c_str(), &pst) == 0) {
        if (pst.st_dev != devId) {
          return current;
        }
      } else {
        break;
      }
      current = parent;
    }
    return current;
  } catch (...) {
    return "/";
  }
}

std::vector<fs::path> FileManager::getAllTrashFilesPaths() {
  std::vector<fs::path> paths;
  fs::path homeTrash = getTrashFilesPath();
  if (!homeTrash.empty()) {
    paths.push_back(homeTrash);
  }

  uid_t uid = getuid();
#ifdef __APPLE__
  try {
    if (fs::exists("/Volumes") && fs::is_directory("/Volumes")) {
      for (const auto& entry : fs::directory_iterator("/Volumes")) {
        std::error_code ec;
        if (entry.is_directory(ec) && !entry.is_symlink(ec)) {
          fs::path localTrash = entry.path() / ".Trashes" / std::to_string(uid);
          if (fs::exists(localTrash, ec) && fs::is_directory(localTrash, ec)) {
            paths.push_back(localTrash);
          }
        }
      }
    }
  } catch (...) {
  }
#else
  const char* home = std::getenv("HOME");
  std::vector<fs::path> scanDirs;
  if (home) {
    std::string user = fs::path(home).filename().string();
    scanDirs.push_back("/media/" + user);
    scanDirs.push_back("/run/media/" + user);
  }
  scanDirs.push_back("/mnt");

  for (const auto& scanDir : scanDirs) {
    try {
      if (fs::exists(scanDir) && fs::is_directory(scanDir)) {
        for (const auto& entry : fs::directory_iterator(scanDir)) {
          if (entry.is_directory()) {
            fs::path localTrash = entry.path() / (".Trash-" + std::to_string(uid));
            if (fs::exists(localTrash) && fs::is_directory(localTrash)) {
              paths.push_back(localTrash / "files");
            }
          }
        }
      }
    } catch (...) {
    }
  }
#endif
  return paths;
}

bool FileManager::moveToTrash(const fs::path& path) {
#ifndef __APPLE__
  if (isCommandAvailable("gio")) {
    std::string cmd = "gio trash " + escapeShellArg(path.string()) + " > /dev/null 2>&1";
    if (std::system(cmd.c_str()) == 0) {
      return true;
    }
  }
#endif

  try {
    fs::path absPath = fs::absolute(path);
    fs::path mountPoint = getMountPoint(absPath);

    const char* home = std::getenv("HOME");
    if (!home)
      return false;
    fs::path homePath(home);

    struct stat st_mount, st_home;
    if (stat(mountPoint.c_str(), &st_mount) != 0 || stat(homePath.c_str(), &st_home) != 0) {
      return false;
    }

    bool samePartition = (st_mount.st_dev == st_home.st_dev);
    fs::path trashFiles;

#ifdef __APPLE__
    if (samePartition) {
      trashFiles = homePath / ".Trash";
    } else {
      uid_t uid = getuid();
      fs::path volTrash = mountPoint / ".Trashes" / std::to_string(uid);
      std::error_code ec;
      if (!fs::exists(volTrash, ec)) {
        fs::create_directories(volTrash, ec);
      }
      trashFiles = (!ec && fs::is_directory(volTrash, ec)) ? volTrash : (homePath / ".Trash");
    }
    fs::create_directories(trashFiles);
#else
    fs::path trashDir;
    if (samePartition) {
      trashDir = homePath / ".local/share/Trash";
    } else {
      uid_t uid = getuid();
      fs::path localTrash = mountPoint / (".Trash-" + std::to_string(uid));
      if (!fs::exists(localTrash)) {
        try {
          fs::create_directories(localTrash);
          fs::permissions(localTrash, fs::perms::owner_all, fs::perm_options::replace);
        } catch (...) {
          return false;
        }
      }
      trashDir = localTrash;
    }

    trashFiles = trashDir / "files";
    fs::path trashInfo = trashDir / "info";

    fs::create_directories(trashFiles);
    fs::create_directories(trashInfo);
#endif

    std::string filename = absPath.filename().string();
    fs::path destFile = trashFiles / filename;

    int counter = 1;
    while (fs::exists(destFile)) {
      destFile = trashFiles / (filename + "_" + std::to_string(counter));
      counter++;
    }

    try {
      fs::rename(absPath, destFile);
    } catch (const std::filesystem::filesystem_error&) {
      fs::copy(absPath, destFile,
               fs::copy_options::recursive | fs::copy_options::overwrite_existing);
      fs::remove_all(absPath);
    }

    fs::path destInfo = getTrashInfoFilePath(destFile);
    if (destInfo.has_parent_path()) {
      fs::create_directories(destInfo.parent_path());
    }
    std::ofstream out(destInfo);
    if (out.is_open()) {
      out << "[Trash Info]\n";
      out << "Path=" << absPath.string() << "\n";

      std::time_t now = std::time(nullptr);
      char buf[100];
      std::tm ltime{};
      if (localtime_r(&now, &ltime) != nullptr) {
        std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &ltime);
        out << "DeletionDate=" << buf << "\n";
      }
      out.close();
    }
    return true;
  } catch (...) {
    return false;
  }
}

fs::path FileManager::findTrashedFile(const fs::path& origPath) {
  try {
    fs::path absPath = fs::absolute(origPath);
    std::vector<fs::path> searchInfoDirs;
#ifdef __APPLE__
    searchInfoDirs.push_back(fs::path(getCacheDir()) / "trashinfo");
#else
    const char* home = std::getenv("HOME");
    if (home) {
      searchInfoDirs.push_back(fs::path(home) / ".local/share/Trash/info");
    }
    uid_t uid = getuid();
    fs::path mountPoint = getMountPoint(absPath);
    fs::path localInfo = mountPoint / (".Trash-" + std::to_string(uid)) / "info";
    if (fs::exists(localInfo)) {
      searchInfoDirs.push_back(localInfo);
    }
#endif

    for (const auto& infoDir : searchInfoDirs) {
      if (!fs::exists(infoDir))
        continue;
      for (const auto& entry : fs::directory_iterator(infoDir)) {
        if (entry.path().extension() != ".trashinfo")
          continue;
        std::ifstream f(entry.path());
        std::string line;
        while (std::getline(f, line)) {
          if (line.rfind("Path=", 0) == 0 && line.substr(5) == absPath.string()) {
            std::string base = entry.path().stem().string();
#ifdef __APPLE__
            for (const auto& filesDir : getAllTrashFilesPaths()) {
              fs::path candidate = filesDir / base;
              if (fs::exists(candidate)) {
                return candidate;
              }
            }
#else
            return infoDir.parent_path() / "files" / base;
#endif
          }
        }
      }
    }
  } catch (...) {
  }
  return "";
}

bool FileManager::restoreTrashItem(const fs::path& trashedPath) {
  TrashInfo ti = getTrashInfo(trashedPath);
  if (ti.originalPath.empty())
    return false;
  try {
    fs::path dest(ti.originalPath);
    if (dest.has_parent_path()) {
      fs::create_directories(dest.parent_path());
    }
    if (fs::exists(dest)) {
      std::string newName = dest.filename().string() + "_restored";
      dest = dest.parent_path() / newName;
      int count = 1;
      while (fs::exists(dest)) {
        dest = dest.parent_path() / (newName + "_" + std::to_string(count));
        count++;
      }
    }
    try {
      fs::rename(trashedPath, dest);
    } catch (const std::filesystem::filesystem_error&) {
      fs::copy(trashedPath, dest,
               fs::copy_options::recursive | fs::copy_options::overwrite_existing);
      fs::remove_all(trashedPath);
    }

    fs::path infoFile = getTrashInfoFilePath(trashedPath);
    if (!infoFile.empty() && fs::exists(infoFile)) {
      fs::remove(infoFile);
    }
    return true;
  } catch (...) {
    return false;
  }
}

void FileManager::handleUndoTrash() {
  if (lastTrashedFiles.empty()) {
    setStatus("Nothing to undo");
    return;
  }

  int successCount = 0;
  for (const auto& p : lastTrashedFiles) {
    if (restoreTrashItem(p)) {
      successCount++;
    }
  }

  if (successCount > 0) {
    setStatus("Undone: Restored " + std::to_string(successCount) + " item(s)");
  } else {
    setStatus("Undo failed");
  }
  lastTrashedFiles.clear();
  reloadAll();
}

void FileManager::handleMoveToTrash() {
  std::vector<fs::path> targets = getTargetPaths();
  if (targets.empty())
    return;

  std::string countStr = (targets.size() > 1) ? std::to_string(targets.size()) + " items"
                                              : targets[0].filename().string();
  std::string confirm = promptInput("Move " + countStr + " to Trash? (y/n)");
  if (confirm != "y" && confirm != "Y")
    return;

  startTrashTask(targets);
  multiSelection.clear();
}

void FileManager::handleRestoreFromTrash() {
  std::vector<fs::path> targets = getTargetPaths();
  if (targets.empty())
    return;

  std::string countStr = (targets.size() > 1) ? std::to_string(targets.size()) + " items"
                                              : targets[0].filename().string();
  std::string confirm = promptInput("Restore " + countStr + " from Trash? (y/n)");
  if (confirm != "y" && confirm != "Y")
    return;

  int successCount = 0;
  for (const auto& p : targets) {
    if (restoreTrashItem(p)) {
      successCount++;
    }
  }

  if (successCount == (int)targets.size()) {
    setStatus("Restored successfully");
  } else {
    setStatus("Restored " + std::to_string(successCount) + "/" + std::to_string(targets.size()) +
              " items");
  }

  multiSelection.clear();
  reloadAll();
}

void FileManager::handleEmptyTrash() {
  std::string confirm = promptInput("Empty Trash? All files will be permanently deleted. (y/n)");
  if (confirm != "y" && confirm != "Y")
    return;

  std::vector<fs::path> targets;
  std::vector<fs::path> trashDirs = getAllTrashFilesPaths();
  for (const auto& filesDir : trashDirs) {
    try {
      if (fs::exists(filesDir)) {
        for (const auto& entry : fs::directory_iterator(filesDir)) {
          targets.push_back(entry.path());
          fs::path infoFile = getTrashInfoFilePath(entry.path());
          if (!infoFile.empty() && fs::exists(infoFile)) {
            targets.push_back(infoFile);
          }
        }
      }
#ifndef __APPLE__
      fs::path trashInfo = filesDir.parent_path() / "info";
      if (fs::exists(trashInfo)) {
        for (const auto& entry : fs::directory_iterator(trashInfo)) {
          targets.push_back(entry.path());
        }
      }
#endif
    } catch (...) {
    }
  }

  if (targets.empty()) {
    setStatus("Trash is already empty");
    return;
  }

  startDeleteTask(targets);
  setStatus("Emptying Trash in background...");
}

void FileManager::toggleTrashMode() {
  if (isTrashMode) {
    isTrashMode = false;
    if (!preTrashPath.empty() && fs::exists(preTrashPath)) {
      currentPath = preTrashPath;
    } else {
      const char* home = std::getenv("HOME");
      currentPath = home ? fs::path(home) : "/";
    }
    reloadAll();
    selectedIndex = 0;
    scrollOffset = 0;
    setStatus("Exited Trash");
  } else {
    fs::path trashPath = getTrashFilesPath();
    if (trashPath.empty()) {
      setStatus("Error: Trash not available");
      return;
    }
    if (!fs::exists(trashPath)) {
      try {
        fs::create_directories(trashPath);
      } catch (...) {
        setStatus("Error: Trash not available");
        return;
      }
    }
    preTrashPath = currentPath;
    isTrashMode = true;
    currentPath = trashPath;
    reloadAll();
    selectedIndex = 0;
    scrollOffset = 0;
    setStatus("Entered Trash Manager (press 'T' to exit, 'r' to restore, 'e' to empty)");
  }
}

std::string FileManager::resolveMtpPath(uid_t uid, const std::string& host) {
  std::string path = "/run/user/" + std::to_string(uid) + "/gvfs/mtp:host=" + host;
  if (fs::exists(path))
    return path;

  std::string gvfsBase = "/run/user/" + std::to_string(uid) + "/gvfs";
  try {
    if (fs::exists(gvfsBase)) {
      for (const auto& entry : fs::directory_iterator(gvfsBase)) {
        std::string name = entry.path().filename().string();
        if (name.rfind("mtp:host=", 0) == 0) {
          if (name.find(host) != std::string::npos) {
            return entry.path().string();
          }
          return entry.path().string();
        }
      }
    }
  } catch (...) {
  }

  return path;
}

std::vector<FileManager::DeviceInfo> FileManager::detectDevices() {
  std::vector<DeviceInfo> devices;
#ifdef __APPLE__
  try {
    if (fs::exists("/Volumes") && fs::is_directory("/Volumes")) {
      for (const auto& entry : fs::directory_iterator("/Volumes")) {
        std::error_code ec;
        if (entry.is_symlink(ec)) {
          fs::path target = fs::read_symlink(entry.path(), ec);
          if (target == "/")
            continue;
        }
        if (entry.is_directory(ec)) {
          DeviceInfo dev;
          dev.name = entry.path().filename().string();
          dev.type = "Block";
          dev.isMounted = true;
          dev.canUnmount = true;
          dev.mountPath = entry.path().string();
          devices.push_back(dev);
        }
      }
    }
  } catch (...) {
  }

  if (isCommandAvailable("diskutil")) {
    FILE* listPipe = popen("diskutil list external 2>/dev/null", "r");
    if (listPipe) {
      std::vector<std::string> partIds;
      char buf[512];
      while (fgets(buf, sizeof(buf), listPipe)) {
        std::string line(buf);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
          line.pop_back();
        }
        size_t colonPos = line.find(':');
        if (colonPos != std::string::npos) {
          size_t lastSpace = line.find_last_of(" \t");
          if (lastSpace != std::string::npos) {
            std::string id = line.substr(lastSpace + 1);
            if (id.rfind("disk", 0) == 0 && id.find('s', 4) != std::string::npos) {
              partIds.push_back(id);
            }
          }
        }
      }
      pclose(listPipe);

      for (const auto& id : partIds) {
        std::string devNode = "/dev/" + id;
        FILE* infoPipe = popen(("diskutil info " + escapeShellArg(devNode) + " 2>/dev/null").c_str(), "r");
        if (!infoPipe)
          continue;
        std::string volName;
        std::string mountPt;
        bool mounted = false;
        while (fgets(buf, sizeof(buf), infoPipe)) {
          std::string line(buf);
          while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
            line.pop_back();
          }
          if (line.find("Volume Name:") != std::string::npos) {
            volName = line.substr(line.find(':') + 1);
          } else if (line.find("Mount Point:") != std::string::npos) {
            mountPt = line.substr(line.find(':') + 1);
          } else if (line.find("Mounted:") != std::string::npos) {
            mounted = (line.find("Yes") != std::string::npos);
          }
        }
        pclose(infoPipe);

        auto trim = [](std::string& s) {
          size_t first = s.find_first_not_of(" \t");
          s = (first == std::string::npos) ? "" : s.substr(first);
        };
        trim(volName);
        trim(mountPt);
        if (volName == "Not applicable (no file system)")
          volName.clear();

        if (mounted && !mountPt.empty()) {
          bool matched = false;
          for (auto& existing : devices) {
            if (existing.mountPath == mountPt) {
              existing.unixDevice = devNode;
              matched = true;
              break;
            }
          }
          if (!matched) {
            DeviceInfo dev;
            dev.name = volName.empty() ? fs::path(mountPt).filename().string() : volName;
            dev.unixDevice = devNode;
            dev.type = "Block";
            dev.isMounted = true;
            dev.canUnmount = true;
            dev.mountPath = mountPt;
            devices.push_back(dev);
          }
        } else {
          DeviceInfo dev;
          dev.name = volName.empty() ? id : volName;
          dev.unixDevice = devNode;
          dev.type = "Block";
          dev.isMounted = false;
          dev.canMount = true;
          devices.push_back(dev);
        }
      }
    }
  }
  return devices;
#else
  FILE* pipe = popen("gio mount -li 2>/dev/null", "r");
  if (!pipe)
    return devices;

  char buffer[512];
  DeviceInfo curDev;
  bool inVolume = false;
  uid_t uid = geteuid();

  while (fgets(buffer, sizeof(buffer), pipe)) {
    std::string line(buffer);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
      line.pop_back();
    }

    std::string trimmed = line;
    size_t firstNonSpace = trimmed.find_first_not_of(" \t");
    if (firstNonSpace != std::string::npos) {
      trimmed = trimmed.substr(firstNonSpace);
    } else {
      trimmed = "";
    }

    if (trimmed.rfind("Volume(", 0) == 0) {
      if (inVolume) {
        devices.push_back(curDev);
      }
      inVolume = true;
      curDev = DeviceInfo();
      size_t colon = trimmed.find("): ");
      if (colon != std::string::npos) {
        curDev.name = trimmed.substr(colon + 3);
      } else {
        curDev.name = "Unknown Volume";
      }
      continue;
    }

    if (!inVolume)
      continue;

    if (!line.empty() && !isspace(line[0]) && trimmed.rfind("Volume(", 0) != 0) {
      devices.push_back(curDev);
      inVolume = false;
      continue;
    }

    if (trimmed.empty())
      continue;
    std::string propLine = trimmed;

    if (propLine.rfind("Type: GProxyVolume (GProxyVolumeMonitorMTP)", 0) == 0) {
      curDev.type = "MTP";
    } else if (propLine.rfind("Type: GProxyVolume (GProxyVolumeMonitorUDisks2)", 0) == 0) {
      curDev.type = "Block";
    } else if (propLine.rfind("unix-device:", 0) == 0) {
      size_t quoteStart = propLine.find('\'');
      size_t quoteEnd = propLine.find('\'', quoteStart + 1);
      if (quoteStart != std::string::npos && quoteEnd != std::string::npos) {
        curDev.unixDevice = propLine.substr(quoteStart + 1, quoteEnd - quoteStart - 1);
      }
    } else if (propLine.rfind("activation_root=", 0) == 0) {
      curDev.activationRoot = propLine.substr(16);
    } else if (propLine.rfind("can_mount=", 0) == 0) {
      curDev.canMount = (propLine.substr(10) == "1");
    } else if (propLine.rfind("Mount(", 0) == 0) {
      curDev.isMounted = true;
      size_t arrow = propLine.find(" -> ");
      if (arrow != std::string::npos) {
        std::string uri = propLine.substr(arrow + 4);
        if (uri.rfind("file://", 0) == 0) {
          curDev.mountPath = urlDecode(uri.substr(7));
          if (!curDev.mountPath.empty() && curDev.mountPath.back() == '/') {
            curDev.mountPath.pop_back();
          }
        } else if (uri.rfind("mtp://", 0) == 0) {
          std::string host = uri.substr(6);
          if (!host.empty() && host.back() == '/') {
            host.pop_back();
          }
          curDev.mountPath = resolveMtpPath(uid, host);
        } else if (uri.rfind("gphoto2://", 0) == 0) {
          std::string host = uri.substr(10);
          if (!host.empty() && host.back() == '/') {
            host.pop_back();
          }
          curDev.mountPath = "/run/user/" + std::to_string(uid) + "/gvfs/gphoto2:host=" + host;
        }
      }
    } else if (propLine.rfind("can_unmount=", 0) == 0) {
      curDev.canUnmount = (propLine.substr(12) == "1");
    }
  }

  if (inVolume) {
    devices.push_back(curDev);
  }

  pclose(pipe);
  return devices;
#endif
}

void FileManager::runMountCommand(const std::string& startMsg, const std::string& okMsg,
                                  const std::string& failPrefix, const std::string& cmd) {
  setStatus(startMsg);
  FILE* p = popen(cmd.c_str(), "r");
  if (!p) {
    setStatus(failPrefix + "Failed to run mount command");
    return;
  }
  char buf[256];
  std::string err;
  while (fgets(buf, sizeof(buf), p)) {
    err += buf;
  }
  int status = pclose(p);
  if (status == 0) {
    setStatus(okMsg);
  } else {
    while (!err.empty() && (err.back() == '\n' || err.back() == '\r'))
      err.pop_back();
    if (err.empty())
      err = "Process exited with code " + std::to_string(status);
    setStatus(failPrefix + err);
  }
}

void FileManager::mountDevice(const FileManager::DeviceInfo& dev) {
  std::string cmd;
#ifdef __APPLE__
  if (!dev.unixDevice.empty()) {
    cmd = "diskutil mount " + escapeShellArg(dev.unixDevice) + " 2>&1";
  } else {
    return;
  }
#else
  if (!dev.unixDevice.empty()) {
    cmd = "gio mount -d " + escapeShellArg(dev.unixDevice) + " 2>&1";
  } else if (!dev.activationRoot.empty()) {
    cmd = "gio mount " + escapeShellArg(dev.activationRoot) + " 2>&1";
  } else {
    return;
  }
#endif
  runMountCommand("Mounting " + dev.name + "...", "Mounted " + dev.name,
                  "Mount failed: ", cmd);
}

void FileManager::unmountDevice(const FileManager::DeviceInfo& dev) {
#ifdef __APPLE__
  std::string target = !dev.mountPath.empty() ? dev.mountPath : dev.unixDevice;
  if (target.empty())
    return;
  std::string cmd = "diskutil unmount " + escapeShellArg(target) + " 2>&1";
#else
  std::string target;
  if (!dev.activationRoot.empty()) {
    target = dev.activationRoot;
  } else if (!dev.mountPath.empty()) {
    target = "file://" + dev.mountPath;
  } else {
    return;
  }
  std::string cmd = "gio mount -u " + escapeShellArg(target) + " 2>&1";
#endif
  runMountCommand("Unmounting " + dev.name + "...", "Unmounted " + dev.name,
                  "Unmount failed: ", cmd);
}

