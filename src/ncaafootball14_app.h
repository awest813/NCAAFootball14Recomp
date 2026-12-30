// ncaafootball14 - ReXGlue Recompiled Project

#pragma once

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <timeapi.h>
#endif

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/rex_app.h>
#include <rex/system/gpu_plugin.h>
#include <rex/ui/presenter.h>

REXCVAR_DEFINE_STRING(gpu_backend, "vulkan", "GPU",
                      "Graphics API backend for the Xenos plugin: vulkan, d3d12, or any.");

#include "ncaa14_cluster_trace.h"
#include "ncaa14_highlight_trace.h"
#include "ncaa14_launcher.h"
#include "ncaa14_perf_hud.h"
#include "ncaa14_resource_load_trace.h"
#include "ncaa14_shadow_trace.h"
#include "ncaa14_service_trace.h"
#include "ncaa14_windows_polish.h"

// The load-flow step that requests in-game services, the step that drains that
// request, and the loading-state transition into pregame.
REX_EXTERN(__imp__sub_82836FD0);
REX_EXTERN(__imp__sub_82837750);
REX_EXTERN(__imp__sub_824F9EA8);

namespace ncaa14 {

// Guest addresses for the base disc (0.0.0.2, no title update).
constexpr uint32_t kStartInGameServicesStep = 0x82836FD0;
constexpr uint32_t kDrainServicesStep = 0x82837750;
constexpr uint32_t kLoadingTransition = 0x824F9EA8;
constexpr uint32_t kFlowDrainReceiverPtr = 0x83DD1A38;
constexpr uint32_t kGameIdMgrPtr = 0x83E51888;

// A mascot game can reach pregame before the queued service request is drained,
// so the transition waits for the GameIDMgr singleton to exist.
inline std::atomic<bool> g_ingame_services_requested{false};
inline std::atomic<uint32_t> g_transition_deferrals{0};

// About 10 s of loading frames; if the services never come up, proceed rather
// than hang.
constexpr uint32_t kMaxTransitionDeferrals = 300;

}  // namespace ncaa14

REX_HOOK_RAW(ncaa14_fix_start_ingame_services) {
  if (ncaa14::trace::Enabled()) {
    ncaa14::trace::Mark(base, "start-services enter", ctx.lr, ctx.r3.u32);
  }
  __imp__sub_82836FD0(ctx, base);
  if (ncaa14::trace::Enabled()) {
    ncaa14::trace::MarkDone(base, "start-services exit", ctx.r3.u32);
  }
  if ((ctx.r3.u32 & 0xFF) != 0) {
    ncaa14::g_ingame_services_requested.store(true, std::memory_order_release);
  }
}

REX_HOOK_RAW(ncaa14_fix_loading_transition) {
  if (ncaa14::g_ingame_services_requested.load(std::memory_order_acquire)) {
    auto guest_u32 = [base](uint32_t address) {
      return rex::memory::load_and_swap<uint32_t>(base + address);
    };
    // Keep running the drain step the loading state ran every frame, so that
    // entering pregame does not stop the queue being serviced.
    const uint32_t receiver = guest_u32(ncaa14::kFlowDrainReceiverPtr);
    uint32_t drained = 1;
    if (receiver != 0) {
      const auto saved_r3 = ctx.r3;
      const auto saved_r4 = ctx.r4;
      const auto saved_f1 = ctx.f1;
      const auto saved_lr = ctx.lr;
      ctx.r3.u32 = receiver;
      __imp__sub_82837750(ctx, base);
      drained = ctx.r3.u32 & 0xFF;
      ctx.r3 = saved_r3;
      ctx.r4 = saved_r4;
      ctx.f1 = saved_f1;
      ctx.lr = saved_lr;
    }
    const bool constructed = guest_u32(ncaa14::kGameIdMgrPtr) != 0;
    if (drained != 0 && constructed) {
      const uint32_t deferred = ncaa14::g_transition_deferrals.exchange(0);
      ncaa14::g_ingame_services_requested.store(false, std::memory_order_release);
      if (deferred != 0) {
        REXLOG_INFO("[pregame] in-game services ready; transition proceeds after {} deferred frame(s)",
                    deferred);
      }
    } else {
      const uint32_t deferred = ncaa14::g_transition_deferrals.fetch_add(1) + 1;
      if (deferred == 1) {
        REXLOG_INFO("[pregame] holding loading->pregame transition until in-game services are up "
                    "(drained={} GameIDMgr constructed={})",
                    drained, constructed ? 1 : 0);
      }
      if (deferred <= ncaa14::kMaxTransitionDeferrals) {
        ctx.r3.u32 = 0;
        return;
      }
      REXLOG_ERROR("[pregame] in-game services still absent after {} deferred frames; proceeding",
                   deferred - 1);
      ncaa14::g_transition_deferrals.store(0);
      ncaa14::g_ingame_services_requested.store(false, std::memory_order_release);
    }
  }
  __imp__sub_824F9EA8(ctx, base);
}

class Ncaafootball14App : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(
      rex::ui::WindowedAppContext& ctx) {
    return std::unique_ptr<Ncaafootball14App>(new Ncaafootball14App(ctx, "ncaafootball14",
        PPCImageConfig));
  }

  // The launcher runs before the runtime exists and resumes initialisation
  // with the chosen paths. A run that passes --game_data_root skips it.
  std::optional<rex::PathConfig> OnFinalizePaths(
      const rex::PathConfig& defaults, std::function<void(rex::PathConfig)> resume) override {
    if (!ncaa14::launcher::ShouldShow() || !imgui_drawer()) {
      return defaults;
    }
    ncaa14::win::ApplyDarkTitleBar();
    REXLOG_INFO("[launcher] shown (game directory {})",
                defaults.game_data_root.empty() ? "not set" : "from config");
    new ncaa14::launcher::LauncherDialog(imgui_drawer(), immediate_drawer(), app_context(),
                                         window(), defaults, std::move(resume));
    return std::nullopt;
  }

  void OnConfigureFonts(ImFontAtlas* atlas) override {
    if (!ncaa14::launcher::ShouldShow()) return;
    const float dpi_scale =
        window() ? float(window()->GetDpi()) / float(window()->GetMediumDpi()) : 1.0f;
    ncaa14::launcher::ConfigureFonts(atlas, dpi_scale);
  }

  void OnPostSetup() override {
    if (!ncaa14::trace::Install(runtime()->function_dispatcher())) {
      REXLOG_ERROR("service trace requested but incomplete; its ordering cannot be trusted");
    }
    if (!ncaa14::cluster::Install(runtime()->function_dispatcher(), runtime()->memory())) {
      REXLOG_ERROR("sideline texture build trace requested but incomplete");
    }
    if (!ncaa14::highlight::Install(runtime()->function_dispatcher())) {
      REXLOG_ERROR("highlight export trace requested but incomplete");
    }
    if (!ncaa14::resload::Install(runtime()->function_dispatcher())) {
      REXLOG_ERROR("resource load trace requested but incomplete");
    }
    if (!ncaa14::shadow::Install(runtime()->function_dispatcher())) {
      REXLOG_ERROR("shadow renderer trace requested but incomplete");
    }

    // Install the in-game service ordering. REX_NCAA_PREGAME_CONTROL is a
    // diagnostic that restores the unordered behaviour.
    if (std::getenv("REX_NCAA_PREGAME_CONTROL") != nullptr) {
      REXLOG_WARN("REX_NCAA_PREGAME_CONTROL set; in-game service startup ordering NOT installed");
    } else if (!runtime()->function_dispatcher()->SetFunction(ncaa14::kStartInGameServicesStep,
                                                              &ncaa14_fix_start_ingame_services) ||
               !runtime()->function_dispatcher()->SetFunction(ncaa14::kLoadingTransition,
                                                              &ncaa14_fix_loading_transition)) {
      REXLOG_ERROR("could not order in-game service startup; mascot pregame may crash");
    }

    if (std::getenv("REX_NCAA_NO_READBACK") != nullptr) {
      REXLOG_WARN("REX_NCAA_NO_READBACK set; the field will render black in daylight");
    } else if (!rex::cvar::HasNonDefaultValue("readback_resolve")) {
      // In daylight the title relights the field on the GPU and reads the result
      // back with the CPU; without readback that read returns zeros.
      if (rex::cvar::SetFlagByName("readback_resolve", "fast")) {
        REXLOG_INFO("resolve readback enabled: fast");
      } else {
        REXLOG_ERROR("could not enable resolve readback; the field will render black");
      }
    }

    // Apply any launcher-updated present effect (OFF / CAS / FSR) immediately
    // without requiring an extra restart.
    if (auto* gs = runtime() ? runtime()->graphics_system() : nullptr) {
      if (auto* presenter = gs->presenter()) {
        presenter->RefreshGuestOutputPaintConfigFromCVar();
      }
      if (imgui_drawer() && window()) {
        perf_hud_ = new ncaa14::PerfHudDialog(imgui_drawer(), window(), gs);
      }
    }
    ncaa14::win::ApplyDarkTitleBar();

    StartInputFeed();
    StartPerfMonitor();
  }

  void OnShutdown() override {
    if (perf_hud_) {
      perf_hud_->DetachAndClose();
      perf_hud_ = nullptr;
    }
    perf_stop_.store(true, std::memory_order_release);
    if (perf_thread_.joinable()) {
      perf_thread_.join();
    }
    input_feed_stop_.store(true, std::memory_order_release);
    if (input_feed_thread_.joinable()) {
      input_feed_thread_.join();
    }
    ncaa14::win::RestoreProcessOptimizations();
  }

  // The title renders through the Xenos plugin. A double-click passes no
  // flags, so it is the default unless another plugin is named.
  void OnPreSetup(rex::RuntimeConfig& config) override {
    ncaa14::win::ApplyProcessOptimizations();
    ncaa14::win::InstallCrashDialog();
    if (config.gpu_plugin.empty()) config.gpu_plugin = "xenos";
    // Avoid visual tearing while keeping Vulkan presentation non-blocking:
    // VulkanPresenter prefers MAILBOX (tear-free, non-blocking) and falls back
    // to IMMEDIATE on drivers without MAILBOX (e.g. Intel Arc Windows) so FIFO
    // VSync never stalls GPU resolve readback fences.
    auto set_default = [](const char* name, const char* value) {
      if (rex::cvar::GetFlagSource(name) == rex::cvar::Source::kDefault) {
        rex::cvar::SetFlagByName(name, value);
      }
    };
    set_default("vulkan_allow_present_mode_mailbox", "true");
    set_default("vulkan_allow_present_mode_immediate", "true");
    set_default("vulkan_immediate_dwm_flush", "false");
    set_default("d3d12_allow_variable_refresh_rate_and_tearing", "false");
    // Basic graphic enhancement: FidelityFX CAS sharpening by default (crisp
    // edges with minimal GPU cost). Explicit config or CLI flags still win.
    set_default("present_effect", "cas");
    set_default("present_cas_additional_sharpness", "0.35");

    // Prefer Vulkan when compiled into the plugin (it implements fence-tracked
    // fast resolve readback for the field relight and avoids D3D12 ROV/RTV
    // quirks on Intel Arc), falling back to the plugin's default backend.
    if (!config.graphics && !config.gpu_plugin.empty()) {
      const std::string backend = REXCVAR_GET(gpu_backend);
      if (!backend.empty() && backend != "any") {
        config.graphics = rex::system::LoadGpuPlugin(config.gpu_plugin, backend);
        if (!config.graphics) {
          REXLOG_WARN("GPU backend '{}' unavailable; falling back to default backend", backend);
        }
      }
      if (!config.graphics) {
        config.graphics = rex::system::LoadGpuPlugin(config.gpu_plugin);
      }
    }
    // Apply GPU-plugin cvars after the plugin DLL has registered them.
    // Default to RTV on D3D12 so Intel Arc GPUs avoid ROV menu corruption and
    // 15-fps stalls; batch Vulkan PM4 buffers into one submission per frame
    // (fences/waits still flush on demand) to cut driver submission overhead.
    set_default("render_target_path_d3d12", "rtv");
    set_default("vulkan_submit_on_primary_buffer_end", "false");
    // Exact Xenos D24FS8 float24 depth conversion in pixel shaders prevents
    // far-plane skybox and distant stadium Z-clipping (black skyboxes / dark
    // silhouettes in CFB Revamped and Stock) while maintaining locked 60 FPS.
    set_default("depth_float24_round", "true");
    set_default("depth_float24_convert_in_pixel_shader", "true");

    // When internal resolution scaling (1440p / 4K+) is active, give the
    // texture cache headroom for scaled render targets and sample from the
    // center of each scaled block during field-relight readback downscale.
    const int32_t scale_x = rex::cvar::Query<int32_t>("draw_resolution_scale_x");
    const int32_t scale_y = rex::cvar::Query<int32_t>("draw_resolution_scale_y");
    if (scale_x > 1 || scale_y > 1) {
      set_default("readback_resolve_half_pixel_offset", "true");
      set_default("texture_cache_memory_limit_soft", "1024");
      set_default("texture_cache_memory_limit_hard", "2048");
    }

    // Default to keyboard and mouse on desktop; on Steam Deck / Gamescope
    // Gaming Mode, default to gamepad-first + fullscreen native 720p for locked
    // 60 FPS and battery efficiency. Explicit config or CLI flags always win.
    const bool steam_deck = ncaa14::launcher::IsSteamDeck();
    if (steam_deck) {
      set_default("mnk_mode", "false");
      set_default("fullscreen", "true");
    } else {
      set_default("mnk_mode", "true");
    }
    if (ncaa14::launcher::ShouldShow()) ncaa14::launcher::PrepareWindow();
  }

 private:
  // Optional automated test feed (NCAA14_INPUT_FILE): reads "down <vk>" /
  // "up <vk>" lines appended to the file and injects them into the window's
  // input queue without touching desktop focus.
  void StartInputFeed() {
    const char* file = std::getenv("NCAA14_INPUT_FILE");
    if (!file || !*file || !window()) return;
    std::string path = file;
    rex::ui::Window* win = window();
    input_feed_stop_.store(false, std::memory_order_release);
    REXLOG_INFO("[test] following NCAA14_INPUT_FILE '{}'", path);
    input_feed_thread_ = std::thread([this, win, path = std::move(path)] {
      std::streamoff consumed = 0;
      std::vector<std::string> lines;
      while (!input_feed_stop_.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        lines.clear();
        {
          std::ifstream in(path, std::ios::binary);
          if (!in.is_open()) continue;
          in.seekg(0, std::ios::end);
          if (in.tellg() < consumed) consumed = 0;
          in.seekg(consumed);
          std::string line;
          while (std::getline(in, line) && !in.eof()) {
            consumed = in.tellg();
            lines.push_back(std::move(line));
          }
        }
        for (const auto& line : lines) {
          if (input_feed_stop_.load(std::memory_order_acquire)) break;
          std::istringstream words(line);
          std::string verb;
          unsigned vk = 0;
          if (!(words >> verb >> vk)) continue;
          using Kind = rex::ui::Window::InjectedInput::Kind;
          if (verb == "down" || verb == "up") {
            win->QueueInjectedInput({verb == "down" ? Kind::kKeyDown : Kind::kKeyUp,
                                     static_cast<rex::ui::VirtualKey>(vk),
                                     rex::ui::MouseEvent::Button::kLeft, 0, 0});
          }
        }
      }
    });
  }

  // Optional 1 Hz swap-rate telemetry (NCAA14_PERF=1) for verifying 60 FPS.
  void StartPerfMonitor() {
    const char* env = std::getenv("NCAA14_PERF");
    if (!env || !*env || env[0] == '0') return;
    auto* gs = runtime() ? runtime()->graphics_system() : nullptr;
    if (!gs) return;
    perf_stop_.store(false, std::memory_order_release);
    perf_thread_ = std::thread([this, gs] {
      uint64_t prev_swaps = gs->swap_count();
      auto prev_time = std::chrono::steady_clock::now();
      while (!perf_stop_.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        if (perf_stop_.load(std::memory_order_acquire)) break;
        const auto now = std::chrono::steady_clock::now();
        const uint64_t cur_swaps = gs->swap_count();
        const double secs =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - prev_time).count() / 1000.0;
        const double fps = secs > 0.0 ? double(cur_swaps - prev_swaps) / secs : 0.0;
        REXLOG_INFO("[perf] fps={:.1f} swaps={}", fps, cur_swaps);
        prev_swaps = cur_swaps;
        prev_time = now;
      }
    });
  }

  ncaa14::PerfHudDialog* perf_hud_ = nullptr;
  std::atomic<bool> input_feed_stop_{false};
  std::thread input_feed_thread_;
  std::atomic<bool> perf_stop_{false};
  std::thread perf_thread_;
};
