#include "utils.h"
#include <algorithm>
#include <clocale>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <unordered_map>
#include <mutex>
#include <ncurses.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

// Definition of configuration constants
std::set<std::string> VIDEO_EXTS = {
    ".mp4", ".mkv", ".avi", ".mov", ".flv", ".wmv", ".webm", ".m4v", ".mpg", ".mpeg",
    ".ts", ".m2ts", ".vob", ".ogv", ".3gp", ".f4v"
};
std::set<std::string> IMAGE_EXTS = {
    ".png", ".jpg", ".jpeg", ".gif", ".bmp", ".webp", ".svg", ".tiff", ".tif", ".ico",
    ".psd", ".ai", ".avif", ".heic", ".heif", ".jxl", ".raw", ".cr2", ".nef", ".dng",
    ".exr", ".hdr", ".xcf", ".kra", ".fig"
};
std::set<std::string> FRONTEND_EXTS = {
    ".js", ".mjs", ".cjs", ".jsx", ".ts", ".mts", ".cts", ".tsx",
    ".css", ".scss", ".sass", ".less", ".styl",
    ".vue", ".html", ".svelte", ".htm", ".astro", ".mjx", ".dart", ".swift"
};
std::set<std::string> SCRIPTS_EXTS = {
    ".sh", ".bash", ".zsh", ".fish", ".ksh", ".csh", ".tcsh", ".nu", ".command",
    ".pl", ".pm", ".t", ".awk", ".el", ".just",
    ".ps1", ".psm1", ".bat", ".cmd", ".vbs", ".wsf"
};
std::set<std::string> CONFIG_EXTS = {
    ".json", ".json5", ".jsonc", ".xml", ".xsd", ".xsl", ".gpx", ".yaml", ".yml",
    ".toml", ".ini", ".conf", ".cfg", ".prefs", ".properties", ".lock", ".hl",
    ".nix", ".hcl", ".tf", ".tfvars", ".editorconfig", ".prettierrc", ".nvmrc", ".service",
    ".env", ".dockerfile", ".gitignore", ".gitconfig", ".gitattributes", ".gitmodules"
};
std::set<std::string> DOCUMENTATION_EXTS = {
    ".md", ".markdown", ".txt", ".text", ".log", ".pdf",
    ".tex", ".bib", ".typ", ".rst", ".adoc", ".org",
    ".doc", ".docx", ".odt", ".rtf", ".ppt", ".pptx", ".odp",
    ".xls", ".xlsx", ".ods", ".csv", ".tsv"
};
std::set<std::string> CORE_EXTS = {
    ".py", ".pyw", ".ipynb", ".pyc", ".pyd", ".rb", ".ru", ".gemspec", ".php",
    ".cpp", ".cxx", ".cc", ".hpp", ".hxx", ".ixx", ".c++", ".h++", ".c", ".h",
    ".rs", ".zig", ".odin", ".v", ".vsh", ".gleam", ".nim", ".asm", ".s",
    ".ex", ".exs", ".erl", ".hrl", ".ml", ".mli",
    ".java", ".class", ".jar", ".war", ".go", ".lua", ".luau",
    ".sql", ".db", ".sqlite", ".sqlite3", ".db3", ".mdb", ".accdb",
    ".proto", ".graphql", ".gql", ".prisma", ".glsl", ".wgsl", ".hlsl", ".vert", ".frag",
    ".cmake", ".make", ".diff", ".patch",
    ".kt", ".kts", ".cs", ".csx", ".scala", ".sc", ".hs", ".lhs",
    ".clj", ".cljs", ".cljc", ".edn", ".r", ".rmd", ".jl", ".fs", ".fsi", ".fsx"
};
std::set<std::string> FONT_EXTS = {".woff", ".woff2", ".ttf", ".eot", ".otf", ".pfb", ".pfm", ".dfont"};
std::set<std::string> AUDIO_EXTS = {
    ".mp3", ".wav", ".flac", ".m4a", ".aac", ".ogg", ".wma", ".opus", ".mid", ".midi",
    ".alac", ".aiff", ".ape", ".dsd", ".dsf", ".wv", ".mka", ".amr"
};
std::set<std::string> ARCHIVE_EXTS = {
    ".zip", ".tar", ".gz", ".tgz", ".7z", ".rar", ".xz", ".bz2", ".tbz2", ".tbz",
    ".txz", ".lzma", ".zst", ".lz4", ".cpio", ".cab"
};

bool configShowHidden = false;
std::string configSortMode = "name";
std::string configViewMode = "columns";
volatile sig_atomic_t g_terminationSignal = 0;
bool configGridThumbnails = true;
bool configFrecency = true;
bool configGitStatus = true;
double configParentWidth = 0.18;
double configCurrentWidth = 0.32;
bool configHidePreview = false;
bool configHideParent = false;
bool configHidePinned = false;
std::chrono::steady_clock::time_point globalStartTime;
extern const std::string FYZENOR_VERSION = "4.5.0";

std::string g_icon_dir = " ";
std::string g_icon_video = " ";
std::string g_icon_image = " ";
std::string g_icon_core = " ";
std::string g_icon_frontend = "󰖟 ";
std::string g_icon_config = " ";
std::string g_icon_script = " ";
std::string g_icon_docs = " ";
std::string g_icon_font = " ";
std::string g_icon_file = " ";
std::string g_icon_music = " ";
std::string g_icon_pin = " ";
std::string g_icon_zip = "󰿺 ";
std::string g_icon_link = "󰌹 ";
std::string g_icon_selected = "✓";

const char* ICON_DIR = g_icon_dir.c_str();
const char* ICON_VIDEO = g_icon_video.c_str();
const char* ICON_IMAGE = g_icon_image.c_str();
const char* ICON_CORE = g_icon_core.c_str();
const char* ICON_FRONTEND = g_icon_frontend.c_str();
const char* ICON_CONFIG = g_icon_config.c_str();
const char* ICON_SCRIPT = g_icon_script.c_str();
const char* ICON_DOCS = g_icon_docs.c_str();
const char* ICON_FONT = g_icon_font.c_str();
const char* ICON_FILE = g_icon_file.c_str();
const char* ICON_MUSIC = g_icon_music.c_str();
const char* ICON_PIN = g_icon_pin.c_str();
const char* ICON_ZIP = g_icon_zip.c_str();
const char* ICON_LINK = g_icon_link.c_str();
const char* ICON_SELECTED = g_icon_selected.c_str();

const std::string PREVIEW_TEMP = "/tmp/fm_preview_thumb.png";
const uintmax_t SIZE_CALCULATING = UINTMAX_MAX;

std::string getCacheDir() {
  const char* home = getenv("HOME");
  fs::path cacheDir;
  if (home) {
    cacheDir = fs::path(home) / ".cache/fyzenor/previews";
  } else {
    cacheDir = fs::temp_directory_path() / "fyzenor/previews";
  }
  if (!fs::exists(cacheDir)) {
    try {
      fs::create_directories(cacheDir);
    } catch (...) {
      return "/tmp";
    }
  }
  return cacheDir.string();
}

bool isFyzenorCachePath(const fs::path& p) {
  if (p.empty()) {
    return false;
  }

  std::string pStr;
  try {
    pStr = fs::absolute(p).lexically_normal().string();
  } catch (...) {
    pStr = p.string();
  }

  // 1. Direct path string check for fyzenor cache directories
  if (pStr.find("/.cache/fyzenor") != std::string::npos ||
      pStr.find("/fyzenor/previews") != std::string::npos ||
      pStr.find("/fyzenor/run") != std::string::npos) {
    return true;
  }

  // 2. Check dynamically against getCacheDir()
  try {
    std::string cDir = fs::absolute(getCacheDir()).lexically_normal().string();
    if (!cDir.empty() && cDir != "/" && cDir != "/tmp") {
      if (pStr == cDir || pStr.rfind(cDir + "/", 0) == 0) {
        return true;
      }
      fs::path cParent = fs::path(cDir).parent_path();
      std::string cParentStr = cParent.lexically_normal().string();
      if (!cParentStr.empty() && cParentStr != "/" && cParentStr != "/tmp" && cParentStr != "/home") {
        if (pStr == cParentStr || pStr.rfind(cParentStr + "/", 0) == 0) {
          return true;
        }
      }
    }
  } catch (...) {}

  // 3. Check filename suffixes generated by fyzenor cache
  std::string fn = p.filename().string();
  if (fn.length() >= 9 && fn.rfind("_grid.png") == fn.length() - 9) {
    return true;
  }
  if (fn.length() >= 7 && fn.rfind(".gthumb") == fn.length() - 7) {
    return true;
  }
  if (fn == "thumb.png" || fn == "fm_preview_thumb.png") {
    return true;
  }

  return false;
}

bool isTrashPath(const fs::path& p) {
  if (p.empty()) {
    return false;
  }

  std::string pStr;
  try {
    pStr = fs::absolute(p).lexically_normal().string();
  } catch (...) {
    pStr = p.string();
  }

  // 1. Direct path check for standard FreeDesktop and system Trash locations
  if (pStr.find("/.local/share/Trash") != std::string::npos ||
      pStr.find("/.Trash-") != std::string::npos ||
      pStr.find("/.Trash/") != std::string::npos ||
      pStr.rfind("trash://", 0) == 0) {
    return true;
  }

  // 2. Dynamic check for HOME/.local/share/Trash
  const char* home = std::getenv("HOME");
  if (home) {
    try {
      std::string homeTrash = (fs::path(home) / ".local/share/Trash").lexically_normal().string();
      if (!homeTrash.empty() && (pStr == homeTrash || pStr.rfind(homeTrash + "/", 0) == 0)) {
        return true;
      }
    } catch (...) {}
  }

  return false;
}

std::string getCachePath(const fs::path& p, int w, int h) {
  std::string ext = p.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
  if (isFyzenorCachePath(p) && (IMAGE_EXTS.count(ext) > 0)) {
    return p.string();
  }
  if (isTrashPath(p)) {
    return PREVIEW_TEMP;
  }

  std::string pStr = p.string();
  std::string cDir = getCacheDir();
  if (!cDir.empty() && pStr.rfind(cDir, 0) == 0 && (IMAGE_EXTS.count(ext) > 0)) {
    return pStr;
  }

  uintmax_t mtime = 0;
  try {
    mtime = fs::last_write_time(p).time_since_epoch().count();
  } catch (...) {
    mtime = 0;
  }

  try {
    std::string to_hash =
        p.string() + std::to_string(mtime) + std::to_string(w) + std::to_string(h);

    unsigned long hash = 5381;
    for (char c : to_hash)
      hash = ((hash << 5) + hash) + (unsigned char)c;

    char hex[32];
    snprintf(hex, sizeof(hex), "%lx", hash);
    return (fs::path(getCacheDir()) / (std::string(hex) + ".png")).string();
  } catch (...) {
    return (fs::path(getCacheDir()) / "thumb.png").string();
  }
}

std::string getSecureRuntimeDir() {
  const char* xdg = getenv("XDG_RUNTIME_DIR");
  std::string baseDir;
  if (xdg && *xdg) {
    baseDir = std::string(xdg) + "/fyzenor";
  } else {
    baseDir = "/tmp/fyzenor-" + std::to_string(getuid());
  }

  struct stat st;
  if (lstat(baseDir.c_str(), &st) == 0) {
    if (S_ISLNK(st.st_mode)) {
      unlink(baseDir.c_str());
      std::error_code ec;
      fs::create_directories(baseDir, ec);
      chmod(baseDir.c_str(), 0700);
    } else if (!S_ISDIR(st.st_mode) || st.st_uid != getuid()) {
      const char* home = getenv("HOME");
      if (home && *home) {
        baseDir = std::string(home) + "/.cache/fyzenor/run";
      } else {
        baseDir = "/tmp/fyzenor-safe-" + std::to_string(getuid());
      }
      std::error_code ec;
      fs::create_directories(baseDir, ec);
      chmod(baseDir.c_str(), 0700);
    } else {
      chmod(baseDir.c_str(), 0700);
    }
  } else {
    std::error_code ec;
    fs::create_directories(baseDir, ec);
    chmod(baseDir.c_str(), 0700);
  }
  return baseDir;
}

std::string getSecureTaskPidPath(int taskId, const std::string& prefix) {
  std::string dir = getSecureRuntimeDir();
  std::string filePath = dir + "/" + prefix + "_" + std::to_string(taskId) + ".pid";
  unlink(filePath.c_str());
  return filePath;
}

static size_t get_utf8_char_length(const std::string& str, size_t i) {
  if (i >= str.length()) return 0;
  unsigned char c = static_cast<unsigned char>(str[i]);
  if (c < 0x80) return 1;
  size_t char_len = 1;
  if ((c & 0xE0) == 0xC0) char_len = 2;
  else if ((c & 0xF0) == 0xE0) char_len = 3;
  else if ((c & 0xF8) == 0xF0) char_len = 4;
  else return 1;

  if (i + char_len > str.length()) return 1;
  for (size_t k = 1; k < char_len; ++k) {
    if ((static_cast<unsigned char>(str[i + k]) & 0xC0) != 0x80) {
      return 1;
    }
  }
  return char_len;
}

size_t utf8_length(const std::string& str) {
  size_t len = 0;
  size_t i = 0;
  while (i < str.length()) {
    size_t char_len = get_utf8_char_length(str, i);
    i += (char_len > 0 ? char_len : 1);
    len++;
  }
  return len;
}

std::string utf8_safe_truncate(const std::string& str, size_t max_cols) {
  size_t cols = 0;
  size_t bytes = 0;
  while (bytes < str.length() && cols < max_cols) {
    size_t char_len = get_utf8_char_length(str, bytes);
    if (char_len == 0 || bytes + char_len > str.length()) {
      break;
    }
    cols++;
    bytes += char_len;
  }
  if (bytes < str.length()) {
    return str.substr(0, bytes) + "...";
  }
  return str;
}

std::string utf8_safe_truncate_left(const std::string& str, size_t max_cols) {
  size_t total_cols = utf8_length(str);
  if (total_cols <= max_cols) {
    return str;
  }
  size_t cols = 0;
  size_t bytes = str.length();
  while (bytes > 0 && cols < max_cols) {
    size_t char_len = 1;
    while (char_len <= bytes) {
      unsigned char c = static_cast<unsigned char>(str[bytes - char_len]);
      if ((c & 0xC0) != 0x80) {
        break;
      }
      char_len++;
    }
    if (char_len > bytes) {
      bytes = 0;
    } else {
      bytes -= char_len;
    }
    cols++;
  }
  return "..." + str.substr(bytes);
}

std::string utf8_safe_truncate_middle(const std::string& str, size_t max_cols) {
  size_t total_cols = utf8_length(str);
  if (total_cols <= max_cols) {
    return str;
  }
  if (max_cols <= 4) {
    return utf8_safe_truncate(str, max_cols);
  }

  // Find file extension if present
  std::string ext = "";
  size_t lastDot = str.find_last_of('.');
  if (lastDot != std::string::npos && lastDot > 0 && (str.length() - lastDot) <= 6) {
    ext = str.substr(lastDot);
  }

  size_t avail = max_cols - 3; // reserve 3 columns for "..."
  size_t ext_cols = utf8_length(ext);

  size_t left_target = 0;
  size_t right_target = 0;

  if (!ext.empty() && ext_cols + 2 <= avail) {
    right_target = ext_cols;
    left_target = avail - ext_cols;
  } else {
    left_target = (avail + 1) / 2;
    right_target = avail - left_target;
  }

  size_t left_cols = 0;
  size_t left_bytes = 0;
  while (left_bytes < str.length() && left_cols < left_target) {
    size_t clen = get_utf8_char_length(str, left_bytes);
    if (clen == 0 || left_bytes + clen > str.length()) break;
    left_cols++;
    left_bytes += clen;
  }
  std::string leftPart = str.substr(0, left_bytes);

  size_t right_cols = 0;
  size_t right_bytes = str.length();
  while (right_bytes > 0 && right_cols < right_target) {
    size_t clen = 1;
    while (clen <= right_bytes) {
      unsigned char c = static_cast<unsigned char>(str[right_bytes - clen]);
      if ((c & 0xC0) != 0x80) break;
      clen++;
    }
    if (clen > right_bytes) {
      right_bytes = 0;
    } else {
      right_bytes -= clen;
    }
    right_cols++;
  }
  std::string rightPart = str.substr(right_bytes);

  std::string sep = "...";
  if (!ext.empty() && ext.front() == '.') {
    sep = "..";
  }
  return leftPart + sep + rightPart;
}

FileStyle getFileStyle(const std::string& name, const std::string& ext, bool isDir, bool isEmptyDir) {
  std::string lowerName = name;
  std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), ::tolower);

  if (isDir) {
    static const std::unordered_map<std::string, FileStyle> DIR_STYLES = {
        {".git", {1, " "}}, {".github", {1, " "}}, {"git", {1, " "}},
        {"node_modules", {1, " "}},
        {"src", {1, "󱧼 "}}, {"source", {1, "󱧼 "}}, {"sources", {1, "󱧼 "}}, {"code", {1, "󱧼 "}},
        {"build", {1, "󱂀 "}}, {"bin", {1, "󱂀 "}}, {"target", {1, "󱂀 "}},
        {"dist", {1, "󱂀 "}}, {"out", {1, "󱂀 "}}, {"release", {1, "󱂀 "}}, {"debug", {1, "󱂀 "}},
        {"include", {1, "󰙶 "}}, {"headers", {1, "󰙶 "}}, {"include_dir", {1, "󰙶 "}}, {"inc", {1, "󰙶 "}},
        {"test", {1, "󰙨 "}}, {"tests", {1, "󰙨 "}}, {"spec", {1, "󰙨 "}}, {"specs", {1, "󰙨 "}},
        {"__tests__", {1, "󰙨 "}}, {"testing", {1, "󰙨 "}},
        {"doc", {1, "󰈙 "}}, {"docs", {1, "󰈙 "}}, {"documentation", {1, "󰈙 "}}, {"manual", {1, "󰈙 "}},
        {"ebooks", {1, "\uF02D "}}, {"books", {1, "\uF02D "}},
        {"notes", {1, "\uF02D "}}, {"vault", {1, "\uF02D "}}, {"obsidian", {1, "\uF02D "}}, {".obsidian", {1, "\uF02D "}},
        {"img", {1, "󰥶 "}}, {"images", {1, "󰥶 "}}, {"pictures", {1, "󰥶 "}}, {"pics", {1, "󰥶 "}},
        {"photos", {1, "󰥶 "}}, {"assets", {1, "󰥶 "}}, {"static", {1, "󰥶 "}}, {"public", {1, "󰥶 "}},
        {"screenshots", {1, "\U000F0379 "}}, {"screenshot", {1, "\U000F0379 "}},
        {"wallpaper", {1, "\U000F0E09 "}}, {"wallpapers", {1, "\U000F0E09 "}},
        {"music", {1, "󰎆 "}}, {"songs", {1, "󰎆 "}}, {"audio", {1, "󰎆 "}}, {"sounds", {1, "󰎆 "}},
        {"video", {1, "󰎁 "}}, {"videos", {1, "󰎁 "}}, {"movies", {1, "󰎁 "}},
        {"series", {1, "󰎁 "}}, {"anime", {1, "󰎁 "}}, {"clips", {1, "󰎁 "}},
        {"downloads", {1, "󰇚 "}}, {"download", {1, "󰇚 "}},
        {"desktop", {1, "󰪧 "}},
        {"documents", {1, "󱧬 "}}, {"document", {1, "󱧬 "}},
        {".vscode", {1, " "}}, {".idea", {1, " "}}, {".settings", {1, " "}},
        {"nvim", {1, "\uE62B "}}, {".nvim", {1, "\uE62B "}},
        {"kitty", {1, "\uE795 "}}, {"tmux", {1, "\uE795 "}}, {"fish", {1, "\uE795 "}}, {"zsh", {1, "\uE795 "}},
        {"hypr", {1, "\uF359 "}}, {".hypr", {1, "\uF359 "}},
        {"hyprland", {1, "\uF359 "}}, {".hyprland", {1, "\uF359 "}},
        {"discord", {1, "\U000F066F "}}, {".discord", {1, "\U000F066F "}},
        {"discordcanary", {1, "\U000F066F "}}, {"discordptb", {1, "\U000F066F "}},
        {"vencord", {1, "\U000F066F "}}, {"vesktop", {1, "\U000F066F "}},
        {"betterdiscord", {1, "\U000F066F "}}, {".betterdiscord", {1, "\U000F066F "}},
        {"armcord", {1, "\U000F066F "}}, {"equibop", {1, "\U000F066F "}}, {"legcord", {1, "\U000F066F "}},
        {"config", {1, " "}}, {".config", {1, " "}}, {"settings", {1, " "}}, {"preferences", {1, " "}},
        {"lib", {1, "󰓏 "}}, {"libs", {1, "󰓏 "}}, {"library", {1, "󰓏 "}}, {"libraries", {1, "󰓏 "}},
        {"plugins", {1, "\U000F0431 "}}, {".plugins", {1, "\U000F0431 "}},
        {"fonts", {1, "\U000F0277 "}}, {".fonts", {1, "\U000F0277 "}},
        {"lua", {1, " "}}, {"scripts", {1, "\uE795 "}},
        {"android", {1, "\U000F0032 "}}, {".android", {1, "\U000F0032 "}},
        {"apk", {1, "\U000F0032 "}}, {"apks", {1, "\U000F0032 "}},
        {"ios", {1, "\U000F0035 "}},
        {"docker", {1, "󰡨 "}}, {".docker", {1, "󰡨 "}},
        {"pytorch", {1, "\uE87B "}}, {"torch", {1, "\uE87B "}}, {".torch", {1, "\uE87B "}},
        {"weights", {1, "\U000F09D1 "}}, {"checkpoints", {1, "\U000F09D1 "}},
        {"loras", {1, "\U000F09D1 "}}, {"lora", {1, "\U000F09D1 "}},
        {"ollama", {1, "\U000F09D1 "}}, {".ollama", {1, "\U000F09D1 "}},
        {"huggingface", {1, "\U000F09D1 "}}, {".huggingface", {1, "\U000F09D1 "}},
        {"k8s", {1, "\U000F10FE "}}, {".kube", {1, "\U000F10FE "}},
        {"terraform", {1, "\U000F1062 "}}, {".terraform", {1, "\U000F1062 "}},
        {"api", {1, "󱧼 "}}, {"routes", {1, "󱧼 "}}, {"components", {1, "󱧼 "}},
        {"hooks", {1, "󱧼 "}}, {"utils", {1, "󱧼 "}}, {"helpers", {1, "󱧼 "}},
        {"models", {1, "󱧼 "}}, {"views", {1, "󱧼 "}}, {"controllers", {1, "󱧼 "}}, {"services", {1, "󱧼 "}},
        {"temp", {1, "󰏕 "}}, {"tmp", {1, "󰏕 "}}, {"cache", {1, "󰏕 "}}, {".cache", {1, "󰏕 "}},
        {"trash", {1, "\U000F0A7A "}}, {".trash", {1, "\U000F0A7A "}},
        {"db", {1, " "}}, {"database", {1, " "}}, {"sql", {1, " "}},
        {"data", {1, " "}}, {"migrations", {1, " "}},
        {"logs", {1, "󰘔 "}}, {"log", {1, "󰘔 "}},
        {"backup", {1, "󰁯 "}}, {"backups", {1, "󰁯 "}}, {"archive", {1, "󰁯 "}}, {"archives", {1, "󰁯 "}},
        {".ssh", {1, "󰣀 "}}, {"ssh", {1, "󰣀 "}}, {"keys", {1, "󰣀 "}}, {".gnupg", {1, "󰣀 "}},
        {"mail", {1, "󰇰 "}}, {"email", {1, "󰇰 "}}, {"mails", {1, "󰇰 "}},
        {"games", {1, "󰊖 "}}, {"game", {1, "󰊖 "}},
        {"apps", {1, "󰀻 "}}, {"applications", {1, "󰀻 "}}, {"programs", {1, "󰀻 "}},
        {"theme", {1, "󰔎 "}}, {"themes", {1, "󰔎 "}}, {"styles", {1, "󰔎 "}}, {"css", {1, "󰔎 "}},
    };
    auto it = DIR_STYLES.find(lowerName);
    if (it != DIR_STYLES.end())
      return it->second;
    return {1, isEmptyDir ? " " : ICON_DIR};
  }

  static const std::unordered_map<std::string, FileStyle> EXACT_FILE_STYLES = {
      {"cmakelists.txt", {16, " "}},
      {"makefile", {16, " "}}, {"gnumakefile", {16, " "}}, {"makefile.win", {16, " "}},
      {"makefile.am", {16, " "}}, {"makefile.in", {16, " "}},
      {"justfile", {26, " "}}, {".justfile", {26, " "}},
      {"meson.build", {16, " "}}, {"meson_options.txt", {25, " "}}, {"build.ninja", {16, " "}},
      {"pkgbuild", {17, "\uF303 "}},
      {"license", {26, "󰘥 "}}, {"license.txt", {26, "󰘥 "}}, {"copying", {26, "󰘥 "}},
      {"license.md", {26, "󰘥 "}}, {"copyleft", {26, "󰘥 "}},
      {"security.md", {26, "\U000F0483 "}},
      {"readme", {27, "󰂺 "}}, {"readme.md", {27, "󰂺 "}}, {"readme.txt", {27, "󰂺 "}},
      {"changelog", {27, "󰂺 "}}, {"changelog.md", {27, "󰂺 "}}, {"contributing.md", {27, "󰂺 "}},
      {"agents.md", {27, "\U000F06A9 "}}, {"claude.md", {27, "\U000F06A9 "}},
      {"gemini.md", {27, "\U000F06A9 "}}, {"robots.txt", {25, "\U000F06A9 "}},
      {"sitemap.xml", {25, "󰗀 "}},
      {"package.json", {24, " "}},
      {"package-lock.json", {25, " "}}, {"yarn.lock", {25, " "}}, {"pnpm-lock.yaml", {25, " "}},
      {"deno.json", {24, " "}}, {"deno.jsonc", {24, " "}}, {"deno.lock", {25, " "}},
      {"bun.lock", {25, " "}}, {"bun.lockb", {25, " "}}, {"bunfig.toml", {25, " "}},
      {"cargo.toml", {16, " "}}, {"cargo.lock", {25, " "}},
      {"pyproject.toml", {16, " "}}, {"requirements.txt", {16, " "}}, {"pipfile", {16, " "}},
      {"poetry.lock", {25, " "}}, {"uv.lock", {25, " "}}, {".python-version", {25, " "}},
      {"flake.nix", {25, "\uF313 "}}, {"flake.lock", {25, "\uF313 "}},
      {"default.nix", {25, "\uF313 "}}, {"shell.nix", {25, "\uF313 "}},
      {"go.mod", {16, " "}}, {"go.sum", {16, " "}}, {"go.work", {16, " "}},
      {"composer.json", {16, " "}}, {"composer.lock", {16, " "}},
      {"gemfile", {16, " "}}, {"gemfile.lock", {16, " "}},
      {"dockerfile", {25, "󰡨 "}}, {".dockerignore", {25, "󰡨 "}},
      {"docker-compose.yml", {25, "󰡨 "}}, {"docker-compose.yaml", {25, "󰡨 "}},
      {".gitignore", {25, " "}}, {".gitconfig", {25, " "}},
      {".gitattributes", {25, " "}}, {".gitmodules", {25, " "}},
      {".env", {25, " "}}, {".env.local", {25, " "}}, {".env.development", {25, " "}},
      {".env.test", {25, " "}}, {".env.production", {25, " "}},
      {"webpack.config.js", {24, "󰘦 "}}, {"webpack.config.ts", {24, "󰘦 "}},
      {"tsconfig.json", {25, " "}},
      {"babel.config.js", {24, " "}}, {"babel.config.json", {24, " "}},
      {"vite.config.js", {24, "\U000F140B "}}, {"vite.config.ts", {24, "\U000F140B "}},
      {"next.config.js", {24, " "}}, {"next.config.mjs", {24, " "}}, {"next.config.ts", {24, " "}},
      {"nuxt.config.ts", {24, " "}}, {"nuxt.config.js", {24, " "}},
      {"astro.config.mjs", {24, "\U000F14DE "}}, {"astro.config.ts", {24, "\U000F14DE "}},
      {"tailwind.config.js", {24, "󱏿 "}}, {"tailwind.config.ts", {24, "󱏿 "}},
      {"eslint.config.js", {25, " "}}, {".eslintrc", {25, " "}}, {".eslintrc.js", {25, " "}},
      {".eslintrc.json", {25, " "}}, {".eslintignore", {25, " "}},
      {".prettierrc", {25, " "}}, {".prettierignore", {25, " "}},
      {".editorconfig", {25, " "}}, {".nvmrc", {24, " "}}, {".node-version", {24, " "}},
      {".bashrc", {26, " "}}, {".bash_profile", {26, " "}}, {".bash_logout", {26, " "}},
      {".zshrc", {26, " "}}, {".zshenv", {26, " "}}, {".zprofile", {26, " "}},
      {".vimrc", {25, "\uE62B "}}, {".nvimrc", {25, "\uE62B "}}, {"init.vim", {25, "\uE62B "}},
      {"hyprland.conf", {25, "\uF359 "}}, {"hyprlock.conf", {25, "\uF359 "}},
      {"hypridle.conf", {25, "\uF359 "}}, {"hyprpaper.conf", {25, "\uF359 "}},
      {"hyprsunset.conf", {25, "\uF359 "}}, {"hyprlauncher.conf", {25, "\uF359 "}},
      {"hyprqt6engine.conf", {25, "\uF359 "}}, {"hyprpm.toml", {25, "\uF359 "}},
      {"xdph.conf", {25, "\uF359 "}},
  };
  if (auto it = EXACT_FILE_STYLES.find(lowerName); it != EXACT_FILE_STYLES.end())
    return it->second;

  std::string lowerExt = ext;
  std::transform(lowerExt.begin(), lowerExt.end(), lowerExt.begin(), ::tolower);

  // Hyprland modular config files (e.g., hyprbars.conf, hypr*.conf)
  if (lowerName.rfind("hypr", 0) == 0 && (lowerExt == ".conf" || lowerExt == ".hl"))
    return {25, "\uF359 "};

  // PyTorch sharded/named model weights (e.g., pytorch_model.bin, pytorch_model-00001-of-00002.safetensors)
  if (lowerName.rfind("pytorch_model", 0) == 0)
    return {lowerExt == ".json" ? 25 : 16, "\uE87B "};

  // Check compound extensions for archives/packages such as .pkg.tar.zst or .tar.gz
  if (lowerName.size() > 12 && lowerName.compare(lowerName.size() - 12, 12, ".pkg.tar.zst") == 0)
    return {17, "\uF303 "};

  static const std::unordered_map<std::string, FileStyle> EXT_STYLES = {
      // Android & Mobile packages
      {".apk", {17, "\uE70E "}}, {".apks", {17, "\uE70E "}}, {".apkm", {17, "\uE70E "}},
      {".xapk", {17, "\uE70E "}}, {".aab", {17, "\uE70E "}}, {".obb", {17, "\uE70E "}},
      {".ipa", {17, "\U000F0035 "}},

      // OS installers, packages, binaries & disk/VM images
      {".deb", {17, "\uE77D "}}, {".rpm", {17, "\uE7BB "}},
      {".dmg", {17, "\U000F0035 "}}, {".pkg", {17, "\U000F0035 "}},
      {".appimage", {26, "\U000F03D7 "}}, {".flatpak", {17, "\U000F03D7 "}},
      {".flatpakref", {25, "\U000F03D7 "}}, {".snap", {17, "\U000F03D7 "}},
      {".xbps", {17, "\U000F03D7 "}}, {".zst", {17, "\U000F03D7 "}},
      {".lz4", {17, "\U000F03D7 "}}, {".cpio", {17, "\U000F03D7 "}}, {".cab", {17, "\U000F03D7 "}},
      {".exe", {26, "\U000F05B3 "}}, {".msi", {17, "\U000F05B3 "}}, {".msix", {17, "\U000F05B3 "}},
      {".dll", {25, "\U000F05B3 "}}, {".sys", {25, "\U000F05B3 "}},
      {".so", {25, "\uEAE8 "}}, {".a", {25, "\uEAE8 "}}, {".o", {25, "\uEAE8 "}},
      {".bin", {26, "\uEAE8 "}}, {".elf", {26, "\uEAE8 "}},
      {".wasm", {16, "\uE6A1 "}},
      // PyTorch & ML / AI Model Weights
      {".pt", {16, "\uE87B "}}, {".pth", {16, "\uE87B "}}, {".pt2", {16, "\uE87B "}},
      {".ptc", {16, "\uE87B "}}, {".ptl", {16, "\uE87B "}}, {".pwf", {16, "\uE87B "}},
      {".torchscript", {16, "\uE87B "}}, {".mar", {16, "\uE87B "}},
      {".safetensors", {16, "\U000F09D1 "}}, {".onnx", {16, "\U000F09D1 "}},
      {".gguf", {16, "\U000F09D1 "}}, {".ggml", {16, "\U000F09D1 "}},
      {".ckpt", {16, "\U000F09D1 "}}, {".pb", {16, "\U000F09D1 "}},
      {".tflite", {16, "\U000F09D1 "}}, {".mlmodel", {16, "\U000F09D1 "}},
      {".h5", {16, "\U000F09D1 "}}, {".hdf5", {16, "\U000F09D1 "}},
      {".npy", {16, "\U000F09D1 "}}, {".npz", {16, "\U000F09D1 "}},
      {".pkl", {16, "\U000F09D1 "}}, {".joblib", {16, "\U000F09D1 "}},
      {".desktop", {25, "\U000F07C0 "}},
      {".iso", {17, "\U000F05EE "}}, {".img", {17, "\U000F05EE "}}, {".qcow2", {17, "\U000F05EE "}},
      {".vdi", {17, "\U000F05EE "}}, {".vmdk", {17, "\U000F05EE "}},
      {".ova", {17, "\U000F05EE "}}, {".ovf", {17, "\U000F05EE "}}, {".rom", {17, "\U000F05EE "}},

      // Languages & Systems
      {".py", {16, " "}}, {".pyw", {16, " "}}, {".ipynb", {16, " "}},
      {".pyc", {16, " "}}, {".pyd", {16, " "}},
      {".rs", {16, " "}},
      {".go", {16, " "}},
      {".cpp", {16, " "}}, {".cxx", {16, " "}}, {".cc", {16, " "}},
      {".hpp", {16, " "}}, {".hxx", {16, " "}}, {".ixx", {16, " "}},
      {".c++", {16, " "}}, {".h++", {16, " "}},
      {".c", {16, " "}}, {".h", {16, " "}},
      {".zig", {16, " "}}, {".odin", {16, "\U000F061A "}}, {".asm", {16, "\U000F061A "}}, {".s", {16, "\U000F061A "}},
      {".v", {16, " "}}, {".vsh", {26, " "}},
      {".cmake", {16, " "}},
      {".nim", {16, " "}}, {".gleam", {16, " "}},
      {".ex", {16, " "}}, {".exs", {16, " "}},
      {".erl", {16, " "}}, {".hrl", {16, " "}},
      {".ml", {16, " "}}, {".mli", {16, " "}},
      {".java", {16, " "}}, {".class", {16, " "}}, {".jar", {16, " "}}, {".war", {16, " "}},
      {".js", {24, " "}}, {".mjs", {24, " "}}, {".cjs", {24, " "}},
      {".ts", {24, " "}}, {".mts", {24, " "}}, {".cts", {24, " "}},
      {".tsx", {24, " "}}, {".jsx", {24, " "}},
      {".vue", {24, " "}}, {".svelte", {24, " "}}, {".astro", {24, "\U000F14DE "}},
      {".php", {16, " "}}, {".phtml", {16, " "}}, {".php4", {16, " "}}, {".php5", {16, " "}},
      {".rb", {16, " "}}, {".ru", {16, " "}}, {".gemspec", {16, " "}},
      {".lua", {16, " "}}, {".luau", {16, " "}},
      {".pl", {26, " "}}, {".pm", {26, " "}}, {".t", {26, " "}},
      {".hs", {16, " "}}, {".lhs", {16, " "}},
      {".scala", {16, " "}}, {".sc", {16, " "}},
      {".clj", {16, " "}}, {".cljs", {16, " "}}, {".cljc", {16, " "}}, {".edn", {16, " "}},
      {".r", {16, " "}}, {".rmd", {16, " "}},
      {".jl", {16, " "}},
      {".dart", {24, " "}}, {".swift", {16, " "}},
      {".kt", {16, " "}}, {".kts", {16, " "}},
      {".cs", {16, " "}}, {".csx", {16, " "}},
      {".fs", {16, " "}}, {".fsi", {16, " "}}, {".fsx", {16, " "}},
      {".sql", {25, " "}}, {".db", {25, " "}}, {".sqlite", {25, " "}},
      {".sqlite3", {25, " "}}, {".db3", {25, " "}}, {".mdb", {25, " "}}, {".accdb", {25, " "}},
      {".prisma", {25, " "}}, {".graphql", {24, "\U000F0877 "}}, {".gql", {24, "\U000F0877 "}},
      {".proto", {16, " "}},
      {".glsl", {16, "\U000F061A "}}, {".wgsl", {16, "\U000F061A "}}, {".hlsl", {16, "\U000F061A "}},
      {".vert", {16, "\U000F061A "}}, {".frag", {16, "\U000F061A "}},
      {".vim", {25, "\uE62B "}},
      {".diff", {25, "\uF440 "}}, {".patch", {25, "\uF440 "}},

      // Web, Styles & Scripts
      {".html", {24, " "}}, {".htm", {24, " "}},
      {".css", {24, " "}}, {".scss", {24, " "}}, {".sass", {24, " "}},
      {".less", {24, " "}}, {".styl", {24, " "}},
      {".sh", {26, " "}}, {".bash", {26, " "}}, {".zsh", {26, " "}},
      {".fish", {26, " "}}, {".ksh", {26, " "}}, {".csh", {26, " "}},
      {".tcsh", {26, " "}}, {".nu", {26, " "}}, {".command", {26, " "}},
      {".ps1", {26, " "}}, {".psm1", {26, " "}}, {".bat", {26, " "}},
      {".cmd", {26, " "}}, {".vbs", {26, " "}}, {".wsf", {26, " "}},

      // Config, DevOps & Security Keys
      {".json", {25, " "}}, {".json5", {25, " "}}, {".jsonc", {25, " "}},
      {".yaml", {25, " "}}, {".yml", {25, " "}},
      {".toml", {25, " "}}, {".ini", {25, " "}}, {".conf", {25, " "}},
      {".cfg", {25, " "}}, {".prefs", {25, " "}}, {".properties", {25, " "}},
      {".hl", {25, "\uF359 "}},
      {".service", {25, " "}},
      {".nix", {25, "\uF313 "}},
      {".tf", {25, "\U000F1062 "}}, {".tfvars", {25, "\U000F1062 "}}, {".hcl", {25, "\U000F1062 "}},
      {".xml", {25, "󰗀 "}}, {".xsd", {25, "󰗀 "}}, {".xsl", {25, "󰗀 "}}, {".gpx", {25, "󰗀 "}},
      {".pem", {28, "\uF084 "}}, {".crt", {28, "\uF084 "}}, {".cer", {28, "\uF084 "}},
      {".key", {28, "\uF084 "}}, {".pub", {28, "\uF084 "}}, {".asc", {28, "\uF084 "}},
      {".gpg", {28, "\uF084 "}}, {".sig", {28, "\uF084 "}}, {".p12", {28, "\uF084 "}}, {".pfx", {28, "\uF084 "}},

      // Documents, E-books, LaTeX, Subtitles, Graphics & 3D
      {".md", {27, " "}}, {".markdown", {27, " "}},
      {".txt", {27, "󰈙 "}}, {".text", {27, "󰈙 "}}, {".log", {27, "󰈙 "}},
      {".rst", {27, "󰈙 "}}, {".adoc", {27, "󰈙 "}}, {".org", {27, "󰈙 "}},
      {".tex", {27, "\uE69B "}}, {".bib", {27, "\uE69B "}}, {".typ", {27, "\uE69B "}},
      {".pdf", {27, "󰈦 "}},
      {".epub", {27, "\uF02D "}}, {".mobi", {27, "\uF02D "}}, {".azw3", {27, "\uF02D "}},
      {".djvu", {27, "\uF02D "}}, {".cbz", {27, "\uF02D "}}, {".cbr", {27, "\uF02D "}},
      {".doc", {27, "󰈬 "}}, {".docx", {27, "󰈬 "}}, {".odt", {27, "󰈬 "}}, {".rtf", {27, "󰈬 "}},
      {".xls", {27, "󰈛 "}}, {".xlsx", {27, "󰈛 "}}, {".ods", {27, "󰈛 "}},
      {".csv", {27, "󰈛 "}}, {".tsv", {27, "󰈛 "}},
      {".ppt", {27, "󰈧 "}}, {".pptx", {27, "󰈧 "}}, {".odp", {27, "󰈧 "}},
      {".srt", {27, "\U000F0A16 "}}, {".vtt", {27, "\U000F0A16 "}},
      {".sub", {27, "\U000F0A16 "}}, {".ass", {27, "\U000F0A16 "}},
      {".torrent", {28, "\U000F01DA "}},
      {".svg", {5, "\U000F0721 "}},
      {".psd", {5, " "}}, {".xcf", {5, " "}}, {".kra", {5, " "}}, {".fig", {5, " "}},
      {".blend", {5, "\U000F01A7 "}}, {".obj", {5, "\U000F01A7 "}}, {".fbx", {5, "\U000F01A7 "}},
      {".gltf", {5, "\U000F01A7 "}}, {".glb", {5, "\U000F01A7 "}}, {".stl", {5, "\U000F01A7 "}},
  };
  if (auto it = EXT_STYLES.find(lowerExt); it != EXT_STYLES.end())
    return it->second;

  if (VIDEO_EXTS.count(lowerExt))
    return {4, ICON_VIDEO};
  if (IMAGE_EXTS.count(lowerExt))
    return {5, ICON_IMAGE};
  if (AUDIO_EXTS.count(lowerExt))
    return {4, ICON_MUSIC};
  if (FRONTEND_EXTS.count(lowerExt))
    return {24, ICON_FRONTEND};
  if (CONFIG_EXTS.count(lowerExt))
    return {25, ICON_CONFIG};
  if (SCRIPTS_EXTS.count(lowerExt))
    return {26, ICON_SCRIPT};
  if (DOCUMENTATION_EXTS.count(lowerExt))
    return {27, ICON_DOCS};
  if (FONT_EXTS.count(lowerExt))
    return {28, ICON_FONT};
  if (CORE_EXTS.count(lowerExt))
    return {16, ICON_CORE};
  if (ARCHIVE_EXTS.count(lowerExt))
    return {17, ICON_ZIP};

  return {2, ICON_FILE};
}

int getFinalPair(int base, bool isSelected, bool isSecondary) {
  if (isSelected)
    return base + 40;
  if (isSecondary)
    return base + 80;
  return base;
}

static const std::string base64_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                        "abcdefghijklmnopqrstuvwxyz"
                                        "0123456789+/";

std::string base64_encode(const unsigned char* bytes, size_t len) {
  std::string ret;
  int i = 0;
  int j = 0;
  unsigned char char_array_3[3];
  unsigned char char_array_4[4];

  while (len--) {
    char_array_3[i++] = *(bytes++);
    if (i == 3) {
      char_array_4[0] = (char_array_3[0] & 0xfc) >> 2;
      char_array_4[1] = ((char_array_3[0] & 0x03) << 4) + ((char_array_3[1] & 0xf0) >> 4);
      char_array_4[2] = ((char_array_3[1] & 0x0f) << 2) + ((char_array_3[2] & 0xc0) >> 6);
      char_array_4[3] = char_array_3[2] & 0x3f;
      for (i = 0; (i < 4); i++)
        ret += base64_chars[char_array_4[i]];
      i = 0;
    }
  }
  if (i) {
    for (j = i; j < 3; j++)
      char_array_3[j] = '\0';
    char_array_4[0] = (char_array_3[0] & 0xfc) >> 2;
    char_array_4[1] = ((char_array_3[0] & 0x03) << 4) + ((char_array_3[1] & 0xf0) >> 4);
    char_array_4[2] = ((char_array_3[1] & 0x0f) << 2) + ((char_array_3[2] & 0xc0) >> 6);
    char_array_4[3] = char_array_3[2] & 0x3f;
    for (j = 0; (j < i + 1); j++)
      ret += base64_chars[char_array_4[j]];
    while ((i++ < 3))
      ret += '=';
  }
  return ret;
}

std::string formatSize(uintmax_t size) {
  if (size == SIZE_CALCULATING)
    return "...";
  const char* units[] = {"B", "KB", "MB", "GB", "TB"};
  int i = 0;
  double dSize = static_cast<double>(size);
  while (dSize > 1024 && i < 4) {
    dSize /= 1024;
    i++;
  }
  char buffer[32];
  snprintf(buffer, sizeof(buffer), "%.1f %s", dSize, units[i]);
  return std::string(buffer);
}

std::string getFileModifiedTime(const fs::path& path) {
  if (path.string().find("/gvfs/") != std::string::npos) {
    return "Unknown";
  }
  try {
    auto ftime = fs::last_write_time(path);
    auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ftime - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
    std::time_t ctime = std::chrono::system_clock::to_time_t(sctp);
    std::tm ltime{};
    if (localtime_r(&ctime, &ltime) != nullptr) {
      char buffer[64];
      std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %I:%M:%S %p", &ltime);
      return std::string(buffer);
    }
    return "Unknown";
  } catch (...) {
    return "Unknown";
  }
}

bool is_binary_file(const std::string& path) {
  try {
    if (fs::is_directory(path))
      return false;
  } catch (...) {
    return false;
  }
  std::ifstream file(path, std::ios::binary);
  if (!file)
    return false;
  char buffer[512];
  file.read(buffer, sizeof(buffer));
  size_t n = file.gcount();
  for (size_t i = 0; i < n; ++i) {
    if (buffer[i] == '\0')
      return true;
  }
  return false;
}

std::string escapeShellArg(const std::string& str) {
  std::string result = "'";
  for (char c : str) {
    if (c == '\'') {
      result += "'\\''";
    } else {
      result += c;
    }
  }
  result += "'";
  return result;
}

std::string expandMacroCommand(const std::string& rawCmd, const std::string& currentFile,
                               const std::vector<fs::path>& selection) {
  std::string cmd = rawCmd;
  size_t pos;
  while ((pos = cmd.find("$f")) != std::string::npos) {
    cmd.replace(pos, 2, escapeShellArg(currentFile));
  }

  if (cmd.find("$s") != std::string::npos) {
    std::string selList;
    if (!selection.empty()) {
      for (const auto& p : selection) {
        selList += escapeShellArg(p.string()) + " ";
      }
      if (!selList.empty())
        selList.pop_back();
    } else {
      selList = escapeShellArg(currentFile);
    }
    while ((pos = cmd.find("$s")) != std::string::npos) {
      cmd.replace(pos, 2, selList);
    }
  }
  return cmd;
}

int decodeSystemExitStatus(int status) {
  if (status == -1)
    return -1;
  if (WIFEXITED(status))
    return WEXITSTATUS(status);
  if (WIFSIGNALED(status))
    return 128 + WTERMSIG(status);
  if (WIFSTOPPED(status))
    return 128 + WSTOPSIG(status);
  return status;
}

bool fuzzyMatch(const std::string& str, const std::string& query) {
  if (query.empty())
    return true;
  size_t queryIdx = 0;
  for (char c : str) {
    if (tolower(c) == tolower(query[queryIdx])) {
      queryIdx++;
      if (queryIdx == query.length()) {
        return true;
      }
    }
  }
  return false;
}

bool isCommandAvailable(const std::string& cmd) {
  if (cmd.empty()) return false;
  static std::unordered_map<std::string, bool> cache;
  static std::mutex cacheMutex;

  std::lock_guard<std::mutex> lock(cacheMutex);
  auto it = cache.find(cmd);
  if (it != cache.end()) {
    return it->second;
  }

  bool available = false;
  if (cmd.find('/') != std::string::npos) {
    available = (access(cmd.c_str(), X_OK) == 0);
  } else {
    const char* pathEnv = getenv("PATH");
    if (pathEnv) {
      std::string pStr(pathEnv);
      std::stringstream ss(pStr);
      std::string dir;
      while (std::getline(ss, dir, ':')) {
        if (dir.empty()) dir = ".";
        std::error_code ec;
        fs::path fullPath = fs::path(dir) / cmd;
        if (access(fullPath.c_str(), X_OK) == 0) {
          available = true;
          break;
        }
      }
    }
  }

  cache[cmd] = available;
  return available;
}

short hexTo256(const std::string& hex) {
  if (hex.length() < 7 || hex[0] != '#') return -1;
  int r = 0, g = 0, b = 0;
  if (sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b) != 3) return -1;

  static const int cubeSteps[6] = {0, 95, 135, 175, 215, 255};
  int bestDist = 100000000;
  short bestIdx = 16;

  // 6x6x6 color cube (indices 16..231)
  for (int r6 = 0; r6 < 6; ++r6) {
    int cr = cubeSteps[r6];
    for (int g6 = 0; g6 < 6; ++g6) {
      int cg = cubeSteps[g6];
      for (int b6 = 0; b6 < 6; ++b6) {
        int cb = cubeSteps[b6];
        int dr = r - cr;
        int dg = g - cg;
        int db = b - cb;
        int dist = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
        if (dist < bestDist) {
          bestDist = dist;
          bestIdx = static_cast<short>(16 + 36 * r6 + 6 * g6 + b6);
        }
      }
    }
  }

  // 24-step grayscale ramp (indices 232..255)
  for (int i = 0; i < 24; ++i) {
    int gray = 8 + i * 10;
    int dr = r - gray;
    int dg = g - gray;
    int db = b - gray;
    int dist = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
    if (dist < bestDist) {
      bestDist = dist;
      bestIdx = static_cast<short>(232 + i);
    }
  }

  return bestIdx;
}

void initColors() {
  start_color();
  use_default_colors();

  std::unordered_map<std::string, std::string> colors = {
      {"DIR", "#89b4fa"},     {"FILE", "#cdd6f4"},       {"SEL_BG", "#585b70"},
      {"MEDIA", "#f9e2af"},   {"IMAGE", "#f5c2e7"},      {"BORDER", "#b4befe"},
      {"SUCCESS", "#a6e3a1"}, {"ERROR", "#f38ba8"},      {"MULTI", "#f5e0dc"},
      {"PIN_BG", "#cba6f7"},  {"PIN_BORDER", "#89b4fa"}, {"SEC_SEL_BG", "#313244"},
      {"CORE", "#a6e3a1"},    {"ARCHIVE", "#eba0ac"},    {"FRONTEND", "#fab387"},
      {"CONFIG", "#94e2d5"},  {"SCRIPT", "#f9e2af"},     {"DOCS", "#f2cdcd"},
      {"FONT", "#cba6f7"}};

  const char* home = getenv("HOME");
  if (home) {
    fs::path configDir = fs::path(home) / ".config/fyzenor";
    if (!fs::exists(configDir))
      fs::create_directories(configDir);
    fs::path colorFile = configDir / "theme.toml";
    if (fs::exists(colorFile)) {
      std::ifstream f(colorFile);
      std::string line;
      std::string section = "";
      while (std::getline(f, line)) {
        auto first = line.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) continue;
        auto last = line.find_last_not_of(" \t\r\n");
        line = line.substr(first, last - first + 1);

        if (line.empty() || line[0] == '#') continue;

        if (line[0] == '[' && line.back() == ']') {
          section = line.substr(1, line.length() - 2);
          std::transform(section.begin(), section.end(), section.begin(), ::tolower);
          continue;
        }

        size_t pos = line.find('=');
        if (pos != std::string::npos) {
          std::string key = line.substr(0, pos);
          std::string val = line.substr(pos + 1);

          auto k_first = key.find_first_not_of(" \t");
          if (k_first != std::string::npos) {
            auto k_last = key.find_last_not_of(" \t");
            key = key.substr(k_first, k_last - k_first + 1);
          }
          auto v_first = val.find_first_not_of(" \t");
          if (v_first != std::string::npos) {
            auto v_last = val.find_last_not_of(" \t");
            val = val.substr(v_first, v_last - v_first + 1);
          }

          if (!val.empty() && val.front() == '"' && val.back() == '"') {
            val = val.substr(1, val.length() - 2);
          } else if (!val.empty() && val.front() == '\'' && val.back() == '\'') {
            val = val.substr(1, val.length() - 2);
          }

          if (section == "colors") {
            std::transform(key.begin(), key.end(), key.begin(), ::toupper);
            std::replace(key.begin(), key.end(), '-', '_');
            if (!val.empty() && val[0] == '#') {
              colors[key] = val;
            }
          }
        }
      }
    }
  }

  // Ensure MULTI selection foreground has sufficient luminance and contrast
  if (colors.count("MULTI")) {
    std::string multiHex = colors["MULTI"];
    if (multiHex.length() >= 7 && multiHex[0] == '#') {
      int r = 0, g = 0, b = 0;
      if (sscanf(multiHex.c_str() + 1, "%02x%02x%02x", &r, &g, &b) == 3) {
        double lum = 0.2126 * r + 0.7152 * g + 0.0722 * b;
        if (lum < 165.0 && lum > 0) {
          double factor = 175.0 / lum;
          r = std::min(255, (int)(r * factor + 0.5));
          g = std::min(255, (int)(g * factor + 0.5));
          b = std::min(255, (int)(b * factor + 0.5));
          char buf[16];
          snprintf(buf, sizeof(buf), "#%02x%02x%02x", r, g, b);
          colors["MULTI"] = std::string(buf);
        } else if (lum <= 0) {
          colors["MULTI"] = "#f5e0dc";
        }
      }
    }
  }

  auto getC = [&](const std::string& key) -> short {
    auto it = colors.find(key);
    if (it != colors.end()) {
      short idx = hexTo256(it->second);
      if (idx != -1) return idx;
    }
    return -1;
  };

  if (COLORS < 256) {
    init_pair(1, COLOR_CYAN, -1);
    init_pair(2, COLOR_WHITE, -1);
    init_pair(4, COLOR_YELLOW, -1);
    init_pair(5, COLOR_MAGENTA, -1);
    init_pair(16, COLOR_GREEN, -1);
    init_pair(17, COLOR_RED, -1);
    init_pair(24, COLOR_YELLOW, -1);
    init_pair(25, COLOR_WHITE, -1);
    init_pair(26, COLOR_CYAN, -1);
    init_pair(27, COLOR_RED, -1);
    init_pair(28, COLOR_MAGENTA, -1);

    short selBg = COLOR_BLUE;
    short secSelBg = COLOR_CYAN;

    std::vector<int> bases = {1, 2, 4, 5, 16, 17, 24, 25, 26, 27, 28};
    for (int base : bases) {
      short fg = COLOR_WHITE;
      if (base == 1) fg = COLOR_CYAN;
      else if (base == 4) fg = COLOR_YELLOW;
      else if (base == 5) fg = COLOR_MAGENTA;
      else if (base == 16) fg = COLOR_GREEN;
      else if (base == 17) fg = COLOR_RED;
      else if (base == 24) fg = COLOR_YELLOW;
      else if (base == 25) fg = COLOR_WHITE;
      else if (base == 26) fg = COLOR_CYAN;
      else if (base == 27) fg = COLOR_RED;
      else if (base == 28) fg = COLOR_MAGENTA;

      if (base + 40 < COLOR_PAIRS)
        init_pair(base + 40, fg, selBg);
      if (base + 80 < COLOR_PAIRS)
        init_pair(base + 80, fg, secSelBg);
    }

    init_pair(6, COLOR_BLUE, -1);
    init_pair(7, COLOR_GREEN, -1);
    init_pair(8, COLOR_RED, -1);
    init_pair(9, COLOR_YELLOW, -1);
    init_pair(15, COLOR_CYAN, -1);
    init_pair(10, COLOR_WHITE, COLOR_BLUE);
    init_pair(18, COLOR_YELLOW, -1);
    return;
  }

  short cDir = getC("DIR");
  short cFile = getC("FILE");
  short cSelBg = getC("SEL_BG");
  short cMedia = getC("MEDIA");
  short cImage = getC("IMAGE");
  short cBorder = getC("BORDER");
  short cSuccess = getC("SUCCESS");
  short cError = getC("ERROR");
  short cMulti = getC("MULTI");
  short cPinBg = getC("PIN_BG");
  short cPinBorder = getC("PIN_BORDER");
  short cSecSelBg = getC("SEC_SEL_BG");
  short cCore = getC("CORE");
  short cArchive = getC("ARCHIVE");
  short cFrontend = getC("FRONTEND");
  short cConfig = getC("CONFIG");
  short cScript = getC("SCRIPT");
  short cDocs = getC("DOCS");
  short cFont = getC("FONT");
  if (colors.find("ACTIVE_BORDER") == colors.end()) {
    auto pIt = colors.find("PIN_BORDER");
    if (pIt != colors.end()) {
      colors["ACTIVE_BORDER"] = pIt->second;
    } else {
      auto dIt = colors.find("DIR");
      colors["ACTIVE_BORDER"] = (dIt != colors.end()) ? dIt->second : "#e5c36c";
    }
  }
  short cActiveBorder = getC("ACTIVE_BORDER");

  // Fallback to ANSI / 256-color cube indices if getC returned -1
  if (cDir < 0) cDir = COLOR_CYAN;
  if (cFile < 0) cFile = COLOR_WHITE;
  if (cSelBg < 0) cSelBg = 241;
  if (cMedia < 0) cMedia = COLOR_YELLOW;
  if (cImage < 0) cImage = COLOR_MAGENTA;
  if (cBorder < 0) cBorder = COLOR_BLUE;
  if (cSuccess < 0) cSuccess = COLOR_GREEN;
  if (cError < 0) cError = COLOR_RED;
  if (cMulti < 0) cMulti = COLOR_YELLOW;
  if (cPinBg < 0) cPinBg = 238;
  if (cPinBorder < 0) cPinBorder = COLOR_CYAN;
  if (cSecSelBg < 0) cSecSelBg = 236;
  if (cCore < 0) cCore = COLOR_GREEN;
  if (cArchive < 0) cArchive = COLOR_RED;
  if (cFrontend < 0) cFrontend = COLOR_YELLOW;
  if (cConfig < 0) cConfig = COLOR_CYAN;
  if (cScript < 0) cScript = COLOR_YELLOW;
  if (cDocs < 0) cDocs = COLOR_WHITE;
  if (cFont < 0) cFont = COLOR_MAGENTA;
  if (cActiveBorder < 0) cActiveBorder = COLOR_YELLOW;

  init_pair(1, cDir, -1);          // DIR
  init_pair(2, cFile, -1);         // FILE
  init_pair(4, cMedia, -1);        // MEDIA
  init_pair(5, cImage, -1);        // IMAGE
  init_pair(16, cCore, -1);        // CORE
  init_pair(17, cArchive, -1);     // ARCHIVE
  init_pair(24, cFrontend, -1);    // FRONTEND
  init_pair(25, cConfig, -1);      // CONFIG
  init_pair(26, cScript, -1);      // SCRIPT
  init_pair(27, cDocs, -1);        // DOCS
  init_pair(28, cFont, -1);        // FONT

  init_pair(41, cDir, cSelBg);     // SEL_DIR
  init_pair(42, cFile, cSelBg);    // SEL_FILE
  init_pair(44, cMedia, cSelBg);   // SEL_MEDIA
  init_pair(45, cImage, cSelBg);   // SEL_IMAGE
  init_pair(56, cCore, cSelBg);    // SEL_CORE
  init_pair(57, cArchive, cSelBg); // SEL_ARCHIVE
  init_pair(64, cFrontend, cSelBg);// SEL_FRONTEND
  init_pair(65, cConfig, cSelBg);  // SEL_CONFIG
  init_pair(66, cScript, cSelBg);  // SEL_SCRIPT
  init_pair(67, cDocs, cSelBg);    // SEL_DOCS
  init_pair(68, cFont, cSelBg);    // SEL_FONT

  init_pair(81, cDir, cSecSelBg);     // SEC_SEL_DIR
  init_pair(82, cFile, cSecSelBg);    // SEC_SEL_FILE
  init_pair(84, cMedia, cSecSelBg);   // SEC_SEL_MEDIA
  init_pair(85, cImage, cSecSelBg);   // SEC_SEL_IMAGE
  init_pair(96, cCore, cSecSelBg);    // SEC_SEL_CORE
  init_pair(97, cArchive, cSecSelBg); // SEC_SEL_ARCHIVE
  init_pair(104, cFrontend, cSecSelBg);// SEC_SEL_FRONTEND
  init_pair(105, cConfig, cSecSelBg);  // SEC_SEL_CONFIG
  init_pair(106, cScript, cSecSelBg);  // SEC_SEL_SCRIPT
  init_pair(107, cDocs, cSecSelBg);    // SEC_SEL_DOCS
  init_pair(108, cFont, cSecSelBg);    // SEC_SEL_FONT

  init_pair(6, cBorder, -1);       // BORDER
  init_pair(7, cSuccess, -1);      // SUCCESS
  init_pair(8, cError, -1);        // ERROR
  init_pair(9, cMulti, -1);        // MULTI
  init_pair(15, cPinBorder, -1);   // PIN_BORDER
  init_pair(10, cSecSelBg, cPinBg); // SEL_PIN
  init_pair(18, cActiveBorder, -1); // ACTIVE_BORDER
}

void loadConfiguration() {
  const char* home = getenv("HOME");
  if (!home) return;
  fs::path confDir = fs::path(home) / ".config/fyzenor";
  fs::path confPath = confDir / "config.toml";

  try {
    if (!fs::exists(confDir)) {
      fs::create_directories(confDir);
    }
  } catch (...) {}

  if (!fs::exists(confPath)) {
    std::ofstream out(confPath);
    if (out.is_open()) {
      out << "# Fyzenor Configuration File\n\n"
          << "[general]\n"
          << "show_hidden = false\n"
          << "sort_mode = \"name\" # \"name\", \"size\", or \"date\"\n"
          << "frecency = true # Track visited directories for the Z jump overlay\n"
          << "git_status = true # Show per-file git badges and branch in the status bar\n\n"
          << "[layout]\n"
          << "parent_width = 0.18\n"
          << "current_width = 0.32\n"
          << "hide_preview = false\n"
          << "hide_parent = false\n"
          << "hide_pinned = false\n\n"
          << "[icons]\n"
          << "dir = \" \"\n"
          << "video = \" \"\n"
          << "image = \" \"\n"
          << "core = \" \"\n"
          << "frontend = \"󰖟 \"\n"
          << "config = \" \"\n"
          << "script = \" \"\n"
          << "docs = \" \"\n"
          << "font = \" \"\n"
          << "file = \" \"\n"
          << "music = \" \"\n"
          << "pin = \" \"\n"
          << "zip = \"󰿺 \"\n"
          << "link = \"󰌹 \"\n\n"
          << "[categories]\n";
      auto writeCategoryArray = [&](const char* key, const std::set<std::string>& exts) {
        out << key << " = [";
        bool first = true;
        for (const auto& item : exts) {
          if (!first)
            out << ", ";
          out << "\"" << item << "\"";
          first = false;
        }
        out << "]\n";
      };
      writeCategoryArray("video", VIDEO_EXTS);
      writeCategoryArray("image", IMAGE_EXTS);
      writeCategoryArray("frontend", FRONTEND_EXTS);
      writeCategoryArray("scripts", SCRIPTS_EXTS);
      writeCategoryArray("config", CONFIG_EXTS);
      writeCategoryArray("documentation", DOCUMENTATION_EXTS);
      writeCategoryArray("core", CORE_EXTS);
      writeCategoryArray("font", FONT_EXTS);
      writeCategoryArray("audio", AUDIO_EXTS);
      writeCategoryArray("archive", ARCHIVE_EXTS);
      out.close();
    }
  }

  std::ifstream f(confPath);
  if (!f.is_open()) return;

  std::string line;
  std::string section = "";

  auto trim = [](const std::string& s) {
    auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return std::string("");
    auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
  };

  auto parse_string = [](const std::string& val) {
    auto first = val.find('"');
    auto last = val.find_last_of('"');
    if (first != std::string::npos && last != std::string::npos && first < last) {
      return val.substr(first + 1, last - first - 1);
    }
    return val;
  };

  auto parse_list = [&](const std::string& val) {
    std::set<std::string> res;
    auto start = val.find('[');
    auto end = val.find(']');
    if (start != std::string::npos && end != std::string::npos && start < end) {
      std::string content = val.substr(start + 1, end - start - 1);
      std::stringstream ss(content);
      std::string item;
      while (std::getline(ss, item, ',')) {
        item = trim(item);
        std::string s_val = parse_string(item);
        if (!s_val.empty()) {
          res.insert(s_val);
        }
      }
    }
    return res;
  };

  while (std::getline(f, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '#') continue;

    if (line[0] == '[' && line.back() == ']') {
      section = line.substr(1, line.length() - 2);
      std::transform(section.begin(), section.end(), section.begin(), ::tolower);
      continue;
    }

    auto eq = line.find('=');
    if (eq == std::string::npos) continue;

    std::string key = trim(line.substr(0, eq));
    std::string val = trim(line.substr(eq + 1));
    auto hash = val.find('#');
    if (hash != std::string::npos) {
      val = trim(val.substr(0, hash));
    }

    std::transform(key.begin(), key.end(), key.begin(), ::tolower);

    if (section == "general") {
      if (key == "show_hidden") {
        configShowHidden = (val == "true");
      } else if (key == "sort_mode") {
        configSortMode = parse_string(val);
      } else if (key == "view_mode") {
        configViewMode = parse_string(val);
      } else if (key == "grid_thumbnails" || key == "thumbnails") {
        configGridThumbnails = (val == "true");
      } else if (key == "frecency") {
        configFrecency = (val == "true");
      } else if (key == "git_status") {
        configGitStatus = (val == "true");
      }
    } else if (section == "layout") {
      if (key == "parent_width") {
        try { configParentWidth = std::stod(val); } catch (...) {}
      } else if (key == "current_width") {
        try { configCurrentWidth = std::stod(val); } catch (...) {}
      } else if (key == "hide_preview") {
        configHidePreview = (val == "true");
      } else if (key == "hide_parent") {
        configHideParent = (val == "true");
      } else if (key == "hide_pinned") {
        configHidePinned = (val == "true");
      } else if (key == "view_mode") {
        configViewMode = parse_string(val);
      } else if (key == "grid_thumbnails" || key == "thumbnails") {
        configGridThumbnails = (val == "true");
      }
    } else if (section == "icons") {
      std::string icon_val = parse_string(val);
      if (key == "dir") g_icon_dir = icon_val;
      else if (key == "video") g_icon_video = icon_val;
      else if (key == "image") g_icon_image = icon_val;
      else if (key == "core") g_icon_core = icon_val;
      else if (key == "frontend") g_icon_frontend = icon_val;
      else if (key == "config") g_icon_config = icon_val;
      else if (key == "script") g_icon_script = icon_val;
      else if (key == "docs" || key == "file") {
        g_icon_docs = icon_val;
        g_icon_file = icon_val;
      }
      else if (key == "font") g_icon_font = icon_val;
      else if (key == "music") g_icon_music = icon_val;
      else if (key == "pin") g_icon_pin = icon_val;
      else if (key == "zip") g_icon_zip = icon_val;
      else if (key == "link") g_icon_link = icon_val;
      else if (key == "selected") g_icon_selected = icon_val;
    } else if (section == "categories") {
      std::set<std::string> ext_set = parse_list(val);
      if (!ext_set.empty()) {
        if (key == "video") VIDEO_EXTS = ext_set;
        else if (key == "image") IMAGE_EXTS = ext_set;
        else if (key == "frontend") FRONTEND_EXTS = ext_set;
        else if (key == "scripts") SCRIPTS_EXTS = ext_set;
        else if (key == "config") CONFIG_EXTS = ext_set;
        else if (key == "documentation") DOCUMENTATION_EXTS = ext_set;
        else if (key == "core") CORE_EXTS = ext_set;
        else if (key == "font") FONT_EXTS = ext_set;
        else if (key == "audio") AUDIO_EXTS = ext_set;
        else if (key == "archive") ARCHIVE_EXTS = ext_set;
      }
    }
  }

  // Re-assign pointers to ensure they point to the updated std::string buffers
  ICON_DIR = g_icon_dir.c_str();
  ICON_VIDEO = g_icon_video.c_str();
  ICON_IMAGE = g_icon_image.c_str();
  ICON_CORE = g_icon_core.c_str();
  ICON_FRONTEND = g_icon_frontend.c_str();
  ICON_CONFIG = g_icon_config.c_str();
  ICON_SCRIPT = g_icon_script.c_str();
  ICON_DOCS = g_icon_docs.c_str();
  ICON_FONT = g_icon_font.c_str();
  ICON_FILE = g_icon_file.c_str();
  ICON_MUSIC = g_icon_music.c_str();
  ICON_PIN = g_icon_pin.c_str();
  ICON_ZIP = g_icon_zip.c_str();
  ICON_LINK = g_icon_link.c_str();
  ICON_SELECTED = g_icon_selected.c_str();
}

std::string urlDecode(const std::string& str) {
  std::string decoded = "";
  for (size_t i = 0; i < str.length(); ++i) {
    if (str[i] == '%' && i + 2 < str.length() &&
        std::isxdigit(static_cast<unsigned char>(str[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(str[i + 2]))) {
      std::string hex = str.substr(i + 1, 2);
      try {
        char val = static_cast<char>(std::stoul(hex, nullptr, 16));
        decoded += val;
      } catch (...) {
        decoded += str[i];
      }
      i += 2;
    } else {
      decoded += str[i];
    }
  }
  return decoded;
}

std::vector<fs::path> parsePastedPaths(const std::string& data) {
  std::vector<fs::path> paths;
  std::string current = "";
  bool inQuotes = false;
  char quoteChar = '\0';

  auto addPath = [&paths](const std::string& raw) {
    if (raw.empty()) return;
    std::string pStr = urlDecode(raw);
    if (pStr.rfind("file://", 0) == 0) {
      pStr = pStr.substr(7);
      if (pStr.rfind("localhost", 0) == 0) {
        pStr = pStr.substr(9);
      }
    }
    try {
      fs::path p(pStr);
      if (fs::exists(p)) {
        paths.push_back(p);
      }
    } catch (...) {}
  };

  for (size_t i = 0; i < data.length(); ++i) {
    char c = data[i];
    if (inQuotes) {
      if (c == quoteChar) {
        inQuotes = false;
      } else {
        current += c;
      }
    } else {
      if (c == '\'' || c == '"') {
        inQuotes = true;
        quoteChar = c;
      } else if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
        addPath(current);
        current = "";
      } else {
        current += c;
      }
    }
  }
  addPath(current);
  return paths;
}

std::string keyToName(int ch) {
  if (ch >= 1 && ch <= 26 && ch != 9 && ch != 10 && ch != 13) {
    char c = 'A' + ch - 1;
    return "Ctrl+" + std::string(1, c);
  }
  if (ch == 9) return "Tab";
  if (ch == 10 || ch == 13) return "Enter";
  if (ch == 127 || ch == 8) return "Backspace";
#ifdef KEY_F0
  if (ch >= KEY_F(1) && ch <= KEY_F(12)) {
    return "F" + std::to_string(ch - KEY_F(0));
  }
#endif
#ifdef KEY_DC
  if (ch == KEY_DC) return "Delete";
#endif
#ifdef KEY_BACKSPACE
  if (ch == KEY_BACKSPACE) return "Backspace";
#endif
  if (ch >= 32 && ch <= 126) {
    return std::string(1, (char)ch);
  }
  return "";
}

bool getImageDimensions(const std::string& path, int& outW, int& outH) {
  outW = 0;
  outH = 0;
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;

  std::vector<unsigned char> header(65536);
  f.read(reinterpret_cast<char*>(header.data()), header.size());
  size_t n = f.gcount();
  if (n < 16) return false;

  // PNG
  if (n >= 24 && header[0] == 0x89 && header[1] == 'P' && header[2] == 'N' && header[3] == 'G' &&
      header[4] == 0x0D && header[5] == 0x0A && header[6] == 0x1A && header[7] == 0x0A) {
    outW = (header[16] << 24) | (header[17] << 16) | (header[18] << 8) | header[19];
    outH = (header[20] << 24) | (header[21] << 16) | (header[22] << 8) | header[23];
    return (outW > 0 && outH > 0);
  }

  // GIF
  if (n >= 10 && header[0] == 'G' && header[1] == 'I' && header[2] == 'F') {
    outW = header[6] | (header[7] << 8);
    outH = header[8] | (header[9] << 8);
    return (outW > 0 && outH > 0);
  }

  // BMP
  if (n >= 26 && header[0] == 'B' && header[1] == 'M') {
    outW = header[18] | (header[19] << 8) | (header[20] << 16) | (header[21] << 24);
    int32_t h = header[22] | (header[23] << 8) | (header[24] << 16) | (header[25] << 24);
    outH = std::abs(h);
    return (outW > 0 && outH > 0);
  }

  // WEBP
  if (n >= 30 && header[0] == 'R' && header[1] == 'I' && header[2] == 'F' && header[3] == 'F' &&
      header[8] == 'W' && header[9] == 'E' && header[10] == 'B' && header[11] == 'P') {
    if (header[12] == 'V' && header[13] == 'P' && header[14] == '8' && header[15] == 'X') {
      outW = 1 + (header[24] | (header[25] << 8) | (header[26] << 16));
      outH = 1 + (header[27] | (header[28] << 8) | (header[29] << 16));
      return (outW > 0 && outH > 0);
    } else if (header[12] == 'V' && header[13] == 'P' && header[14] == '8' && header[15] == ' ') {
      if (n >= 30 && header[23] == 0x9D && header[24] == 0x01 && header[25] == 0x2A) {
        outW = (header[26] | (header[27] << 8)) & 0x3FFF;
        outH = (header[28] | (header[29] << 8)) & 0x3FFF;
        return (outW > 0 && outH > 0);
      }
    } else if (header[12] == 'V' && header[13] == 'P' && header[14] == '8' && header[15] == 'L') {
      if (n >= 25 && header[20] == 0x2F) {
        uint32_t b0 = header[21], b1 = header[22], b2 = header[23], b3 = header[24];
        outW = 1 + (((b1 & 0x3F) << 8) | b0);
        outH = 1 + (((b3 & 0xF) << 10) | (b2 << 2) | ((b1 & 0xC0) >> 6));
        return (outW > 0 && outH > 0);
      }
    }
  }

  // JPEG
  if (n >= 4 && header[0] == 0xFF && header[1] == 0xD8) {
    size_t i = 2;
    while (i + 4 < n) {
      if (header[i] != 0xFF) {
        i++;
        continue;
      }
      unsigned char marker = header[i + 1];
      if (marker == 0xC0 || marker == 0xC1 || marker == 0xC2) {
        if (i + 9 <= n) {
          outH = (header[i + 5] << 8) | header[i + 6];
          outW = (header[i + 7] << 8) | header[i + 8];
          return (outW > 0 && outH > 0);
        }
      }
      if (marker == 0xD9 || marker == 0xDA)
        break;
      uint16_t length = (header[i + 2] << 8) | header[i + 3];
      i += 2 + length;
    }
  }

  return false;
}

std::string getAspectRatioLabel(int w, int h) {
  if (w <= 0 || h <= 0) return "";
  double ratio = static_cast<double>(w) / static_cast<double>(h);
  if (std::abs(ratio - 16.0 / 9.0) < 0.05) return "16:9";
  if (std::abs(ratio - 9.0 / 16.0) < 0.05) return "9:16";
  if (std::abs(ratio - 4.0 / 3.0) < 0.05) return "4:3";
  if (std::abs(ratio - 3.0 / 4.0) < 0.05) return "3:4";
  if (std::abs(ratio - 1.0) < 0.05) return "1:1";
  if (std::abs(ratio - 21.0 / 9.0) < 0.08) return "21:9";
  if (std::abs(ratio - 3.0 / 2.0) < 0.05) return "3:2";
  if (std::abs(ratio - 2.0 / 3.0) < 0.05) return "2:3";
  return "";
}

std::string getFileTypeDescription(const std::string& ext, bool isDir, bool isSymlink, mode_t mode, uintmax_t dirItemCount) {
  if (isDir) {
    if (dirItemCount > 1000) {
      return "Directory (1000+ items)";
    }
    if (dirItemCount > 0) {
      return "Directory (" + std::to_string(dirItemCount) + " item" + (dirItemCount == 1 ? "" : "s") + ")";
    }
    return "Directory";
  }
  if (isSymlink) {
    return "Symbolic Link";
  }

  std::string e = ext;
  std::transform(e.begin(), e.end(), e.begin(), ::tolower);

  static const std::unordered_map<std::string, const char*> EXT_DESCRIPTIONS = {
      // Android, Mobile & OS Packages / Installers / Images
      {".apk", "Android Package"}, {".apks", "Android Split APK Set"},
      {".apkm", "Android App Bundle (APKM)"}, {".xapk", "Android XAPK Package"},
      {".aab", "Android App Bundle"}, {".obb", "Android OBB Data"},
      {".ipa", "iOS App Archive"},
      {".deb", "Debian Package"}, {".rpm", "RPM Package"},
      {".appimage", "Linux AppImage"}, {".flatpak", "Flatpak Package"},
      {".flatpakref", "Flatpak Reference"}, {".snap", "Snap Package"},
      {".xbps", "XBPS Package"},
      {".dmg", "macOS Disk Image"}, {".pkg", "macOS Installer Package"},
      {".exe", "Windows Executable"}, {".msi", "Windows Installer"},
      {".msix", "Windows MSIX Package"}, {".dll", "Dynamic Link Library"},
      {".sys", "System Driver"}, {".so", "Shared Library"},
      {".a", "Static Library"}, {".o", "Object File"},
      {".bin", "Binary Image"}, {".elf", "ELF Binary"},
      {".wasm", "WebAssembly Module"},
      {".pt", "PyTorch Model / Checkpoint"}, {".pth", "PyTorch Model / Checkpoint"},
      {".pt2", "PyTorch Model / Checkpoint"}, {".ptc", "PyTorch Model / Checkpoint"},
      {".ptl", "PyTorch Mobile Model"}, {".pwf", "PyTorch Weights File"},
      {".torchscript", "PyTorch TorchScript Model"}, {".mar", "TorchServe Model Archive"},
      {".safetensors", "Safetensors Model Weights"}, {".onnx", "ONNX Model"},
      {".gguf", "LLM Model (GGUF)"}, {".ggml", "LLM Model (GGML)"},
      {".ckpt", "Model Checkpoint"}, {".tflite", "TensorFlow Lite Model"},
      {".mlmodel", "Core ML Model"}, {".h5", "HDF5 Model / Data"}, {".hdf5", "HDF5 Model / Data"},
      {".npy", "NumPy Array Data"}, {".npz", "NumPy Archive"},
      {".pkl", "Serialized Python Object"}, {".joblib", "Joblib Model / Cache"},
      {".desktop", "Desktop Entry"},
      {".iso", "ISO Disc Image"}, {".img", "Disk Image"},
      {".qcow2", "QEMU Disk Image"}, {".vdi", "VirtualBox Disk Image"},
      {".vmdk", "VMware Disk Image"}, {".ova", "Virtual Appliance"},
      {".ovf", "Virtualization Descriptor"}, {".rom", "ROM Image"},

      // Documents, E-books & Media Text
      {".pdf", "PDF Document"},
      {".epub", "E-Book Document"}, {".mobi", "E-Book Document"},
      {".azw3", "Kindle E-Book"}, {".djvu", "DjVu Document"},
      {".cbz", "Comic Book Archive"}, {".cbr", "Comic Book Archive"},
      {".doc", "Word Document"}, {".docx", "Word Document"},
      {".xls", "Spreadsheet"}, {".xlsx", "Spreadsheet"},
      {".csv", "Spreadsheet"}, {".tsv", "Spreadsheet"},
      {".ppt", "Presentation"}, {".pptx", "Presentation"},
      {".md", "Markdown Document"}, {".markdown", "Markdown Document"},
      {".rst", "reStructuredText Document"}, {".adoc", "AsciiDoc Document"}, {".org", "Org Document"},
      {".tex", "LaTeX Document"}, {".bib", "BibTeX Bibliography"}, {".typ", "Typst Document"},
      {".txt", "Plain Text Document"}, {".text", "Plain Text Document"},
      {".log", "Log File"},
      {".rtf", "Document"}, {".odt", "Document"}, {".ods", "Document"},
      {".srt", "Subtitle File"}, {".vtt", "WebVTT Subtitle"},
      {".sub", "Subtitle File"}, {".ass", "ASS Subtitle"},
      {".torrent", "BitTorrent File"},

      // Code, Config & Security
      {".c", "C Source File"}, {".h", "C Header File"},
      {".cpp", "C++ Source File"}, {".cc", "C++ Source File"}, {".cxx", "C++ Source File"},
      {".hpp", "C++ Header File"}, {".hxx", "C++ Header File"}, {".ixx", "C++ Header File"},
      {".py", "Python Script"}, {".pyw", "Python Script"}, {".ipynb", "Jupyter Notebook"},
      {".rs", "Rust Source File"}, {".zig", "Zig Source File"},
      {".go", "Go Source File"}, {".java", "Java Source File"},
      {".kt", "Kotlin Source File"}, {".kts", "Kotlin Source File"},
      {".dart", "Dart Source File"}, {".swift", "Swift Source File"},
      {".js", "JavaScript File"}, {".mjs", "JavaScript File"}, {".cjs", "JavaScript File"},
      {".ts", "TypeScript File"}, {".mts", "TypeScript File"}, {".cts", "TypeScript File"},
      {".jsx", "React Component"}, {".tsx", "React Component"},
      {".vue", "Vue Component"}, {".svelte", "Svelte Component"}, {".astro", "Astro Component"},
      {".html", "HTML Document"}, {".htm", "HTML Document"},
      {".css", "Stylesheet"}, {".scss", "Stylesheet"}, {".sass", "Stylesheet"},
      {".less", "Stylesheet"}, {".styl", "Stylesheet"},
      {".svg", "SVG Vector Image"},
      {".json", "JSON Data File"}, {".json5", "JSON Data File"}, {".jsonc", "JSON Data File"},
      {".yaml", "YAML Configuration"}, {".yml", "YAML Configuration"},
      {".toml", "TOML Configuration"}, {".xml", "XML Document"},
      {".nix", "Nix Expression"},
      {".tf", "Terraform Configuration"}, {".tfvars", "Terraform Variables"}, {".hcl", "HCL Configuration"},
      {".proto", "Protocol Buffers Schema"},
      {".graphql", "GraphQL Schema"}, {".gql", "GraphQL Query"},
      {".prisma", "Prisma Schema"},
      {".sh", "Shell Script"}, {".bash", "Shell Script"}, {".zsh", "Shell Script"},
      {".fish", "Fish Script"}, {".nu", "Nushell Script"},
      {".lua", "Lua Script"}, {".luau", "Luau Script"}, {".vim", "Vim Script"},
      {".sql", "SQL Database Script"}, {".cmake", "CMake Build Script"},
      {".dockerfile", "Docker Configuration"},
      {".conf", "Configuration File"}, {".ini", "Configuration File"}, {".cfg", "Configuration File"},
      {".hl", "Hyprlang Configuration"},
      {".pem", "Certificate / Key"}, {".crt", "Certificate / Key"}, {".cer", "Certificate / Key"},
      {".key", "Private Key"}, {".pub", "Public Key"}, {".gpg", "PGP Encrypted File"},
      {".patch", "Patch File"}, {".diff", "Diff File"},
  };
  if (auto it = EXT_DESCRIPTIONS.find(e); it != EXT_DESCRIPTIONS.end())
    return it->second;

  // Media
  if (IMAGE_EXTS.count(e)) {
    std::string u = e.empty() ? "" : e.substr(1);
    std::transform(u.begin(), u.end(), u.begin(), ::toupper);
    return u + " Image";
  }
  if (VIDEO_EXTS.count(e)) {
    std::string u = e.empty() ? "" : e.substr(1);
    std::transform(u.begin(), u.end(), u.begin(), ::toupper);
    return u + " Video";
  }
  if (AUDIO_EXTS.count(e)) {
    std::string u = e.empty() ? "" : e.substr(1);
    std::transform(u.begin(), u.end(), u.begin(), ::toupper);
    return u + " Audio";
  }
  if (ARCHIVE_EXTS.count(e)) {
    std::string u = e.empty() ? "" : e.substr(1);
    std::transform(u.begin(), u.end(), u.begin(), ::toupper);
    return u + " Archive";
  }
  if (FONT_EXTS.count(e)) {
    std::string u = e.empty() ? "" : e.substr(1);
    std::transform(u.begin(), u.end(), u.begin(), ::toupper);
    return u + " Font";
  }

  // Executable check
  if ((mode & 0111) != 0) {
    return "Executable Binary";
  }

  if (!e.empty() && e[0] == '.') {
    std::string u = e.substr(1);
    std::transform(u.begin(), u.end(), u.begin(), ::toupper);
    return u + " File";
  }
  return "Regular File";
}

static std::string toLowerCopy(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
  return s;
}

bool isPreviewableArchive(const std::string& ext, const std::string& filename) {
  std::string lowerExt = toLowerCopy(ext);
  std::string lowerName = toLowerCopy(fs::path(filename).filename().string());

  if (lowerName.size() > 8 &&
      (lowerName.compare(lowerName.size() - 8, 8, ".tar.zst") == 0 ||
       lowerName.compare(lowerName.size() - 8, 8, ".tar.bz2") == 0)) {
    return true;
  }
  if (lowerName.size() > 7 &&
      (lowerName.compare(lowerName.size() - 7, 7, ".tar.gz") == 0 ||
       lowerName.compare(lowerName.size() - 7, 7, ".tar.xz") == 0)) {
    return true;
  }

  if (ARCHIVE_EXTS.count(lowerExt))
    return true;

  static const std::set<std::string> PACKAGE_ARCHIVES = {
      ".apk", ".apks", ".apkm", ".xapk", ".aab", ".jar", ".war", ".deb", ".rpm",
  };
  return PACKAGE_ARCHIVES.count(lowerExt) > 0;
}

bool isPreviewableAudio(const std::string& ext) {
  return AUDIO_EXTS.count(toLowerCopy(ext)) > 0;
}

bool isSpecialTextFilename(const std::string& filename) {
  std::string lowerName = toLowerCopy(fs::path(filename).filename().string());
  if (lowerName.empty())
    return false;

  static const std::set<std::string> TEXT_FILENAMES = {
      "dockerfile", "containerfile", "makefile", "gnumakefile", "makefile.win",
      "makefile.am", "makefile.in", "justfile", ".justfile", "pkgbuild",
      "cmakelists.txt", "meson.build", "meson_options.txt", "build.ninja",
      "gemfile", "gemfile.lock", "procfile", "vagrantfile",
      "license", "license.txt", "license.md", "copying", "copyleft",
      "readme", "readme.md", "readme.txt", "changelog", "changelog.md",
      "contributing.md", "security.md", "agents.md", "claude.md", "gemini.md",
      "robots.txt", "requirements.txt", "pipfile", "poetry.lock", "uv.lock",
      "cargo.lock", "go.mod", "go.sum", "go.work", "flake.lock",
      ".python-version", ".nvmrc", ".node-version",
      ".gitignore", ".gitconfig", ".gitattributes", ".gitmodules",
      ".dockerignore", ".eslintignore", ".eslintrc", ".prettierrc", ".prettierignore",
      ".editorconfig", ".env",
      ".bashrc", ".bash_profile", ".bash_logout",
      ".zshrc", ".zshenv", ".zprofile",
      ".vimrc", ".nvimrc", "init.vim",
  };
  if (TEXT_FILENAMES.count(lowerName) > 0)
    return true;

  return lowerName.rfind(".env.", 0) == 0;
}

std::string getShellInitScript(const std::string& shellName) {
  std::string sh = shellName;
  std::transform(sh.begin(), sh.end(), sh.begin(), ::tolower);

  if (sh == "bash" || sh == "zsh") {
    return
        "fy() {\n"
        "  local tmp\n"
        "  tmp=\"$(mktemp -t \"fyzenor-cwd.XXXXXX\")\" || return\n"
        "  command fyzenor \"$@\" --cwd-file=\"$tmp\"\n"
        "  if [ -f \"$tmp\" ]; then\n"
        "    local cwd\n"
        "    cwd=\"$(command cat -- \"$tmp\")\"\n"
        "    if [ -n \"$cwd\" ] && [ \"$cwd\" != \"$PWD\" ] && [ -d \"$cwd\" ]; then\n"
        "      builtin cd -- \"$cwd\"\n"
        "    fi\n"
        "    rm -f -- \"$tmp\"\n"
        "  fi\n"
        "}\n";
  }

  if (sh == "fish") {
    return
        "function fy\n"
        "  set -l tmp (mktemp -t \"fyzenor-cwd.XXXXXX\")\n"
        "  command fyzenor $argv --cwd-file=\"$tmp\"\n"
        "  if test -f \"$tmp\"\n"
        "    set -l cwd (command cat -- \"$tmp\")\n"
        "    if test -n \"$cwd\" -a \"$cwd\" != \"$PWD\" -a -d \"$cwd\"\n"
        "      builtin cd -- \"$cwd\"\n"
        "    end\n"
        "    rm -f -- \"$tmp\"\n"
        "  end\n"
        "end\n";
  }

  if (sh == "nu" || sh == "nushell") {
    return
        "def --env fy [...args] {\n"
        "  let tmp = (mktemp -t \"fyzenor-cwd.XXXXXX\")\n"
        "  ^fyzenor ...$args --cwd-file=($tmp)\n"
        "  if ($tmp | path exists) {\n"
        "    let cwd = (open $tmp | str trim)\n"
        "    if ($cwd != \"\") and ($cwd != $env.PWD) and ($cwd | path exists) {\n"
        "      cd $cwd\n"
        "    }\n"
        "    rm -fp $tmp\n"
        "  }\n"
        "}\n";
  }

  return "";
}

std::string getPreferredEditor() {
  const char* editor = getenv("EDITOR");
  if (!editor || !*editor) {
    editor = getenv("VISUAL");
  }
  if (editor && *editor) {
    return std::string(editor);
  }
  if (isCommandAvailable("nvim")) {
    return "nvim";
  }
  if (isCommandAvailable("nano")) {
    return "nano";
  }
  return "vi";
}

namespace {
void handleTerminationSignal(int sig) {
  g_terminationSignal = sig;
}
} // namespace

void installSignalHandlers() {
  struct sigaction sa{};
  sa.sa_handler = handleTerminationSignal;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = 0;
  sigaction(SIGINT, &sa, nullptr);
  sigaction(SIGTERM, &sa, nullptr);
  sigaction(SIGHUP, &sa, nullptr);

  struct sigaction saPipe{};
  saPipe.sa_handler = SIG_IGN;
  sigemptyset(&saPipe.sa_mask);
  saPipe.sa_flags = 0;
  sigaction(SIGPIPE, &saPipe, nullptr);
}


