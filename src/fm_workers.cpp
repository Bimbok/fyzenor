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
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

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

void FileManager::initInotify() {
  inotifyFd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  if (inotifyFd < 0)
    return;
  inotifyThread = std::thread(&FileManager::inotifyWorker, this);
}

void FileManager::inotifyWorker() {
  char buffer[4096] __attribute__((aligned(__alignof__(struct inotify_event))));

  while (!stopInotify) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(inotifyFd, &rfds);

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 200000; // 200ms check for responsiveness

    int ret = select(inotifyFd + 1, &rfds, nullptr, nullptr, &tv);
    if (ret > 0 && FD_ISSET(inotifyFd, &rfds)) {
      ssize_t len = read(inotifyFd, buffer, sizeof(buffer));
      if (len <= 0) {
        if (len < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
          // No data ready
        }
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
          std::lock_guard<std::mutex> lock(inotifyMutex);
          watchDescriptors.erase(event->wd);
          ptr += eventSize;
          continue;
        }

        if (event->mask & (IN_CREATE | IN_DELETE | IN_MODIFY | IN_MOVED_TO | IN_MOVED_FROM |
                           IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF)) {
          bool isDevicePath = false;
          {
            std::lock_guard<std::mutex> lock(inotifyMutex);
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
        inotifyTriggered = true;
      }
      if (gotDeviceChange) {
        devicesTriggered = true;
      }
    }
  }
}

void FileManager::updateInotifyWatches() {
  if (inotifyFd < 0)
    return;

  std::lock_guard<std::mutex> lock(inotifyMutex);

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

  // Add device paths (media & gvfs) to monitor mounts live
  uid_t uid = geteuid();
  fs::path gvfsPath = "/run/user/" + std::to_string(uid) + "/gvfs";
  if (fs::exists(gvfsPath)) {
    pathsToWatch.push_back(gvfsPath);
  }
  fs::path mediaPath = "/media";
  if (fs::exists(mediaPath)) {
    pathsToWatch.push_back(mediaPath);
    const char* user = getenv("USER");
    if (user) {
      fs::path userMediaPath = mediaPath / user;
      if (fs::exists(userMediaPath)) {
        pathsToWatch.push_back(userMediaPath);
      }
    }
  }

  std::vector<fs::path> validPaths;
  for (const auto& p : pathsToWatch) {
    std::error_code ec;
    if (fs::exists(p, ec) && fs::is_directory(p, ec)) {
      validPaths.push_back(p);
    }
  }
  pathsToWatch = std::move(validPaths);
  std::sort(pathsToWatch.begin(), pathsToWatch.end());
  pathsToWatch.erase(std::unique(pathsToWatch.begin(), pathsToWatch.end()), pathsToWatch.end());

  std::set<fs::path> newPaths(pathsToWatch.begin(), pathsToWatch.end());
  std::set<fs::path> currentWatched;
  for (auto const& [wd, path] : watchDescriptors) {
    currentWatched.insert(path);
  }
  if (newPaths == currentWatched) {
    return;
  }

  for (auto const& [wd, path] : watchDescriptors) {
    inotify_rm_watch(inotifyFd, wd);
  }
  watchDescriptors.clear();

  for (const auto& path : pathsToWatch) {
    try {
      if (fs::exists(path) && fs::is_directory(path)) {
        int wd = inotify_add_watch(inotifyFd, path.string().c_str(),
                                   IN_CREATE | IN_DELETE | IN_MODIFY | IN_MOVED_TO |
                                       IN_MOVED_FROM | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF);
        if (wd >= 0) {
          watchDescriptors[wd] = path;
        }
      }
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
        if (dirSizeCache.size() >= 4096) {
          dirSizeCache.clear();
        }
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
        if (dirSizeCache.size() >= 4096) {
          dirSizeCache.clear();
        }
        dirSizeCache[job.path.string()] = size;
      }
    }
  }
}

void FileManager::touchSessionImageCacheLocked(const std::string& path) {
  auto kit = std::find(sessionImageCacheKeys.begin(), sessionImageCacheKeys.end(), path);
  if (kit != sessionImageCacheKeys.end()) {
    sessionImageCacheKeys.erase(kit);
  }
  sessionImageCacheKeys.push_back(path);
}

void FileManager::insertSessionImageCacheLocked(const std::string& path, const std::string& b64,
                                                int w, int h) {
  auto kit = std::find(sessionImageCacheKeys.begin(), sessionImageCacheKeys.end(), path);
  if (kit != sessionImageCacheKeys.end()) {
    sessionImageCacheKeys.erase(kit);
  }
  while (sessionImageCache.size() >= 100 && !sessionImageCacheKeys.empty()) {
    std::string lruKey = sessionImageCacheKeys.front();
    sessionImageCacheKeys.erase(sessionImageCacheKeys.begin());
    sessionImageCache.erase(lruKey);
  }
  sessionImageCache[path] = {b64, w, h};
  sessionImageCacheKeys.push_back(path);
}

bool FileManager::readPreviewCommandOutput(const std::string& cmd, long long reqId,
                                           std::vector<std::string>& lines, int maxLines) {
  FILE* pipe = popen(("( " + cmd + " ) < /dev/null").c_str(), "r");
  if (!pipe)
    return false;

  char buf[4096];
  bool hasData = false;
  while (fgets(buf, sizeof(buf), pipe) != nullptr) {
    if (reqId != requestID.load() || stopWorker)
      break;
    std::string ln(buf);
    if (!ln.empty() && ln.back() == '\n')
      ln.pop_back();
    lines.push_back(ln);
    hasData = true;
    if (maxLines > 0 && static_cast<int>(lines.size()) >= maxLines)
      break;
  }
  pclose(pipe);
  return hasData;
}

void FileManager::startAsyncPreview(const std::string& path, PreviewType type, int previewHeight,
                       int previewWidth, const std::string& overrideCmd, bool fullScreen) {
  long long reqId = ++requestID;
  imageReady = false;

  std::lock_guard<std::mutex> lock(previewMutex);
  requestedPath = path;

  if (type == PreviewType::IMAGE) {
    queueImageLookAhead(previewHeight, previewWidth);

    auto it = sessionImageCache.find(path);
    if (it != sessionImageCache.end()) {
      touchSessionImageCacheLocked(path);
      cachedBase64 = it->second.b64;
      cachedImgW = it->second.w;
      cachedImgH = it->second.h;
      cachedPath = path;
      imageReady = true;
      previewCv.notify_one();
      return;
    }
  }

  nextPreviewJob = std::make_unique<PreviewJob>(
      PreviewJob{path, type, previewHeight, previewWidth, reqId, overrideCmd, fullScreen});
  previewCv.notify_one();
}

void FileManager::queueImageLookAhead(int previewHeight, int previewWidth) {
  // Callers must hold previewMutex and be on the UI thread (this reads
  // currentFiles/selectedIndex). Rebuilt only when the requested image changes,
  // including cache hits served directly by drawPreview, so look-ahead keeps
  // advancing as the user moves through a directory.
  if (requestedPath == lookAheadPath)
    return;
  lookAheadPath = requestedPath;

  prefetchQueue.clear();
  if (currentFiles.empty() || selectedIndex >= currentFiles.size())
    return;

  auto isMediaFile = [](const FileEntry& fe) {
    if (fe.is_directory)
      return false;
    std::string e = fe.extension;
    std::transform(e.begin(), e.end(), e.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return IMAGE_EXTS.count(e) > 0 || VIDEO_EXTS.count(e) > 0;
  };
  auto queueLookAhead = [&](size_t idx) {
    const FileEntry& fe = currentFiles[idx];
    if (!isMediaFile(fe))
      return;
    if (sessionImageCache.find(fe.path.string()) != sessionImageCache.end())
      return;
    prefetchQueue.push_back(PreviewJob{fe.path.string(), PreviewType::IMAGE, previewHeight,
                                       previewWidth, requestID.load(), ""});
  };

  const size_t LOOKAHEAD = 3;
  for (size_t d = 1; d <= LOOKAHEAD; ++d) {
    if (selectedIndex + d < currentFiles.size())
      queueLookAhead(selectedIndex + d);
    if (selectedIndex >= d)
      queueLookAhead(selectedIndex - d);
  }
  if (!prefetchQueue.empty())
    previewCv.notify_one();
}

bool FileManager::generateImageThumbnail(const std::string& path, int targetW, int targetH,
                                         std::string& outB64, int& outW, int& outH) {
  outB64.clear();
  outW = 0;
  outH = 0;

  std::string ext = fs::path(path).extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return (char)std::tolower(c); });
  bool isVid = VIDEO_EXTS.count(ext) > 0;

  bool inCache = isFyzenorCachePath(path);
  bool inTrash = isTrashPath(path);
  bool noDiskCache = inCache || inTrash;
  std::string cachePath;
  if (inCache && (IMAGE_EXTS.count(ext) > 0) && fs::exists(path)) {
    cachePath = path;
  } else if (noDiskCache) {
    cachePath = PREVIEW_TEMP;
  } else {
    cachePath = getCachePath(path, targetW, targetH);
  }

  // Fast path: Kitty expects PNG data (f=100), so a PNG that already fits the
  // preview box can be transmitted as-is without spawning ffmpeg at all.
  if (!isVid && ext == ".png") {
    int srcW = 0, srcH = 0;
    if (getImageDimensions(path, srcW, srcH) && srcW > 0 && srcH > 0 && srcW <= targetW &&
        srcH <= targetH) {
      std::ifstream direct(path, std::ios::binary);
      if (direct) {
        std::vector<unsigned char> buf((std::istreambuf_iterator<char>(direct)), {});
        if (!buf.empty()) {
          outB64 = base64_encode(buf.data(), buf.size());
          outW = srcW;
          outH = srcH;
          return true;
        }
      }
    }
  }

  if (!noDiskCache && cachePath == (fs::path(getCacheDir()) / "thumb.png").string()) {
    try {
      fs::remove(cachePath);
    } catch (...) {
    }
  }

  if (!fs::exists(cachePath) || (noDiskCache && cachePath == PREVIEW_TEMP)) {
    std::string scaleFilter = "scale=" + std::to_string(targetW) + ":" + std::to_string(targetH) +
                              ":force_original_aspect_ratio=decrease";

    // -threads 1 avoids thread-pool spin-up dominating tiny thumbnail jobs and
    // -compression_level 1 trades slightly larger PNGs for much faster encoding.
    std::string cmd;
    if (isVid) {
      cmd = "ffmpeg -nostdin -y -v error -skip_frame nokey -ss 00:00:00 -threads 1 -i " +
            escapeShellArg(path) + " -vf " + escapeShellArg(scaleFilter) +
            " -frames:v 1 -threads 1 -c:v png -compression_level 1 -f image2 " +
            escapeShellArg(cachePath) + " > /dev/null 2>&1 < /dev/null";
    } else {
      cmd = "ffmpeg -nostdin -y -v error -threads 1 -i " + escapeShellArg(path) + " -vf " +
            escapeShellArg(scaleFilter) +
            " -frames:v 1 -threads 1 -c:v png -compression_level 1 -f image2 " +
            escapeShellArg(cachePath) + " > /dev/null 2>&1 < /dev/null";
    }
    int res = system(cmd.c_str());
    (void)res;
  }

  if (!fs::exists(cachePath))
    return false;

  // Read dimensions with the built-in header parser instead of spawning ffprobe.
  getImageDimensions(cachePath, outW, outH);

  std::ifstream file(cachePath, std::ios::binary);
  if (!file)
    return false;
  std::vector<unsigned char> buffer((std::istreambuf_iterator<char>(file)), {});
  if (buffer.empty())
    return false;
  outB64 = base64_encode(buffer.data(), buffer.size());
  return !outB64.empty();
}

void FileManager::processPreviewWorker() {
  while (!stopWorker) {
    std::unique_ptr<PreviewJob> job;
    bool isPrefetch = false;
    {
      std::unique_lock<std::mutex> lock(previewMutex);
      previewCv.wait(lock, [this] {
        return nextPreviewJob != nullptr || !prefetchQueue.empty() || stopWorker;
      });
      if (stopWorker)
        break;
      if (nextPreviewJob) {
        job = std::move(nextPreviewJob);
      } else {
        job = std::make_unique<PreviewJob>(prefetchQueue.front());
        prefetchQueue.pop_front();
        isPrefetch = true;
      }
    }

    if (!job)
      continue;

    if (isPrefetch) {
      std::lock_guard<std::mutex> lock(previewMutex);
      // Explicit requests always win over look-ahead work.
      if (nextPreviewJob)
        continue;
      if (sessionImageCache.find(job->path) != sessionImageCache.end())
        continue;
    } else if (job->reqId != requestID) {
      continue;
    }

    std::error_code jobEc;
    // Virtual paths (e.g. "archive.zip::member") have no on-disk existence; only
    // real files need this check.
    if (job->overrideCmd.empty() && !fs::exists(job->path, jobEc))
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

      if (!isPrefetch && job->reqId != requestID)
        continue;

      int finalW = 0, finalH = 0;
      bool ok = generateImageThumbnail(job->path, targetW, targetH, b64, finalW, finalH);

      if (isPrefetch) {
        // Populate the session cache only; never disturb the visible preview.
        if (ok) {
          std::lock_guard<std::mutex> lock(previewMutex);
          insertSessionImageCacheLocked(job->path, b64, finalW, finalH);
        }
        continue;
      }

      std::lock_guard<std::mutex> lock(previewMutex);
      if (job->reqId != requestID.load())
        continue;
      if (!ok) {
        insertSessionImageCacheLocked(job->path, "", 0, 0);
        cachedPath = job->path;
        cachedBase64 = "";
        imageReady = true;
        continue;
      }
      cachedImgW = finalW;
      cachedImgH = finalH;
      cachedBase64 = b64;
      insertSessionImageCacheLocked(job->path, b64, finalW, finalH);
      cachedPath = job->path;
      imageReady = true;
    } else if (job->type == PreviewType::TEXT) {
      if (isPrefetch)
        continue;

      if (!job->overrideCmd.empty()) {
        // Archive members are streamed by an explicit command rather than read
        // from a real file on disk.
        std::vector<std::string> out;
        readPreviewCommandOutput(job->overrideCmd, job->reqId, out, 300);
        std::lock_guard<std::mutex> lock(previewMutex);
        if (job->reqId == requestID.load()) {
          cachedTextLines = out;
          cachedPath = job->path;
          imageReady = true;
        }
        continue;
      }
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

      bool isArchive = isPreviewableArchive(ext, job->path);
      bool isAudio = isPreviewableAudio(ext);

      if (isArchive) {
        std::string escapedPath = escapeShellArg(job->path);
        std::string lowerName = fs::path(job->path).filename().string();
        std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        auto endsWith = [&](const std::string& suffix) {
          return lowerName.size() >= suffix.size() &&
                 lowerName.compare(lowerName.size() - suffix.size(), suffix.size(), suffix) == 0;
        };

        std::string archiveCmd;
        if (ext == ".zip" || ext == ".apk" || ext == ".apks" || ext == ".apkm" ||
            ext == ".xapk" || ext == ".aab" || ext == ".jar" || ext == ".war") {
          if (isCommandAvailable("unzip")) {
            archiveCmd = "unzip -l " + escapedPath + " 2>/dev/null | head -n 300";
          } else if (isCommandAvailable("bsdtar")) {
            archiveCmd = "bsdtar -tf " + escapedPath + " 2>/dev/null | head -n 300";
          } else if (isCommandAvailable("7z")) {
            archiveCmd = "7z l " + escapedPath + " 2>/dev/null | head -n 300";
          }
        } else if (ext == ".deb") {
          if (isCommandAvailable("dpkg")) {
            archiveCmd = "dpkg -c " + escapedPath + " 2>/dev/null | head -n 300";
          } else if (isCommandAvailable("ar")) {
            archiveCmd = "ar t " + escapedPath + " 2>/dev/null | head -n 300";
          } else if (isCommandAvailable("7z")) {
            archiveCmd = "7z l " + escapedPath + " 2>/dev/null | head -n 300";
          }
        } else if (ext == ".rpm") {
          if (isCommandAvailable("rpm")) {
            archiveCmd = "rpm -qlp " + escapedPath + " 2>/dev/null | head -n 300";
          } else if (isCommandAvailable("bsdtar")) {
            archiveCmd = "bsdtar -tf " + escapedPath + " 2>/dev/null | head -n 300";
          } else if (isCommandAvailable("7z")) {
            archiveCmd = "7z l " + escapedPath + " 2>/dev/null | head -n 300";
          }
        } else if (ext == ".7z" || ext == ".cab") {
          if (isCommandAvailable("7z")) {
            archiveCmd = "7z l " + escapedPath + " 2>/dev/null | head -n 300";
          } else if (isCommandAvailable("bsdtar")) {
            archiveCmd = "bsdtar -tf " + escapedPath + " 2>/dev/null | head -n 300";
          }
        } else if (ext == ".rar") {
          if (isCommandAvailable("unrar")) {
            archiveCmd = "unrar l " + escapedPath + " 2>/dev/null | head -n 300";
          } else if (isCommandAvailable("7z")) {
            archiveCmd = "7z l " + escapedPath + " 2>/dev/null | head -n 300";
          } else if (isCommandAvailable("bsdtar")) {
            archiveCmd = "bsdtar -tf " + escapedPath + " 2>/dev/null | head -n 300";
          }
        } else if (endsWith(".tar.zst")) {
          if (isCommandAvailable("bsdtar")) {
            archiveCmd = "bsdtar -tf " + escapedPath + " 2>/dev/null | head -n 300";
          } else {
            archiveCmd = "tar --zstd -tf " + escapedPath + " 2>/dev/null | head -n 300";
          }
        } else if (ext == ".zst") {
          if (isCommandAvailable("zstd")) {
            archiveCmd = "zstd -lv " + escapedPath + " 2>/dev/null | head -n 100";
          } else if (isCommandAvailable("bsdtar")) {
            archiveCmd = "bsdtar -tf " + escapedPath + " 2>/dev/null | head -n 300";
          }
        } else if (ext == ".tar") {
          archiveCmd = "tar -tf " + escapedPath + " 2>/dev/null | head -n 300";
        } else if (ext == ".gz" || ext == ".tgz" || endsWith(".tar.gz")) {
          archiveCmd = "tar -ztf " + escapedPath + " 2>/dev/null | head -n 300";
        } else if (ext == ".bz2" || ext == ".tbz" || ext == ".tbz2" || endsWith(".tar.bz2")) {
          archiveCmd = "tar -jtf " + escapedPath + " 2>/dev/null | head -n 300";
        } else if (ext == ".xz" || ext == ".txz" || endsWith(".tar.xz")) {
          archiveCmd = "tar -Jtf " + escapedPath + " 2>/dev/null | head -n 300";
        } else if (ext == ".lzma") {
          archiveCmd = isCommandAvailable("7z")
                           ? ("7z l " + escapedPath + " 2>/dev/null | head -n 300")
                           : ("tar --lzma -tf " + escapedPath + " 2>/dev/null | head -n 300");
        } else if (ext == ".lz4" || ext == ".cpio") {
          if (isCommandAvailable("bsdtar")) {
            archiveCmd = "bsdtar -tf " + escapedPath + " 2>/dev/null | head -n 300";
          } else if (ext == ".cpio") {
            archiveCmd = "cpio -t < " + escapedPath + " 2>/dev/null | head -n 300";
          }
        }

        lines.push_back("\033[1;36mArchive Contents:\033[0m");
        lines.push_back("--------------------------------");
        if (!archiveCmd.empty() && !readPreviewCommandOutput(archiveCmd, job->reqId, lines, 305)) {
          lines.push_back("(No list tool available or empty archive)");
        }
      } else if (isAudio) {
        std::string escapedPath = escapeShellArg(job->path);
        std::string mediaCmd;
        if (isCommandAvailable("mediainfo")) {
          mediaCmd = "mediainfo " + escapedPath + " 2>/dev/null | head -n 40";
        } else if (isCommandAvailable("ffprobe")) {
          mediaCmd = "ffprobe -v error -show_format -show_streams " + escapedPath +
                     " 2>/dev/null | grep -E "
                     "\"codec_name|duration|bit_rate|width|height|sample_rate|channels|title|"
                     "artist\" | head -n 40";
        }

        lines.push_back("\033[1;35mMedia Info Metadata:\033[0m");
        lines.push_back("--------------------------------");
        if (!mediaCmd.empty()) {
          if (!readPreviewCommandOutput(mediaCmd, job->reqId, lines, 45)) {
            lines.push_back("(Failed to read stream metadata)");
          }
        } else {
          lines.push_back("(Install 'mediainfo' or 'ffmpeg' for full metadata previews)");
        }
      } else if (ext == ".pdf") {
        if (isCommandAvailable("pdftotext")) {
          std::string pdfCmd =
              "pdftotext -layout -l 3 " + escapeShellArg(job->path) + " - 2>/dev/null | head -n 40";
          lines.push_back("\033[1;32mPDF Document Preview (First 3 Pages):\033[0m");
          lines.push_back("--------------------------------");
          if (!readPreviewCommandOutput(pdfCmd, job->reqId, lines, 45)) {
            lines.push_back("(Empty or encrypted PDF document)");
          }
        } else {
          lines.push_back(" \033[1;31m[PDF File - No Preview]\033[0m ");
          lines.push_back(" (Install 'poppler-utils' / 'pdftotext' to view text preview) ");
        }
      } else if (is_binary_file(job->path)) {
        lines.push_back("\033[1;31m[Binary File]\033[0m");
      } else {
        if (job->reqId != requestID.load())
          continue;

        bool gotOutput = false;
        std::string cmd;
        int maxPreviewLines = std::max(job->previewHeight * 40, 3000);
        const std::string wrapMode = job->fullScreen ? "never" : "character";
        if (isCommandAvailable("bat")) {
          cmd = "bat --color=always --style=plain --paging=never "
                "--wrap=" + wrapMode + " --line-range=:" +
                std::to_string(maxPreviewLines) + " " + escapeShellArg(job->path) + " 2>/dev/null";
        } else if (isCommandAvailable("batcat")) {
          cmd = "batcat --color=always --style=plain --paging=never "
                "--wrap=" + wrapMode + " --line-range=:" +
                std::to_string(maxPreviewLines) + " " + escapeShellArg(job->path) + " 2>/dev/null";
        }

        if (!cmd.empty()) {
          gotOutput = readPreviewCommandOutput(cmd, job->reqId, lines, maxPreviewLines);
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
              if (!job->fullScreen && clean.length() > (size_t)job->previewWidth)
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

void FileManager::requestGitStatus() {
  if (!configGitStatus || isTrashMode || isArchiveMode)
    return;
  {
    std::lock_guard<std::mutex> lock(gitJobMutex);
    gitJobDir = currentPath.string();
    gitJobPending = true;
    gitJobId++;
  }
  gitCv.notify_one();
}

std::shared_ptr<GitRepoStatus> FileManager::currentGitStatus(std::string* outDir) {
  std::lock_guard<std::mutex> lock(gitResultMutex);
  if (outDir)
    *outDir = gitStatusDir;
  return gitStatusSnapshot;
}

void FileManager::processGitStatusWorker() {
  while (!stopGitWorker) {
    std::string dir;
    long long id;
    {
      std::unique_lock<std::mutex> lock(gitJobMutex);
      gitCv.wait(lock, [this] { return gitJobPending || stopGitWorker; });
      if (stopGitWorker)
        break;
      dir = gitJobDir;
      id = gitJobId.load();
      gitJobPending = false;
    }
    if (dir.empty())
      continue;

    // Porcelain paths are repo-root relative, so also resolve the toplevel and
    // reduce them to directory-local entries. The pathspec keeps the work
    // limited to this directory's contents, which keeps large repos cheap.
    std::string cmd = "git -C " + escapeShellArg(dir) +
                      " rev-parse --show-toplevel 2>/dev/null && git -C " + escapeShellArg(dir) +
                      " status --porcelain=v1 --branch --untracked-files=normal -- . "
                      "2>/dev/null < /dev/null";
    std::string output;
    FILE* pipe = popen(cmd.c_str(), "r");
    if (pipe) {
      char buf[4096];
      while (fgets(buf, sizeof(buf), pipe)) {
        if (stopGitWorker)
          break;
        output += buf;
      }
      pclose(pipe);
    }

    // First line is the repository root; the rest is the status report.
    std::string root;
    size_t firstNl = output.find('\n');
    if (firstNl != std::string::npos) {
      root = output.substr(0, firstNl);
      output = output.substr(firstNl + 1);
    } else {
      output.clear();
    }

    std::string prefix;
    if (!root.empty() && dir != root && dir.rfind(root, 0) == 0) {
      prefix = dir.substr(root.size());
      while (!prefix.empty() && prefix.front() == '/')
        prefix.erase(prefix.begin());
      if (!prefix.empty())
        prefix += "/";
    }

    auto status = std::make_shared<GitRepoStatus>(GitStatusParser::parse(output, prefix));
    {
      std::lock_guard<std::mutex> lock(gitResultMutex);
      if (id != gitJobId.load())
        continue; // a newer directory was requested meanwhile
      gitStatusSnapshot = std::move(status);
      gitStatusDir = dir;
      gitStatusDirty = true;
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

      std::string targetPng =
          noDiskCache
              ? (fs::temp_directory_path() /
                 ("fyzenor_grid_tmp_" + std::to_string(getpid()) + ".png"))
                    .string()
              : diskCachePng;
      std::string cmd;
      if (isVid) {
        cmd = "ffmpeg -nostdin -y -v error -skip_frame nokey -ss 00:00:00 -threads 1 -i " +
              escapeShellArg(filePath) + " -filter_complex " + escapeShellArg(filterComplex) +
              " -map \"[hi]\" -frames:v 1 -pix_fmt rgba -c:v png -compression_level 1 -threads 1 " +
              escapeShellArg(targetPng) +
              " -map \"[lo]\" -frames:v 1 -f rawvideo -pix_fmt rgb24 - 2>/dev/null";
      } else {
        cmd = "ffmpeg -nostdin -y -v error -threads 1 -i " + escapeShellArg(filePath) +
              " -filter_complex " + escapeShellArg(filterComplex) +
              " -map \"[hi]\" -frames:v 1 -pix_fmt rgba -c:v png -compression_level 1 -threads 1 " +
              escapeShellArg(targetPng) +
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
      // Bounded FIFO eviction instead of wiping the entire thumbnail map.
      while (gridThumbnailMap.size() >= 1000 && !gridThumbnailLru.empty()) {
        std::string oldest = gridThumbnailLru.front();
        gridThumbnailLru.pop_front();
        gridThumbnailMap.erase(oldest);
      }
      bool ready = (!b64.empty() || !lines.empty());
      if (gridThumbnailMap.find(filePath) == gridThumbnailMap.end())
        gridThumbnailLru.push_back(filePath);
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

    constexpr size_t MAX_SEARCH_RESULTS = 5000;
    bool truncated = false;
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
            if (results.size() >= MAX_SEARCH_RESULTS) {
              truncated = true;
              break;
            }
          }
        } catch (...) {
        }
      }

      auto now = std::chrono::steady_clock::now();
      if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastUpdate).count() > 100 &&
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
      if (truncated || reqId != searchRequestID.load()) {
        kill(-childPid, SIGTERM);
      }
      waitpid(childPid, nullptr, 0);
    }

    if (reqId == searchRequestID.load()) {
      std::lock_guard<std::mutex> lock(searchResultMutex);
      pendingSearchResults = std::move(results);
      if (pendingSearchResults.empty()) {
        pendingSearchStatus = emptyMessage;
      } else if (truncated) {
        pendingSearchStatus = statusPrefix + "Found " + std::to_string(MAX_SEARCH_RESULTS) +
                              "+ matches (limit reached)";
      } else {
        pendingSearchStatus =
            statusPrefix + "Found " + std::to_string(pendingSearchResults.size()) + " matches";
      }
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

