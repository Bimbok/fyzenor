#include "file_manager.h"
#include "utils.h"
#include "file_entry.h"
#include "undo_history.h"
#include "frecency.h"
#include "git_status.h"
#include "archive_browser.h"
#include "open_with.h"
#include "text_viewer.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

#define TEST_CHECK(cond)                                                                           \
  do {                                                                                             \
    if (!(cond)) {                                                                                 \
      std::cerr << "FAILED: " << #cond << " at " << __FILE__ << ":" << __LINE__ << std::endl;      \
      std::exit(1);                                                                                \
    }                                                                                              \
  } while (0)

static void testUtf8AndTruncation() {
  TEST_CHECK(utf8_length("hello") == 5);
  TEST_CHECK(utf8_length("héllo") == 5);
  TEST_CHECK(utf8_length("") == 0);

  TEST_CHECK(utf8_safe_truncate("abcdef", 10) == "abcdef");
  TEST_CHECK(utf8_safe_truncate("abcdef", 4) == "abcd...");
  TEST_CHECK(utf8_safe_truncate("héllo", 2) == "hé...");

  TEST_CHECK(utf8_safe_truncate_left("abcdefgh", 5) == "...defgh");
  TEST_CHECK(utf8_safe_truncate_middle("CrowdsEGIRL02.pdf", 20) == "CrowdsEGIRL02.pdf");
  std::string mid = utf8_safe_truncate_middle("very_long_filename_example.pdf", 16);
  TEST_CHECK(utf8_length(mid) <= 16);
  TEST_CHECK(mid.rfind(".pdf") != std::string::npos);
}

static void testShellEscapeAndFuzzyAndUrl() {
  TEST_CHECK(escapeShellArg("hello") == "'hello'");
  TEST_CHECK(escapeShellArg("it's") == "'it'\\''s'");
  TEST_CHECK(escapeShellArg("$(rm -rf /)`id`\"quoted\"") == "'$(rm -rf /)`id`\"quoted\"'");

  TEST_CHECK(fuzzyMatch("file_manager.cpp", "fmcpp"));
  TEST_CHECK(fuzzyMatch("FileManager", "fm"));
  TEST_CHECK(!fuzzyMatch("abc", "abcd"));
  TEST_CHECK(fuzzyMatch("anything", ""));

  TEST_CHECK(urlDecode("file%20name%2Btest.png") == "file name+test.png");
  TEST_CHECK(urlDecode("100%ZZbad") == "100%ZZbad");
  TEST_CHECK(urlDecode("a+b.txt") == "a+b.txt");

  fs::path pasteDir = fs::temp_directory_path() / "fyzenor_paste_test";
  fs::create_directories(pasteDir);
  fs::path f1 = pasteDir / "hello world.txt";
  fs::path f2 = pasteDir / "plain.txt";
  std::ofstream(f1).put('x');
  std::ofstream(f2).put('y');

  std::string pasted = "'file://" + pasteDir.string() + "/hello%20world.txt' " + f2.string() +
                       " /tmp/definitely_nonexistent_fyzenor_file";
  auto parsed = parsePastedPaths(pasted);
  TEST_CHECK(parsed.size() == 2);
  TEST_CHECK(parsed[0] == f1);
  TEST_CHECK(parsed[1] == f2);
  fs::remove_all(pasteDir);
}

static void testFormatSizeAndFileTypes() {
  TEST_CHECK(formatSize(0) == "0.0 B");
  TEST_CHECK(formatSize(512) == "512.0 B");
  TEST_CHECK(formatSize(2048) == "2.0 KB");
  TEST_CHECK(formatSize(2 * 1024 * 1024) == "2.0 MB");
  TEST_CHECK(formatSize(SIZE_CALCULATING) == "...");

  TEST_CHECK(getAspectRatioLabel(1920, 1080) == "16:9");
  TEST_CHECK(getAspectRatioLabel(1080, 1920) == "9:16");
  TEST_CHECK(getAspectRatioLabel(800, 600) == "4:3");
  TEST_CHECK(getAspectRatioLabel(500, 500) == "1:1");
  TEST_CHECK(getAspectRatioLabel(0, 100).empty());

  TEST_CHECK(getFileTypeDescription(".pdf", false, false) == "PDF Document");
  TEST_CHECK(getFileTypeDescription(".cpp", false, false) == "C++ Source File");
  TEST_CHECK(getFileTypeDescription(".py", false, false) == "Python Script");
  TEST_CHECK(getFileTypeDescription("", true, false, 0, 0) == "Directory");
  TEST_CHECK(getFileTypeDescription("", true, false, 0, 1) == "Directory (1 item)");
  TEST_CHECK(getFileTypeDescription("", true, false, 0, 5) == "Directory (5 items)");
  TEST_CHECK(getFileTypeDescription("", true, false, 0, 1001) == "Directory (1000+ items)");
  TEST_CHECK(getFileTypeDescription("", false, true) == "Symbolic Link");
  TEST_CHECK(getFileTypeDescription("", false, false, 0755) == "Executable Binary");
  TEST_CHECK(getFileTypeDescription("", false, false, 0644) == "Regular File");
}

static void testImageHeaderParsing() {
  fs::path tmpDir = fs::temp_directory_path() / "fyzenor_unit_tests";
  fs::create_directories(tmpDir);

  // Synthetic 1920x1080 PNG header (24+ bytes)
  fs::path pngPath = tmpDir / "test.png";
  {
    unsigned char png[24] = {
        0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A,
        0x00, 0x00, 0x00, 0x0D, 'I', 'H', 'D', 'R',
        0x00, 0x00, 0x07, 0x80, // 1920
        0x00, 0x00, 0x04, 0x38  // 1080
    };
    std::ofstream f(pngPath, std::ios::binary);
    f.write(reinterpret_cast<const char*>(png), sizeof(png));
  }
  int w = 0, h = 0;
  TEST_CHECK(getImageDimensions(pngPath.string(), w, h));
  TEST_CHECK(w == 1920 && h == 1080);

  // Synthetic 320x240 GIF header
  fs::path gifPath = tmpDir / "test.gif";
  {
    unsigned char gif[16] = {
        'G', 'I', 'F', '8', '9', 'a',
        0x40, 0x01, // 320 LE
        0xF0, 0x00, // 240 LE
        0, 0, 0, 0, 0, 0
    };
    std::ofstream f(gifPath, std::ios::binary);
    f.write(reinterpret_cast<const char*>(gif), sizeof(gif));
  }
  TEST_CHECK(getImageDimensions(gifPath.string(), w, h));
  TEST_CHECK(w == 320 && h == 240);

  // Corrupt / non-existent image must safely return false
  TEST_CHECK(!getImageDimensions((tmpDir / "missing.png").string(), w, h));
  TEST_CHECK(w == 0 && h == 0);

  fs::remove_all(tmpDir);
}

static void testCacheAndTrashPathsAndGridLayout() {
  std::string cacheDir = getCacheDir();
  TEST_CHECK(!cacheDir.empty());
  TEST_CHECK(isFyzenorCachePath(fs::path(cacheDir) / "abc.png"));
  TEST_CHECK(!isFyzenorCachePath(fs::path("/tmp/regular/abc.png")));

  TEST_CHECK(isTrashPath("/home/user/.local/share/Trash/files/foo"));
  TEST_CHECK(isTrashPath("/mnt/data/.Trash-1000/files/bar"));
  TEST_CHECK(!isTrashPath("/home/user/Downloads/foo"));

  auto gl = FileManager::computeGridLayout(130, 36);
  TEST_CHECK(gl.cardW == 20);
  TEST_CHECK(gl.numCols >= 1);
  TEST_CHECK(gl.visibleRows >= 1);
  TEST_CHECK(gl.totalGridH <= gl.usableH);
  if (gl.showInspector) {
    TEST_CHECK(gl.inspH >= 2 && gl.inspH <= 3);
    TEST_CHECK(gl.totalGridH + gl.inspH <= gl.usableH);
  }

  for (auto [tw, th] : std::vector<std::pair<int, int>>{{0, 0}, {5, 3}, {12, 5}, {21, 9}}) {
    auto tiny = FileManager::computeGridLayout(tw, th);
    TEST_CHECK(tiny.numCols >= 1);
    TEST_CHECK(tiny.visibleRows >= 1);
    TEST_CHECK(tiny.cardW >= 1);
  }

  // Responsive LayoutPlan breakpoints
  int splitOff = 0;
  auto wide = FileManager::computeLayoutPlan(140, 40, false, false, false, false, false, false,
                                             true, splitOff, 0.18, 0.32);
  TEST_CHECK(wide.showPinned && wide.showParent && wide.showCurrent && wide.showPreview);
  TEST_CHECK(wide.wPinned >= 18);
  TEST_CHECK(wide.wPinned + wide.wCurrent + wide.wPreview == 140);

  auto compact = FileManager::computeLayoutPlan(80, 22, false, false, false, false, false, false,
                                                true, splitOff, 0.18, 0.32);
  TEST_CHECK(!compact.showPinned && !compact.showParent);
  TEST_CHECK(compact.showCurrent && compact.showPreview);
  TEST_CHECK(compact.wCurrent + compact.wPreview == 80);
  TEST_CHECK(compact.wCurrent >= 36);

  auto compactPinned = FileManager::computeLayoutPlan(80, 22, false, false, false, false, false,
                                                      true, true, splitOff, 0.18, 0.32);
  TEST_CHECK(compactPinned.showPinned && compactPinned.showCurrent && !compactPinned.showPreview);
  TEST_CHECK(compactPinned.wPinned >= 20);

  auto ultraCompact = FileManager::computeLayoutPlan(45, 16, false, false, false, false, false,
                                                     false, true, splitOff, 0.18, 0.32);
  TEST_CHECK(!ultraCompact.showPinned && !ultraCompact.showParent && !ultraCompact.showPreview);
  TEST_CHECK(ultraCompact.showCurrent && ultraCompact.wCurrent == 45);

  auto tinyTerm = FileManager::computeLayoutPlan(6, 2, false, false, false, false, false, false,
                                                 true, splitOff, 0.18, 0.32);
  TEST_CHECK(tinyTerm.termW == 12 && tinyTerm.termH == 4 && tinyTerm.paneH == 2);
  TEST_CHECK(tinyTerm.showCurrent && tinyTerm.wCurrent >= 1);

  auto tinyDual = FileManager::computeLayoutPlan(30, 20, true, false, false, false, false, false,
                                                 true, splitOff, 0.18, 0.32, 0, 0);
  TEST_CHECK(tinyDual.showCurrent && !tinyDual.showPreview && tinyDual.wCurrent == 30);

  // Responsive Help modal breakpoints
  auto helpWide = FileManager::computeHelpLayout(160, 42);
  TEST_CHECK(helpWide.twoCol && helpWide.w >= 110 && helpWide.w <= 118);
  TEST_CHECK(helpWide.midCol == helpWide.w / 2 && helpWide.footerDividerRow == helpWide.h - 3);
  TEST_CHECK(helpWide.displayRows >= 20);

  auto helpMedium = FileManager::computeHelpLayout(96, 25);
  TEST_CHECK(!helpMedium.twoCol && helpMedium.w == 78);
  TEST_CHECK(helpMedium.footerDividerRow == helpMedium.h - 3);
  TEST_CHECK(helpMedium.displayRows >= 10 && helpMedium.showArrow);

  auto helpTiny = FileManager::computeHelpLayout(36, 12);
  TEST_CHECK(!helpTiny.twoCol && helpTiny.w == 34 && helpTiny.h == 10);
  TEST_CHECK(helpTiny.displayRows >= 1 && helpTiny.keyFieldW < 15);
}

static void testShellInitScripts() {
  std::string bash = getShellInitScript("bash");
  std::string zsh = getShellInitScript("Zsh");
  std::string fish = getShellInitScript("fish");
  std::string nu = getShellInitScript("nu");
  std::string nushell = getShellInitScript("nushell");

  TEST_CHECK(!bash.empty() && bash == zsh);
  TEST_CHECK(bash.find("fy()") != std::string::npos);
  TEST_CHECK(bash.find("--cwd-file=\"$tmp\"") != std::string::npos);

  TEST_CHECK(fish.find("function fy") != std::string::npos);
  TEST_CHECK(fish.find("--cwd-file=\"$tmp\"") != std::string::npos);

  TEST_CHECK(!nu.empty() && nu == nushell);
  TEST_CHECK(nu.find("def --env fy") != std::string::npos);
  TEST_CHECK(nu.find("--cwd-file=($tmp)") != std::string::npos);

  TEST_CHECK(getShellInitScript("unknown").empty());
  TEST_CHECK(getShellInitScript("").empty());
  TEST_CHECK(!getPreferredEditor().empty());
}

static void testNerdFontIconsAndDescriptions() {
  // Android packages & case-insensitive extension matching
  auto apk = getFileStyle("app-release.apk", ".apk", false, false);
  auto apks = getFileStyle("bundle.apks", ".apks", false, false);
  auto apkm = getFileStyle("mod.apkm", ".apkm", false, false);
  auto xapk = getFileStyle("game.xapk", ".xapk", false, false);
  auto apkUpper = getFileStyle("APP.APK", ".APK", false, false);
  TEST_CHECK(std::string(apk.icon) == "\uE70E " && apk.pair == 17);
  TEST_CHECK(std::string(apks.icon) == apk.icon);
  TEST_CHECK(std::string(apkm.icon) == apk.icon);
  TEST_CHECK(std::string(xapk.icon) == apk.icon);
  TEST_CHECK(std::string(apkUpper.icon) == apk.icon);

  TEST_CHECK(getFileTypeDescription(".apk", false, false) == "Android Package");
  TEST_CHECK(getFileTypeDescription(".apks", false, false) == "Android Split APK Set");
  TEST_CHECK(getFileTypeDescription(".apkm", false, false) == "Android App Bundle (APKM)");
  TEST_CHECK(getFileTypeDescription(".xapk", false, false) == "Android XAPK Package");

  // OS packages, disk images, modern configs, e-books & special binaries
  TEST_CHECK(std::string(getFileStyle("pkg.deb", ".deb", false, false).icon) == "\uE77D ");
  TEST_CHECK(std::string(getFileStyle("pkg.rpm", ".rpm", false, false).icon) == "\uE7BB ");
  TEST_CHECK(std::string(getFileStyle("tool.AppImage", ".AppImage", false, false).icon) == "\U000F03D7 ");
  TEST_CHECK(std::string(getFileStyle("arch.iso", ".iso", false, false).icon) == "\U000F05EE ");
  TEST_CHECK(std::string(getFileStyle("ARCH.ISO", ".ISO", false, false).icon) == "\U000F05EE ");
  TEST_CHECK(std::string(getFileStyle("setup.exe", ".exe", false, false).icon) == "\U000F05B3 ");
  TEST_CHECK(std::string(getFileStyle("app.dmg", ".dmg", false, false).icon) == "\U000F0035 ");
  TEST_CHECK(std::string(getFileStyle("book.epub", ".epub", false, false).icon) == "\uF02D ");
  TEST_CHECK(std::string(getFileStyle("mod.wasm", ".wasm", false, false).icon) == "\uE6A1 ");
  TEST_CHECK(std::string(getFileStyle("icon.svg", ".svg", false, false).icon) == "\U000F0721 ");
  TEST_CHECK(std::string(getFileStyle("pkg-1.0.pkg.tar.zst", ".zst", false, false).icon) == "\uF303 ");

  TEST_CHECK(getFileTypeDescription(".deb", false, false) == "Debian Package");
  TEST_CHECK(getFileTypeDescription(".rpm", false, false) == "RPM Package");
  TEST_CHECK(getFileTypeDescription(".iso", false, false) == "ISO Disc Image");
  TEST_CHECK(getFileTypeDescription(".nix", false, false) == "Nix Expression");
  TEST_CHECK(getFileTypeDescription(".wasm", false, false) == "WebAssembly Module");

  // Special filenames & directories
  TEST_CHECK(std::string(getFileStyle("flake.nix", ".nix", false, false).icon) == "\uF313 ");
  TEST_CHECK(std::string(getFileStyle("Cargo.toml", ".toml", false, false).icon) == " ");
  TEST_CHECK(std::string(getFileStyle("PKGBUILD", "", false, false).icon) == "\uF303 ");
  TEST_CHECK(std::string(getFileStyle("android", "", true, false).icon) == "\U000F0032 ");
  TEST_CHECK(std::string(getFileStyle("node_modules", "", true, false).icon) == " ");
  TEST_CHECK(std::string(getFileStyle("screenshots", "", true, false).icon) == "\U000F0379 ");
  TEST_CHECK(std::string(getFileStyle("plugins", "", true, false).icon) == "\U000F0431 ");

  // Hyprland directories & config files (nf-linux-hyprland U+F359)
  TEST_CHECK(std::string(getFileStyle("hypr", "", true, false).icon) == "\uF359 ");
  TEST_CHECK(std::string(getFileStyle("hyprland", "", true, false).icon) == "\uF359 ");
  TEST_CHECK(std::string(getFileStyle("hyprland.conf", ".conf", false, false).icon) == "\uF359 ");
  TEST_CHECK(std::string(getFileStyle("hyprlock.conf", ".conf", false, false).icon) == "\uF359 ");
  TEST_CHECK(std::string(getFileStyle("hypridle.conf", ".conf", false, false).icon) == "\uF359 ");
  TEST_CHECK(std::string(getFileStyle("hyprpaper.conf", ".conf", false, false).icon) == "\uF359 ");
  TEST_CHECK(std::string(getFileStyle("hyprcustom.conf", ".conf", false, false).icon) == "\uF359 ");
  TEST_CHECK(std::string(getFileStyle("rules.hl", ".hl", false, false).icon) == "\uF359 ");
  TEST_CHECK(getFileTypeDescription(".hl", false, false) == "Hyprlang Configuration");

  // Discord & client mod directories (nf-md-discord U+F066F)
  TEST_CHECK(std::string(getFileStyle("discord", "", true, false).icon) == "\U000F066F ");
  TEST_CHECK(std::string(getFileStyle("Vencord", "", true, false).icon) == "\U000F066F ");
  TEST_CHECK(std::string(getFileStyle("vesktop", "", true, false).icon) == "\U000F066F ");

  // PyTorch & ML model icons (nf-dev-pytorch U+E87B, nf-md-brain U+F09D1)
  TEST_CHECK(std::string(getFileStyle("pytorch", "", true, false).icon) == "\uE87B ");
  TEST_CHECK(std::string(getFileStyle(".torch", "", true, false).icon) == "\uE87B ");
  TEST_CHECK(std::string(getFileStyle("weights", "", true, false).icon) == "\U000F09D1 ");
  TEST_CHECK(std::string(getFileStyle("model.pt", ".pt", false, false).icon) == "\uE87B ");
  TEST_CHECK(std::string(getFileStyle("ckpt.PTH", ".PTH", false, false).icon) == "\uE87B ");
  TEST_CHECK(std::string(getFileStyle("export.torchscript", ".torchscript", false, false).icon) == "\uE87B ");
  TEST_CHECK(std::string(getFileStyle("pytorch_model.bin", ".bin", false, false).icon) == "\uE87B ");
  TEST_CHECK(std::string(getFileStyle("pytorch_model-00001-of-00002.safetensors", ".safetensors", false, false).icon) == "\uE87B ");
  TEST_CHECK(std::string(getFileStyle("model.safetensors", ".safetensors", false, false).icon) == "\U000F09D1 ");
  TEST_CHECK(std::string(getFileStyle("net.onnx", ".onnx", false, false).icon) == "\U000F09D1 ");
  TEST_CHECK(std::string(getFileStyle("llama.gguf", ".gguf", false, false).icon) == "\U000F09D1 ");
  TEST_CHECK(getFileTypeDescription(".pt", false, false) == "PyTorch Model / Checkpoint");
  TEST_CHECK(getFileTypeDescription(".pth", false, false) == "PyTorch Model / Checkpoint");
  TEST_CHECK(getFileTypeDescription(".safetensors", false, false) == "Safetensors Model Weights");
  TEST_CHECK(getFileTypeDescription(".onnx", false, false) == "ONNX Model");

  // Generic archive fallback still works for extended archive types like .zst
  TEST_CHECK(ARCHIVE_EXTS.count(".zst") == 1);
  TEST_CHECK(ARCHIVE_EXTS.count(".lz4") == 1);
}

static void testPreviewClassificationAndConfigSync() {
  // Archive & package preview detection (unified across render & worker)
  TEST_CHECK(isPreviewableArchive(".apk", "app.apk"));
  TEST_CHECK(isPreviewableArchive(".APK", "APP.APK"));
  TEST_CHECK(isPreviewableArchive(".apks", "split.apks"));
  TEST_CHECK(isPreviewableArchive(".apkm", "bundle.apkm"));
  TEST_CHECK(isPreviewableArchive(".deb", "pkg.deb"));
  TEST_CHECK(isPreviewableArchive(".rpm", "pkg.rpm"));
  TEST_CHECK(isPreviewableArchive(".zst", "pkg.pkg.tar.zst"));
  TEST_CHECK(isPreviewableArchive(".txz", "src.txz"));
  TEST_CHECK(isPreviewableArchive(".jar", "lib.jar"));
  TEST_CHECK(!isPreviewableArchive(".cpp", "main.cpp"));
  TEST_CHECK(!isPreviewableArchive("", "Dockerfile"));

  // Audio preview detection
  TEST_CHECK(isPreviewableAudio(".mp3"));
  TEST_CHECK(isPreviewableAudio(".FLAC"));
  TEST_CHECK(isPreviewableAudio(".alac"));
  TEST_CHECK(!isPreviewableAudio(".png"));

  // Extensionless, dotfile & case-insensitive code/text detection
  TEST_CHECK(isSpecialTextFilename("Dockerfile"));
  TEST_CHECK(isSpecialTextFilename("PKGBUILD"));
  TEST_CHECK(isSpecialTextFilename(".bashrc"));
  TEST_CHECK(isSpecialTextFilename(".env.local"));
  TEST_CHECK(FileManager::isCodeFile("", "Dockerfile"));
  TEST_CHECK(FileManager::isCodeFile("", "Makefile"));
  TEST_CHECK(FileManager::isCodeFile("", "PKGBUILD"));
  TEST_CHECK(FileManager::isCodeFile("", ".bashrc"));
  TEST_CHECK(FileManager::isCodeFile(".txt", "CMakeLists.txt"));
  TEST_CHECK(FileManager::isCodeFile(".MD", "README.MD"));
  TEST_CHECK(FileManager::isCodeFile(".JSON", "SETTINGS.JSON"));
  TEST_CHECK(!FileManager::isCodeFile(".apk", "app.apk"));
  TEST_CHECK(!FileManager::isCodeFile(".jar", "lib.jar"));
  TEST_CHECK(!FileManager::isCodeFile(".pdf", "doc.pdf"));
  TEST_CHECK(!FileManager::isCodeFile(".db", "data.db"));
}

static void writeText(const fs::path& p, const std::string& text) {
  std::ofstream f(p, std::ios::binary);
  f << text;
}

static std::string readText(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

static void testUndoRedoRename() {
  fs::path dir = fs::temp_directory_path() / "fyzenor_undo_rename";
  fs::remove_all(dir);
  fs::create_directories(dir);

  fs::path oldPath = dir / "old.txt";
  fs::path newPath = dir / "new.txt";
  writeText(oldPath, "payload");

  UndoHistory history;
  TEST_CHECK(!history.canUndo());
  TEST_CHECK(history.undo().attempted == false);

  TEST_CHECK(UndoHistory::movePath(oldPath, newPath));
  history.record(UndoOpType::RENAME, "Rename old.txt to new.txt", {{oldPath, newPath}});
  TEST_CHECK(history.canUndo() && history.undoCount() == 1);
  TEST_CHECK(history.nextUndoLabel() == "Rename old.txt to new.txt");
  TEST_CHECK(!history.canRedo());

  auto undoRes = history.undo();
  TEST_CHECK(undoRes.succeeded == 1 && undoRes.failed == 0);
  TEST_CHECK(UndoHistory::pathExists(oldPath) && !UndoHistory::pathExists(newPath));
  TEST_CHECK(readText(oldPath) == "payload");
  TEST_CHECK(history.canRedo() && !history.canUndo());

  auto redoRes = history.redo();
  TEST_CHECK(redoRes.succeeded == 1 && redoRes.failed == 0);
  TEST_CHECK(!UndoHistory::pathExists(oldPath) && UndoHistory::pathExists(newPath));
  TEST_CHECK(readText(newPath) == "payload");
  TEST_CHECK(history.canUndo() && !history.canRedo());

  // Undo never clobbers an unrelated file that appeared at the original path.
  TEST_CHECK(history.undo().succeeded == 1);
  writeText(newPath, "intruder");
  auto blocked = history.redo();
  TEST_CHECK(blocked.succeeded == 0 && blocked.failed == 1);
  TEST_CHECK(readText(newPath) == "intruder");
  TEST_CHECK(readText(oldPath) == "payload");

  fs::remove_all(dir);
}

static void testUndoRedoBulkRenameSwap() {
  fs::path dir = fs::temp_directory_path() / "fyzenor_undo_swap";
  fs::remove_all(dir);
  fs::create_directories(dir);

  fs::path a = dir / "a.txt";
  fs::path b = dir / "b.txt";
  writeText(a, "AAA");
  writeText(b, "BBB");

  // Simulate the app's two-phase bulk rename swapping the two names.
  fs::path tmp = dir / ".tmp_swap";
  TEST_CHECK(UndoHistory::movePath(a, tmp));
  TEST_CHECK(UndoHistory::movePath(b, a));
  TEST_CHECK(UndoHistory::movePath(tmp, b));
  TEST_CHECK(readText(a) == "BBB" && readText(b) == "AAA");

  UndoHistory history;
  history.record(UndoOpType::RENAME, "Bulk rename 2 items", {{a, b}, {b, a}});

  auto undoRes = history.undo();
  TEST_CHECK(undoRes.succeeded == 2 && undoRes.failed == 0);
  TEST_CHECK(readText(a) == "AAA" && readText(b) == "BBB");

  auto redoRes = history.redo();
  TEST_CHECK(redoRes.succeeded == 2 && redoRes.failed == 0);
  TEST_CHECK(readText(a) == "BBB" && readText(b) == "AAA");

  fs::remove_all(dir);
}

static void testUndoRedoMoveAcrossDirectories() {
  fs::path dir = fs::temp_directory_path() / "fyzenor_undo_move";
  fs::remove_all(dir);
  fs::path srcDir = dir / "src";
  fs::path dstDir = dir / "dst";
  fs::create_directories(srcDir);

  fs::path src = srcDir / "doc.txt";
  fs::path dest = dstDir / "doc.txt";
  writeText(src, "move me");

  UndoHistory history;
  TEST_CHECK(UndoHistory::movePath(src, dest));
  history.record(UndoOpType::MOVE, "Move 1 item", {{src, dest}});

  TEST_CHECK(history.undo().succeeded == 1);
  TEST_CHECK(UndoHistory::pathExists(src) && !UndoHistory::pathExists(dest));
  TEST_CHECK(readText(src) == "move me");

  TEST_CHECK(history.redo().succeeded == 1);
  TEST_CHECK(!UndoHistory::pathExists(src) && UndoHistory::pathExists(dest));

  fs::remove_all(dir);
}

static void testUndoRedoCopyUsesTrash() {
  fs::path dir = fs::temp_directory_path() / "fyzenor_undo_copy";
  fs::remove_all(dir);
  fs::create_directories(dir);

  fs::path src = dir / "original.txt";
  fs::path dest = dir / "copy.txt";
  fs::path trashDir = dir / "trash";
  fs::create_directories(trashDir);
  writeText(src, "copy me");
  TEST_CHECK(UndoHistory::copyPath(src, dest));

  int trashed = 0;
  UndoHistory history([&](const fs::path& p) {
    fs::path target = trashDir / p.filename();
    if (!UndoHistory::movePath(p, target))
      return false;
    trashed++;
    return true;
  });
  history.record(UndoOpType::COPY, "Copy 1 item", {{src, dest}});

  auto undoRes = history.undo();
  TEST_CHECK(undoRes.succeeded == 1 && trashed == 1);
  TEST_CHECK(!UndoHistory::pathExists(dest));
  TEST_CHECK(UndoHistory::pathExists(trashDir / "copy.txt"));
  TEST_CHECK(UndoHistory::pathExists(src)); // source is untouched

  auto redoRes = history.redo();
  TEST_CHECK(redoRes.succeeded == 1);
  TEST_CHECK(UndoHistory::pathExists(dest) && readText(dest) == "copy me");

  // Without a trash handler, copy undo must refuse to delete anything.
  UndoHistory noTrash;
  noTrash.record(UndoOpType::COPY, "Copy 1 item", {{src, dest}});
  auto refused = noTrash.undo();
  TEST_CHECK(refused.succeeded == 0 && refused.failed == 1);
  TEST_CHECK(UndoHistory::pathExists(dest));

  fs::remove_all(dir);
}

static void testUndoHistoryStackRules() {
  UndoHistory history;
  history.record(UndoOpType::RENAME, "noop", {});
  TEST_CHECK(!history.canUndo()); // empty operations are ignored

  fs::path dir = fs::temp_directory_path() / "fyzenor_undo_stack";
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path a = dir / "a";
  fs::path b = dir / "b";
  writeText(a, "1");
  writeText(b, "2");

  history.record(UndoOpType::RENAME, "one", {{a, dir / "a2"}});
  history.record(UndoOpType::RENAME, "two", {{b, dir / "b2"}});
  TEST_CHECK(history.undoCount() == 2);
  TEST_CHECK(history.nextUndoLabel() == "two");

  // Entries with identical src/dest are dropped as no-ops.
  history.record(UndoOpType::RENAME, "self", {{a, a}});
  TEST_CHECK(history.undoCount() == 2);

  history.clear();
  TEST_CHECK(!history.canUndo() && !history.canRedo());
  TEST_CHECK(history.redo().attempted == false);

  // New records invalidate the redo stack.
  writeText(dir / "c", "3");
  TEST_CHECK(UndoHistory::movePath(dir / "c", dir / "c2"));
  history.record(UndoOpType::RENAME, "three", {{dir / "c", dir / "c2"}});
  TEST_CHECK(history.undo().succeeded == 1);
  TEST_CHECK(history.canRedo());
  history.record(UndoOpType::RENAME, "four", {{dir / "c", dir / "c3"}});
  TEST_CHECK(!history.canRedo());

  // History is bounded.
  for (size_t i = 0; i < UndoHistory::MAX_OPERATIONS + 10; ++i) {
    history.record(UndoOpType::RENAME, "filler", {{a, b}});
  }
  TEST_CHECK(history.undoCount() == UndoHistory::MAX_OPERATIONS);

  fs::remove_all(dir);
}

static void testUndoRedoDirectoryTree() {
  fs::path dir = fs::temp_directory_path() / "fyzenor_undo_tree";
  fs::remove_all(dir);
  fs::path src = dir / "tree";
  fs::create_directories(src / "nested");
  writeText(src / "root.txt", "root");
  writeText(src / "nested" / "leaf.txt", "leaf");
  std::error_code ec;
  fs::create_symlink(src / "root.txt", src / "nested" / "link.txt", ec);
  TEST_CHECK(!ec);

  fs::path dest = dir / "tree_copy";
  fs::path trashDir = dir / "trash";
  fs::create_directories(trashDir);

  UndoHistory history([&](const fs::path& p) {
    return UndoHistory::movePath(p, trashDir / p.filename());
  });

  TEST_CHECK(UndoHistory::copyPath(src, dest));
  TEST_CHECK(readText(dest / "nested" / "leaf.txt") == "leaf");
  history.record(UndoOpType::COPY, "Copy 1 item", {{src, dest}});

  TEST_CHECK(history.undo().succeeded == 1);
  TEST_CHECK(!UndoHistory::pathExists(dest));
  TEST_CHECK(readText(trashDir / "tree_copy" / "nested" / "leaf.txt") == "leaf");

  TEST_CHECK(history.redo().succeeded == 1);
  TEST_CHECK(readText(dest / "root.txt") == "root");
  TEST_CHECK(readText(dest / "nested" / "leaf.txt") == "leaf");
  TEST_CHECK(fs::is_symlink(fs::symlink_status(dest / "nested" / "link.txt")));
  TEST_CHECK(fs::read_symlink(dest / "nested" / "link.txt") == src / "root.txt");

  // Moving a whole directory away and back again.
  fs::path moved = dir / "elsewhere" / "tree_copy";
  TEST_CHECK(UndoHistory::movePath(dest, moved));
  history.record(UndoOpType::MOVE, "Move 1 item", {{dest, moved}});
  TEST_CHECK(history.undo().succeeded == 1);
  TEST_CHECK(UndoHistory::pathExists(dest) && !UndoHistory::pathExists(moved));
  TEST_CHECK(history.redo().succeeded == 1);
  TEST_CHECK(readText(moved / "nested" / "leaf.txt") == "leaf");

  fs::remove_all(dir);
}

static void testFrecencyScoring() {
  const uint64_t now = 10000000; // large enough that WEEK*4 stays positive
  const uint64_t HOUR = 3600, DAY = 24 * 3600, WEEK = 7 * DAY;

  TEST_CHECK(FrecencyStore::computeScore(10.0, now, now) == 40.0);
  TEST_CHECK(FrecencyStore::computeScore(10.0, now - HOUR + 1, now) == 40.0);
  TEST_CHECK(FrecencyStore::computeScore(10.0, now - HOUR, now) == 20.0);
  TEST_CHECK(FrecencyStore::computeScore(10.0, now - DAY + 1, now) == 20.0);
  TEST_CHECK(FrecencyStore::computeScore(10.0, now - DAY, now) == 5.0);
  TEST_CHECK(FrecencyStore::computeScore(10.0, now - WEEK + 1, now) == 5.0);
  TEST_CHECK(FrecencyStore::computeScore(10.0, now - WEEK, now) == 2.5);
  TEST_CHECK(FrecencyStore::computeScore(10.0, 0, now) == 2.5);

  // Clock skew must not produce negative ages or absurd scores.
  TEST_CHECK(FrecencyStore::computeScore(10.0, now + 5000, now) == 40.0);

  // A moderately used recent directory outranks a heavily used stale one.
  double recent = FrecencyStore::computeScore(10.0, now - 60, now);
  double stale = FrecencyStore::computeScore(50.0, now - WEEK * 4, now);
  TEST_CHECK(recent > stale);
}

static void testFrecencyMatching() {
  using Terms = std::vector<std::string>;
  TEST_CHECK(FrecencyStore::splitTerms("  Foo   bar ").size() == 2);
  TEST_CHECK(FrecencyStore::splitTerms("").empty());

  TEST_CHECK(FrecencyStore::matches("/foo/bar", {}));
  TEST_CHECK(FrecencyStore::matches("/foo/bar", Terms{"bar"}));
  TEST_CHECK(FrecencyStore::matches("/foo/bar", Terms{"fo", "ba"}));
  TEST_CHECK(FrecencyStore::matches("/FOO/BAR", Terms{"foo", "bar"})); // case-insensitive
  TEST_CHECK(!FrecencyStore::matches("/bar/foo", Terms{"fo", "ba"}));  // order matters
  TEST_CHECK(!FrecencyStore::matches("/bar/foo", Terms{"bar"}));       // last term = basename
  TEST_CHECK(FrecencyStore::matches("/foo/bar", Terms{"foo/bar"}));
  TEST_CHECK(!FrecencyStore::matches("/foo/bar/baz", Terms{"foo/bar"}));
  TEST_CHECK(FrecencyStore::matches("/home/user/fyzenor", Terms{"fyze"}));
  TEST_CHECK(!FrecencyStore::matches("/home/user/fyzenor", Terms{"nope"}));
}

static void testFrecencyLocalStore() {
  fs::path dir = fs::temp_directory_path() / "fyzenor_frecency_test";
  fs::remove_all(dir);
  fs::path dataA = dir / "alpha";
  fs::path dataB = dir / "beta";
  fs::create_directories(dataA);
  fs::create_directories(dataB);
  fs::path dbFile = dir / "db" / "frecency";

  {
    FrecencyStore store(dbFile, false);
    TEST_CHECK(!store.usingZoxide());
    TEST_CHECK(store.ranked().empty());

    store.add(dataA);
    store.add(dataB);
    store.add(dataB);
    store.add(dir / "does-not-exist"); // ignored

    auto ranked = store.ranked();
    TEST_CHECK(ranked.size() == 2);
    TEST_CHECK(ranked[0].path == dataB.string());
    TEST_CHECK(ranked[0].rank == 2.0);
    TEST_CHECK(ranked[1].rank == 1.0);
    TEST_CHECK(ranked[0].score > ranked[1].score);

    store.save();
    TEST_CHECK(fs::exists(dbFile));
  }

  // State survives a restart.
  {
    FrecencyStore store(dbFile, false);
    auto ranked = store.ranked();
    TEST_CHECK(ranked.size() == 2);
    TEST_CHECK(ranked[0].path == dataB.string());
    TEST_CHECK(ranked[0].rank == 2.0);
    store.add(dataA);
    store.save();
  }
  {
    FrecencyStore store(dbFile, false);
    auto ranked = store.ranked();
    TEST_CHECK(ranked.size() == 2);
    TEST_CHECK(ranked[0].path == dataA.string()); // now tied and recently visited
    TEST_CHECK(ranked[0].rank == 2.0);
  }

  // Paths with spaces and tabs-adjacent characters round-trip correctly.
  fs::path spaced = dir / "with space";
  fs::create_directories(spaced);
  {
    FrecencyStore store(dbFile, false);
    store.add(spaced);
    store.save();
  }
  {
    FrecencyStore store(dbFile, false);
    bool found = false;
    for (const auto& e : store.ranked()) {
      if (e.path == spaced.string())
        found = true;
    }
    TEST_CHECK(found);
  }

  fs::remove_all(dir);
}

static void testFrecencyAging() {
  fs::path dir = fs::temp_directory_path() / "fyzenor_frecency_aging";
  fs::remove_all(dir);
  fs::create_directories(dir);

  // Write an over-budget database directly, then let load() age it down.
  fs::path dbFile = dir / "frecency";
  {
    std::ofstream out(dbFile);
    // 20 entries of rank 1000 each = 20000 > MAX_AGE (10000)
    for (int i = 0; i < 20; ++i) {
      fs::create_directories(dir / ("d" + std::to_string(i)));
      out << "1000.0\t" << FrecencyStore::now() << "\t" << (dir / ("d" + std::to_string(i))).string()
          << "\n";
    }
    // One weak entry that should be dropped by aging.
    fs::create_directories(dir / "weak");
    out << "1.0\t" << FrecencyStore::now() << "\t" << (dir / "weak").string() << "\n";
  }

  FrecencyStore store(dbFile, false);
  auto ranked = store.ranked();
  double total = 0.0;
  bool weakPresent = false;
  for (const auto& e : ranked) {
    total += e.rank;
    if (e.path == (dir / "weak").string())
      weakPresent = true;
    TEST_CHECK(e.rank >= 1.0);
  }
  TEST_CHECK(!weakPresent);
  TEST_CHECK(total <= FrecencyStore::MAX_AGE);

  fs::remove_all(dir);
}

static void testGitStatusParsing() {
  // Outside a repository git prints nothing on stdout.
  {
    auto status = GitStatusParser::parse("");
    TEST_CHECK(!status.isRepo);
    TEST_CHECK(status.branchLabel().empty());
    TEST_CHECK(GitStatusParser::badgeFor({}).empty());
  }

  // Branch, ahead/behind, and the different change kinds.
  {
    const std::string out =
        "## main...origin/main [ahead 2, behind 1]\n"
        "M  src/staged.cpp\n"
        " M src/modified.cpp\n"
        "MM src/both.cpp\n"
        "A  src/added.cpp\n"
        "?? newfile.txt\n"
        "?? assets/\n"
        "!! build/\n"
        "UU conflicted.cpp\n";
    auto status = GitStatusParser::parse(out);
    TEST_CHECK(status.isRepo);
    TEST_CHECK(status.branch == "main");
    TEST_CHECK(status.ahead == 2 && status.behind == 1);
    TEST_CHECK(status.branchLabel() == "main ↑2 ↓1");

    TEST_CHECK(status.entries.at("src").staged);
    TEST_CHECK(status.entries.at("src").modified);
    TEST_CHECK(GitStatusParser::badgeFor(status.entries.at("src")) == "M");
    TEST_CHECK(status.entries.at("newfile.txt").untracked);
    TEST_CHECK(GitStatusParser::badgeFor(status.entries.at("newfile.txt")) == "?");
    TEST_CHECK(status.entries.at("assets").untracked); // trailing slash stripped
    TEST_CHECK(status.entries.count("build") == 0);    // ignored entries skipped
    TEST_CHECK(status.entries.at("conflicted.cpp").conflict);
    TEST_CHECK(GitStatusParser::badgeFor(status.entries.at("conflicted.cpp")) == "!");
  }

  // Staged-only and untracked-only badges and their colors.
  {
    auto status = GitStatusParser::parse("## dev\nA  added.cpp\n?? note.txt\n");
    TEST_CHECK(status.branch == "dev");
    TEST_CHECK(status.branchLabel() == "dev");
    TEST_CHECK(GitStatusParser::badgeFor(status.entries.at("added.cpp")) == "+");
    TEST_CHECK(GitStatusParser::badgeColorFor(status.entries.at("added.cpp")) == 7);
    TEST_CHECK(GitStatusParser::badgeColorFor(status.entries.at("note.txt")) == 15);
    TEST_CHECK(GitStatusParser::badgeColorFor({true, false, false, true}) == 8);
  }

  // Detached HEAD, no commits yet, and rename targets.
  {
    auto detached = GitStatusParser::parse("## HEAD (no branch)\n");
    TEST_CHECK(detached.branch == "detached");
    auto fresh = GitStatusParser::parse("## No commits yet on main\n");
    TEST_CHECK(fresh.branch == "main");
    auto renamed = GitStatusParser::parse("## main\nR  old name.cpp -> new name.cpp\n");
    TEST_CHECK(renamed.entries.count("new name.cpp") == 1);
    TEST_CHECK(renamed.entries.count("old name.cpp") == 0);
  }

  // Quoted paths with spaces and escapes.
  {
    auto status = GitStatusParser::parse("## main\n M \"dir with space/my file.cpp\"\n");
    TEST_CHECK(status.entries.count("dir with space") == 1);
    TEST_CHECK(status.entries.at("dir with space").modified);
    TEST_CHECK(GitStatusParser::unquotePath("\"a\\\"b\"") == "a\"b");
    TEST_CHECK(GitStatusParser::unquotePath("plain.txt") == "plain.txt");
  }

  // Nested changes aggregate onto the top-level directory entry.
  {
    auto status = GitStatusParser::parse("## main\n M src/a/b/c.cpp\n?? src/x/y.txt\n");
    TEST_CHECK(status.entries.size() == 1);
    TEST_CHECK(status.entries.at("src").modified);
    TEST_CHECK(status.entries.at("src").untracked);
  }

  // Repo-root-relative porcelain paths reduced to a subdirectory view.
  {
    auto status = GitStatusParser::parse(
        "## main\n M src/a.cpp\n M other/b.cpp\n?? src/nested/deep.txt\n", "src/");
    TEST_CHECK(status.entries.count("a.cpp") == 1);
    TEST_CHECK(status.entries.count("nested") == 1);
    TEST_CHECK(status.entries.count("other") == 0); // outside the viewed directory
    TEST_CHECK(status.entries.at("a.cpp").modified);
  }
}

static void testArchiveParsingAndNavigation() {
  const std::string listing =
      "docs/\n"
      "docs/readme.txt\n"
      "docs/guides/\n"
      "docs/guides/setup.md\n"
      "src/main.cpp\n"
      "README.md\n"
      "empty/\n";
  auto members = ArchiveBrowser::parseListing(listing);
  TEST_CHECK(members.size() == 7);
  TEST_CHECK(members[0].isDir);
  TEST_CHECK(!members[1].isDir);

  // Root children: synthesized directories plus top-level files.
  auto root = ArchiveBrowser::childrenOf(members, "");
  TEST_CHECK(root.size() == 4); // docs, src, README.md, empty
  auto findChild = [](const std::vector<ArchiveMember>& v, const std::string& path) {
    for (const auto& m : v) {
      if (m.path == path)
        return m;
    }
    return ArchiveMember{};
  };
  TEST_CHECK(findChild(root, "docs").isDir);
  TEST_CHECK(findChild(root, "src").isDir);
  TEST_CHECK(findChild(root, "empty").isDir);
  TEST_CHECK(!findChild(root, "README.md").isDir);

  // Second level and beyond.
  auto docs = ArchiveBrowser::childrenOf(members, "docs");
  TEST_CHECK(docs.size() == 2); // readme.txt, guides
  TEST_CHECK(findChild(docs, "docs/guides").isDir);
  TEST_CHECK(!findChild(docs, "docs/readme.txt").isDir);
  auto guides = ArchiveBrowser::childrenOf(members, "docs/guides");
  TEST_CHECK(guides.size() == 1 && guides[0].path == "docs/guides/setup.md");

  TEST_CHECK(ArchiveBrowser::childrenOf(members, "missing").empty());

  // Prefix navigation helpers.
  TEST_CHECK(ArchiveBrowser::joinPrefix("", "a") == "a");
  TEST_CHECK(ArchiveBrowser::joinPrefix("a", "b") == "a/b");
  TEST_CHECK(ArchiveBrowser::parentPrefix("a/b/c") == "a/b");
  TEST_CHECK(ArchiveBrowser::parentPrefix("a") == "");
  TEST_CHECK(ArchiveBrowser::parentPrefix("") == "");

  // 7z long listing rows carry sizes and directory flags.
  const std::string sevenZ =
      "2026-01-01 10:00:00 D....            0            0  docs\n"
      "2026-01-01 10:00:01 ....A         1234          567  docs/a.txt\n";
  auto z = ArchiveBrowser::parseListing(sevenZ);
  TEST_CHECK(z.size() == 2);
  TEST_CHECK(z[0].isDir && z[0].path == "docs");
  TEST_CHECK(!z[1].isDir && z[1].path == "docs/a.txt" && z[1].size == 1234);
}

static void testArchivePathSafety() {
  TEST_CHECK(ArchiveBrowser::isSafeMemberPath("docs/a.txt"));
  TEST_CHECK(ArchiveBrowser::isSafeMemberPath("a/b/c.png"));
  TEST_CHECK(ArchiveBrowser::isSafeMemberPath("dir/*"));
  TEST_CHECK(!ArchiveBrowser::isSafeMemberPath("/etc/passwd"));
  TEST_CHECK(!ArchiveBrowser::isSafeMemberPath("../escape.txt"));
  TEST_CHECK(!ArchiveBrowser::isSafeMemberPath("a/../../escape.txt"));
  TEST_CHECK(!ArchiveBrowser::isSafeMemberPath("..\\escape.txt")); // backslash traversal too
  TEST_CHECK(!ArchiveBrowser::isSafeMemberPath("C:/windows/system32.dll"));
  TEST_CHECK(!ArchiveBrowser::isSafeMemberPath(""));
}

static void testArchiveCommands() {
  const fs::path archive = "/tmp/demo archive.zip";
  const std::string quoted = "'/tmp/demo archive.zip'";

  std::string list = ArchiveBrowser::listCommand(archive);
  TEST_CHECK(!list.empty());
  TEST_CHECK(list.find(quoted) != std::string::npos);

  std::string preview = ArchiveBrowser::previewCommand(archive, "docs/a.txt");
  TEST_CHECK(preview.find("'docs/a.txt'") != std::string::npos);

  std::string extract = ArchiveBrowser::extractCommand(archive, "/tmp/out", {"docs/a.txt"});
  TEST_CHECK(extract.find("'/tmp/out'") != std::string::npos);
  TEST_CHECK(extract.find("'docs/a.txt'") != std::string::npos);

  // Unsafe members are filtered out; if all are unsafe, nothing runs.
  std::string mixed = ArchiveBrowser::extractCommand(archive, "/tmp/out", {"../evil", "ok.txt"});
  TEST_CHECK(mixed.find("evil") == std::string::npos);
  TEST_CHECK(mixed.find("ok.txt") != std::string::npos);
  TEST_CHECK(ArchiveBrowser::extractCommand(archive, "/tmp/out", {"../evil"}).empty());

  // Whole-archive extraction takes no member arguments.
  std::string all = ArchiveBrowser::extractCommand(archive, "/tmp/out", {});
  TEST_CHECK(all.find("ok.txt") == std::string::npos);
  TEST_CHECK(all.find("'/tmp/out'") != std::string::npos);
}

static void testMacroExpansionSafety() {
  // Simple substitution stays quoted.
  TEST_CHECK(expandMacroCommand("nvim $f", "/tmp/a.txt", {}) == "nvim '/tmp/a.txt'");

  // Filenames must not be able to break out of the command.
  std::string hostile = "/tmp/$(touch pwned) `id` \"quoted\" it's.txt";
  std::string expanded = expandMacroCommand("run $f", hostile, {});
  TEST_CHECK(expanded.find("$(touch pwned)") != std::string::npos); // inert, single-quoted
  TEST_CHECK(expanded == "run '/tmp/$(touch pwned) `id` \"quoted\" it'\\''s.txt'");

  // Selection expansion uses the same quoting and falls back to the current file.
  std::vector<fs::path> sel = {"/tmp/one two.txt", "/tmp/three.txt"};
  std::string multi = expandMacroCommand("cp $s /dest", "/tmp/a.txt", sel);
  TEST_CHECK(multi == "cp '/tmp/one two.txt' '/tmp/three.txt' /dest");
  TEST_CHECK(expandMacroCommand("cp $s /dest", "/tmp/a.txt", {}) == "cp '/tmp/a.txt' /dest");

  // Both placeholders can appear in one command.
  TEST_CHECK(expandMacroCommand("diff $f $f", "/x", {}) == "diff '/x' '/x'");
}

static void testExitStatusDecoding() {
  TEST_CHECK(decodeSystemExitStatus(0) == 0);
  TEST_CHECK(decodeSystemExitStatus(256) == 1);   // exit(1) as returned by system()
  TEST_CHECK(decodeSystemExitStatus(512) == 2);
  TEST_CHECK(decodeSystemExitStatus(9) == 137);   // killed by SIGKILL -> 128 + 9
  TEST_CHECK(decodeSystemExitStatus(-1) == -1);
}

static void testOpenWithDesktopParsing() {
  const std::string desktop =
      "# comment\n"
      "[Desktop Entry]\n"
      "Type=Application\n"
      "Name=Plain Editor\n"
      "Name[en_GB]=British Editor\n"
      "GenericName=Text Editor\n"
      "Exec=editor --new-window \"%F\"\n"
      "Icon=editor-icon\n"
      "Path=/tmp\n"
      "Terminal=true\n"
      "NoDisplay=true\n"
      "MimeType=text/plain;text/x-c++src;\n"
      "[Desktop Action Other]\n"
      "Exec=must-not-override\n";
  auto app = parseDesktopApplication(desktop, "editor.desktop", "en_GB.UTF-8", "/tmp/editor.desktop");
  TEST_CHECK(app.has_value());
  TEST_CHECK(app->name == "British Editor");
  TEST_CHECK(app->genericName == "Text Editor");
  TEST_CHECK(app->exec == "editor --new-window \"%F\"");
  TEST_CHECK(app->icon == "editor-icon");
  TEST_CHECK(app->workingDirectory == "/tmp");
  TEST_CHECK(app->terminal && app->noDisplay);
  TEST_CHECK(app->desktopFile == "/tmp/editor.desktop");

  auto fallback = parseDesktopApplication(desktop, "editor.desktop", "en_US.UTF-8");
  TEST_CHECK(fallback && fallback->name == "Plain Editor");
  TEST_CHECK(!parseDesktopApplication("[Desktop Entry]\nType=Link\nExec=x\n", "link.desktop"));
  TEST_CHECK(!parseDesktopApplication("[Desktop Entry]\nType=Application\nHidden=true\nExec=x\n",
                                      "hidden.desktop"));
  TEST_CHECK(!parseDesktopApplication("[Desktop Entry]\nType=Application\nName=No Exec\n",
                                      "invalid.desktop"));
}

static void testOpenWithAssociations() {
  const fs::path root = fs::temp_directory_path() / "fyzenor_open_with_tests";
  fs::remove_all(root);
  const fs::path user = root / "user";
  const fs::path system = root / "system";
  fs::create_directories(user);
  fs::create_directories(system);

  auto writeDesktop = [](const fs::path& dir, const std::string& id, const std::string& name,
                         const std::string& extra = "") {
    std::ofstream out(dir / id);
    out << "[Desktop Entry]\nType=Application\nName=" << name << "\nExec=viewer %F\n" << extra;
  };
  writeDesktop(user, "default.desktop", "Default Editor", "NoDisplay=true\nMimeType=text/plain;\n");
  writeDesktop(user, "added.desktop", "Added Editor", "NoDisplay=true\n");
  writeDesktop(user, "alpha.desktop", "Alpha Viewer", "MimeType=text/*;\n");
  writeDesktop(user, "removed.desktop", "Removed Viewer", "MimeType=text/plain;\n");
  writeDesktop(user, "nodisplay.desktop", "Invisible Viewer", "NoDisplay=true\nMimeType=text/plain;\n");
  writeDesktop(user, "missing.desktop", "Missing Viewer",
               "TryExec=/definitely/missing/fyzenor-open-with\nMimeType=text/plain;\n");
  writeDesktop(user, "duplicate.desktop", "User Copy", "MimeType=text/plain;\n");
  writeDesktop(system, "duplicate.desktop", "System Copy", "MimeType=text/plain;\n");
  writeDesktop(system, "low-default.desktop", "Low Default", "MimeType=text/plain;\n");
  writeDesktop(system, "hidden.desktop", "Hidden Viewer", "Hidden=true\nMimeType=text/plain;\n");

  const fs::path high = root / "high-mimeapps.list";
  const fs::path low = root / "low-mimeapps.list";
  std::ofstream(high) << "[Default Applications]\n"
                      << "text/plain=absent.desktop;default.desktop;low-default.desktop\n"
                      << "[Added Associations]\n"
                      << "text/plain=added.desktop;default.desktop;\n"
                      << "[Removed Associations]\n"
                      << "text/plain=removed.desktop;\n";
  std::ofstream(low) << "[Default Applications]\ntext/plain=low-default.desktop\n";

  OpenWithEnvironment environment;
  environment.applicationDirs = {user, system};
  environment.mimeAppsFiles = {high, low};
  environment.locale = "en_US.UTF-8";
  auto apps = discoverOpenWithApplications("text/plain", environment);

  TEST_CHECK(apps.size() == 5);
  TEST_CHECK(apps[0].id == "default.desktop" && apps[0].isDefault);
  TEST_CHECK(apps[1].id == "added.desktop" && !apps[1].isDefault);
  TEST_CHECK(apps[2].id == "alpha.desktop");
  TEST_CHECK(apps[3].id == "low-default.desktop" && !apps[3].isDefault);
  TEST_CHECK(apps[4].id == "duplicate.desktop" && apps[4].name == "User Copy");
  for (const auto& app : apps) {
    TEST_CHECK(app.id != "removed.desktop");
    TEST_CHECK(app.id != "nodisplay.desktop");
    TEST_CHECK(app.id != "missing.desktop");
    TEST_CHECK(app.id != "hidden.desktop");
  }
  TEST_CHECK(discoverOpenWithApplications("not-a-mime", environment).empty());
  fs::remove_all(root);
}

static void testOpenWithCommandExpansion() {
  OpenWithApplication app;
  app.id = "viewer.desktop";
  app.name = "Viewer";
  app.icon = "viewer icon";
  app.desktopFile = "/tmp/viewer.desktop";
  app.exec = "viewer --title \"Hello World\" %F";
  const std::vector<fs::path> paths = {"/tmp/a b.txt", "/tmp/$(touch PWNED) `id`.txt"};
  auto commands = buildOpenWithCommands(app, paths);
  TEST_CHECK(commands.size() == 1);
  TEST_CHECK(commands[0].find("'Hello World'") != std::string::npos);
  TEST_CHECK(commands[0].find("'/tmp/a b.txt'") != std::string::npos);
  TEST_CHECK(commands[0].find("'/tmp/$(touch PWNED) `id`.txt'") != std::string::npos);
  TEST_CHECK(commands[0].find("viewer --title") == std::string::npos); // every token is quoted

  app.exec = "viewer %f";
  commands = buildOpenWithCommands(app, paths);
  TEST_CHECK(commands.size() == 2);
  TEST_CHECK(commands[0].find("'/tmp/a b.txt'") != std::string::npos);
  TEST_CHECK(commands[1].find("'/tmp/$(touch PWNED) `id`.txt'") != std::string::npos);

  app.exec = "browser %u";
  commands = buildOpenWithCommands(app, {"/tmp/a b#100%.txt"});
  TEST_CHECK(commands.size() == 1);
  TEST_CHECK(commands[0].find("'file:///tmp/a%20b%23100%25.txt'") != std::string::npos);

  app.exec = "viewer --all";
  commands = buildOpenWithCommands(app, paths);
  TEST_CHECK(commands.size() == 1);
  TEST_CHECK(commands[0].find("'/tmp/a b.txt'") != std::string::npos);

  app.exec = "viewer %i %c %k %d %% %F";
  commands = buildOpenWithCommands(app, {"/tmp/a.txt"});
  TEST_CHECK(commands.size() == 1);
  TEST_CHECK(commands[0].find("'--icon' 'viewer icon'") != std::string::npos);
  TEST_CHECK(commands[0].find("'Viewer' '/tmp/viewer.desktop' '%' '/tmp/a.txt'") !=
             std::string::npos);

  app.exec = "viewer \"unterminated %f";
  TEST_CHECK(buildOpenWithCommands(app, paths).empty());
  app.exec = "viewer %f";
  app.workingDirectory = "/tmp/work dir";
  commands = buildOpenWithCommands(app, {"/tmp/a.txt"});
  TEST_CHECK(commands.size() == 1);
  TEST_CHECK(commands[0].rfind("( cd '/tmp/work dir' && ", 0) == 0);
  commands = buildOpenWithCommands(app, {"relative file.txt"});
  TEST_CHECK(commands.size() == 1);
  TEST_CHECK(commands[0].find(escapeShellArg(fs::absolute("relative file.txt").string())) !=
             std::string::npos);
  TEST_CHECK(buildOpenWithCommands(app, {}).empty());

  std::string error;
  TEST_CHECK(!setOpenWithDefault("invalid", "viewer.desktop", &error) && !error.empty());
  TEST_CHECK(!setOpenWithDefault("text/plain", "../viewer.desktop", &error));
}

static void testTextViewerLayout() {
  const std::vector<std::string> lines = {"abcdef", "héllo", "", "\033[31mabcdef\033[0m"};
  auto rows = buildTextViewerRows(lines, 3, true);
  TEST_CHECK(rows.size() == 7);
  TEST_CHECK(rows[0].text == "abc" && rows[0].sourceLine == 0 && !rows[0].continuation);
  TEST_CHECK(rows[1].text == "def" && rows[1].sourceLine == 0 && rows[1].continuation);
  TEST_CHECK(rows[2].text == "hél" && rows[2].sourceLine == 1);
  TEST_CHECK(rows[3].text == "lo" && rows[3].continuation);
  TEST_CHECK(rows[4].text.empty() && rows[4].sourceLine == 2 && !rows[4].continuation);
  // ANSI bytes consume no visible columns and active SGR color continues.
  TEST_CHECK(rows[5].text == "\033[31mabc");
  TEST_CHECK(rows[6].text == "\033[31mdef\033[0m");
  TEST_CHECK(rows[6].sourceLine == 3 && rows[6].continuation);

  auto unwrapped = buildTextViewerRows(lines, 3, false);
  TEST_CHECK(unwrapped.size() == lines.size());
  TEST_CHECK(unwrapped[0].text == "abcdef" && !unwrapped[0].continuation);
  TEST_CHECK(buildTextViewerRows(lines, 0, true).empty());

  TEST_CHECK(clampTextViewerScroll(-5, 100, 20) == 0);
  TEST_CHECK(clampTextViewerScroll(50, 100, 20) == 50);
  TEST_CHECK(clampTextViewerScroll(99, 100, 20) == 80);
  TEST_CHECK(clampTextViewerScroll(5, 10, 20) == 0);
  TEST_CHECK(clampTextViewerScroll(5, 0, 20) == 0);
  TEST_CHECK(clampTextViewerScroll(5, 100, 0) == 0);
  TEST_CHECK(decimalDigits(0) == 1);
  TEST_CHECK(decimalDigits(9) == 1);
  TEST_CHECK(decimalDigits(10) == 2);
  TEST_CHECK(decimalDigits(10000) == 5);
}

int main() {
  testUtf8AndTruncation();
  testShellEscapeAndFuzzyAndUrl();
  testFormatSizeAndFileTypes();
  testImageHeaderParsing();
  testCacheAndTrashPathsAndGridLayout();
  testShellInitScripts();
  testNerdFontIconsAndDescriptions();
  testPreviewClassificationAndConfigSync();
  testUndoRedoRename();
  testUndoRedoBulkRenameSwap();
  testUndoRedoMoveAcrossDirectories();
  testUndoRedoCopyUsesTrash();
  testUndoRedoDirectoryTree();
  testUndoHistoryStackRules();
  testFrecencyScoring();
  testFrecencyMatching();
  testFrecencyLocalStore();
  testFrecencyAging();
  testGitStatusParsing();
  testArchiveParsingAndNavigation();
  testArchivePathSafety();
  testArchiveCommands();
  testMacroExpansionSafety();
  testExitStatusDecoding();
  testOpenWithDesktopParsing();
  testOpenWithAssociations();
  testOpenWithCommandExpansion();
  testTextViewerLayout();
  std::cout << "All fyzenor unit tests passed!" << std::endl;
  return 0;
}
