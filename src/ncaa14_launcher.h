// The launcher, shown when the executable starts with no game directory. It
// extracts a disc image, picks a game or mod, and saves those choices.

#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL_dialog.h>
#include <imgui.h>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/rex_app.h>
#include <rex/ui/image_decode.h>
#include <rex/system/xam/content_manager.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/window_sdl.h>
#include <rex/ui/imgui_drawer.h>
#include <rex/ui/immediate_drawer.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/window.h>
#include <rex/ui/window_listener.h>
#include <rex/ui/windowed_app_context.h>

#include "fonts/montserrat_black.h"
#include "fonts/montserrat_extrabold.h"
#include "fonts/montserrat_medium.h"


REXCVAR_DEFINE_BOOL(launcher, true, "UI",
                    "Show the launcher before the game starts. A --game_data_root on the command "
                    "line skips it, so scripted runs are unaffected.");
REXCVAR_DEFINE_STRING(launcher_page, "", "UI",
                      "DIAGNOSTIC. Open the launcher on this page for a capture: controls");
REXCVAR_DEFINE_BOOL(launcher_mod_prompted, false, "UI",
                    "The launcher has offered the College Football Revamped install once after the "
                    "game files were added; the offer is not repeated.");

namespace ncaa14::launcher {

// NCAA Football 14's title id, which names the content folder its packages
// install into.
constexpr uint32_t kTitleId = 0x454109B6;

// Disc image extraction. An XDVDFS directory table is a binary tree of
// variable-length entries; a subtree link of 0 or 0xFFFF means no child.
class IsoExtractor {
 public:
  static constexpr uint32_t kSector = 2048;

  struct Entry {
    std::string name;
    uint32_t sector = 0;
    uint32_t size = 0;
    bool directory = false;
  };

  bool Open(const std::filesystem::path& iso, std::string& error) {
    file_.open(iso, std::ios::binary);
    if (!file_) {
      error = "cannot open the disc image";
      return false;
    }
    static const uint64_t kPartitionOffsets[] = {0x0, 0xFD90000, 0x2080000, 0x4100000, 0x18300000};
    for (uint64_t offset : kPartitionOffsets) {
      char magic[20];
      file_.seekg(static_cast<std::streamoff>(offset + 32ull * kSector));
      file_.read(magic, sizeof(magic));
      if (file_ && std::memcmp(magic, "MICROSOFT*XBOX*MEDIA", 20) == 0) {
        partition_ = offset;
        uint8_t root[8];
        file_.read(reinterpret_cast<char*>(root), 8);
        root_sector_ = Le32(root);
        root_size_ = Le32(root + 4);
        return true;
      }
      file_.clear();
    }
    error = "not an Xbox 360 disc image (no XDVDFS descriptor found)";
    return false;
  }

  // Lists one directory table. Order follows the tree walk, which is the
  // on-disc sort order.
  std::vector<Entry> List(uint32_t sector, uint32_t size) {
    std::vector<Entry> out;
    if (size == 0 || size > (64u << 20)) return out;
    std::vector<uint8_t> table(size);
    file_.seekg(static_cast<std::streamoff>(partition_ + static_cast<uint64_t>(sector) * kSector));
    file_.read(reinterpret_cast<char*>(table.data()), size);
    if (!file_) {
      file_.clear();
      return out;
    }
    Walk(table, 0, out, 0);
    return out;
  }

  uint32_t root_sector() const { return root_sector_; }
  uint32_t root_size() const { return root_size_; }

  // Copies one file's bytes to `dst`, reporting progress through `done`.
  bool CopyFile(const Entry& e, const std::filesystem::path& dst, std::atomic<uint64_t>& done) {
    std::ofstream out(dst, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    std::vector<char> buffer(1u << 20);
    uint64_t remaining = e.size;
    file_.seekg(static_cast<std::streamoff>(partition_ + static_cast<uint64_t>(e.sector) * kSector));
    while (remaining > 0) {
      const size_t chunk = static_cast<size_t>(std::min<uint64_t>(remaining, buffer.size()));
      file_.read(buffer.data(), static_cast<std::streamsize>(chunk));
      if (!file_) return false;
      out.write(buffer.data(), static_cast<std::streamsize>(chunk));
      if (!out) return false;
      remaining -= chunk;
      done.fetch_add(chunk, std::memory_order_relaxed);
    }
    return true;
  }

 private:
  static uint32_t Le32(const uint8_t* p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
  }
  static uint16_t Le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

  void Walk(const std::vector<uint8_t>& t, uint32_t offset, std::vector<Entry>& out, int depth) {
    if (depth > 64 || offset + 14 > t.size()) return;
    if (t[offset] == 0xFF && t[offset + 1] == 0xFF) return;  // padding
    const uint16_t left = Le16(&t[offset]);
    const uint16_t right = Le16(&t[offset + 2]);
    if (left != 0 && left != 0xFFFF) Walk(t, left * 4u, out, depth + 1);
    Entry e;
    e.sector = Le32(&t[offset + 4]);
    e.size = Le32(&t[offset + 8]);
    const uint8_t attributes = t[offset + 12];
    const uint8_t name_length = t[offset + 13];
    if (offset + 14 + name_length <= t.size()) {
      e.name.assign(reinterpret_cast<const char*>(&t[offset + 14]), name_length);
      e.directory = (attributes & 0x10) != 0;
      out.push_back(e);
    }
    if (right != 0 && right != 0xFFFF) Walk(t, right * 4u, out, depth + 1);
  }

  std::ifstream file_;
  uint64_t partition_ = 0;
  uint32_t root_sector_ = 0;
  uint32_t root_size_ = 0;
};

// Runs an extraction on its own thread and exposes progress for the UI.
class ExtractionJob {
 public:
  ~ExtractionJob() {
    if (thread_.joinable()) thread_.join();
  }

  void Start(std::filesystem::path iso, std::filesystem::path out_dir) {
    iso_ = std::move(iso);
    out_dir_ = std::move(out_dir);
    running_ = true;
    thread_ = std::thread([this] { Run(); });
  }

  bool running() const { return running_.load(std::memory_order_acquire); }
  bool succeeded() const { return succeeded_.load(std::memory_order_acquire); }
  uint64_t done() const { return done_.load(std::memory_order_relaxed); }
  uint64_t total() const { return total_.load(std::memory_order_relaxed); }
  std::string message() {
    std::lock_guard<std::mutex> lock(mutex_);
    return message_;
  }
  const std::filesystem::path& out_dir() const { return out_dir_; }

 private:
  void SetMessage(std::string m) {
    std::lock_guard<std::mutex> lock(mutex_);
    message_ = std::move(m);
  }

  void Run() {
    IsoExtractor iso;
    std::string error;
    if (!iso.Open(iso_, error)) {
      SetMessage(error);
      running_ = false;
      return;
    }
    // First pass sizes the job so the bar is honest; second pass copies.
    std::vector<std::pair<IsoExtractor::Entry, std::filesystem::path>> files;
    uint64_t total = 0;
    std::function<void(uint32_t, uint32_t, const std::filesystem::path&)> gather =
        [&](uint32_t sector, uint32_t size, const std::filesystem::path& dir) {
          for (const auto& e : iso.List(sector, size)) {
            if (e.directory) {
              gather(e.sector, e.size, dir / e.name);
            } else {
              files.emplace_back(e, dir / e.name);
              total += e.size;
            }
          }
        };
    gather(iso.root_sector(), iso.root_size(), out_dir_);
    total_ = total;
    if (files.empty()) {
      SetMessage("the disc image has no files");
      running_ = false;
      return;
    }
    std::error_code ec;
    for (const auto& [e, path] : files) {
      std::filesystem::create_directories(path.parent_path(), ec);
      SetMessage("extracting " + e.name);
      if (!iso.CopyFile(e, path, done_)) {
        SetMessage("failed while writing " + path.filename().string());
        running_ = false;
        return;
      }
    }
    SetMessage(fmt::format("extracted {} files", files.size()));
    succeeded_ = true;
    running_ = false;
  }

  std::filesystem::path iso_;
  std::filesystem::path out_dir_;
  std::thread thread_;
  std::atomic<bool> running_{false};
  std::atomic<bool> succeeded_{false};
  std::atomic<uint64_t> done_{0};
  std::atomic<uint64_t> total_{0};
  std::mutex mutex_;
  std::string message_;
};

// Mod installation. A mod is replacement disc archives (qkl_*.ast) installed
// into its own game root; the stock game directory is never touched.
class InstallJob {
 public:
  ~InstallJob() {
    if (thread_.joinable()) thread_.join();
  }
  void Start(std::filesystem::path source, std::filesystem::path stock_game,
             std::filesystem::path mod_root) {
    source_ = std::move(source);
    stock_game_ = std::move(stock_game);
    mod_root_ = std::move(mod_root);
    running_ = true;
    thread_ = std::thread([this] { Run(); });
  }
  bool running() const { return running_.load(); }
  bool succeeded() const { return succeeded_.load(); }
  uint64_t done() const { return done_.load(); }
  uint64_t total() const { return total_.load(); }
  std::string message() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return message_;
  }
  const std::filesystem::path& mod_root() const { return mod_root_; }

  // The archives a folder offers, keyed by the disc file they replace.
  static std::vector<std::pair<std::filesystem::path, std::string>> Archives(
      const std::filesystem::path& source, const std::filesystem::path& stock_game) {
    std::vector<std::pair<std::filesystem::path, std::string>> found;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(source, ec)) {
      if (!entry.is_regular_file(ec)) continue;
      std::string ext = entry.path().extension().string();
      for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (ext != ".ast") continue;
      // The disc's own spelling of the name wins, whatever case the download used.
      std::string stem = entry.path().stem().string();
      for (const auto& disc : std::filesystem::directory_iterator(stock_game, ec)) {
        std::string disc_stem = disc.path().stem().string();
        std::string disc_ext = disc.path().extension().string();
        for (char& c : disc_ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        auto lower = [](std::string t) { for (char& c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return t; };
        if (disc_ext == ".ast" && lower(disc_stem) == lower(stem)) {
          found.emplace_back(entry.path(), disc.path().filename().string());
          break;
        }
      }
    }
    return found;
  }

 private:
  void SetMessage(std::string text) {
    std::lock_guard<std::mutex> lock(mutex_);
    message_ = std::move(text);
  }

  // A hard link when the volume allows (the disc and the mod on one drive),
  // else a symbolic link (the game reads through it), else a copy.
  static bool Place(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code ec;
    std::filesystem::remove(to, ec);
    ec.clear();
    std::filesystem::create_hard_link(from, to, ec);
    if (!ec) return true;
    ec.clear();
    std::filesystem::create_symlink(std::filesystem::absolute(from, ec), to, ec);
    if (!ec) return true;
    ec.clear();
    std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
    return !ec;
  }

  void Run() {
    std::error_code ec;
    const auto archives = Archives(source_, stock_game_);
    if (archives.empty()) {
      SetMessage("no replacement archives (qkl_*.ast) in that folder");
      running_ = false;
      return;
    }
    // Count first so the bar is honest.
    std::vector<std::filesystem::path> stock_files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(stock_game_, ec)) {
      if (entry.is_regular_file(ec)) stock_files.push_back(entry.path());
    }
    std::filesystem::path dlc_source;
    for (const char* name : {"dlc", "DLC"}) {
      if (std::filesystem::is_directory(source_ / name, ec)) dlc_source = source_ / name;
    }
    std::vector<std::filesystem::path> dlc_files;
    // The packages the game will see: the files at the top of dlc/. A
    // subdirectory holds alternatives for the player to choose from.
    std::vector<std::filesystem::path> dlc_packages;
    if (!dlc_source.empty()) {
      for (const auto& entry : std::filesystem::recursive_directory_iterator(dlc_source, ec)) {
        if (entry.is_regular_file(ec)) dlc_files.push_back(entry.path());
      }
      for (const auto& entry : std::filesystem::directory_iterator(dlc_source, ec)) {
        if (entry.is_regular_file(ec)) dlc_packages.push_back(entry.path());
      }
      std::sort(dlc_packages.begin(), dlc_packages.end());
    }
    total_ = stock_files.size() + archives.size() + dlc_files.size() + dlc_packages.size();

    const std::filesystem::path game = mod_root_ / "game";
    std::filesystem::create_directories(game, ec);
    std::filesystem::create_directories(mod_root_ / "userdata", ec);
    for (const auto& file : stock_files) {
      const std::filesystem::path relative = std::filesystem::relative(file, stock_game_, ec);
      const std::filesystem::path target = game / relative;
      std::filesystem::create_directories(target.parent_path(), ec);
      SetMessage("linking " + relative.filename().string());
      if (!Place(file, target)) {
        SetMessage("could not place " + relative.string());
        running_ = false;
        return;
      }
      ++done_;
    }
    for (const auto& [from, disc_name] : archives) {
      SetMessage("installing " + disc_name);
      if (!Place(from, game / disc_name)) {
        SetMessage("could not install " + disc_name);
        running_ = false;
        return;
      }
      ++done_;
    }
    if (!dlc_files.empty()) {
      const std::filesystem::path dlc = mod_root_ / "dlc";
      for (const auto& file : dlc_files) {
        const std::filesystem::path relative = std::filesystem::relative(file, dlc_source, ec);
        const std::filesystem::path target = dlc / relative;
        std::filesystem::create_directories(target.parent_path(), ec);
        SetMessage("adding " + relative.filename().string());
        if (!Place(file, target)) {
          SetMessage("could not add " + relative.string());
          running_ = false;
          return;
        }
        ++done_;
      }
      // Lay the packages down in the mod's user data here on the worker, so
      // PLAY does not have to extract them on the UI thread.
      for (const auto& package : dlc_packages) {
        const std::string name = package.filename().string();
        SetMessage("installing content " + name);
        using rex::X_RESULT;
        const X_RESULT result = rex::system::xam::ContentManager::InstallPackage(
            mod_root_ / "userdata", kTitleId, dlc / package.filename());
        if (result != X_ERROR_SUCCESS) {
          SetMessage(fmt::format("could not install content {} ({:08X})", name, uint32_t(result)));
          running_ = false;
          return;
        }
        ++done_;
      }
    }
    SetMessage(fmt::format("installed: {} archives{}", archives.size(),
                           dlc_packages.empty() ? "" : fmt::format(", {} content packages", dlc_packages.size())));
    succeeded_ = true;
    running_ = false;
  }

  std::filesystem::path source_;
  std::filesystem::path stock_game_;
  std::filesystem::path mod_root_;
  std::thread thread_;
  std::atomic<bool> running_{false};
  std::atomic<bool> succeeded_{false};
  std::atomic<uint64_t> done_{0};
  std::atomic<uint64_t> total_{0};
  mutable std::mutex mutex_;
  std::string message_;
};

// Fonts. The atlas is baked once at start-up, so each role gets three sizes.
// ImGui lays out in logical units; glyphs are baked at physical size.
struct Fonts {
  static constexpr int kTiers = 3;
  // Body size per tier; every other size and every layout dimension is a
  // multiple of it.
  static constexpr float kBody[kTiers] = {20.0f, 30.0f, 40.0f};
  static constexpr float kWordmarkRatio = 2.2f;
  static constexpr float kValueRatio = 2.0f;
  static constexpr float kLabelRatio = 1.0f;
  static constexpr float kLightRatio = 0.85f;
  static constexpr float kButtonRatio = 0.8f;
  // The first-run pages add the statement and yard-number sizes of the
  // heaviest weight, a reading size, and the action-block size.
  static constexpr float kDisplayRatio = 4.0f;
  static constexpr float kRulerRatio = 1.8f;
  static constexpr float kProseRatio = 1.6f;
  static constexpr float kActionRatio = 1.45f;
  static constexpr float kBigRatio = 3.2f;

  ImFont* wordmark[kTiers] = {};  // Black, the title when the disc's logo is not available
  ImFont* value[kTiers] = {};     // ExtraBold, a tile's big value
  ImFont* label[kTiers] = {};     // ExtraBold, a tile's name
  ImFont* light[kTiers] = {};     // Medium, secondary lines and paths
  ImFont* button[kTiers] = {};    // ExtraBold, prompts and small buttons
  ImFont* display[kTiers] = {};   // Black, the first-run statement
  ImFont* ruler[kTiers] = {};     // Black, the yard numbers
  ImFont* prose[kTiers] = {};     // Medium at reading size, the first-run line
  ImFont* action[kTiers] = {};    // ExtraBold, the first-run action blocks
  ImFont* big[kTiers] = {};       // ExtraBold, the card values and PLAY

  void Build(ImFontAtlas* atlas, float scale) {
    dpi_scale = scale;
    ImFontConfig config;
    config.OversampleH = 2;
    config.OversampleV = 1;
    static const ImWchar kLatin[] = {0x0020, 0x00FF, 0x2190, 0x2193, 0};
    static const ImWchar kAscii[] = {0x0020, 0x007E, 0};
    for (int t = 0; t < kTiers; ++t) {
      const float fs = kBody[t] * scale;
      wordmark[t] = atlas->AddFontFromMemoryCompressedBase85TTF(
          kMontserratBlack_compressed_data_base85, fs * kWordmarkRatio, &config, kAscii);
      value[t] = atlas->AddFontFromMemoryCompressedBase85TTF(
          kMontserratExtraBold_compressed_data_base85, fs * kValueRatio, &config, kAscii);
      label[t] = atlas->AddFontFromMemoryCompressedBase85TTF(
          kMontserratExtraBold_compressed_data_base85, fs * kLabelRatio, &config, kLatin);
      light[t] = atlas->AddFontFromMemoryCompressedBase85TTF(
          kMontserratMedium_compressed_data_base85, fs * kLightRatio, &config, kLatin);
      button[t] = atlas->AddFontFromMemoryCompressedBase85TTF(
          kMontserratExtraBold_compressed_data_base85, fs * kButtonRatio, &config, kLatin);
      static const ImWchar kCaps[] = {0x0020, 0x005F, 0};
      static const ImWchar kDigits[] = {0x0030, 0x0039, 0};
      display[t] = atlas->AddFontFromMemoryCompressedBase85TTF(
          kMontserratBlack_compressed_data_base85, fs * kDisplayRatio, &config, kCaps);
      ruler[t] = atlas->AddFontFromMemoryCompressedBase85TTF(
          kMontserratBlack_compressed_data_base85, fs * kRulerRatio, &config, kDigits);
      prose[t] = atlas->AddFontFromMemoryCompressedBase85TTF(
          kMontserratMedium_compressed_data_base85, fs * kProseRatio, &config, kLatin);
      action[t] = atlas->AddFontFromMemoryCompressedBase85TTF(
          kMontserratExtraBold_compressed_data_base85, fs * kActionRatio, &config, kLatin);
      big[t] = atlas->AddFontFromMemoryCompressedBase85TTF(
          kMontserratExtraBold_compressed_data_base85, fs * kBigRatio, &config, kAscii);
    }
  }
  static int TierFor(float display_height) {
    return display_height < 1000.0f ? 0 : display_height < 1600.0f ? 1 : 2;
  }
  // The smallest bake that is not smaller than the wanted body size.
  static int TierForSize(float body) {
    for (int t = 0; t < kTiers; ++t) {
      if (body <= kBody[t] + 0.01f) return t;
    }
    return kTiers - 1;
  }
  bool built() const { return wordmark[0] != nullptr; }
  // Physical pixels per logical unit, as the drawer scales draw data.
  float dpi_scale = 1.0f;
};
inline Fonts g_fonts;

// For ReXApp::OnConfigureFonts. The launcher's faces are only worth the atlas
// space when the launcher will actually be shown.
inline void ConfigureFonts(ImFontAtlas* atlas, float dpi_scale) {
  g_fonts.Build(atlas, dpi_scale);
  REXLOG_INFO("[launcher] fonts baked for display scale {:.2f}", dpi_scale);
}

// Key art. The disc's "nxeart" package is an STFS container of JPEGs in 4 KiB
// blocks; it is scanned for block-aligned images rather than parsed.
class KeyArt {
 public:
  static constexpr uint32_t kBlock = 4096;

  // A decoded image and the texture made from it.
  struct Image {
    std::unique_ptr<rex::ui::ImmediateTexture> texture;
    int width = 0;
    int height = 0;
    explicit operator bool() const { return texture != nullptr; }
  };

  // Loads the key art and, from the disc package, the logo cut from the box art.
  bool Load(const std::filesystem::path& source, rex::ui::ImmediateDrawer* drawer) {
    Reset();
    if (!drawer) return false;
    std::ifstream in(source, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<Decoded> images;
    const std::string ext = source.extension().string();
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg") {
      Decoded d;
      d.rgba = rex::ui::DecodeImageRGBA(file.data(), file.size(), d.width, d.height);
      if (!d.rgba.empty()) images.push_back(std::move(d));
    } else {
      images = PackageJpegs(file);
    }
    if (images.empty()) {
      REXLOG_WARN("[launcher] no usable image in '{}'", source.string());
      return false;
    }
    std::sort(images.begin(), images.end(), [](const Decoded& a, const Decoded& b) {
      return static_cast<int64_t>(a.width) * a.height > static_cast<int64_t>(b.width) * b.height;
    });
    art_ = Upload(drawer, images[0]);
    if (images.size() > 1) logo_ = Upload(drawer, CutLogo(images[1]));
    REXLOG_INFO("[launcher] key art {}x{}{} from '{}'", images[0].width, images[0].height,
                logo_ ? fmt::format(", logo cut from the {}x{} box art", images[1].width, images[1].height)
                      : "",
                source.string());
    return static_cast<bool>(art_);
  }
  void Reset() {
    art_ = Image();
    logo_ = Image();
  }
  const Image& art() const { return art_; }
  const Image& logo() const { return logo_; }

 private:
  struct Decoded {
    std::vector<uint8_t> rgba;
    int width = 0;
    int height = 0;
  };

  // Cuts the logo from the box art: dark and red pixels form the ink, and an
  // opening removes the keylines, strokes and shadows around the letters.
  static Decoded CutLogo(const Decoded& cover) {
    const auto fx = [&](float f) { return static_cast<int>(cover.width * f + 0.5f); };
    const auto fy = [&](float f) { return static_cast<int>(cover.height * f + 0.5f); };
    const int x0 = fx(0.0571f), x1 = fx(0.6714f), y0 = fy(0.4781f), y1 = fy(0.6906f);
    const int line1_bottom = fy(0.5969f);
    const int line1_left = fx(0.2167f), line1_right = fx(0.5095f);
    Decoded logo;
    logo.width = x1 - x0;
    logo.height = y1 - y0;
    const int w = logo.width, h = logo.height;
    const auto pixel = [&](int x, int y) { return &cover.rgba[(static_cast<size_t>(y) * cover.width + x) * 4]; };

    std::vector<uint8_t> ink(static_cast<size_t>(w) * h, 0);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const int cx = x + x0, cy = y + y0;
        if (cy < line1_bottom && (cx < line1_left || cx > line1_right)) continue;
        const uint8_t* p = pixel(cx, cy);
        const float lum = (0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) / 255.0f;
        const bool red = p[0] > 120 && p[0] > p[1] + 50 && p[0] > p[2] + 50;
        ink[static_cast<size_t>(y) * w + x] = (lum < 0.5f || red) ? 1 : 0;
      }
    }
    // Opening: erode then dilate by the same radius.
    const auto morph = [&](const std::vector<uint8_t>& in, int radius, bool erode) {
      std::vector<uint8_t> out(in.size(), 0);
      for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
          bool value = erode;
          for (int dy = -radius; dy <= radius && value == erode; ++dy) {
            for (int dx = -radius; dx <= radius; ++dx) {
              const int xx = x + dx, yy = y + dy;
              const bool set = xx >= 0 && xx < w && yy >= 0 && yy < h && in[static_cast<size_t>(yy) * w + xx];
              if (erode ? !set : set) {
                value = !erode;
                break;
              }
            }
          }
          out[static_cast<size_t>(y) * w + x] = value ? 1 : 0;
        }
      }
      return out;
    };
    const std::vector<uint8_t> fill = morph(morph(ink, 2, true), 2, false);
    const std::vector<uint8_t> edge = morph(fill, 1, false);

    // The one-pixel rim outside the fill takes the source pixel's own darkness,
    // so the edge is the letter's, not a flat grey ring.
    logo.rgba.resize(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const size_t i = static_cast<size_t>(y) * w + x;
        const uint8_t* src = pixel(x + x0, y + y0);
        uint8_t* dst = &logo.rgba[i * 4];
        dst[0] = src[0];
        dst[1] = src[1];
        dst[2] = src[2];
        const float lum = (0.299f * src[0] + 0.587f * src[1] + 0.114f * src[2]) / 255.0f;
        const bool red = src[0] > 120 && src[0] > src[1] + 50 && src[0] > src[2] + 50;
        const float dark = std::clamp((0.62f - lum) / 0.28f, 0.0f, 1.0f);
        dst[3] = (fill[i] || red) ? 255 : edge[i] ? static_cast<uint8_t>(dark * 255.0f + 0.5f) : 0;
      }
    }
    return logo;
  }

  static Image Upload(rex::ui::ImmediateDrawer* drawer, const Decoded& d) {
    Image image;
    image.texture = drawer->CreateTexture(static_cast<uint32_t>(d.width),
                                          static_cast<uint32_t>(d.height),
                                          rex::ui::ImmediateTextureFilter::kLinear, false,
                                          d.rgba.data());
    image.width = d.width;
    image.height = d.height;
    return image;
  }

  // Every decodable JPEG stored at a block boundary in the package. Start of
  // image followed by any marker: the art carries Exif, not JFIF.
  static std::vector<Decoded> PackageJpegs(const std::vector<uint8_t>& file) {
    static const uint8_t kSoi[] = {0xFF, 0xD8, 0xFF};
    static const uint8_t kEoi[] = {0xFF, 0xD9};
    std::vector<size_t> starts;
    for (size_t offset = 0; offset + sizeof(kSoi) <= file.size(); offset += kBlock) {
      if (std::memcmp(file.data() + offset, kSoi, sizeof(kSoi)) == 0) {
        starts.push_back(offset);
      }
    }
    std::vector<Decoded> images;
    for (size_t i = 0; i < starts.size(); ++i) {
      const size_t begin = starts[i];
      const size_t limit = i + 1 < starts.size() ? starts[i + 1] : file.size();
      // Embedded thumbnails end with the same marker, so take the last one.
      size_t end = limit;
      while (end >= begin + 2) {
        if (file[end - 2] == kEoi[0] && file[end - 1] == kEoi[1]) break;
        --end;
      }
      if (end < begin + 2) continue;
      Decoded d;
      d.rgba = rex::ui::DecodeImageRGBA(file.data() + begin, end - begin, d.width, d.height);
      if (!d.rgba.empty() && d.width >= 64 && d.height >= 64) images.push_back(std::move(d));
    }
    return images;
  }

  Image art_;
  Image logo_;
};

// The launcher is a desktop window and must not come up fullscreen; the
// fullscreen choice belongs to the game and is applied at PLAY.
inline bool& GameFullscreen() {
  static bool value = true;
  return value;
}
inline void PrepareWindow() {
  GameFullscreen() = rex::cvar::Query<bool>("fullscreen");
  rex::cvar::SetFlagByName("fullscreen", "false");
}

// The dialog itself.
class LauncherDialog final : public rex::ui::ImGuiDialog,
                             public rex::ui::WindowListener,
                             public rex::ui::WindowInputListener {
 public:
  LauncherDialog(rex::ui::ImGuiDrawer* drawer, rex::ui::ImmediateDrawer* immediate_drawer,
                 rex::ui::WindowedAppContext& app_context, rex::ui::Window* window,
                 rex::PathConfig defaults, std::function<void(rex::PathConfig)> resume)
      : ImGuiDialog(drawer),
        immediate_drawer_(immediate_drawer),
        app_context_(app_context),
        window_(window),
        defaults_(std::move(defaults)),
        resume_(std::move(resume)) {
    std::snprintf(game_dir_, sizeof(game_dir_), "%s", defaults_.game_data_root.string().c_str());
    scale_index_ = std::clamp(rex::cvar::Query<int32_t>("draw_resolution_scale_x"), 1, kScaleCount) - 1;
    fullscreen_ = GameFullscreen();
    mod_prompted_ = rex::cvar::Query<bool>("launcher_mod_prompted");
    if (rex::cvar::Query<std::string>("launcher_page") == "controls") controls_page_ = true;
    ScanMods();
    // The step diagram is the setup's story: it stays on the main page only in
    // the session that came through setup, never on a later launch.
    setup_session_ = !IsGameDir(game_dir_) || (mods_.empty() && !mod_prompted_);
    // A disc image or game folder may be dropped on the window. Key events
    // arrive before the overlay drawer's so a captured key does not act twice.
    if (window_) {
      window_->AddListener(this);
      window_->AddInputListener(this, kInputZOrder);
    }
    // The runtime's input driver owns the pads once the game runs; until
    // then the launcher polls SDL itself, and gives the subsystem back before
    // the runtime starts so the driver enumerates the pads afresh.
    pad_.subsystem = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    if (!pad_.subsystem) REXLOG_WARN("[launcher] no gamepad subsystem: {}", SDL_GetError());
  }

  ~LauncherDialog() override {
    ReleasePad();
    if (window_) {
      window_->RemoveInputListener(this);
      window_->RemoveListener(this);
    }
  }

  // The game directory the runtime reads: an extracted disc with default.xex at its top.
  static bool IsGameDir(const std::filesystem::path& dir) {
    std::error_code ec;
    return !dir.empty() && std::filesystem::is_regular_file(dir / "default.xex", ec);
  }

 protected:
  void OnDraw(ImGuiIO& io) override {
    PollDialogs();
    EnsureArt();
    PollPad();
    // PLAY draws one more frame, reading LOADING, before launching: the launch
    // blocks this thread until the runtime is up.
    if (launching_ && launch_frames_++ > 0) {
      LaunchNow();
      return;
    }

    const ImVec2 size = io.DisplaySize;
    // The body size follows the window in both dimensions; the tier is the
    // nearest bake at or above it, so glyphs are only ever drawn smaller.
    const float wanted = std::clamp(std::min(size.y / 45.0f, size.x / 80.0f), 10.0f, Fonts::kBody[Fonts::kTiers - 1]);
    const int tier = Fonts::TierForSize(wanted);
    const bool fonts = g_fonts.built();
    ImFont* fallback = ImGui::GetFont();
    Type type;
    type.wordmark = fonts ? g_fonts.wordmark[tier] : fallback;
    type.value = fonts ? g_fonts.value[tier] : fallback;
    type.label = fonts ? g_fonts.label[tier] : fallback;
    type.light = fonts ? g_fonts.light[tier] : fallback;
    type.button = fonts ? g_fonts.button[tier] : fallback;
    type.display = fonts ? g_fonts.display[tier] : fallback;
    type.ruler = fonts ? g_fonts.ruler[tier] : fallback;
    type.prose = fonts ? g_fonts.prose[tier] : fallback;
    type.action = fonts ? g_fonts.action[tier] : fallback;
    type.big = fonts ? g_fonts.big[tier] : fallback;
    const float fs = fonts ? wanted : ImGui::GetFontSize();
    type.fs = fs;
    type.scale = fonts ? g_fonts.dpi_scale : 1.0f;

    const bool busy = (extraction_ && extraction_->running()) || (install_ && install_->running());
    const bool game_ok = IsGameDir(game_dir_);
    // Right after the game files arrive, the mod is offered once.
    const bool mod_step = game_ok && mods_.empty() && !mod_prompted_;
    if (!game_ok || mod_step) {
      DrawPlaybookGround(ImGui::GetBackgroundDrawList(), type, size, mod_step);
    } else if (controls_page_) {
      DrawSheetGround(ImGui::GetBackgroundDrawList(), type, size);
    } else {
      DrawBackground(io, type);
    }

    // One window covering the display; everything in it is drawn by hand and
    // hit-tested with invisible buttons, in the manner of the title's menus.
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                   ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::Begin("##launcher", nullptr, flags)) {
      ImDrawList* dl = ImGui::GetWindowDrawList();
      if (!game_ok || mod_step) {
        DrawFirstRun(dl, type, size, busy, mod_step);
        ImGui::End();
        ImGui::PopStyleVar(3);
        return;
      }
      if (controls_page_) {
        DrawControls(dl, type, size);
        ImGui::End();
        ImGui::PopStyleVar(3);
        return;
      }

      // Keyboard, as on the console: left and right change the focused tile's
      // value, up and down move between tiles.
      if (!busy) {
        if (nav_.down) focus_ = (focus_ + 1) % kTileCount;
        if (nav_.up) focus_ = (focus_ + kTileCount - 1) % kTileCount;
        if (nav_.left) Step(focus_, -1);
        if (nav_.right) Step(focus_, +1);
        if (nav_.accept) {
          if (focus_ == kTileControls) {
            OpenControls();
          } else {
            Play();
          }
        }
        if (nav_.back) app_context_.QuitFromUIThread();
        if (ImGui::IsKeyPressed(ImGuiKey_M) && mods_.empty()) BrowseModFolder();
      }

      const float margin = 3.0f * fs;
      const float bar_h = 3.0f * fs;
      DrawMainPage(dl, type, size, busy);

      // Prompt bar along the bottom: keys on the left, status on the right.
      const ImVec2 bmin(0.0f, size.y - bar_h);
      dl->AddRectFilled(bmin, size, IM_COL32(0, 0, 0, 235));
      dl->AddRectFilled(bmin, ImVec2(size.x, bmin.y + 0.1f * fs), IM_COL32(255, 255, 255, 40));
      {
        float x = margin;
        const float y = bmin.y + bar_h * 0.5f;
        x = DrawPrompt(dl, type, x, y, AcceptCap(), focus_ == kTileControls ? "CONTROLS" : "PLAY", !busy);
        x = DrawPrompt(dl, type, x, y, BackCap(), "QUIT", true);
        x = DrawPrompt(dl, type, x, y, nullptr, "CHANGE", !busy);

        // Only transient messages on the right: extraction progress, and the
        // result of an action. Nothing is shown otherwise.
        std::string status;
        ImU32 status_col = kGrey;
        bool path_like = false;
        if (install_) {
          status = install_->message();
          status_col = install_->running() ? kGold : install_->succeeded() ? kGreen : kAccentBright;
        } else if (extraction_) {
          status = extraction_->message();
          status_col = extraction_->running() ? kGold : extraction_->succeeded() ? kGreen : kAccentBright;
        } else if (!status_.empty()) {
          status = status_;
          status_col = kGold;
        }
        const float ss = fs * Fonts::kLightRatio;
        const float avail = size.x - margin - x - 1.0f * fs;
        ImVec2 st = type.light->CalcTextSizeA(ss, FLT_MAX, 0.0f, status.c_str());
        if (st.x > avail && status.size() > 8) {
          while (st.x > avail && status.size() > 4) {
            if (path_like) {
              status.erase(0, 1);
            } else {
              status.pop_back();
            }
            st = type.light->CalcTextSizeA(ss, FLT_MAX, 0.0f, (status + "...").c_str());
          }
          status = path_like ? "..." + status : status + "...";
        }
        if (!status.empty()) {
          dl->AddText(type.light, ss, ImVec2(size.x - margin - st.x, y - st.y * 0.5f), status_col, status.c_str());
        }
      }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
  }

 private:
  struct Mod {
    std::string name;
    std::filesystem::path root;
  };

  // The fonts and body size chosen for this frame's window height.
  struct Type {
    ImFont* wordmark = nullptr;
    ImFont* value = nullptr;
    ImFont* label = nullptr;
    ImFont* light = nullptr;
    ImFont* button = nullptr;
    ImFont* display = nullptr;
    ImFont* ruler = nullptr;
    ImFont* prose = nullptr;
    ImFont* action = nullptr;
    ImFont* big = nullptr;
    float fs = 20.0f;
    float scale = 1.0f;
    // Rounds a logical coordinate to a whole physical pixel, so that edges
    // drawn at it are sharp rather than split across two pixels.
    float Snap(float v) const { return std::round(v * scale) / scale; }
  };

  enum Tile { kTileMod, kTileScale, kTileFullscreen, kTileControls, kTileCount };
  // The render scale ceiling is the SDK's, seven per axis.
  static constexpr int kScaleCount = 7;

  // The title's palette: near-black tiles and strips, white type, gold for
  // the value being changed, red-orange for the one thing to press.
  static constexpr ImU32 kWhite = IM_COL32(255, 255, 255, 255);
  static constexpr ImU32 kGrey = IM_COL32(170, 170, 172, 255);
  static constexpr ImU32 kGold = IM_COL32(250, 189, 1, 255);
  static constexpr ImU32 kGreen = IM_COL32(120, 210, 110, 255);
  static constexpr ImU32 kStrip = IM_COL32(28, 28, 28, 235);
  static constexpr ImU32 kStripLight = IM_COL32(247, 247, 247, 255);
  static constexpr ImU32 kInk = IM_COL32(24, 24, 26, 255);
  static constexpr ImU32 kTile = IM_COL32(6, 6, 7, 236);
  static constexpr ImU32 kTileTop = IM_COL32(26, 26, 28, 236);
  static constexpr ImU32 kDisabled = IM_COL32(60, 60, 62, 255);
  static constexpr ImU32 kAccent = IM_COL32(217, 67, 47, 255);
  static constexpr ImU32 kAccentBright = IM_COL32(236, 92, 70, 255);
  static constexpr ImU32 kAccentDim = IM_COL32(160, 46, 32, 255);
  // The title screen's paper and pen, which the main page shares with the
  // first-run pages below the cut.
  static constexpr ImU32 kPaper = IM_COL32(242, 241, 238, 255);
  static constexpr ImU32 kCard = IM_COL32(243, 242, 239, 255);
  static constexpr ImU32 kPen = IM_COL32(22, 22, 22, 255);
  static constexpr ImU32 kPenGrey = IM_COL32(94, 92, 89, 255);
  static constexpr ImU32 kPlayEdge = IM_COL32(142, 18, 24, 255);
  // Body units from the top of the window to the sheet the cards sit on.
  static constexpr float kCutUnits = 23.4f;

  std::filesystem::path mods_root() const { return defaults_.user_data_root / "mods"; }

  static std::string Upper(std::string text) {
    for (char& c : text) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return text;
  }

  // Changes a stepper tile's value by one notch, wrapping.
  void Step(int tile, int direction) {
    switch (tile) {
      case kTileMod: {
        const int count = static_cast<int>(mods_.size()) + 1;
        mod_index_ = (mod_index_ + direction + count) % count;
        break;
      }
      case kTileScale:
        scale_index_ = (scale_index_ + direction + kScaleCount) % kScaleCount;
        break;
      case kTileFullscreen:
        fullscreen_ = !fullscreen_;
        break;
      default:
        break;
    }
  }

  // Draws an image scaled to fill the rectangle, cropping the overflow evenly.
  static void AddImageCover(ImDrawList* dl, const KeyArt::Image& image, ImVec2 rmin, ImVec2 rmax,
                            ImU32 tint) {
    const float w = rmax.x - rmin.x, h = rmax.y - rmin.y;
    const float scale = std::max(w / image.width, h / image.height);
    const float shown_w = w / (image.width * scale);
    const float shown_h = h / (image.height * scale);
    const ImVec2 uv0((1.0f - shown_w) * 0.5f, (1.0f - shown_h) * 0.5f);
    const ImVec2 uv1(uv0.x + shown_w, uv0.y + shown_h);
    dl->AddImage(reinterpret_cast<ImTextureID>(image.texture.get()), rmin, rmax, uv0, uv1, tint);
  }
  // The same, keeping the top of the image rather than its middle.
  static void AddImageCoverTop(ImDrawList* dl, const KeyArt::Image& image, ImVec2 rmin, ImVec2 rmax,
                               ImU32 tint) {
    const float w = rmax.x - rmin.x, h = rmax.y - rmin.y;
    const float scale = std::max(w / image.width, h / image.height);
    const float shown_w = w / (image.width * scale);
    const float shown_h = h / (image.height * scale);
    const ImVec2 uv0((1.0f - shown_w) * 0.5f, 0.0f);
    const ImVec2 uv1(uv0.x + shown_w, shown_h);
    dl->AddImage(reinterpret_cast<ImTextureID>(image.texture.get()), rmin, rmax, uv0, uv1, tint);
  }

  // Text with letter spacing, as the title sets its small labels.
  static float TrackedWidth(ImFont* font, float px, const char* text, float tracking) {
    float w = 0.0f;
    for (const char* c = text; *c; ++c) w += font->CalcTextSizeA(px, FLT_MAX, 0.0f, c, c + 1).x + tracking * px;
    return w - tracking * px;
  }
  static void AddTextTracked(ImDrawList* dl, ImFont* font, float px, ImVec2 pos, ImU32 col, const char* text,
                             float tracking) {
    for (const char* c = text; *c; ++c) {
      dl->AddText(font, px, pos, col, c, c + 1);
      pos.x += font->CalcTextSizeA(px, FLT_MAX, 0.0f, c, c + 1).x + tracking * px;
    }
  }

  // A card on the sheet: paper with a pen border, the value between chevrons,
  // the name at the bottom left. With focus it inverts to ink and grows past
  // its neighbours.
  void DrawTile(ImDrawList* dl, const Type& type, int tile, ImVec2 tmin, ImVec2 tmax, bool busy) {
    const float fs = type.fs;
    char id[16];
    std::snprintf(id, sizeof(id), "##tile%d", tile);
    ImGui::SetCursorScreenPos(tmin);
    // The chevrons and buttons inside the card are items of their own.
    ImGui::SetNextItemAllowOverlap();
    const bool tile_pressed = ImGui::InvisibleButton(id, ImVec2(tmax.x - tmin.x, tmax.y - tmin.y));
    const bool hot = ImGui::IsItemHovered();
    if (hot) focus_ = tile;
    if (tile == kTileControls && tile_pressed && !busy) OpenControls();
    const bool focused = focus_ == tile;

    ImVec2 cmin = tmin, cmax = tmax;
    if (focused) {
      cmin = ImVec2(type.Snap(tmin.x - 0.3f * fs), type.Snap(tmin.y - 0.8f * fs));
      cmax = ImVec2(type.Snap(tmax.x + 0.3f * fs), type.Snap(tmax.y + 0.8f * fs));
    }
    dl->AddRectFilled(cmin, cmax, focused ? kPen : kCard);
    if (!focused) {
      // Four bars on whole pixels: a stroked rectangle is centred on its path
      // and anti-aliased, which blurs both edges.
      const float t = std::max(2.0f, std::round((hot ? 0.25f : 0.15f) * fs * type.scale)) / type.scale;
      dl->AddRectFilled(cmin, ImVec2(cmax.x, cmin.y + t), kPen);
      dl->AddRectFilled(ImVec2(cmin.x, cmax.y - t), cmax, kPen);
      dl->AddRectFilled(cmin, ImVec2(cmin.x + t, cmax.y), kPen);
      dl->AddRectFilled(ImVec2(cmax.x - t, cmin.y), cmax, kPen);
    }
    const ImU32 ink = focused ? kWhite : kPen;
    const ImU32 sub = focused ? kGrey : kPenGrey;

    // The page card carries its one word as the value and no name.
    static const char* kNames[kTileCount] = {"VERSION", "SCALE", "FULLSCREEN", ""};
    const float label_size = 1.3f * fs;
    if (kNames[tile][0]) {
      AddTextTracked(dl, type.label, label_size, ImVec2(cmin.x + 0.8f * fs, cmax.y - 1.0f * fs - label_size), ink,
                     kNames[tile], 0.08f);
    }

    // Value, as large as the card's width allows.
    const float value_size = fs * Fonts::kBigRatio;
    const float centre_y = cmin.y + (cmax.y - cmin.y) * 0.42f;
    const float centre_x = (cmin.x + cmax.x) * 0.5f;
    auto centred = [&](ImFont* font, float px, float y, ImU32 col, const char* text) {
      const ImVec2 ts = font->CalcTextSizeA(px, FLT_MAX, 0.0f, text);
      dl->AddText(font, px, ImVec2(centre_x - ts.x * 0.5f, y - ts.y * 0.5f), col, text);
    };
    const char* big = "";
    const char* small_line = nullptr;
    std::string mod_name;
    static const char* kScaleBig[kScaleCount] = {"1x", "2x", "3x", "4x", "5x", "6x", "7x"};
    static const char* kScaleSmall[kScaleCount] = {"1280x720",  "2560x1440", "3840x2160", "5120x2880",
                                                   "6400x3600", "7680x4320", "8960x5040"};
    switch (tile) {
      case kTileMod:
        if (mod_index_ == 0) {
          big = "STOCK";
        } else {
          mod_name = Upper(mods_[mod_index_ - 1].name);
          big = mod_name.c_str();
        }
        break;
      case kTileScale:
        big = kScaleBig[scale_index_];
        small_line = kScaleSmall[scale_index_];
        break;
      case kTileFullscreen:
        big = fullscreen_ ? "ON" : "OFF";
        break;
      case kTileControls:
        big = "CONTROLS";
        break;
      default:
        break;
    }
    // Long values step down until they fit; a page card has no chevrons to clear.
    const float avail = cmax.x - cmin.x - (tile == kTileControls ? 1.6f : 4.0f) * fs;
    float px = value_size;
    while (px > fs * Fonts::kLabelRatio && type.big->CalcTextSizeA(px, FLT_MAX, 0.0f, big).x > avail) px -= 0.1f * fs;
    centred(type.big, px, centre_y, ink, big);
    if (small_line) centred(type.prose, fs * Fonts::kProseRatio, centre_y + px * 0.5f + 1.0f * fs, sub, small_line);

    if (tile == kTileMod) {
      // Installing a mod: pick the folder with its files. Once one is
      // installed the card only steps between stock and the mod.
      const float pad = 0.8f * fs;
      const float bw = cmax.x - cmin.x - 2.0f * pad;
      const float bh = 1.5f * fs;
      const ImVec2 bmin(cmin.x + pad, centre_y + px * 0.5f + 1.0f * fs);
      if (install_ && install_->running()) {
        const uint64_t total = install_->total();
        const float fraction = total ? static_cast<float>(install_->done()) / total : 0.0f;
        const ImVec2 gmax(bmin.x + bw, bmin.y + 0.5f * fs);
        dl->AddRectFilled(bmin, gmax, focused ? IM_COL32(255, 255, 255, 40) : IM_COL32(0, 0, 0, 30));
        dl->AddRectFilled(bmin, ImVec2(bmin.x + bw * fraction, gmax.y), kAccent);
      } else if (mods_.empty()) {
        ImGui::SetCursorScreenPos(bmin);
        ImGui::BeginDisabled(busy);
        const bool pressed = ImGui::InvisibleButton("##installmod", ImVec2(bw, bh));
        ImGui::EndDisabled();
        const bool bhot = ImGui::IsItemHovered();
        const float t = std::max(2.0f, std::round((bhot ? 0.25f : 0.15f) * fs * type.scale)) / type.scale;
        const ImVec2 bmax(bmin.x + bw, bmin.y + bh);
        dl->AddRectFilled(bmin, ImVec2(bmax.x, bmin.y + t), ink);
        dl->AddRectFilled(ImVec2(bmin.x, bmax.y - t), bmax, ink);
        dl->AddRectFilled(bmin, ImVec2(bmin.x + t, bmax.y), ink);
        dl->AddRectFilled(ImVec2(bmax.x - t, bmin.y), bmax, ink);
        const float bs = fs * Fonts::kButtonRatio;
        const char* text = "INSTALL MOD";
        const ImVec2 ts = type.button->CalcTextSizeA(bs, FLT_MAX, 0.0f, text);
        dl->AddText(type.button, bs, ImVec2(bmin.x + (bw - ts.x) * 0.5f, bmin.y + (bh - ts.y) * 0.5f), ink, text);
        if (pressed) BrowseModFolder();
      }
    }

    // Chevrons, each a hit region of its own. A page card has no value to step.
    const float ch = 0.8f * fs;
    for (int dir = -1; tile != kTileControls && dir <= 1; dir += 2) {
      const float cx = dir < 0 ? cmin.x + 1.1f * fs : cmax.x - 1.1f * fs;
      char cid[20];
      std::snprintf(cid, sizeof(cid), "##step%d_%d", tile, dir);
      ImGui::SetCursorScreenPos(ImVec2(cx - ch, centre_y - ch));
      ImGui::BeginDisabled(busy);
      if (ImGui::InvisibleButton(cid, ImVec2(2.0f * ch, 2.0f * ch))) Step(tile, dir);
      ImGui::EndDisabled();
      AddChevron(dl, ImVec2(cx, centre_y), dir, 0.8f * fs, 0.48f * fs, 0.42f * fs,
                 ImGui::IsItemHovered() ? kAccentBright : kAccent);
    }
  }

  // A thick arrowhead pointing left or right, as on the title's steppers: two
  // arms, each a filled parallelogram, meeting at the tip.
  static void AddChevron(ImDrawList* dl, ImVec2 c, int dir, float half_h, float half_w, float thick, ImU32 col) {
    const float tip = c.x + dir * half_w, back = c.x - dir * half_w;
    const float in = dir * thick;
    for (int sign = -1; sign <= 1; sign += 2) {
      const float y = c.y + sign * half_h;
      const ImVec2 arm[4] = {ImVec2(back, y), ImVec2(back + in, y), ImVec2(tip, c.y), ImVec2(tip - in, c.y)};
      dl->AddConvexPolyFilled(arm, 4, col);
    }
  }

  // The main page: the logo and the step line on the art, four cards and
  // PLAY on the sheet below the cut.
  void DrawMainPage(ImDrawList* dl, const Type& type, ImVec2 size, bool busy) {
    const float fs = type.fs;
    float lockup_bottom = 0.0f, lockup_left = 0.0f, lockup_width = 0.0f;
    if (art_.logo()) {
      // The logo is a small bitmap; enlarging it much would soften it.
      const float lh = std::min(4.9f * fs, 1.25f * art_.logo().height);
      const float lw = lh * art_.logo().width / art_.logo().height;
      const ImVec2 lmin(type.Snap(7.8f * fs), type.Snap(2.4f * fs));
      dl->AddImage(reinterpret_cast<ImTextureID>(art_.logo().texture.get()), lmin,
                   ImVec2(lmin.x + lw, lmin.y + lh));
      lockup_bottom = lmin.y + lh;
      lockup_left = lmin.x + 0.06f * lw;
      lockup_width = lw * 0.90f;
    } else {
      const float wm = fs * Fonts::kWordmarkRatio;
      const ImVec2 p(7.8f * fs, 3.2f * fs);
      const float w1 = type.wordmark->CalcTextSizeA(wm, FLT_MAX, 0.0f, "NCAA FOOTBALL ").x;
      dl->AddText(type.wordmark, wm, p, kPen, "NCAA FOOTBALL ");
      dl->AddText(type.wordmark, wm, ImVec2(p.x + w1, p.y), kAccent, "14");
      lockup_bottom = p.y + wm;
      lockup_left = p.x;
      lockup_width = w1 + type.wordmark->CalcTextSizeA(wm, FLT_MAX, 0.0f, "14").x;
    }
    // The product name's second line, in the first-run pages' headline face,
    // as wide as the mark above it.
    const char* second = "RECOMPILED";
    const float probe = 2.0f * fs;
    const float px = probe * lockup_width / type.display->CalcTextSizeA(probe, FLT_MAX, 0.0f, second).x;
    const float top = lockup_bottom + 0.3f * fs;
    dl->AddText(type.display, px, ImVec2(type.Snap(lockup_left), type.Snap(top)), kPen, second);
    const float second_bottom = top + type.display->CalcTextSizeA(px, FLT_MAX, 0.0f, second).y;
    if (setup_session_) {
      const float y0 = type.Snap(second_bottom + 3.4f * fs), x0 = type.Snap(lockup_left);
      const ImVec2 nodes[3] = {ImVec2(x0 + 1.5f * fs, y0), ImVec2(x0 + 9.0f * fs, y0 + 5.0f * fs),
                               ImVec2(x0 + 16.5f * fs, y0)};
      DrawStepDiagram(dl, type, nodes, 2);
    }

    // The card row and PLAY share the content width; PLAY takes the right
    // third, the cards the rest up to their full size.
    const float margin = 5.2f * fs;
    const float content = size.x - 2.0f * margin;
    const float play_w = 0.22f * content;
    const float gap = 0.9f * fs;
    const float card_w = std::min(12.5f * fs, (content - play_w - 1.6f * fs - 3.0f * gap) / 4.0f);
    const float card_h = 13.7f * fs;
    const float row_y = type.Snap(kCutUnits * fs + 2.4f * fs);
    // The focused card is drawn last so its growth covers its neighbours.
    for (int pass = 0; pass < 2; ++pass) {
      for (int i = 0; i < kTileCount; ++i) {
        if ((i == focus_) != (pass == 1)) continue;
        const ImVec2 tmin(type.Snap(margin + i * (card_w + gap)), row_y);
        const ImVec2 tmax(type.Snap(tmin.x + card_w), type.Snap(row_y + card_h));
        DrawTile(dl, type, i, tmin, tmax, busy);
      }
    }

    // PLAY, as the title screen's PRESS START block, beside the row.
    const float play_h = 4.6f * fs;
    const ImVec2 pmin(type.Snap(size.x - margin - play_w), type.Snap(row_y + card_h - play_h));
    const ImVec2 pmax(type.Snap(size.x - margin), type.Snap(row_y + card_h));
    ImGui::SetCursorScreenPos(pmin);
    const bool enabled = !busy;
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton("##play", ImVec2(pmax.x - pmin.x, pmax.y - pmin.y));
    ImGui::EndDisabled();
    const bool hot = enabled && ImGui::IsItemHovered();
    dl->AddRectFilled(pmin, pmax, enabled ? kPlayEdge : kDisabled);
    const float t = std::max(2.0f, std::round(0.15f * fs * type.scale)) / type.scale;
    DrawPressStartBlock(dl, ImVec2(pmin.x + t, pmin.y + t), ImVec2(pmax.x - t, pmax.y - t), fs, enabled, hot);
    const float ps = fs * Fonts::kBigRatio;
    const char* label = launching_ ? "LOADING" : "PLAY";
    const ImVec2 ts = type.big->CalcTextSizeA(ps, FLT_MAX, 0.0f, label);
    const ImVec2 tp((pmin.x + pmax.x - ts.x) * 0.5f, (pmin.y + pmax.y - ts.y) * 0.5f);
    dl->AddText(type.big, ps, ImVec2(tp.x + 0.08f * fs, tp.y + 0.08f * fs), IM_COL32(0, 0, 0, 90), label);
    dl->AddText(type.big, ps, tp, enabled ? kWhite : kGrey, label);
    if (pressed) Play();
  }

  // The controls page. The keyboard stands in for a controller, the mouse for
  // the right stick; each binding is a runtime keybind_* option.
  struct Bind {
    const char* cvar;
    const char* label;
  };
  static constexpr Bind kBinds[] = {
      {"keybind_lstick_up", "MOVE UP"},          {"keybind_lstick_down", "MOVE DOWN"},
      {"keybind_lstick_left", "MOVE LEFT"},      {"keybind_lstick_right", "MOVE RIGHT"},
      {"keybind_a", "A"},                        {"keybind_b", "B"},
      {"keybind_x", "X"},                        {"keybind_y", "Y"},
      {"keybind_left_shoulder", "LEFT BUMPER"},  {"keybind_right_shoulder", "RIGHT BUMPER"},
      {"keybind_left_trigger", "LEFT TRIGGER"},  {"keybind_right_trigger", "RIGHT TRIGGER"},
      {"keybind_lstick_press", "LEFT STICK PRESS"}, {"keybind_rstick_press", "RIGHT STICK PRESS"},
      {"keybind_dpad_up", "D-PAD UP"},           {"keybind_dpad_down", "D-PAD DOWN"},
      {"keybind_dpad_left", "D-PAD LEFT"},       {"keybind_dpad_right", "D-PAD RIGHT"},
      {"keybind_back", "BACK"},                  {"keybind_start", "START"},
      {"keybind_guide", "GUIDE"},
  };
  static constexpr int kBindCount = static_cast<int>(sizeof(kBinds) / sizeof(kBinds[0]));
  static constexpr int kBindRows = (kBindCount + 1) / 2;

  void OpenControls() {
    controls_page_ = true;
    controls_focus_ = 0;
    capturing_ = -1;
  }
  void CloseControls() {
    controls_page_ = false;
    capturing_ = -1;
    SaveChoices();
  }

  // The name the runtime stores, shown the way a key cap would read it.
  static std::string KeyDisplay(const std::string& name) {
    if (name.empty()) return "NONE";
    if (name == "LMB") return "LEFT MOUSE";
    if (name == "RMB") return "RIGHT MOUSE";
    if (name == "MMB") return "MIDDLE MOUSE";
    if (name == "Return") return "ENTER";
    if (name == "Escape") return "ESC";
    std::string out;
    for (size_t i = 0; i < name.size(); ++i) {
      const unsigned char c = name[i];
      const bool boundary = i > 0 && std::islower(static_cast<unsigned char>(name[i - 1])) &&
                            (std::isupper(c) || std::isdigit(c));
      if (boundary) out += ' ';
      out += static_cast<char>(std::toupper(c));
    }
    return out;
  }

  static std::string BindDefault(const char* cvar) {
    for (const auto& entry : rex::cvar::GetRegistry()) {
      if (entry.name == cvar) return entry.default_value;
    }
    return {};
  }

  // Key presses reach the page through the window while a binding is being
  // captured, so the key itself is known by the name the runtime will parse.
  void OnKeyDown(rex::ui::KeyEvent& e) override {
    if (capturing_ < 0) return;
    const rex::ui::VirtualKey vk = e.virtual_key();
    if (vk != rex::ui::VirtualKey::kEscape) {
      const std::string name = rex::ui::VirtualKeyToString(vk);
      if (name.empty()) return;
      rex::cvar::SetFlagByName(kBinds[capturing_].cvar, name);
    }
    capturing_ = -1;
    capture_ended_frame_ = ImGui::GetFrameCount();
    e.set_handled(true);
  }
  void OnMouseDown(rex::ui::MouseEvent& e) override {
    if (capturing_ < 0) return;
    const char* name = nullptr;
    switch (e.button()) {
      case rex::ui::MouseEvent::Button::kLeft: name = "LMB"; break;
      case rex::ui::MouseEvent::Button::kRight: name = "RMB"; break;
      case rex::ui::MouseEvent::Button::kMiddle: name = "MMB"; break;
      default: return;
    }
    rex::cvar::SetFlagByName(kBinds[capturing_].cvar, name);
    capturing_ = -1;
    capture_ended_frame_ = ImGui::GetFrameCount();
    e.set_handled(true);
  }

  void DrawControls(ImDrawList* dl, const Type& type, ImVec2 size) {
    const float fs = type.fs;
    const float bar_h = 3.0f * fs;

    // The key that ended a capture must not also act on the page.
    const bool keys = capturing_ < 0 && ImGui::GetFrameCount() > capture_ended_frame_ + 1;
    if (keys) {
      const int column_start = controls_focus_ < kBindRows ? 0 : kBindRows;
      const int column_size = controls_focus_ < kBindRows ? kBindRows : kBindCount - kBindRows;
      if (nav_.down) {
        controls_focus_ = column_start + (controls_focus_ - column_start + 1) % column_size;
      }
      if (nav_.up) {
        controls_focus_ = column_start + (controls_focus_ - column_start + column_size - 1) % column_size;
      }
      if (nav_.right && controls_focus_ < kBindRows) {
        controls_focus_ = std::min(controls_focus_ + kBindRows, kBindCount - 1);
      }
      if (nav_.left && controls_focus_ >= kBindRows) {
        controls_focus_ -= kBindRows;
      }
      if (nav_.accept) capturing_ = controls_focus_;
      if (nav_.reset) {
        rex::cvar::SetFlagByName(kBinds[controls_focus_].cvar, BindDefault(kBinds[controls_focus_].cvar));
      }
      if (nav_.back) CloseControls();
    }

    // The statement, as on the first-run pages, then two columns of rows on
    // the sheet: the action, a rule, and its key in a pen-outlined cap.
    // The headline and the two columns form one block, centred on the sheet.
    const float col_gap = 4.0f * fs;
    const float col_w = std::min(25.0f * fs, (size.x - 15.6f * fs - col_gap) * 0.5f);
    const float margin = type.Snap((size.x - (2.0f * col_w + col_gap)) * 0.5f);
    const float dp = fs * Fonts::kDisplayRatio;
    const ImVec2 hp(margin, type.Snap(2.6f * fs));
    dl->AddText(type.display, dp, hp, kPen, "CONTROLS");
    const float top = hp.y + dp + 1.4f * fs;
    const float row_h = std::min(2.7f * fs, (size.y - bar_h - 1.5f * fs - top) / kBindRows);
    const float name_size = 1.35f * fs, cap_size = 1.1f * fs;
    const ImU32 kRule = IM_COL32(196, 195, 192, 255);
    const float rule_t = std::max(1.0f, std::round(0.06f * fs * type.scale)) / type.scale;
    const float pen_t = std::max(2.0f, std::round(0.12f * fs * type.scale)) / type.scale;
    auto cap = [&](float right, float y, const char* text, ImU32 fill, ImU32 ink, bool outlined) {
      const ImVec2 ts = type.button->CalcTextSizeA(cap_size, FLT_MAX, 0.0f, text);
      const float cap_h = 1.9f * fs, cap_w = std::max(cap_h, ts.x + 1.1f * fs);
      const ImVec2 cmin(type.Snap(right - cap_w), type.Snap(y - cap_h * 0.5f));
      const ImVec2 cmax(type.Snap(right), type.Snap(y + cap_h * 0.5f));
      dl->AddRectFilled(cmin, cmax, fill);
      if (outlined) {
        dl->AddRectFilled(cmin, ImVec2(cmax.x, cmin.y + pen_t), ink);
        dl->AddRectFilled(ImVec2(cmin.x, cmax.y - pen_t), cmax, ink);
        dl->AddRectFilled(cmin, ImVec2(cmin.x + pen_t, cmax.y), ink);
        dl->AddRectFilled(ImVec2(cmax.x - pen_t, cmin.y), cmax, ink);
      }
      dl->AddText(type.button, cap_size, ImVec2(cmin.x + (cap_w - ts.x) * 0.5f, y - ts.y * 0.5f), ink, text);
    };
    for (int i = 0; i <= kBindCount; ++i) {
      const int column = i < kBindRows ? 0 : 1;
      const int row = i - column * kBindRows;
      const float x0 = type.Snap(margin + column * (col_w + col_gap));
      const float y = top + (row + 0.5f) * row_h;
      const float y_rule = type.Snap(y + row_h * 0.5f);
      dl->AddRectFilled(ImVec2(x0, y_rule), ImVec2(x0 + col_w, y_rule + rule_t), kRule);
      // The last slot of the second column explains the mouse.
      if (i == kBindCount) {
        dl->AddText(type.label, name_size, ImVec2(x0, y - name_size * 0.5f), kPenGrey, "LOOK");
        cap(x0 + col_w, y, "MOUSE", kPaper, kPenGrey, true);
        break;
      }
      char id[24];
      std::snprintf(id, sizeof(id), "##bind%d", i);
      ImGui::SetCursorScreenPos(ImVec2(x0, y - row_h * 0.5f));
      const bool pressed = ImGui::InvisibleButton(id, ImVec2(col_w, row_h));
      if (ImGui::IsItemHovered() && capturing_ < 0) controls_focus_ = i;
      if (pressed && capturing_ < 0) capturing_ = i;
      const bool focused = controls_focus_ == i;
      const bool capturing = capturing_ == i;
      if (focused) {
        // A pen bar at the row's left, flush with the name.
        dl->AddRectFilled(ImVec2(type.Snap(x0 - 1.2f * fs), type.Snap(y - row_h * 0.5f + 0.35f * fs)),
                          ImVec2(type.Snap(x0 - 1.2f * fs + 0.35f * fs), type.Snap(y + row_h * 0.5f - 0.35f * fs)),
                          capturing ? kAccent : kPen);
      }
      dl->AddText(type.label, name_size, ImVec2(x0, y - name_size * 0.5f), kPen, kBinds[i].label);
      const std::string key = capturing ? "PRESS A KEY" : KeyDisplay(rex::cvar::Query<std::string>(kBinds[i].cvar));
      if (capturing) {
        cap(x0 + col_w, y, key.c_str(), kAccent, kWhite, false);
      } else if (focused) {
        cap(x0 + col_w, y, key.c_str(), kPen, kPaper, false);
      } else {
        cap(x0 + col_w, y, key.c_str(), kPaper, kPen, true);
      }
    }

    // Prompt bar.
    const ImVec2 bmin(0.0f, size.y - bar_h);
    dl->AddRectFilled(bmin, size, IM_COL32(0, 0, 0, 235));
    dl->AddRectFilled(bmin, ImVec2(size.x, bmin.y + 0.1f * fs), IM_COL32(255, 255, 255, 40));
    float x = 3.0f * fs;
    const float y = bmin.y + bar_h * 0.5f;
    if (capturing_ >= 0) {
      x = DrawPrompt(dl, type, x, y, BackCap(), "CANCEL", true);
      const char* hint = "press a key or a mouse button";
      const float ss = fs * Fonts::kLightRatio;
      const ImVec2 st = type.light->CalcTextSizeA(ss, FLT_MAX, 0.0f, hint);
      dl->AddText(type.light, ss, ImVec2(size.x - 3.0f * fs - st.x, y - st.y * 0.5f), kGold, hint);
    } else {
      x = DrawPrompt(dl, type, x, y, AcceptCap(), "REBIND", true);
      x = DrawPrompt(dl, type, x, y, ResetCap(), "DEFAULT", true);
      x = DrawPrompt(dl, type, x, y, BackCap(), "BACK", true);
      x = DrawPrompt(dl, type, x, y, nullptr, "MOVE", true);
    }
  }

  // The first-run pages. With no disc yet there is nothing of the title to
  // show, so these are drawn in the idiom of its title screen.

  static void AddTextRotated(ImDrawList* dl, ImFont* font, float px, ImVec2 centre, ImU32 col,
                             const char* text, float angle) {
    const ImVec2 ts = font->CalcTextSizeA(px, FLT_MAX, 0.0f, text);
    const int first = dl->VtxBuffer.Size;
    dl->AddText(font, px, ImVec2(centre.x - ts.x * 0.5f, centre.y - ts.y * 0.5f), col, text);
    const float c = std::cos(angle), s = std::sin(angle);
    for (int i = first; i < dl->VtxBuffer.Size; ++i) {
      ImVec2& p = dl->VtxBuffer[i].pos;
      const float dx = p.x - centre.x, dy = p.y - centre.y;
      p = ImVec2(centre.x + dx * c - dy * s, centre.y + dx * s + dy * c);
    }
  }

  static void AddDashedBezier(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImVec2 p2, ImVec2 p3, ImU32 col,
                              float thickness, float dash, float gap) {
    // Walk the curve in short steps and stroke alternate runs of it.
    const int steps = 96;
    ImVec2 prev = p0;
    float run = 0.0f;
    bool on = true;
    for (int i = 1; i <= steps; ++i) {
      const float t = static_cast<float>(i) / steps, u = 1.0f - t;
      const ImVec2 p(u * u * u * p0.x + 3 * u * u * t * p1.x + 3 * u * t * t * p2.x + t * t * t * p3.x,
                     u * u * u * p0.y + 3 * u * u * t * p1.y + 3 * u * t * t * p2.y + t * t * t * p3.y);
      if (on) dl->AddLine(prev, p, col, thickness);
      run += std::sqrt((p.x - prev.x) * (p.x - prev.x) + (p.y - prev.y) * (p.y - prev.y));
      if (run >= (on ? dash : gap)) {
        run = 0.0f;
        on = !on;
      }
      prev = p;
    }
  }

  // A pen stroke through several cubic segments, sampled into one polyline
  // so the joints between segments are continuous rather than notched.
  static void AddPenStroke(ImDrawList* dl, const ImVec2* pts, int segments, ImU32 col, float thickness) {
    ImVector<ImVec2> line;
    for (int sgm = 0; sgm < segments; ++sgm) {
      const ImVec2 p0 = pts[sgm * 3], p1 = pts[sgm * 3 + 1], p2 = pts[sgm * 3 + 2], p3 = pts[sgm * 3 + 3];
      const int steps = 48;
      for (int i = (sgm == 0 ? 0 : 1); i <= steps; ++i) {
        const float t = static_cast<float>(i) / steps, u = 1.0f - t;
        line.push_back(ImVec2(u * u * u * p0.x + 3 * u * u * t * p1.x + 3 * u * t * t * p2.x + t * t * t * p3.x,
                              u * u * u * p0.y + 3 * u * u * t * p1.y + 3 * u * t * t * p2.y + t * t * t * p3.y));
      }
    }
    dl->AddPolyline(line.Data, line.Size, col, ImDrawFlags_None, thickness);
    for (int sgm = 1; sgm < segments; ++sgm) dl->AddCircleFilled(pts[sgm * 3], thickness * 0.5f, col, 16);
  }

  static void AddCross(ImDrawList* dl, ImVec2 c, float half, ImU32 col, float thickness) {
    dl->AddLine(ImVec2(c.x - half, c.y - half), ImVec2(c.x + half, c.y + half), col, thickness);
    dl->AddLine(ImVec2(c.x + half, c.y - half), ImVec2(c.x - half, c.y + half), col, thickness);
  }

  // Yard rulers down both edges: numbers reading along the sideline, ticks between.
  static void DrawRulers(ImDrawList* dl, const Type& type, ImVec2 size, float clear_y = -1000.0f) {
    const float fs = type.fs;
    const ImU32 kInkBlack = IM_COL32(22, 22, 22, 255);
    const float rp = fs * Fonts::kRulerRatio;
    static const char* kYards[] = {"40", "50", "40", "30", "20"};
    const float top = size.y * 0.06f, bottom = size.y * 0.84f;
    const float slot = (bottom - top) / 4.0f;
    for (int side = 0; side < 2; ++side) {
      const float cx = side == 0 ? 1.4f * fs : size.x - 1.4f * fs;
      const float angle = side == 0 ? -1.5707963f : 1.5707963f;
      for (int i = 0; i < 5; ++i) {
        const float cy = top + slot * i;
        AddTextRotated(dl, type.ruler, rp, ImVec2(cx, cy), kInkBlack, kYards[i], angle);
        if (i < 4) {
          for (int k = 2; k <= 6; ++k) {
            const float ty = cy + slot * k / 8.0f;
            if (std::abs(ty - clear_y) < 0.8f * fs) continue;
            const float len = (k == 4) ? 1.5f * fs : 0.9f * fs;
            const float x0 = cx - len * 0.5f;
            dl->AddLine(ImVec2(x0, ty), ImVec2(x0 + len, ty), kInkBlack, 0.16f * fs);
          }
        }
      }
    }
  }

  // A plain sheet: the first-run pages' paper and rulers without the route.
  void DrawSheetGround(ImDrawList* dl, const Type& type, ImVec2 size) {
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), size, kPaper);
    const ImU32 clear = IM_COL32(140, 140, 138, 0), shade = IM_COL32(140, 140, 138, 120);
    const float bx = size.x * 0.24f, by = size.y * 0.3f;
    dl->AddRectFilledMultiColor(ImVec2(0.0f, 0.0f), ImVec2(bx, size.y), shade, clear, clear, shade);
    dl->AddRectFilledMultiColor(ImVec2(size.x - bx, 0.0f), size, clear, shade, shade, clear);
    dl->AddRectFilledMultiColor(ImVec2(0.0f, 0.0f), ImVec2(size.x, by), shade, shade, clear, clear);
    dl->AddRectFilledMultiColor(ImVec2(0.0f, size.y - by), size, clear, clear, shade, shade);
    DrawRulers(dl, type, size);
  }

  // The ground: drawn on the background list so the route runs behind the type.
  void DrawPlaybookGround(ImDrawList* dl, const Type& type, ImVec2 size, bool mod_step) {
    const float fs = type.fs;
    const ImU32 kPaper = IM_COL32(242, 241, 238, 255);
    const ImU32 kInkBlack = IM_COL32(22, 22, 22, 255);
    const ImU32 kRed = IM_COL32(217, 67, 47, 215);
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), size, kPaper);
    // Shade falling off towards every edge, as a lit sheet does.
    const ImU32 clear = IM_COL32(140, 140, 138, 0), shade = IM_COL32(140, 140, 138, 120);
    const float bx = size.x * 0.24f, by = size.y * 0.3f;
    dl->AddRectFilledMultiColor(ImVec2(0.0f, 0.0f), ImVec2(bx, size.y), shade, clear, clear, shade);
    dl->AddRectFilledMultiColor(ImVec2(size.x - bx, 0.0f), size, clear, shade, shade, clear);
    dl->AddRectFilledMultiColor(ImVec2(0.0f, 0.0f), ImVec2(size.x, by), shade, shade, clear, clear);
    dl->AddRectFilledMultiColor(ImVec2(0.0f, size.y - by), size, clear, clear, shade, shade);

    DrawRulers(dl, type, size);

    // The marker route: one stroke of a felt pen, running behind the statement.
    const float w = size.x, h = size.y, t = 0.32f * fs;
    if (!mod_step) {
      const ImVec2 route[] = {ImVec2(0.035f * w, -0.02f * h), ImVec2(0.05f * w, 0.25f * h),  ImVec2(0.085f * w, 0.32f * h),
                              ImVec2(0.075f * w, 0.5f * h),  ImVec2(0.065f * w, 0.62f * h), ImVec2(0.03f * w, 0.66f * h),
                              ImVec2(0.05f * w, 0.78f * h),  ImVec2(0.075f * w, 0.88f * h), ImVec2(0.03f * w, 0.95f * h),
                              ImVec2(0.06f * w, 1.02f * h)};
      AddPenStroke(dl, route, 3, kInkBlack, t);
    } else {
      // A route sweeping in from the left with an arrowhead, and one leaving at the foot.
      const ImVec2 tip(0.32f * w, 0.095f * h);
      dl->AddBezierCubic(ImVec2(-0.02f * w, 0.16f * h), ImVec2(0.1f * w, 0.1f * h), ImVec2(0.2f * w, 0.14f * h), tip,
                         kInkBlack, t);
      dl->AddLine(tip, ImVec2(tip.x - 1.3f * fs, tip.y - 0.9f * fs), kInkBlack, t);
      dl->AddLine(tip, ImVec2(tip.x - 1.5f * fs, tip.y + 0.5f * fs), kInkBlack, t);
      dl->AddBezierCubic(ImVec2(0.02f * w, 0.7f * h), ImVec2(0.08f * w, 0.74f * h), ImVec2(0.085f * w, 0.9f * h),
                         ImVec2(0.05f * w, 1.02f * h), kInkBlack, t);
    }

    // Red crosses and specks across the right half, as on the title screen.
    static const float kCrosses[][3] = {{0.58f, 0.70f, 1.15f}, {0.75f, 0.72f, 0.85f}, {0.66f, 0.80f, 1.05f},
                                        {0.845f, 0.81f, 1.25f}, {0.515f, 0.85f, 0.85f}};
    for (const auto& c : kCrosses) AddCross(dl, ImVec2(c[0] * w, c[1] * h), c[2] * fs, kRed, 0.2f * fs);
    uint32_t seed = 0x9E3779B9u;
    auto next = [&seed]() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0f; };
    for (int i = 0; i < 26; ++i) {
      const float x = (0.44f + 0.54f * next()) * w, y = (0.02f + 0.9f * next()) * h;
      const float r = (0.06f + 0.11f * next()) * fs;
      const ImU32 col = IM_COL32(217, 67, 47, 150 + int(80 * next()));
      // None on the play diagram, where they would read as part of it.
      if (x > 0.54f * w && x < 0.88f * w && y > 0.24f * h && y < 0.63f * h) continue;
      dl->AddCircleFilled(ImVec2(x, y), r, col, 12);
    }
  }

  // A numbered play diagram of the three steps, the current one in red. The
  // first-run pages set it beside the statement, the main page under it.
  void DrawStepDiagram(ImDrawList* dl, const Type& type, ImVec2 size, int current) {
    const ImVec2 nodes[3] = {ImVec2(0.61f * size.x, 0.36f * size.y), ImVec2(0.7f * size.x, 0.49f * size.y),
                             ImVec2(0.79f * size.x, 0.35f * size.y)};
    DrawStepDiagram(dl, type, nodes, current);
  }
  void DrawStepDiagram(ImDrawList* dl, const Type& type, const ImVec2 nodes[3], int current) {
    const float fs = type.fs;
    const ImU32 kInkBlack = IM_COL32(22, 22, 22, 255), kPaper = IM_COL32(242, 241, 238, 255);
    const ImU32 kGreyLine = IM_COL32(150, 150, 148, 255), kGreyText = IM_COL32(120, 120, 118, 255);
    static const char* kNames[3] = {"YOUR DISC", "REVAMPED", "KICK OFF"};
    const float r = 1.35f * fs;
    for (int i = 0; i < 2; ++i) {
      const ImVec2 a = nodes[i], b = nodes[i + 1];
      const ImVec2 c1(a.x + (b.x - a.x) * 0.15f, a.y + (b.y - a.y) * 0.9f), c2(a.x + (b.x - a.x) * 0.85f, b.y - (b.y - a.y) * 0.9f);
      if (i < current) {
        dl->AddBezierCubic(a, c1, c2, b, kInkBlack, 0.28f * fs);
      } else {
        AddDashedBezier(dl, a, c1, c2, b, kGreyLine, 0.2f * fs, 0.55f * fs, 0.45f * fs);
      }
    }
    const float np = fs * Fonts::kActionRatio, lp = 1.15f * fs;
    for (int i = 0; i < 3; ++i) {
      const bool now = i == current, done = i < current;
      if (now || done) {
        dl->AddCircleFilled(nodes[i], r, now ? kAccent : kInkBlack, 40);
      } else {
        dl->AddCircleFilled(nodes[i], r, kPaper, 40);
        dl->AddCircle(nodes[i], r, kInkBlack, 40, 0.18f * fs);
      }
      char num[2] = {static_cast<char>('1' + i), 0};
      const ImVec2 ns = type.action->CalcTextSizeA(np, FLT_MAX, 0.0f, num);
      dl->AddText(type.action, np, ImVec2(nodes[i].x - ns.x * 0.5f, nodes[i].y - ns.y * 0.5f),
                  (now || done) ? kWhite : kInkBlack, num);
      // The upper nodes carry their name above, clear of the routes leaving
      // them downwards; the lower node carries its name below.
      const ImVec2 ls = type.label->CalcTextSizeA(lp, FLT_MAX, 0.0f, kNames[i]);
      const float ly = (i == 1) ? nodes[i].y + r + 0.5f * fs : nodes[i].y - r - 0.5f * fs - ls.y;
      dl->AddText(type.label, lp, ImVec2(std::round(nodes[i].x - ls.x * 0.5f), std::round(ly)),
                  (now || done) ? kInkBlack : kGreyText, kNames[i]);
    }
  }

  void DrawFirstRun(ImDrawList* dl, const Type& type, ImVec2 size, bool busy, bool mod_step) {
    const float fs = type.fs;
    // Enter is the block, Escape quits; everything else is a click.
    if (!busy) {
      if (nav_.back) app_context_.QuitFromUIThread();
      if (nav_.accept) mod_step ? BrowseModFolder() : BrowseGameFile();
    }
    const ImU32 kInkBlack = IM_COL32(18, 18, 18, 255);
    const ImU32 kBody = IM_COL32(46, 46, 46, 255);
    const ImU32 kMuted = IM_COL32(112, 112, 110, 255);
    const float margin = size.x * 0.097f;
    const float column = size.x * 0.46f;
    const float bar_h = 3.0f * fs;

    DrawStepDiagram(dl, type, size, mod_step ? 1 : 0);

    float y = size.y * 0.17f;

    // The statement.
    const float dp = fs * Fonts::kDisplayRatio;
    const char* line1 = mod_step ? "PLAY IT" : "SELECT YOUR";
    const char* line2 = mod_step ? "REVAMPED." : "GAME FILES.";
    dl->AddText(type.display, dp, ImVec2(type.Snap(margin), type.Snap(y)), kInkBlack, line1);
    y += dp * 0.98f;
    dl->AddText(type.display, dp, ImVec2(type.Snap(margin), type.Snap(y)), kInkBlack, line2);
    y += dp * 0.98f + 0.9f * fs;

    const float pp = fs * Fonts::kProseRatio;
    const char* claim = mod_step ? "College Football Revamped: current teams, uniforms and rosters. Optional."
                                 : "Your NCAA Football 14 disc image (.iso).";
    y = DrawParagraph(dl, type.prose, pp, pp * 1.45f, margin, y, column, kBody, claim) + 0.8f * fs;

    // The action: the PRESS START block, and an outlined block beside it.
    const float block_h = 4.0f * fs;
    const float ap = 1.9f * fs;
    ImFont* action_font = type.value;
    const float mp = fs * Fonts::kLightRatio;
    uint64_t done = 0, total = 0;
    std::string running_text;
    if (mod_step && install_ && install_->running()) {
      done = install_->done();
      total = install_->total();
      running_text = install_->message();
    } else if (!mod_step && extraction_ && extraction_->running()) {
      done = extraction_->done();
      total = extraction_->total();
      running_text = extraction_->message();
    }
    if (!running_text.empty()) {
      // The block becomes the bar: the brushed red fills it left to right.
      const float frac = total ? std::clamp(float(double(done) / double(total)), 0.0f, 1.0f) : 0.0f;
      const ImVec2 bmin(type.Snap(margin), type.Snap(y)), bmax(type.Snap(margin + column * 0.8f), type.Snap(y + block_h));
      const float t = std::max(2.0f, std::round(0.1f * fs * type.scale)) / type.scale;
      dl->AddRectFilled(bmin, bmax, IM_COL32(255, 255, 255, 120));
      dl->AddRect(bmin, bmax, kInkBlack, 0.0f, 0, t);
      dl->PushClipRect(bmin, ImVec2(bmin.x + (bmax.x - bmin.x) * frac, bmax.y), true);
      DrawPressStartBlock(dl, bmin, bmax, fs, true, false);
      dl->PopClipRect();
      char pct[8];
      std::snprintf(pct, sizeof(pct), "%d%%", static_cast<int>(frac * 100.0f));
      const ImVec2 ps = action_font->CalcTextSizeA(ap, FLT_MAX, 0.0f, pct);
      dl->AddText(action_font, ap, ImVec2(bmax.x + 0.8f * fs, bmin.y + (block_h - ps.y) * 0.5f), kInkBlack, pct);
      y += block_h + 0.8f * fs;
      while (type.light->CalcTextSizeA(mp, FLT_MAX, 0.0f, running_text.c_str()).x > column && running_text.size() > 4) {
        running_text.pop_back();
      }
      dl->AddText(type.light, mp, ImVec2(type.Snap(margin), type.Snap(y)), kMuted, running_text.c_str());
      y += mp * 1.7f;
    } else {
      struct Action { const char* text; void (LauncherDialog::*fn)(); };
      static const Action kGameActions[] = {{"SELECT DISC IMAGE", &LauncherDialog::BrowseGameFile}};
      static const Action kModActions[] = {{"ADD REVAMPED", &LauncherDialog::BrowseModFolder},
                                           {"SKIP FOR NOW", &LauncherDialog::SkipModStep}};
      const Action* actions = mod_step ? kModActions : kGameActions;
      const int action_count = mod_step ? 2 : 1;
      const float pad = 1.6f * fs, gap = 1.0f * fs;
      float bx = margin;
      for (int i = 0; i < action_count; ++i) {
        const Action& a = actions[i];
        const ImVec2 ts = action_font->CalcTextSizeA(ap, FLT_MAX, 0.0f, a.text);
        const ImVec2 bmin(type.Snap(bx), type.Snap(y));
        const ImVec2 bmax(type.Snap(bx + ts.x + 2.0f * pad), type.Snap(y + block_h));
        ImGui::SetCursorScreenPos(bmin);
        ImGui::BeginDisabled(busy);
        const bool pressed = ImGui::InvisibleButton(a.text, ImVec2(bmax.x - bmin.x, bmax.y - bmin.y));
        ImGui::EndDisabled();
        const bool hot = !busy && ImGui::IsItemHovered();
        const ImVec2 tp(type.Snap(bmin.x + pad), type.Snap(bmin.y + (block_h - ts.y) * 0.5f));
        if (i == 0) {
          DrawPressStartBlock(dl, bmin, bmax, fs, !busy, hot);
          dl->AddText(action_font, ap, ImVec2(tp.x + 0.08f * fs, tp.y + 0.08f * fs), IM_COL32(0, 0, 0, 90), a.text);
          dl->AddText(action_font, ap, tp, busy ? kGrey : kWhite, a.text);
        } else {
          if (hot) dl->AddRectFilled(bmin, bmax, IM_COL32(0, 0, 0, 16));
          const float t = std::max(2.0f, std::round(0.12f * fs * type.scale)) / type.scale;
          dl->AddRectFilled(bmin, ImVec2(bmax.x, bmin.y + t), kInkBlack);
          dl->AddRectFilled(ImVec2(bmin.x, bmax.y - t), bmax, kInkBlack);
          dl->AddRectFilled(bmin, ImVec2(bmin.x + t, bmax.y), kInkBlack);
          dl->AddRectFilled(ImVec2(bmax.x - t, bmin.y), bmax, kInkBlack);
          dl->AddText(action_font, ap, tp, busy ? kGrey : kInkBlack, a.text);
        }
        if (pressed) (this->*a.fn)();
        bx = bmax.x + gap;
      }
      y += block_h + 0.8f * fs;
    }

    // What went wrong, if anything.
    std::string status;
    if (!status_.empty()) {
      status = status_;
    } else if (!mod_step && game_dir_[0] != '\0') {
      status = std::string("no default.xex in ") + game_dir_;
    }
    if (!status.empty()) {
      bool cut = false;
      while (type.light->CalcTextSizeA(mp, FLT_MAX, 0.0f, ("..." + status).c_str()).x > column && status.size() > 8) {
        status.erase(0, 1);
        cut = true;
      }
      if (cut) status = "..." + status;
      dl->AddText(type.light, mp, ImVec2(type.Snap(margin), type.Snap(y)), kAccentDim, status.c_str());
      y += mp * 1.7f;
    }

    const float sp = fs * Fonts::kLightRatio;
    const float notice_y = std::max(y + 0.4f * fs, size.y - bar_h - 1.6f * fs);
    dl->AddText(type.light, sp, ImVec2(type.Snap(margin), type.Snap(notice_y)), kMuted,
                mod_step ? "College Football Revamped is a third-party mod. It is not bundled with this port."
                         : "Not affiliated with, endorsed by, or sponsored by Electronic Arts Inc. or the NCAA.");

    // The prompt bar, as on every screen of the title.
    const ImVec2 bmin(0.0f, size.y - bar_h);
    dl->AddRectFilled(bmin, size, IM_COL32(18, 18, 18, 255));
    dl->AddRectFilled(bmin, ImVec2(size.x, bmin.y + 0.1f * fs), IM_COL32(255, 255, 255, 40));
    float x = margin * 0.45f;
    const float py = bmin.y + bar_h * 0.5f;
    x = DrawPrompt(dl, type, x, py, AcceptCap(), mod_step ? "ADD REVAMPED" : "SELECT DISC IMAGE", !busy);
    DrawPrompt(dl, type, x, py, BackCap(), "QUIT", true);
  }

  // Wrapped text, one line at a time so the leading is ours rather than the
  // font's. Returns the y below the last line.
  static float DrawParagraph(ImDrawList* dl, ImFont* font, float px, float line_h, float x, float y,
                             float width, ImU32 col, const char* text) {
    const char* p = text;
    const char* end = text + std::strlen(text);
    while (p < end) {
      const char* wrap = font->CalcWordWrapPosition(px, p, end, width);
      if (wrap == p) wrap = p + 1;
      dl->AddText(font, px, ImVec2(std::round(x), std::round(y)), col, p, wrap);
      p = wrap;
      while (p < end && *p == ' ') ++p;
      y += line_h;
    }
    return y;
  }

  // The title screen's PRESS START block: a red bar brushed with diagonal
  // strokes.
  static void DrawPressStartBlock(ImDrawList* dl, ImVec2 pmin, ImVec2 pmax, float fs, bool enabled,
                                  bool hot) {
    const ImU32 top = !enabled ? IM_COL32(70, 70, 72, 255) : hot ? IM_COL32(236, 80, 62, 255) : IM_COL32(222, 62, 48, 255);
    const ImU32 bottom = !enabled ? IM_COL32(48, 48, 50, 255) : hot ? IM_COL32(200, 52, 40, 255) : IM_COL32(186, 44, 34, 255);
    dl->AddRectFilledMultiColor(pmin, pmax, top, top, bottom, bottom);
    // Brush strokes: thin light diagonals, clipped to the bar.
    dl->PushClipRect(pmin, pmax, true);
    const float h = pmax.y - pmin.y;
    const ImU32 stroke = enabled ? IM_COL32(255, 255, 255, 26) : IM_COL32(255, 255, 255, 12);
    for (float x = pmin.x - h; x < pmax.x + h; x += 0.55f * fs) {
      dl->AddLine(ImVec2(x, pmax.y), ImVec2(x + h * 0.9f, pmin.y), stroke, 0.12f * fs);
    }
    dl->PopClipRect();
  }

  // A key cap and what it does, in the prompt bar; a null key draws the two
  // arrow chevrons instead of a legend. Returns the x after it.
  float DrawPrompt(ImDrawList* dl, const Type& type, float x, float y, const char* key,
                   const char* action, bool enabled) {
    const float fs = type.fs;
    const float bs = fs * Fonts::kButtonRatio;
    const ImVec2 ks = key ? type.button->CalcTextSizeA(bs, FLT_MAX, 0.0f, key) : ImVec2(1.6f * fs, bs);
    const float cap_h = 1.5f * fs;
    const float cap_w = std::max(cap_h, ks.x + 0.9f * fs);
    const ImU32 fg = enabled ? kWhite : kDisabled;
    dl->AddRectFilled(ImVec2(x, y - cap_h * 0.5f), ImVec2(x + cap_w, y + cap_h * 0.5f),
                      enabled ? IM_COL32(52, 52, 54, 255) : IM_COL32(30, 30, 32, 255), 0.2f * fs);
    if (key) {
      dl->AddText(type.button, bs, ImVec2(x + (cap_w - ks.x) * 0.5f, y - ks.y * 0.5f), fg, key);
    } else {
      const float ch = 0.3f * fs, t = 0.12f * fs;
      for (int dir = -1; dir <= 1; dir += 2) {
        const float cx = x + cap_w * 0.5f + dir * 0.45f * fs;
        const float ax = cx - dir * ch * 0.5f, bx = cx + dir * ch * 0.5f;
        dl->AddLine(ImVec2(ax, y - ch), ImVec2(bx, y), fg, t);
        dl->AddLine(ImVec2(bx, y), ImVec2(ax, y + ch), fg, t);
      }
    }
    x += cap_w + 0.5f * fs;
    const ImVec2 as = type.button->CalcTextSizeA(bs, FLT_MAX, 0.0f, action);
    dl->AddText(type.button, bs, ImVec2(x, y - as.y * 0.5f), enabled ? kWhite : kDisabled, action);
    return x + as.x + 2.0f * fs;
  }

  // The key art follows the game directory: launcher_background.png or .jpg in
  // the app's user data root wins, then the disc's own art.
  void EnsureArt() {
    if (art_checked_ && art_checked_dir_ == game_dir_) return;
    art_checked_ = true;
    art_checked_dir_ = game_dir_;
    std::filesystem::path source;
    std::error_code ec;
    for (const char* name : {"launcher_background.png", "launcher_background.jpg"}) {
      const std::filesystem::path candidate = defaults_.user_data_root / name;
      if (std::filesystem::is_regular_file(candidate, ec)) {
        source = candidate;
        break;
      }
    }
    if (source.empty() && IsGameDir(game_dir_)) {
      const std::filesystem::path candidate = std::filesystem::path(game_dir_) / "nxeart";
      if (std::filesystem::is_regular_file(candidate, ec)) source = candidate;
    }
    if (source == art_source_) return;
    art_source_ = source;
    art_.Reset();
    if (!source.empty()) art_.Load(source, immediate_drawer_);
  }

  // The key art at full strength above the cut, the title's paper below it,
  // the rulers crossing both. Without art the paper fills the window.
  void DrawBackground(ImGuiIO& io, const Type& type) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 size = io.DisplaySize;
    const float fs = type.fs;
    const float cut = type.Snap(kCutUnits * fs);
    if (art_.art()) {
      AddImageCoverTop(dl, art_.art(), ImVec2(0.0f, 0.0f), ImVec2(size.x, cut), kWhite);
      // The left third is the first-run pages' paper, so the type on it reads
      // as it does there; the art comes in from the right.
      const ImU32 solid = IM_COL32(242, 241, 238, 240), clear = IM_COL32(242, 241, 238, 0);
      dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(size.x * 0.34f, cut), solid);
      dl->AddRectFilledMultiColor(ImVec2(size.x * 0.34f, 0.0f), ImVec2(size.x * 0.64f, cut), solid, clear, clear,
                                  solid);
    } else {
      dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(size.x, cut), kPaper);
    }
    dl->AddRectFilled(ImVec2(0.0f, cut), size, kPaper);
    // Shade falling off towards the sheet's edges, as on the first-run pages.
    const ImU32 clear = IM_COL32(140, 140, 138, 0), shade = IM_COL32(140, 140, 138, 70);
    const float bx = size.x * 0.2f;
    dl->AddRectFilledMultiColor(ImVec2(0.0f, cut), ImVec2(bx, size.y), shade, clear, clear, shade);
    dl->AddRectFilledMultiColor(ImVec2(size.x - bx, cut), size, clear, shade, shade, clear);
    dl->AddRectFilledMultiColor(ImVec2(0.0f, size.y * 0.8f), size, clear, clear, shade, shade);
    // The cut: a pen stroke along the sheet's top edge, the rulers clear of it.
    const float pen = std::max(2.0f, std::round(0.3f * fs * type.scale)) / type.scale;
    dl->AddRectFilled(ImVec2(0.0f, cut - pen * 0.5f), ImVec2(size.x, cut + pen * 0.5f), kPen);
    DrawRulers(dl, type, size, cut);
  }

  void ScanMods() {
    mods_.clear();
    std::error_code ec;
    const std::filesystem::path root = mods_root();
    if (std::filesystem::is_directory(root, ec)) {
      for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        if (entry.is_directory(ec) && IsGameDir(entry.path() / "game")) {
          mods_.push_back({entry.path().filename().string(), entry.path()});
        }
      }
    }
    if (mod_index_ > static_cast<int>(mods_.size())) mod_index_ = 0;
  }

  // SDL's native dialogs report through a callback; the result is parked and
  // consumed on the next draw. A null list is a failure, empty a cancel.
  static bool DialogFailed(LauncherDialog* self, const char* const* filelist) {
    if (filelist) return false;
    const std::string error = SDL_GetError();
    REXLOG_ERROR("[launcher] file dialog failed: {}", error);
    std::lock_guard<std::mutex> lock(self->pending_mutex_);
    self->pending_status_ = "file dialog failed: " + error;
    return true;
  }
  static void SDLCALL OnFolderChosen(void* userdata, const char* const* filelist, int) {
    auto* self = static_cast<LauncherDialog*>(userdata);
    if (DialogFailed(self, filelist)) return;
    std::lock_guard<std::mutex> lock(self->pending_mutex_);
    if (filelist[0]) self->pending_folder_ = filelist[0];
  }
  static void SDLCALL OnModFolderChosen(void* userdata, const char* const* filelist, int) {
    auto* self = static_cast<LauncherDialog*>(userdata);
    if (DialogFailed(self, filelist)) return;
    std::lock_guard<std::mutex> lock(self->pending_mutex_);
    if (filelist[0]) self->pending_mod_folder_ = filelist[0];
  }
  // One picker serves both forms of the game: a disc image, or default.xex
  // picked inside an extracted folder, which names that folder.
  static void SDLCALL OnGameFileChosen(void* userdata, const char* const* filelist, int) {
    auto* self = static_cast<LauncherDialog*>(userdata);
    if (DialogFailed(self, filelist) || !filelist[0]) return;
    const std::filesystem::path path = filelist[0];
    std::string name = path.filename().string();
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    std::lock_guard<std::mutex> lock(self->pending_mutex_);
    if (name == "default.xex") {
      self->pending_folder_ = path.parent_path().string();
    } else if (name.size() > 4 && name.compare(name.size() - 4, 4, ".iso") == 0) {
      self->pending_iso_ = path.string();
    } else {
      self->pending_status_ = "pick the disc image, or default.xex inside the extracted folder";
    }
  }
  void OnFileDrop(rex::ui::FileDropEvent& e) override {
    const std::filesystem::path path = e.filename();
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    std::error_code ec;
    std::lock_guard<std::mutex> lock(pending_mutex_);
    if (std::filesystem::is_directory(path, ec)) {
      if (IsGameDir(path)) {
        pending_folder_ = path.string();
      } else if (IsGameDir(game_dir_) && !InstallJob::Archives(path, game_dir_).empty()) {
        pending_mod_folder_ = path.string();
      } else {
        pending_status_ = "no default.xex or CFB Revamped archives in " + path.string();
      }
    } else if (ext == ".iso") {
      pending_iso_ = path.string();
    } else {
      pending_status_ = "drop a disc ISO or an extracted game folder";
    }
  }

  // The dialogs are owned by the launcher's window, so they open over it.
  SDL_Window* ParentWindow() const {
    auto* sdl = dynamic_cast<rex::ui::WindowSDL*>(window_);
    return sdl ? sdl->sdl_window() : nullptr;
  }
  void BrowseFolder() {
    REXLOG_INFO("[launcher] folder dialog requested");
    SDL_ShowOpenFolderDialog(&LauncherDialog::OnFolderChosen, this, ParentWindow(),
                             game_dir_[0] ? game_dir_ : nullptr, false);
  }
  void BrowseModFolder() {
    REXLOG_INFO("[launcher] mod folder dialog requested");
    SDL_ShowOpenFolderDialog(&OnModFolderChosen, this, ParentWindow(), nullptr, false);
  }
  void BrowseGameFile() {
    REXLOG_INFO("[launcher] disc image dialog requested");
    static const SDL_DialogFileFilter filters[] = {{"Disc image or default.xex", "iso;xex"}, {"All files", "*"}};
    SDL_ShowOpenFileDialog(&LauncherDialog::OnGameFileChosen, this, ParentWindow(), filters, 2, nullptr, false);
  }
  void PollDialogs() {
    std::string folder, iso, mod_folder, dropped_status;
    {
      std::lock_guard<std::mutex> lock(pending_mutex_);
      mod_folder.swap(pending_mod_folder_);
      folder.swap(pending_folder_);
      iso.swap(pending_iso_);
      dropped_status.swap(pending_status_);
    }
    if (!dropped_status.empty()) status_ = std::move(dropped_status);
    if (!mod_folder.empty()) StartInstall(mod_folder);
    PollInstall();
    if (!folder.empty()) {
      std::snprintf(game_dir_, sizeof(game_dir_), "%s", folder.c_str());
      status_.clear();
      if (IsGameDir(game_dir_)) SaveChoices();
    }
    if (!iso.empty()) StartExtraction(iso);
    if (extraction_ && !extraction_->running() && !extraction_consumed_) {
      extraction_consumed_ = true;
      if (extraction_->succeeded()) {
        std::snprintf(game_dir_, sizeof(game_dir_), "%s", extraction_->out_dir().string().c_str());
        status_.clear();
        SaveChoices();
        extraction_.reset();
      } else {
        status_ = "extraction failed: " + extraction_->message();
        extraction_.reset();
      }
    }
  }

  // A finished installation is scanned into the list and selected.
  void PollInstall() {
    if (!install_ || install_->running() || install_consumed_) return;
    install_consumed_ = true;
    if (install_->succeeded()) {
      mod_prompted_ = true;
      rex::cvar::SetFlagByName("launcher_mod_prompted", "true");
      ScanMods();
      for (size_t i = 0; i < mods_.size(); ++i) {
        if (mods_[i].root == install_->mod_root()) mod_index_ = static_cast<int>(i) + 1;
      }
      focus_ = kTileMod;
      status_.clear();
    } else {
      status_ = "install failed: " + install_->message();
    }
    install_.reset();
  }

  // The offer is made once; afterwards the VERSION tile carries INSTALL MOD.
  void SkipModStep() {
    mod_prompted_ = true;
    rex::cvar::SetFlagByName("launcher_mod_prompted", "true");
    SaveChoices();
  }

  void StartInstall(const std::string& folder) {
    if (!IsGameDir(game_dir_)) {
      status_ = "add the game files first";
      return;
    }
    const std::filesystem::path source = folder;
    const auto archives = InstallJob::Archives(source, game_dir_);
    if (archives.empty()) {
      status_ = "that folder has no replacement archives (qkl_*.ast)";
      return;
    }
    // Named after the folder the files came from, unless it is the known set.
    std::string name = source.filename().string();
    if (name.empty()) name = source.parent_path().filename().string();
    if (archives.size() >= 6) name = "CFB Revamped";
    const std::filesystem::path root = mods_root() / name;
    std::error_code ec;
    std::filesystem::create_directories(mods_root(), ec);
    install_ = std::make_unique<InstallJob>();
    install_consumed_ = false;
    install_->Start(source, game_dir_, root);
    REXLOG_INFO("[launcher] installing mod '{}' from '{}' into '{}'", name, folder, root.string());
  }

  void StartExtraction(const std::string& iso) {
    if (extraction_ && extraction_->running()) return;
    extraction_ = std::make_unique<ExtractionJob>();
    extraction_consumed_ = false;
    status_.clear();
    const std::filesystem::path out = defaults_.user_data_root / "game";
    REXLOG_INFO("[launcher] extracting '{}' to '{}'", iso, out.string());
    extraction_->Start(iso, out);
  }


  // The game folder and display choices, saved in the app's config. A mod's
  // own roots are not saved, so a stock start cannot pick them up.
  void SaveChoices() {
    rex::cvar::SetFlagByName("game_data_root", std::string(game_dir_));
    const std::string scale = std::to_string(scale_index_ + 1);
    rex::cvar::SetFlagByName("draw_resolution_scale_x", scale);
    rex::cvar::SetFlagByName("draw_resolution_scale_y", scale);
    rex::cvar::SetFlagByName("fullscreen", fullscreen_ ? "true" : "false");
    std::error_code ec;
    std::filesystem::create_directories(defaults_.config_path.parent_path(), ec);
    rex::cvar::SaveConfig(defaults_.config_path);
  }

  void Play() {
    if (!IsGameDir(game_dir_) || launching_) return;
    launching_ = true;
  }

  // Polls the connected pad and merges it with the keyboard into one set of
  // navigation edges for this frame.
  void PollPad() {
    Nav nav;
    nav.up = ImGui::IsKeyPressed(ImGuiKey_UpArrow);
    nav.down = ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_Tab);
    nav.left = ImGui::IsKeyPressed(ImGuiKey_LeftArrow);
    nav.right = ImGui::IsKeyPressed(ImGuiKey_RightArrow);
    nav.accept = ImGui::IsKeyPressed(ImGuiKey_Enter);
    nav.back = ImGui::IsKeyPressed(ImGuiKey_Escape);
    nav.reset = ImGui::IsKeyPressed(ImGuiKey_Backspace);
    if (pad_.subsystem) {
      if (pad_.gamepad && !SDL_GamepadConnected(pad_.gamepad)) {
        SDL_CloseGamepad(pad_.gamepad);
        pad_.gamepad = nullptr;
        pad_.name.clear();
        REXLOG_INFO("[launcher] gamepad removed");
      }
      if (!pad_.gamepad) {
        int count = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        if (ids && count > 0) {
          pad_.gamepad = SDL_OpenGamepad(ids[0]);
          if (pad_.gamepad) {
            const char* name = SDL_GetGamepadName(pad_.gamepad);
            pad_.name = name ? name : "";
            REXLOG_INFO("[launcher] gamepad '{}' drives the launcher", pad_.name);
          }
        }
        SDL_free(ids);
      }
      if (pad_.gamepad) {
        static const SDL_GamepadButton kButtons[Pad::kCount] = {
            SDL_GAMEPAD_BUTTON_DPAD_UP,   SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT,
            SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_SOUTH,     SDL_GAMEPAD_BUTTON_EAST,
            SDL_GAMEPAD_BUTTON_WEST,       SDL_GAMEPAD_BUTTON_START};
        bool edge[Pad::kCount];
        for (int i = 0; i < Pad::kCount; ++i) {
          const bool now = SDL_GetGamepadButton(pad_.gamepad, kButtons[i]);
          edge[i] = now && !pad_.held[i];
          pad_.held[i] = now;
        }
        // The left stick steps once per push past the threshold.
        const int16_t ax = SDL_GetGamepadAxis(pad_.gamepad, SDL_GAMEPAD_AXIS_LEFTX);
        const int16_t ay = SDL_GetGamepadAxis(pad_.gamepad, SDL_GAMEPAD_AXIS_LEFTY);
        const int dx = ax > 18000 ? 1 : ax < -18000 ? -1 : 0;
        const int dy = ay > 18000 ? 1 : ay < -18000 ? -1 : 0;
        nav.up = nav.up || edge[0] || (dy < 0 && pad_.stick_y >= 0);
        nav.down = nav.down || edge[1] || (dy > 0 && pad_.stick_y <= 0);
        nav.left = nav.left || edge[2] || (dx < 0 && pad_.stick_x >= 0);
        nav.right = nav.right || edge[3] || (dx > 0 && pad_.stick_x <= 0);
        pad_.stick_x = dx;
        pad_.stick_y = dy;
        nav.accept = nav.accept || edge[4] || edge[7];
        nav.back = nav.back || edge[5];
        nav.reset = nav.reset || edge[6];
      }
    }
    nav_ = nav;
  }

  void ReleasePad() {
    if (pad_.gamepad) {
      SDL_CloseGamepad(pad_.gamepad);
      pad_.gamepad = nullptr;
    }
    if (pad_.subsystem) {
      SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
      pad_.subsystem = false;
    }
  }

  // The prompt bar names the pad's buttons while one is connected.
  const char* AcceptCap() const { return pad_.gamepad ? "A" : "ENTER"; }
  const char* BackCap() const { return pad_.gamepad ? "B" : "ESC"; }
  const char* ResetCap() const { return pad_.gamepad ? "X" : "BACKSPACE"; }

  void LaunchNow() {
    ReleasePad();
    const std::filesystem::path game_dir = game_dir_;
    if (!IsGameDir(game_dir)) return;
    rex::PathConfig paths = defaults_;
    paths.game_data_root = game_dir;
    SaveChoices();
    const std::string scale = std::to_string(scale_index_ + 1);

    if (mod_index_ > 0) {
      const Mod& mod = mods_[mod_index_ - 1];
      paths.game_data_root = mod.root / "game";
      paths.user_data_root = mod.root / "userdata";
      std::error_code ec;
      std::filesystem::create_directories(paths.user_data_root, ec);
      if (std::filesystem::is_directory(mod.root / "dlc", ec)) {
        rex::cvar::SetFlagByName("install_content", (mod.root / "dlc").string());
      }
      REXLOG_INFO("[launcher] mod '{}' selected", mod.name);
    }
    REXLOG_INFO("[launcher] play: game '{}' user data '{}' scale {}x", paths.game_data_root.string(),
                paths.user_data_root.string(), scale);
    auto resume = std::move(resume_);
    rex::ui::Window* window = window_;
    const bool fullscreen = fullscreen_;
    Close();
    resume(paths);
    // Only once the runtime is up: switching first leaves the launcher's
    // last frame in a corner of a fullscreen surface while setup runs.
    if (window) window->SetFullscreen(fullscreen);
  }

  static constexpr const char* kExecutableName =
#if defined(_WIN32)
      "ncaafootball14.exe";
#else
      "ncaafootball14";
#endif

  rex::ui::ImmediateDrawer* immediate_drawer_ = nullptr;
  rex::ui::WindowedAppContext& app_context_;
  rex::ui::Window* window_ = nullptr;
  rex::PathConfig defaults_;
  KeyArt art_;
  std::filesystem::path art_source_;
  std::string art_checked_dir_;
  bool art_checked_ = false;
  std::function<void(rex::PathConfig)> resume_;
  char game_dir_[1024] = {};
  std::vector<Mod> mods_;
  int mod_index_ = 0;
  int scale_index_ = 0;
  static constexpr size_t kInputZOrder = 128;
  int focus_ = kTileMod;
  // The pad the launcher polls while no runtime exists, and this frame's
  // merged keyboard and pad navigation.
  struct Pad {
    static constexpr int kCount = 8;
    bool subsystem = false;
    SDL_Gamepad* gamepad = nullptr;
    std::string name;
    bool held[kCount] = {};
    int stick_x = 0;
    int stick_y = 0;
  } pad_;
  struct Nav {
    bool up = false, down = false, left = false, right = false, accept = false, back = false, reset = false;
  } nav_;
  bool setup_session_ = false;
  bool controls_page_ = false;
  int controls_focus_ = 0;
  int capturing_ = -1;
  int capture_ended_frame_ = -1000;
  std::unique_ptr<InstallJob> install_;
  bool install_consumed_ = false;
  std::string pending_mod_folder_;
  bool fullscreen_ = true;
  bool launching_ = false;
  int launch_frames_ = 0;
  bool mod_prompted_ = false;
  std::string status_;
  std::unique_ptr<ExtractionJob> extraction_;
  bool extraction_consumed_ = false;
  std::mutex pending_mutex_;
  std::string pending_folder_;
  std::string pending_iso_;
  std::string pending_status_;
};

// Whether this start should show the launcher: not when the game directory was
// given on the command line, or when the launcher is switched off.
inline bool ShouldShow() {
  if (!REXCVAR_GET(launcher)) return false;
  if (rex::cvar::GetFlagSource("game_data_root") != rex::cvar::Source::kCommandLine) return true;
  // A shortcut pins a version on the command line; if its files are gone,
  // show the launcher with the problem rather than failing to start.
  return !LauncherDialog::IsGameDir(rex::cvar::Query<std::string>("game_data_root"));
}

}  // namespace ncaa14::launcher
