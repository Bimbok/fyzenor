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

#ifdef __linux__
#include <sys/inotify.h>
#elif defined(__APPLE__)
#include <fcntl.h>
#include <sys/event.h>
#endif

FILE* FileManager::spawnSearchPipe(const std::string& cmd, long long reqId, pid_t& outPid) {
  outPid = -1;
  int pipefd[2];
  if (pipe(pipefd) != 0) {
    return nullptr;
  }

  pid_t pid = fork();
  if (pid < 0) {
    close(pipefd[0]);
    close(pipefd[1]);
    return nullptr;
  }

  if (pid == 0) {
    setpgid(0, 0);
    close(pipefd[0]);
    if (dup2(pipefd[1], STDOUT_FILENO) == -1) {
      _exit(127);
    }
    close(pipefd[1]);
    execl("/bin/sh", "sh", "-c", cmd.c_str(), static_cast<char*>(nullptr));
    _exit(127);
  }

  setpgid(pid, pid);
  close(pipefd[1]);

  {
    std::lock_guard<std::mutex> lock(searchMutex);
    if (reqId != searchRequestID.load()) {
      kill(-pid, SIGTERM);
      waitpid(pid, nullptr, 0);
      close(pipefd[0]);
      return nullptr;
    }
    searchChildPid = pid;
  }

  FILE* fp = fdopen(pipefd[0], "r");
  if (!fp) {
    kill(-pid, SIGTERM);
    waitpid(pid, nullptr, 0);
    close(pipefd[0]);
    std::lock_guard<std::mutex> lock(searchMutex);
    if (searchChildPid == pid) {
      searchChildPid = -1;
    }
    return nullptr;
  }

  outPid = pid;
  return fp;
}

void FileManager::cancelSearch() {
  searchRequestID.fetch_add(1);
  {
    std::lock_guard<std::mutex> lock(searchMutex);
    if (searchChildPid > 0) {
      kill(-searchChildPid, SIGTERM);
    }
  }
  if (searchThread.joinable()) {
    searchThread.join();
  }
}

std::vector<fs::path> FileManager::collectWatchPaths() {
  std::vector<fs::path> pathsToWatch;
  if (isDualPaneMode) {
    if (leftTabIndex < tabs.size()) {
      pathsToWatch.push_back(tabs[leftTabIndex].currentPath);
    }
    if (rightTabIndex < tabs.size()) {
      pathsToWatch.push_back(tabs[rightTabIndex].currentPath);
    }
  } else {
    pathsToWatch.push_back(currentPath);
    if (currentPath.has_parent_path() && currentPath != currentPath.parent_path()) {
      pathsToWatch.push_back(currentPath.parent_path());
    }
  }

#ifdef __linux__
  uid_t uid = geteuid();
  fs::path gvfsPath = "/run/user/" + std::to_string(uid) + "/gvfs";
  pathsToWatch.push_back(gvfsPath);
  fs::path mediaPath = "/media";
  pathsToWatch.push_back(mediaPath);
  const char* user = std::getenv("USER");
  if (user) {
    pathsToWatch.push_back(mediaPath / user);
  }
#elif defined(__APPLE__)
  pathsToWatch.push_back("/Volumes");
#endif

  std::vector<fs::path> validPaths;
  for (const auto& p : pathsToWatch) {
    std::error_code ec;
    if (fs::exists(p, ec) && fs::is_directory(p, ec)) {
      validPaths.push_back(p);
    }
  }
  std::sort(validPaths.begin(), validPaths.end());
  validPaths.erase(std::unique(validPaths.begin(), validPaths.end()), validPaths.end());
  return validPaths;
}

void FileManager::closeFsWatchDescriptors() {
  std::lock_guard<std::mutex> lock(fsWatchMutex);
#ifdef __linux__
  if (fsWatchFd >= 0) {
    for (auto const& [wd, path] : watchDescriptors) {
      inotify_rm_watch(fsWatchFd, wd);
    }
  }
#elif defined(__APPLE__)
  for (auto const& [fd, path] : watchDescriptors) {
    if (fd >= 0) {
      close(fd);
    }
  }
#endif
  watchDescriptors.clear();
}

void FileManager::initFsWatcher() {
#ifdef __linux__
  fsWatchFd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
#elif defined(__APPLE__)
  fsWatchFd = kqueue();
  if (fsWatchFd >= 0) {
    fcntl(fsWatchFd, F_SETFD, FD_CLOEXEC);
  }
#else
  fsWatchFd = -1;
#endif
  if (fsWatchFd < 0)
    return;
  fsWatchThread = std::thread(&FileManager::fsWatcherWorker, this);
}

void FileManager::fsWatcherWorker() {
#ifdef __linux__
  char buffer[4096] __attribute__((aligned(__alignof__(struct inotify_event))));

  while (!stopFsWatch) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fsWatchFd, &rfds);

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 200000; // 200ms check for responsiveness

    int ret = select(fsWatchFd + 1, &rfds, nullptr, nullptr, &tv);
    if (ret > 0 && FD_ISSET(fsWatchFd, &rfds)) {
      ssize_t len = read(fsWatchFd, buffer, sizeof(buffer));
      if (len <= 0) {
        continue;
      }

      bool gotFsChange = false;
      bool gotDeviceChange = false;
      char* ptr = buffer;
      while (ptr + sizeof(struct inotify_event) <= buffer + len) {
        const auto* event = reinterpret_cast<const struct inotify_event*>(ptr);
        size_t eventSize = sizeof(struct inotify_event) + event->len;
        if (ptr + eventSize > buffer + len)
          break;

        if (event->mask & IN_IGNORED) {
          std::lock_guard<std::mutex> lock(fsWatchMutex);
          watchDescriptors.erase(event->wd);
          ptr += eventSize;
          continue;
        }

        if (event->mask & (IN_CREATE | IN_DELETE | IN_MODIFY | IN_MOVED_TO | IN_MOVED_FROM |
                           IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF)) {
          bool isDevicePath = false;
          {
            std::lock_guard<std::mutex> lock(fsWatchMutex);
            auto it = watchDescriptors.find(event->wd);
            if (it != watchDescriptors.end()) {
              const std::string& pathStr = it->second.string();
              if (pathStr.rfind("/media", 0) == 0 || pathStr.find("/gvfs") != std::string::npos) {
                isDevicePath = true;
              }
            }
          }
          if (isDevicePath) {
            gotDeviceChange = true;
          } else {
            gotFsChange = true;
          }
        }
        ptr += eventSize;
      }

      if (gotFsChange) {
        fsWatchTriggered = true;
      }
      if (gotDeviceChange) {
        devicesTriggered = true;
      }
    }
  }
#elif defined(__APPLE__)
  struct kevent events[16];
  struct timespec ts{0, 200000000L}; // 200ms polling interval

  while (!stopFsWatch) {
    int kq = fsWatchFd;
    if (kq < 0)
      break;
    int ret = kevent(kq, nullptr, 0, events, 16, &ts);
    if (ret <= 0)
      continue;

    bool gotFsChange = false;
    bool gotDeviceChange = false;
    for (int i = 0; i < ret; ++i) {
      int fd = static_cast<int>(events[i].ident);
      bool isDevicePath = false;
      {
        std::lock_guard<std::mutex> lock(fsWatchMutex);
        auto it = watchDescriptors.find(fd);
        if (it != watchDescriptors.end()) {
          if (it->second == "/Volumes") {
            isDevicePath = true;
          }
          if (events[i].fflags & (NOTE_DELETE | NOTE_REVOKE)) {
            close(fd);
            watchDescriptors.erase(it);
          }
        }
      }
      if (isDevicePath) {
        gotDeviceChange = true;
      } else {
        gotFsChange = true;
      }
    }
    if (gotFsChange) {
      fsWatchTriggered = true;
    }
    if (gotDeviceChange) {
      devicesTriggered = true;
    }
  }
#endif
}

void FileManager::updateFsWatches() {
  if (fsWatchFd < 0)
    return;

  std::vector<fs::path> pathsToWatch = collectWatchPaths();
  std::set<fs::path> newPaths(pathsToWatch.begin(), pathsToWatch.end());

  {
    std::lock_guard<std::mutex> lock(fsWatchMutex);
    std::set<fs::path> currentWatched;
    for (auto const& [wd, path] : watchDescriptors) {
      currentWatched.insert(path);
    }
    if (newPaths == currentWatched) {
      return;
    }
  }

  closeFsWatchDescriptors();

  std::lock_guard<std::mutex> lock(fsWatchMutex);
  for (const auto& path : pathsToWatch) {
    try {
      if (!fs::exists(path) || !fs::is_directory(path))
        continue;
#ifdef __linux__
      int wd = inotify_add_watch(fsWatchFd, path.string().c_str(),
                                 IN_CREATE | IN_DELETE | IN_MODIFY | IN_MOVED_TO |
                                     IN_MOVED_FROM | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF);
      if (wd >= 0) {
        watchDescriptors[wd] = path;
      }
#elif defined(__APPLE__)
      int fd = open(path.string().c_str(), O_EVTONLY | O_CLOEXEC);
      if (fd >= 0) {
        struct kevent kev;
        EV_SET(&kev, fd, EVFILT_VNODE, EV_ADD | EV_CLEAR,
               NOTE_WRITE | NOTE_DELETE | NOTE_RENAME | NOTE_EXTEND | NOTE_ATTRIB | NOTE_REVOKE,
               0, nullptr);
        if (kevent(fsWatchFd, &kev, 1, nullptr, 0, nullptr) == 0) {
          watchDescriptors[fd] = path;
        } else {
          close(fd);
        }
      }
#endif
    } catch (...) {
    }
  }
}

void FileManager::processSizeQueue() {
  while (!stopWorker) {
    SizeJob job;
    {
      std::unique_lock<std::mutex> lock(queueMutex);
      queueCv.wait(lock, [this] { return !sizeQueue.empty() || stopWorker; });
      if (stopWorker)
        break;
      job = sizeQueue.front();
      sizeQueue.pop_front();
    }

    if (job.viewId != currentViewId)
      continue;

    if (job.path.string().find("/gvfs/") != std::string::npos) {
      {
        std::lock_guard<std::mutex> lock(cacheMutex);
        dirSizeCache[job.path.string()] = 0;
      }
      continue;
    }

    uintmax_t size = 0;
    bool completed = false;
    std::error_code ec;
    if (fs::exists(job.path, ec) && fs::is_directory(job.path, ec)) {
      fs::recursive_directory_iterator it(job.path, fs::directory_options::skip_permission_denied,
                                          ec);
      fs::recursive_directory_iterator end;
      bool wasInterrupted = false;
      while (it != end) {
        if (job.viewId != currentViewId || stopWorker) {
          wasInterrupted = true;
          break;
        }

        std::error_code entryEc;
        if (it->is_symlink(entryEc)) {
          it.increment(ec);
          if (ec) {
            ec.clear();
          }
          continue;
        }
        if (it->is_regular_file(entryEc)) {
          uintmax_t fsize = it->file_size(entryEc);
          if (!entryEc && fsize != static_cast<uintmax_t>(-1)) {
            size += fsize;
          }
        }
        it.increment(ec);
        if (ec) {
          ec.clear();
        }
      }
      if (!wasInterrupted) {
        completed = true;
      }
    }

    if (completed && !stopWorker) {
      if (job.viewId == currentViewId) {
        std::lock_guard<std::mutex> lock(resultMutex);
        resultQueue.push_back({job.path, size, job.viewId});
      }

      // Update the cache with successfully calculated size
      {
        std::lock_guard<std::mutex> lock(cacheMutex);
        dirSizeCache[job.path.string()] = size;
      }
    }
  }
}

void FileManager::startAsyncPreview(const std::string& path, PreviewType type, int previewHeight,
                       int previewWidth) {
  requestID++;
  requestedPath = path;
  imageReady = false;

  if (type == PreviewType::IMAGE) {
    std::lock_guard<std::mutex> lock(previewMutex);
    auto it = sessionImageCache.find(path);
    if (it != sessionImageCache.end()) {
      auto kit = std::find(sessionImageCacheKeys.begin(), sessionImageCacheKeys.end(), path);
      if (kit != sessionImageCacheKeys.end()) {
        sessionImageCacheKeys.erase(kit);
      }
      sessionImageCacheKeys.push_back(path);

      cachedBase64 = it->second.b64;
      cachedImgW = it->second.w;
      cachedImgH = it->second.h;
      cachedPath = path;
      imageReady = true;
      return;
    }
  }

  {
    std::lock_guard<std::mutex> lock(previewMutex);
    nextPreviewJob = std::make_unique<PreviewJob>(
        PreviewJob{path, type, previewHeight, previewWidth, requestID});
  }
  previewCv.notify_one();
}

void FileManager::processPreviewWorker() {
  while (!stopWorker) {
    std::unique_ptr<PreviewJob> job;
    {
      std::unique_lock<std::mutex> lock(previewMutex);
      previewCv.wait(lock, [this] { return nextPreviewJob != nullptr || stopWorker; });
      if (stopWorker)
        break;
      job = std::move(nextPreviewJob);
    }

    if (!job)
      continue;

    if (job->reqId != requestID)
      continue;

    std::error_code jobEc;
    if (!fs::exists(job->path, jobEc))
      continue;

    char testCwdBuf[512];
    if (getcwd(testCwdBuf, sizeof(testCwdBuf)) == nullptr) {
      ::chdir("/tmp");
    }

    std::string b64;
    std::vector<std::string> lines;

    if (job->type == PreviewType::IMAGE) {
      int targetW = (int)((job->previewWidth - 4) * 10);
      int targetH = (int)((job->previewHeight - 4) * 20);
      if (targetW < 10)
        targetW = 10;
      if (targetH < 10)
        targetH = 10;

      std::string ext = fs::path(job->path).extension().string();
      std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
      bool isVid = VIDEO_EXTS.count(ext);

      if (job->reqId != requestID)
        continue;

      bool inCache = isFyzenorCachePath(job->path);
      bool inTrash = isTrashPath(job->path);
      bool noDiskCache = inCache || inTrash;
      std::string cachePath;
      if (inCache && (IMAGE_EXTS.count(ext) > 0) && fs::exists(job->path)) {
        cachePath = job->path;
      } else if (noDiskCache) {
        cachePath = PREVIEW_TEMP;
      } else {
        cachePath = getCachePath(job->path, targetW, targetH);
      }

      if (!noDiskCache && cachePath == (fs::path(getCacheDir()) / "thumb.png").string()) {
        try {
          fs::remove(cachePath);
        } catch (...) {
        }
      }

      if (!fs::exists(cachePath) || (noDiskCache && cachePath == PREVIEW_TEMP)) {
        std::string scaleFilter = "scale=" + std::to_string(targetW) + ":" +
                                  std::to_string(targetH) +
                                  ":force_original_aspect_ratio=decrease";

        std::string cmd;
        if (isVid) {
          cmd = "ffmpeg -y -v error -i " + escapeShellArg(job->path) + " -vf " +
                escapeShellArg(scaleFilter) + " -frames:v 1 -f image2 " +
                escapeShellArg(cachePath) + " > /dev/null 2>&1";
        } else {
          cmd = "ffmpeg -y -v error -i " + escapeShellArg(job->path) + " -vf " +
                escapeShellArg(scaleFilter) + " -f image2 " + escapeShellArg(cachePath) +
                " > /dev/null 2>&1";
        }
        int res = system(cmd.c_str());
        (void)res;
      }

      if (job->reqId != requestID)
        continue;

      if (!fs::exists(cachePath)) {
        std::lock_guard<std::mutex> lock(previewMutex);
        if (job->reqId == requestID) {
          auto kit =
              std::find(sessionImageCacheKeys.begin(), sessionImageCacheKeys.end(), job->path);
          if (kit != sessionImageCacheKeys.end()) {
            sessionImageCacheKeys.erase(kit);
          }
          sessionImageCache[job->path] = {"", 0, 0};
          sessionImageCacheKeys.push_back(job->path);
          cachedPath = job->path;
          cachedBase64 = "";
          imageReady = true;
        }
        continue;
      }

      int finalW = 0, finalH = 0;
      std::string probeCmd = "ffprobe -v error -select_streams v:0 -show_entries "
                             "stream=width,height -of csv=s=x:p=0 " +
                             escapeShellArg(cachePath) + " 2>/dev/null";
      FILE* p = popen(probeCmd.c_str(), "r");
      if (p) {
        char buf[64];
        if (fgets(buf, sizeof(buf), p)) {
          sscanf(buf, "%dx%d", &finalW, &finalH);
        }
        pclose(p);
      }

      if (job->reqId != requestID)
        continue;

      std::ifstream file(cachePath, std::ios::binary);
      if (file) {
        std::vector<unsigned char> buffer(std::istreambuf_iterator<char>(file), {});
        b64 = base64_encode(buffer.data(), buffer.size());
      }

      {
        std::lock_guard<std::mutex> lock(previewMutex);
        if (job->reqId == requestID) {
          cachedImgW = finalW;
          cachedImgH = finalH;
          cachedBase64 = b64;
          auto kit =
              std::find(sessionImageCacheKeys.begin(), sessionImageCacheKeys.end(), job->path);
          if (kit != sessionImageCacheKeys.end()) {
            sessionImageCacheKeys.erase(kit);
          }
          if (sessionImageCache.size() >= 100) {
            if (!sessionImageCacheKeys.empty()) {
              std::string lruKey = sessionImageCacheKeys.front();
              sessionImageCacheKeys.erase(sessionImageCacheKeys.begin());
              sessionImageCache.erase(lruKey);
            }
          }
          sessionImageCache[job->path] = {b64, cachedImgW, cachedImgH};
          sessionImageCacheKeys.push_back(job->path);
          cachedPath = job->path;
          imageReady = true;
        }
      }
    } else if (job->type == PreviewType::TEXT) {
      std::string ext = fs::path(job->path).extension().string();
      for (auto& c : ext)
        c = tolower(c);

      if (pluginManager.hasCustomPreviewer(ext)) {
        std::string luaPreview = pluginManager.runCustomPreviewer(
            ext, job->path, job->previewWidth, job->previewHeight);
        std::vector<std::string> lines;
        std::stringstream ss(luaPreview);
        std::string item;
        while (std::getline(ss, item)) {
          lines.push_back(item);
        }
        std::lock_guard<std::mutex> lock(previewMutex);
        if (job->reqId == requestID) {
          cachedTextLines = lines;
          cachedPath = job->path;
          imageReady = true;
        }
        continue;
      }

      bool isArchive = (ext == ".zip" || ext == ".tar" || ext == ".gz" || ext == ".tgz" ||
                        ext == ".rar" || ext == ".bz2" || ext == ".xz" || ext == ".7z");

      bool isAudio = (ext == ".mp3" || ext == ".wav" || ext == ".flac" || ext == ".ogg" ||
                      ext == ".m4a" || ext == ".aac" || ext == ".opus" || ext == ".wma");

      if (isArchive) {
        std::string archiveCmd;
        if (ext == ".zip") {
          archiveCmd = "unzip -l \"" + job->path + "\" 2>/dev/null | head -n 300";
        } else if (ext == ".7z") {
          archiveCmd = "7z l \"" + job->path + "\" 2>/dev/null | head -n 300";
        } else if (ext == ".rar") {
          archiveCmd = "unrar l \"" + job->path + "\" 2>/dev/null | head -n 300";
        } else if (ext == ".tar") {
          archiveCmd = "tar -tf \"" + job->path + "\" 2>/dev/null | head -n 300";
        } else if (ext == ".gz" || ext == ".tgz") {
          archiveCmd = "tar -ztf \"" + job->path + "\" 2>/dev/null | head -n 300";
        } else if (ext == ".bz2") {
          archiveCmd = "tar -jtf \"" + job->path + "\" 2>/dev/null | head -n 300";
        } else if (ext == ".xz") {
          archiveCmd = "tar -Jtf \"" + job->path + "\" 2>/dev/null | head -n 300";
        }

        lines.push_back("\033[1;36mArchive Contents:\033[0m");
        lines.push_back("--------------------------------");
        if (!archiveCmd.empty()) {
          FILE* pipe = popen(archiveCmd.c_str(), "r");
          if (pipe) {
            char buf[4096];
            bool hasData = false;
            while (fgets(buf, sizeof(buf), pipe) != nullptr) {
              if (job->reqId != requestID || stopWorker)
                break;
              std::string ln(buf);
              if (!ln.empty() && ln.back() == '\n')
                ln.pop_back();
              lines.push_back(ln);
              hasData = true;
            }
            pclose(pipe);
            if (!hasData) {
              lines.push_back("(No list tool available or empty archive)");
            }
          } else {
            lines.push_back("(Failed to run preview command)");
          }
        }
      } else if (isAudio) {
        std::string mediaCmd;
        if (isCommandAvailable("mediainfo")) {
          mediaCmd = "mediainfo \"" + job->path + "\" 2>/dev/null | head -n 40";
        } else if (isCommandAvailable("ffprobe")) {
          mediaCmd = "ffprobe -v error -show_format -show_streams \"" + job->path +
                     "\" 2>/dev/null | grep -E "
                     "\"codec_name|duration|bit_rate|width|height|sample_rate|channels|title|"
                     "artist\" | head -n 40";
        }

        lines.push_back("\033[1;35mMedia Info Metadata:\033[0m");
        lines.push_back("--------------------------------");
        if (!mediaCmd.empty()) {
          FILE* pipe = popen(mediaCmd.c_str(), "r");
          if (pipe) {
            char buf[4096];
            bool hasData = false;
            while (fgets(buf, sizeof(buf), pipe) != nullptr) {
              if (job->reqId != requestID || stopWorker)
                break;
              std::string ln(buf);
              if (!ln.empty() && ln.back() == '\n')
                ln.pop_back();
              lines.push_back(ln);
              hasData = true;
            }
            pclose(pipe);
            if (!hasData) {
              lines.push_back("(Failed to read stream metadata)");
            }
          } else {
            lines.push_back("(Failed to run media probe)");
          }
        } else {
          lines.push_back("(Install 'mediainfo' or 'ffmpeg' for full metadata previews)");
        }
      } else if (ext == ".pdf") {
        if (isCommandAvailable("pdftotext")) {
          std::string pdfCmd =
              "pdftotext -layout -l 3 \"" + job->path + "\" - 2>/dev/null | head -n 40";
          lines.push_back("\033[1;32mPDF Document Preview (First 3 Pages):\033[0m");
          lines.push_back("--------------------------------");
          FILE* pipe = popen(pdfCmd.c_str(), "r");
          if (pipe) {
            char buf[4096];
            bool hasData = false;
            while (fgets(buf, sizeof(buf), pipe) != nullptr) {
              if (job->reqId != requestID || stopWorker)
                break;
              std::string ln(buf);
              if (!ln.empty() && ln.back() == '\n')
                ln.pop_back();
              lines.push_back(ln);
              hasData = true;
            }
            pclose(pipe);
            if (!hasData) {
              lines.push_back("(Empty or encrypted PDF document)");
            }
          } else {
            lines.push_back("(Failed to read PDF document)");
          }
        } else {
          lines.push_back(" \033[1;31m[PDF File - No Preview]\033[0m ");
          lines.push_back(" (Install 'poppler-utils' / 'pdftotext' to view text preview) ");
        }
      } else if (is_binary_file(job->path)) {
        lines.push_back("\033[1;31m[Binary File]\033[0m");
      } else {
        if (job->reqId != requestID)
          continue;

        bool gotOutput = false;
        std::string cmd;
        int maxPreviewLines = std::max(job->previewHeight * 40, 3000);
        if (isCommandAvailable("bat")) {
          cmd = "bat --color=always --style=plain --paging=never "
                "--wrap=character --line-range=:" +
                std::to_string(maxPreviewLines) + " \"" + job->path + "\" 2>/dev/null";
        } else if (isCommandAvailable("batcat")) {
          cmd = "batcat --color=always --style=plain --paging=never "
                "--wrap=character --line-range=:" +
                std::to_string(maxPreviewLines) + " \"" + job->path + "\" 2>/dev/null";
        }

        if (!cmd.empty()) {
          FILE* pipe = popen(cmd.c_str(), "r");
          if (pipe) {
            char buffer[4096];
            while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
              if (job->reqId != requestID || stopWorker)
                break;
              std::string line(buffer);
              if (!line.empty() && line.back() == '\n')
                line.pop_back();
              lines.push_back(line);
              gotOutput = true;
            }
            pclose(pipe);
          }
        }

        if (job->reqId != requestID)
          continue;

        if (!gotOutput) {
          lines.clear();
          std::ifstream f(job->path);
          if (f.is_open()) {
            std::string lineStr;
            int count = 0;
            while (std::getline(f, lineStr) && count < maxPreviewLines) {
              if (job->reqId != requestID || stopWorker)
                break;
              std::string clean;
              for (char c : lineStr) {
                if (c == '\t')
                  clean += "    ";
                else
                  clean += c;
              }
              if (clean.length() > (size_t)job->previewWidth)
                clean = clean.substr(0, job->previewWidth);
              lines.push_back(clean);
              count++;
            }
          }
        }
      }

      {
        std::lock_guard<std::mutex> lock(previewMutex);
        if (job->reqId == requestID) {
          cachedTextLines = lines;
          cachedPath = job->path;
          imageReady = true;
        }
      }
    }
  }
}

void FileManager::processGridThumbnailWorker() {
  while (!stopGridThumbnailWorker) {
    std::string filePath;
    {
      std::unique_lock<std::mutex> lock(gridThumbnailMutex);
      gridThumbnailCv.wait(lock, [this] {
        return !gridThumbnailQueue.empty() || stopGridThumbnailWorker;
      });
      if (stopGridThumbnailWorker)
        break;
      filePath = gridThumbnailQueue.front();
      gridThumbnailQueue.pop_front();
      gridThumbnailPending.erase(filePath);
    }

    if (filePath.empty())
      continue;

    // Check if already in cache
    {
      std::lock_guard<std::mutex> lock(gridThumbnailMutex);
      auto it = gridThumbnailMap.find(filePath);
      if (it != gridThumbnailMap.end() && (it->second.isReady || it->second.isFailed)) {
        continue;
      }
    }

    // Check if file exists
    std::error_code ec;
    if (!fs::exists(filePath, ec)) {
      std::lock_guard<std::mutex> lock(gridThumbnailMutex);
      gridThumbnailMap[filePath] = {"", {}, false, true};
      continue;
    }

    std::string b64;
    std::vector<std::string> lines;
    bool loadedFromDisk = false;

    // 1. If filePath is already a fyzenor grid thumbnail (*_grid.png), load directly without ffmpeg or disk cache
    if (filePath.length() >= 9 && filePath.rfind("_grid.png") == filePath.length() - 9) {
      std::ifstream pf(filePath, std::ios::binary);
      if (pf) {
        std::vector<unsigned char> pbuf((std::istreambuf_iterator<char>(pf)), {});
        pf.close();
        if (!pbuf.empty()) {
          b64 = base64_encode(pbuf.data(), pbuf.size());
          std::string gthumb = filePath.substr(0, filePath.length() - 9) + ".gthumb";
          std::ifstream df(gthumb);
          if (df) {
            std::string l;
            while (std::getline(df, l)) {
              lines.push_back(l);
            }
            df.close();
          }
          loadedFromDisk = true;
        }
      }
    }

    bool inCache = isFyzenorCachePath(filePath);
    bool inTrash = isTrashPath(filePath);
    bool noDiskCache = inCache || inTrash;
    std::string diskCachePng;
    std::string diskCacheAnsi;

    if (!loadedFromDisk && !noDiskCache) {
      // Disk cache check for normal files outside the cache
      uintmax_t mtime = 0;
      try {
        mtime = fs::last_write_time(filePath).time_since_epoch().count();
      } catch (...) {
        mtime = 0;
      }

      std::string to_hash = filePath + "_" + std::to_string(mtime) + "_gthumb_v4";
      unsigned long hash = 5381;
      for (char c : to_hash)
        hash = ((hash << 5) + hash) + (unsigned char)c;
      char hex[32];
      snprintf(hex, sizeof(hex), "%lx", hash);
      diskCachePng = (fs::path(getCacheDir()) / (std::string(hex) + "_grid.png")).string();
      diskCacheAnsi = (fs::path(getCacheDir()) / (std::string(hex) + ".gthumb")).string();

      std::ifstream pf(diskCachePng, std::ios::binary);
      if (pf) {
        std::vector<unsigned char> pbuf((std::istreambuf_iterator<char>(pf)), {});
        pf.close();
        if (!pbuf.empty()) {
          b64 = base64_encode(pbuf.data(), pbuf.size());
          std::ifstream df(diskCacheAnsi);
          if (df) {
            std::string l;
            while (std::getline(df, l)) {
              lines.push_back(l);
            }
            df.close();
          }
          loadedFromDisk = true;
        }
      }
    }

    if (!loadedFromDisk) {
      if (!isCommandAvailable("ffmpeg")) {
        std::lock_guard<std::mutex> lock(gridThumbnailMutex);
        gridThumbnailMap[filePath] = {"", {}, false, true};
        continue;
      }

      std::string ext = fs::path(filePath).extension().string();
      std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
      bool isVid = (VIDEO_EXTS.count(ext) > 0);

      std::string scaleHi = "scale=280:160:force_original_aspect_ratio=decrease,pad=280:160:(ow-iw)/2:(oh-ih)/2:color=black@0.0,setsar=1";
      std::string scaleLo = "scale=14:8:force_original_aspect_ratio=decrease,pad=14:8:(ow-iw)/2:(oh-ih)/2:black,setsar=1";
      std::string filterComplex = "[0:v]" + scaleHi + "[hi];[0:v]" + scaleLo + "[lo]";

      std::string targetPng = noDiskCache ? ("/tmp/fyzenor_grid_tmp_" + std::to_string(getpid()) + ".png") : diskCachePng;
      std::string cmd;
      if (isVid) {
        cmd = "ffmpeg -y -v error -ss 00:00:00 -i " + escapeShellArg(filePath) +
              " -filter_complex " + escapeShellArg(filterComplex) +
              " -map \"[hi]\" -frames:v 1 -pix_fmt rgba -c:v png " + escapeShellArg(targetPng) +
              " -map \"[lo]\" -frames:v 1 -f rawvideo -pix_fmt rgb24 - 2>/dev/null";
      } else {
        cmd = "ffmpeg -y -v error -i " + escapeShellArg(filePath) +
              " -filter_complex " + escapeShellArg(filterComplex) +
              " -map \"[hi]\" -frames:v 1 -pix_fmt rgba -c:v png " + escapeShellArg(targetPng) +
              " -map \"[lo]\" -frames:v 1 -f rawvideo -pix_fmt rgb24 - 2>/dev/null";
      }

      FILE* pipe = popen(cmd.c_str(), "r");
      std::vector<unsigned char> buf(336);
      size_t bytesRead = 0;
      if (pipe) {
        while (bytesRead < 336) {
          size_t n = fread(buf.data() + bytesRead, 1, 336 - bytesRead, pipe);
          if (n == 0)
            break;
          bytesRead += n;
        }
        pclose(pipe);
      }

      if (bytesRead >= 336) {
        lines.resize(4);
        for (int y = 0; y < 4; ++y) {
          std::string& line = lines[y];
          line.clear();
          int topRow = y * 2;
          int botRow = y * 2 + 1;
          for (int x = 0; x < 14; ++x) {
            int topIdx = (topRow * 14 + x) * 3;
            int botIdx = (botRow * 14 + x) * 3;
            int tr = buf[topIdx], tg = buf[topIdx + 1], tb = buf[topIdx + 2];
            int br = buf[botIdx], bg = buf[botIdx + 1], bb = buf[botIdx + 2];
            line += "\033[38;2;" + std::to_string(tr) + ";" + std::to_string(tg) + ";" +
                    std::to_string(tb) + ";48;2;" + std::to_string(br) + ";" +
                    std::to_string(bg) + ";" + std::to_string(bb) + "m▀";
          }
          line += "\033[0m";
        }
        if (!noDiskCache && !diskCacheAnsi.empty()) {
          std::ofstream out(diskCacheAnsi);
          if (out) {
            for (const auto& l : lines) {
              out << l << "\n";
            }
            out.close();
          }
        }
      }

      std::ifstream pf(targetPng, std::ios::binary);
      if (pf) {
        std::vector<unsigned char> pbuf((std::istreambuf_iterator<char>(pf)), {});
        pf.close();
        if (!pbuf.empty()) {
          b64 = base64_encode(pbuf.data(), pbuf.size());
        }
      }

      if (noDiskCache) {
        std::error_code rmEc;
        fs::remove(targetPng, rmEc);
      }
    }

    {
      std::lock_guard<std::mutex> lock(gridThumbnailMutex);
      if (gridThumbnailMap.size() >= 1000) {
        gridThumbnailMap.clear();
      }
      bool ready = (!b64.empty() || !lines.empty());
      gridThumbnailMap[filePath] = {b64, lines, ready, !ready};
      gridThumbnailReady = true;
    }
  }
}

void FileManager::startAsyncSearch(const std::string& cmd, const std::string& statusPrefix,
                      const std::string& emptyMessage, const std::string& spawnErrorMsg,
                      std::function<bool(const fs::path&)> filterFn) {
  setStatus("Searching...");
  isSearching = true;
  currentFiles.clear();
  selectedIndex = 0;
  scrollOffset = 0;
  refresh();

  cancelSearch();
  fs::path searchPath = currentPath;
  long long reqId = searchRequestID.load();

  searchThread = std::thread([this, cmd, statusPrefix, emptyMessage, spawnErrorMsg, filterFn, reqId, searchPath]() {
    std::error_code spEc;
    if (!fs::exists(searchPath, spEc))
      return;

    pid_t childPid = -1;
    FILE* fp = spawnSearchPipe(cmd, reqId, childPid);
    if (!fp) {
      if (reqId == searchRequestID.load()) {
        setStatus(spawnErrorMsg);
      }
      return;
    }

    std::vector<FileEntry> results;
    char buffer[4096];
    auto lastUpdate = std::chrono::steady_clock::now();

    while (reqId == searchRequestID.load() && fgets(buffer, sizeof(buffer), fp) != nullptr) {
      if (reqId != searchRequestID.load())
        break;
      std::string pathStr(buffer);
      if (!pathStr.empty() && pathStr.back() == '\n')
        pathStr.pop_back();
      if (!pathStr.empty()) {
        try {
          fs::path p(pathStr);
          if ((!filterFn || filterFn(p)) && fs::exists(p)) {
            results.emplace_back(p);
          }
        } catch (...) {
        }
      }

      auto now = std::chrono::steady_clock::now();
      if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastUpdate).count() > 50 &&
          !results.empty()) {
        if (reqId == searchRequestID.load()) {
          std::lock_guard<std::mutex> lock(searchResultMutex);
          pendingSearchResults = results;
          pendingSearchStatus =
              statusPrefix + "Searching... Found " + std::to_string(results.size()) + " matches";
          hasPendingSearchResults = true;
          searchReady = true;
        }
        lastUpdate = now;
      }
    }

    fclose(fp);
    {
      std::lock_guard<std::mutex> lock(searchMutex);
      if (searchChildPid == childPid) {
        searchChildPid = -1;
      }
    }
    if (childPid > 0) {
      if (reqId != searchRequestID.load()) {
        kill(-childPid, SIGTERM);
      }
      waitpid(childPid, nullptr, 0);
    }

    if (reqId == searchRequestID.load()) {
      std::lock_guard<std::mutex> lock(searchResultMutex);
      pendingSearchResults = results;
      pendingSearchStatus =
          results.empty()
              ? emptyMessage
              : (statusPrefix + "Found " + std::to_string(results.size()) + " matches");
      hasPendingSearchResults = true;
      searchReady = true;
    }
  });
}

void FileManager::handleSearch() {
  if (!isCommandAvailable("rg")) {
    setStatus("Error: ripgrep ('rg') is not installed");
    return;
  }

  std::string query = promptInput("Search (ripgrep)");
  if (query.empty())
    return;

  std::string cmd = "rg --files-with-matches --smart-case --hidden --glob \"!.git\" " +
                    escapeShellArg(query) + " " + escapeShellArg(currentPath.string()) +
                    " 2>/dev/null";
  startAsyncSearch(cmd, "", "No matches found for: " + query, "Error: Failed to run ripgrep",
                   nullptr);
}

void FileManager::handleFuzzyFind() {
  std::string query = promptInput("Fuzzy Find");
  if (query.empty())
    return;

  fs::path searchPath = currentPath;
  std::string cmd = "find " + escapeShellArg(searchPath.string()) +
                    " -name .git -prune -o -print 2>/dev/null";
  startAsyncSearch(cmd, "Fuzzy Find: ", "No matches found for: " + query, "Error: Failed to run find",
                   [query, searchPath](const fs::path& p) {
                     if (p == searchPath)
                       return false;
                     std::error_code ec;
                     std::string relPath = fs::relative(p, searchPath, ec).string();
                     if (ec)
                       return false;
                     return fuzzyMatch(relPath, query);
                   });
}

