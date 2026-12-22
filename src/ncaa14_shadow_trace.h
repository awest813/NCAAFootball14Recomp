// Diagnostic, REX_NCAA_TRACE_SHADOW=1: the shader parameters, scene types and
// per-player visibility bits the title's shadow renderer works from.

#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/system/function_dispatcher.h>

// The player renderer's Render(scene, dt): a scene type is a four character
// code such as 'SHAD' for the self-shadow map pass.
REX_EXTERN(__imp__sub_8245FFD0);
// The player renderer's Render(scene, dt), which walks the player records.
REX_EXTERN(__imp__sub_82466420);

namespace ncaa14::shadow {

constexpr uint32_t kSceneRender = 0x8245FFD0;
constexpr uint32_t kPlayerRender = 0x82466420;
constexpr uint32_t kSceneMask = 92;       // render object + 92: the scenes it takes part in
constexpr uint32_t kRenderGlobals = 0x83E927AC;  // +24 -> the object whose masks filter each scene pass
constexpr uint32_t kPlayerArray = 740;    // renderer + 740 -> {records*, ?, count}
constexpr uint32_t kPlayerRecordSize = 928;
constexpr uint32_t kPlayerFlags = 919;    // 0x80 main camera, 0x40 shadow camera, 0x20 other
constexpr uint32_t kPlayerLod = 912;
constexpr uint32_t kPlayerMesh = 540;
constexpr uint32_t kShadowGateParameter = 1080;  // renderer + 1080 -> parameter handle
constexpr uint32_t kShadowRenderer = 0x83E9ACF0;  // pointer to the shadow renderer (base disc 0.0.0.2)
constexpr uint32_t kFirstParameter = 68;            // parameter handles at +68 .. +260, one per dword
constexpr uint32_t kLastParameter = 260;
constexpr uint32_t kParameterValue = 76;            // handle + 76 points at the current value

inline bool Enabled() {
  static const bool enabled = std::getenv("REX_NCAA_TRACE_SHADOW") != nullptr;
  return enabled;
}

inline uint32_t Load32(uint8_t* base, uint32_t address) {
  return (address >= 0x1000u && address < 0xC0000000u)
             ? rex::memory::load_and_swap<uint32_t>(base + address)
             : 0;
}

inline float LoadF32(uint8_t* base, uint32_t address) {
  const uint32_t bits = Load32(base, address);
  float value;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

// A parameter handle keeps a pointer to its name somewhere in its first
// 88 bytes; the name lives in the executable's read-only strings.
inline std::string ParameterName(uint8_t* base, uint32_t handle) {
  for (uint32_t offset = 0; offset < 88; offset += 4) {
    const uint32_t candidate = Load32(base, handle + offset);
    if (candidate >= 0x82000000u && candidate < 0x82400000u) {
      std::string name;
      for (uint32_t i = 0; i < 64; ++i) {
        const char c = static_cast<char>(base[candidate + i]);
        if (!c) break;
        if (c < 0x20 || c > 0x7E) return "";
        name.push_back(c);
      }
      if (name.size() >= 3) return name;
    }
  }
  return "";
}

inline std::string FourCC(uint32_t code) {
  std::string s;
  for (int shift = 24; shift >= 0; shift -= 8) {
    const char c = static_cast<char>((code >> shift) & 0xFF);
    s.push_back((c >= 0x20 && c <= 0x7E) ? c : '.');
  }
  return s;
}

inline std::mutex g_mutex;
inline std::map<uint32_t, uint32_t> g_scene_calls;
inline std::map<uint32_t, uint32_t> g_player_scene_calls;
inline std::map<uint32_t, uint32_t> g_player_renderers;  // instance -> calls this second

inline bool GuestReadable(uint32_t address) {
  return address >= 0x1000u && address < 0xC0000000u;
}

inline void DumpPlayers(uint8_t* base, uint32_t player_renderer) {
  const uint32_t array = Load32(base, player_renderer + kPlayerArray);
  const uint32_t records = Load32(base, array);
  const uint32_t count = Load32(base, array + 8);
  if (!GuestReadable(array) || !GuestReadable(records) || count > 64 ||
      !GuestReadable(records + count * kPlayerRecordSize)) {
    REXLOG_INFO("[shadow] instance {:08X} has no player array (array={:08X} records={:08X} count={})",
                player_renderer, array, records, count);
    return;
  }
  const uint32_t gate_handle = Load32(base, player_renderer + kShadowGateParameter);
  const uint32_t gate_value = Load32(base, gate_handle + kParameterValue);
  const uint32_t gate = GuestReadable(gate_value) ? base[gate_value] : 0xFF;
  std::string line;
  uint32_t shadow_visible = 0, main_visible = 0;
  for (uint32_t i = 0; i < count && i < 30; ++i) {
    const uint32_t rec = records + i * kPlayerRecordSize;
    const uint8_t flags = base[rec + kPlayerFlags];
    const int8_t lod = static_cast<int8_t>(base[rec + kPlayerLod]);
    shadow_visible += (flags & 0x40) != 0;
    main_visible += (flags & 0x80) != 0;
    char text[64];
    std::snprintf(text, sizeof(text), "%u:%02X/%02X/%02X lod%d m%d ", i, flags, base[rec + 920],
                  base[rec + 922], lod, Load32(base, rec + kPlayerMesh) != 0);
    line += text;
  }
  REXLOG_INFO("[shadow] players={} main-visible={} shadow-visible={} gate-param={} {}", count,
              main_visible, shadow_visible, gate, line);
}

inline void Dump(uint8_t* base) {
  const uint32_t renderer = Load32(base, kShadowRenderer);
  if (!GuestReadable(renderer)) {
    REXLOG_INFO("[shadow] renderer not created yet");
    return;
  }
  std::string scenes;
  for (const auto& [code, count] : g_scene_calls) {
    scenes += FourCC(code) + "=" + std::to_string(count) + " ";
  }
  g_scene_calls.clear();
  REXLOG_INFO("[shadow] renderer {:08X}: scene calls/s {} flags816={} 817={} 4456..4460={} {} {} {} {} "
              "camera={} near={} far={}",
              renderer, scenes, base[renderer + 816], base[renderer + 817], base[renderer + 4456],
              base[renderer + 4457], base[renderer + 4458], base[renderer + 4459],
              base[renderer + 4460], Load32(base, renderer + 4464), LoadF32(base, renderer + 960),
              LoadF32(base, renderer + 964));
  std::string line;
  for (uint32_t offset = kFirstParameter; offset <= kLastParameter; offset += 4) {
    const uint32_t handle = Load32(base, renderer + offset);
    if (!handle) continue;
    const uint32_t value_ptr = Load32(base, handle + kParameterValue);
    const uint32_t raw = Load32(base, value_ptr);
    char text[160];
    std::snprintf(text, sizeof(text), "+%u %s=%08X(%g) ", offset, ParameterName(base, handle).c_str(),
                  raw, LoadF32(base, value_ptr));
    line += text;
    if (line.size() > 400) {
      REXLOG_INFO("[shadow] {}", line);
      line.clear();
    }
  }
  if (!line.empty()) REXLOG_INFO("[shadow] {}", line);
}

}  // namespace ncaa14::shadow

REX_HOOK_RAW(ncaa14_shadow_scene_render) {
  using namespace ncaa14::shadow;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    ++g_scene_calls[ctx.r4.u32];
  }
  __imp__sub_8245FFD0(ctx, base);
}

REX_HOOK_RAW(ncaa14_shadow_player_render) {
  using namespace ncaa14::shadow;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    ++g_player_scene_calls[ctx.r4.u32];
    ++g_player_renderers[ctx.r3.u32];
    static std::chrono::steady_clock::time_point last{};
    const auto now = std::chrono::steady_clock::now();
    if (now - last > std::chrono::seconds(1)) {
      last = now;
      for (const auto& [instance, calls] : g_player_renderers) {
        REXLOG_INFO("[shadow] instance {:08X} calls/s {}", instance, calls);
        DumpPlayers(base, instance);
      }
      g_player_renderers.clear();
      std::string scenes;
      for (const auto& [code, count] : g_player_scene_calls) {
        scenes += FourCC(code) + "=" + std::to_string(count) + " ";
      }
      g_player_scene_calls.clear();
      const uint32_t filter = Load32(base, Load32(base, kRenderGlobals) + 24);
      const uint32_t filter_vtable = Load32(base, filter);
      REXLOG_INFO("[shadow] player renderer {:08X}: scene calls/s {} scene-mask={:08X} filter={:08X} "
                  "vtable={:08X} masks-fn={:08X}",
                  ctx.r3.u32, scenes, Load32(base, ctx.r3.u32 + kSceneMask), filter, filter_vtable,
                  Load32(base, filter_vtable + 120));
      Dump(base);
    }
  }
  __imp__sub_82466420(ctx, base);
}

namespace ncaa14::shadow {

inline bool Install(rex::runtime::FunctionDispatcher* dispatcher) {
  if (!Enabled()) {
    return true;
  }
  bool ok = dispatcher->SetFunction(kSceneRender, &ncaa14_shadow_scene_render);
  ok &= dispatcher->SetFunction(kPlayerRender, &ncaa14_shadow_player_render);
  REXLOG_INFO("[shadow] trace installed: {}", ok ? "ok" : "FAILED");
  return ok;
}

}  // namespace ncaa14::shadow
