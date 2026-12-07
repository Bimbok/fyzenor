#include "file_manager.h"
#include "utils.h"
#include "file_entry.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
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
    TEST_CHECK(gl.inspH >= 2);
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

int main() {
  testUtf8AndTruncation();
  testShellEscapeAndFuzzyAndUrl();
  testFormatSizeAndFileTypes();
  testImageHeaderParsing();
  testCacheAndTrashPathsAndGridLayout();
  testShellInitScripts();
  std::cout << "All fyzenor unit tests passed!" << std::endl;
  return 0;
}
