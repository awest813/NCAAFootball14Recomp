// Lightweight in-game performance HUD overlay toggled with F3 (or --show_fps).
// Draws zero geometry when hidden so it adds no overhead during normal play.

#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

#include <imgui.h>
#include <rex/cvar.h>
#include <rex/system/interfaces/graphics.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/imgui_drawer.h>
#include <rex/ui/virtual_key.h>
#include <rex/ui/window.h>
#include <rex/ui/window_listener.h>

REXCVAR_DEFINE_BOOL(show_fps, false, "UI",
                    "Show the in-game performance HUD overlay (toggle with F3).");

namespace ncaa14 {

class PerfHudDialog final : public rex::ui::ImGuiDialog,
                            private rex::ui::WindowInputListener {
 public:
  PerfHudDialog(rex::ui::ImGuiDrawer* drawer, rex::ui::Window* window,
                rex::system::IGraphicsSystem* gs)
      : rex::ui::ImGuiDialog(drawer), window_(window), gs_(gs) {
    visible_ = REXCVAR_GET(show_fps);
    if (const char* env = std::getenv("NCAA14_HUD"); env && *env && env[0] != '0') {
      visible_ = true;
    }
    if (window_) {
      window_->AddInputListener(this, kInputZOrder);
    }
    last_sample_time_ = std::chrono::steady_clock::now();
    last_swap_time_ = last_sample_time_;
    last_swap_count_ = gs_ ? gs_->swap_count() : 0;
    last_frame_swap_count_ = last_swap_count_;
  }

  ~PerfHudDialog() override {
    if (window_) {
      window_->RemoveInputListener(this);
      window_ = nullptr;
    }
  }

  void DetachAndClose() {
    if (window_) {
      window_->RemoveInputListener(this);
      window_ = nullptr;
    }
    gs_ = nullptr;
    Close();
  }

 private:
  static constexpr size_t kInputZOrder = 96;
  static constexpr size_t kFrameWindow = 120;

  void OnKeyDown(rex::ui::KeyEvent& e) override {
    if (e.virtual_key() == rex::ui::VirtualKey::kF3 && !e.prev_state()) {
      visible_ = !visible_;
      rex::cvar::SetFlagByName("show_fps", visible_ ? "true" : "false");
      e.set_handled(true);
    }
  }

  void OnDraw(ImGuiIO& io) override {
    if (!visible_ || !gs_) return;

    const auto now = std::chrono::steady_clock::now();
    const uint64_t swaps = gs_->swap_count();

    // Record per-swap frame interval for 1% low calculation.
    if (swaps > last_frame_swap_count_) {
      const double dt_ms =
          std::chrono::duration<double, std::milli>(now - last_swap_time_).count();
      const uint64_t delta_swaps = swaps - last_frame_swap_count_;
      const float per_swap_ms = static_cast<float>(dt_ms / double(delta_swaps));
      if (per_swap_ms > 0.1f && per_swap_ms < 500.0f) {
        frame_times_[frame_cursor_] = per_swap_ms;
        frame_cursor_ = (frame_cursor_ + 1) % kFrameWindow;
        if (frame_filled_ < kFrameWindow) ++frame_filled_;
      }
      last_swap_time_ = now;
      last_frame_swap_count_ = swaps;
    }

    // Update displayed FPS every 250ms for readable stability.
    const double elapsed_s = std::chrono::duration<double>(now - last_sample_time_).count();
    if (elapsed_s >= 0.25) {
      const uint64_t dswaps = (swaps >= last_swap_count_) ? (swaps - last_swap_count_) : 0;
      fps_ = static_cast<float>(double(dswaps) / elapsed_s);
      frame_ms_ = (fps_ > 0.1f) ? (1000.0f / fps_) : 0.0f;
      last_sample_time_ = now;
      last_swap_count_ = swaps;

      if (frame_filled_ >= 10) {
        std::array<float, kFrameWindow> sorted{};
        std::copy_n(frame_times_.begin(), frame_filled_, sorted.begin());
        std::sort(sorted.begin(), sorted.begin() + frame_filled_);
        // 99th percentile frame time -> 1% low FPS.
        const size_t idx = (frame_filled_ * 99) / 100;
        const float p99_ms = sorted[std::min(idx, frame_filled_ - 1)];
        low1_fps_ = (p99_ms > 0.1f) ? (1000.0f / p99_ms) : 0.0f;
      }
    }

    const int scale = std::max(1, rex::cvar::Query<int32_t>("draw_resolution_scale_x"));
    char res_buf[16];
    if (scale == 3) {
      std::snprintf(res_buf, sizeof(res_buf), "4K");
    } else if (scale == 6) {
      std::snprintf(res_buf, sizeof(res_buf), "8K");
    } else {
      std::snprintf(res_buf, sizeof(res_buf), "%dp", scale * 720);
    }
    const std::string fx = rex::cvar::Query<std::string>("present_effect");
    const char* fx_label = (fx == "cas") ? "CAS" : (fx == "fsr") ? "FSR" : "OFF";
    const std::string backend = rex::cvar::Query<std::string>("gpu_backend");
    const char* api_label =
        (backend == "d3d12") ? "D3D12" : (backend == "vulkan") ? "Vulkan" : "Auto";

    ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.72f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;

    if (ImGui::Begin("##ncaa14_perf_hud", nullptr, kFlags)) {
      ImVec4 fps_col(0.32f, 0.92f, 0.48f, 1.0f);
      if (fps_ < 28.0f) {
        fps_col = ImVec4(0.96f, 0.34f, 0.34f, 1.0f);
      } else if (fps_ < 55.0f) {
        fps_col = ImVec4(0.98f, 0.78f, 0.25f, 1.0f);
      }
      ImGui::TextColored(fps_col, "%.1f FPS", fps_);
      ImGui::SameLine();
      ImGui::TextColored(ImVec4(0.86f, 0.88f, 0.92f, 1.0f), " %.1f ms", frame_ms_);
      if (low1_fps_ > 0.0f) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.68f, 0.72f, 0.78f, 1.0f), " | 1%% %.1f", low1_fps_);
      }
      ImGui::TextColored(ImVec4(0.66f, 0.70f, 0.76f, 1.0f), "%s  %s  %s  [F3]", res_buf,
                         fx_label, api_label);
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
  }

  rex::ui::Window* window_ = nullptr;
  rex::system::IGraphicsSystem* gs_ = nullptr;
  bool visible_ = false;
  std::chrono::steady_clock::time_point last_sample_time_{};
  std::chrono::steady_clock::time_point last_swap_time_{};
  uint64_t last_swap_count_ = 0;
  uint64_t last_frame_swap_count_ = 0;
  std::array<float, kFrameWindow> frame_times_{};
  size_t frame_cursor_ = 0;
  size_t frame_filled_ = 0;
  float fps_ = 0.0f;
  float frame_ms_ = 0.0f;
  float low1_fps_ = 0.0f;
};

}  // namespace ncaa14
