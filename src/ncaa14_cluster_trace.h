// Diagnostic, REX_NCAA_TRACE_CLUSTER=1: traces the sideline character texture
// build. Addresses are for the base disc (0.0.0.2, no title update).

#pragma once

#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/xmemory.h>

REX_EXTERN(__imp__sub_8248D310);
REX_EXTERN(__imp__sub_82B30C30);
REX_EXTERN(__imp__sub_82ADE298);
REX_EXTERN(__imp__sub_82B29620);
REX_EXTERN(__imp__sub_83281558);
REX_EXTERN(__imp__sub_82488040);
REX_EXTERN(__imp__sub_836B73B0);

namespace ncaa14::cluster {

// The texture wrapper constructor, for textures the title creates itself.
// Textures loaded from containers arrive with their header and skip it.
constexpr uint32_t kTextureWrapperCreate = 0x836B73B0;

// Guest base address of the texture to locate, from
// REX_NCAA_TRACE_TEXTURE_BASE; zero disables the scan.
inline uint32_t TargetTextureBase() {
  static const uint32_t value = [] {
    const char* text = std::getenv("REX_NCAA_TRACE_TEXTURE_BASE");
    return text != nullptr ? static_cast<uint32_t>(std::strtoul(text, nullptr, 16)) : 0u;
  }();
  return value;
}

inline rex::memory::Memory* g_memory = nullptr;
inline std::atomic<int> g_scans_done{0};
inline std::chrono::steady_clock::time_point g_init_complete_at{};

// The renderer's debug print sink; the shipped build installs an empty one,
// so its messages go nowhere unless replayed into the log.
constexpr uint32_t kRenderDebugPrintSink = 0x826A5F38;

// Renderer tick; the render object manager it drives is at this+16. Its
// loading pass runs each object's loaded check, then init-complete.
constexpr uint32_t kRendererTick = 0x8248D310;
// Factory for the sideline character manager.
constexpr uint32_t kSecondaryCharMgrCreate = 0x82B30C30;
// The manager's loaded check: all scenes loaded and all compositors done.
constexpr uint32_t kSecondaryCharMgrIsLoaded = 0x82ADE298;
// The manager's init-complete step: processes each scene, builds or fills the
// array textures and rebinds the materials.
constexpr uint32_t kSecondaryCharMgrInitComplete = 0x82B29620;
// Texture compositor state machine tick; returns whether the compositor is
// done.
constexpr uint32_t kCompositorTick = 0x83281558;
// Texture compositor render pass, reached through the interface at this+8. It
// marks the compositor done once a pass has nothing left to do.
constexpr uint32_t kCompositorProcess = 0x82488040;

inline bool Enabled() {
  static const bool enabled = std::getenv("REX_NCAA_TRACE_CLUSTER") != nullptr;
  return enabled;
}

inline uint32_t U32(uint8_t* base, uint32_t address) {
  return rex::memory::load_and_swap<uint32_t>(base + address);
}

inline uint8_t U8(uint8_t* base, uint32_t address) { return base[address]; }

inline bool Plausible(uint32_t address) { return address >= 0x10000 && address < 0xC0000000; }

inline std::string CStr(uint8_t* base, uint32_t address, size_t max = 48) {
  if (!Plausible(address)) {
    return "?";
  }
  std::string s;
  for (size_t i = 0; i < max; ++i) {
    const char c = static_cast<char>(base[address + i]);
    if (c == 0) {
      break;
    }
    s += (c >= 0x20 && c < 0x7F) ? c : '.';
  }
  return s;
}

// One line per distinct message per key, and at most one per key every
// `period`, so an unchanging state costs one line, not one per tick.
class Throttle {
 public:
  bool Allow(uint64_t key, const std::string& message, std::chrono::milliseconds period) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = std::chrono::steady_clock::now();
    auto& entry = entries_[key];
    if (entry.message == message && now - entry.last < period) {
      return false;
    }
    entry.message = message;
    entry.last = now;
    return true;
  }

 private:
  struct Entry {
    std::string message;
    std::chrono::steady_clock::time_point last{};
  };
  std::mutex mutex_;
  std::unordered_map<uint64_t, Entry> entries_;
};

inline Throttle& throttle() {
  static Throttle t;
  return t;
}

// Per-item state of one compositor, from its render item list.
inline std::string CompositorItems(uint8_t* base, uint32_t compositor) {
  const uint32_t list = U32(base, compositor + 1308);
  const uint32_t count = U32(base, compositor + 1316);
  std::string s;
  if (!Plausible(list) || count > 256) {
    return fmt::format("items list={:#x} count={}", list, count);
  }
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t item = U32(base, list + 4 * i);
    if (!Plausible(item)) {
      s += fmt::format(" [{}:null]", i);
      continue;
    }
    s += fmt::format(" [{}:st={} gpu={} src={:#x} done={} type={} sel={}]", i, U32(base, item + 144),
                     U32(base, item + 152), U32(base, item + 156), U8(base, item + 77),
                     U8(base, item + 48), U8(base, item + 49));
  }
  return fmt::format("items={}{}", count, s);
}

inline std::string CompositorSummary(uint8_t* base, uint32_t compositor) {
  return fmt::format("compositor {:#x} '{}' state={} flags={:#x}", compositor,
                     CStr(base, U32(base, compositor + 1224)), U32(base, compositor + 1208),
                     U8(base, compositor + 1215));
}

// Formats a guest printf call: variadic arguments are 8-byte slots with the
// integer or pointer in the low word. Unhandled conversions print raw.
inline std::string GuestFormat(uint8_t* base, uint32_t format, uint32_t args) {
  std::string out;
  if (!Plausible(format)) {
    return fmt::format("<format {:#x}>", format);
  }
  uint32_t slot = 0;
  auto next_u32 = [&]() {
    const uint32_t value = Plausible(args) ? U32(base, args + 8 * slot + 4) : 0;
    ++slot;
    return value;
  };
  for (size_t i = 0; i < 512; ++i) {
    const char c = static_cast<char>(base[format + i]);
    if (c == 0) {
      break;
    }
    if (c != '%') {
      out += (c == '\n') ? ' ' : c;
      continue;
    }
    size_t j = i + 1;
    while (j < i + 8) {
      const char f = static_cast<char>(base[format + j]);
      if (f == '-' || f == '+' || f == ' ' || f == '#' || f == '.' || f == 'l' || f == 'h' ||
          (f >= '0' && f <= '9')) {
        ++j;
        continue;
      }
      break;
    }
    const char conv = static_cast<char>(base[format + j]);
    switch (conv) {
      case '%':
        out += '%';
        break;
      case 's':
        out += CStr(base, next_u32(), 96);
        break;
      case 'd':
      case 'i':
        out += fmt::format("{}", static_cast<int32_t>(next_u32()));
        break;
      case 'u':
        out += fmt::format("{}", next_u32());
        break;
      case 'x':
      case 'X':
      case 'p':
        out += fmt::format("{:#x}", next_u32());
        break;
      case 'c':
        out += static_cast<char>(next_u32());
        break;
      case 'f':
      case 'g':
      case 'e': {
        double value = 0.0;
        if (Plausible(args)) {
          const uint64_t bits = (static_cast<uint64_t>(U32(base, args + 8 * slot)) << 32) |
                                U32(base, args + 8 * slot + 4);
          std::memcpy(&value, &bits, sizeof(value));
        }
        ++slot;
        out += fmt::format("{}", value);
        break;
      }
      default:
        out += fmt::format("%{}", conv);
        break;
    }
    i = j;
  }
  return out;
}

inline rex::runtime::FunctionDispatcher* g_dispatcher = nullptr;

// Calls a guest function on the current guest thread with up to four integer
// arguments and returns r3. The caller's registers are untouched.
inline uint32_t CallGuest(PPCContext& ctx, uint8_t* base, uint32_t address, uint32_t r3,
                          uint32_t r4 = 0, uint32_t r5 = 0, uint32_t r6 = 0) {
  if (g_dispatcher == nullptr || !Plausible(address)) {
    return 0;
  }
  ::PPCFunc* fn = g_dispatcher->GetFunction(address);
  if (fn == nullptr) {
    return 0;
  }
  rex::CallFrame frame(ctx);
  frame.ctx.r3.u64 = r3;
  frame.ctx.r4.u64 = r4;
  frame.ctx.r5.u64 = r5;
  frame.ctx.r6.u64 = r6;
  frame.ctx.lr = ctx.lr;
  fn(frame.ctx, base);
  return frame.ctx.r3.u32;
}

// Material parameter lookup by name; the material's parameter table is walked
// by the title's own code.
constexpr uint32_t kMaterialFindParam = 0x836BDAD8;
// The three material slots the sideline manager builds arrays for, as the
// title's own string constants.
constexpr uint32_t kSlotNames[3] = {0x820EC8B0, 0x820EC89C, 0x820EC890};

// One line per material of a scene: its name and the texture bound to each
// array slot, with the texture's guest base address.
inline void DumpSceneMaterials(PPCContext& ctx, uint8_t* base, const char* tag, uint32_t index,
                               uint32_t handle) {
  if (!Plausible(handle)) {
    return;
  }
  const uint32_t holder = U32(base, handle);
  const uint32_t scene = Plausible(holder) ? U32(base, holder + 12) : 0;
  if (!Plausible(scene)) {
    return;
  }
  const uint32_t scene_vt = U32(base, scene);
  const uint32_t content = CallGuest(ctx, base, U32(base, scene_vt + 16), scene);
  if (!Plausible(content)) {
    REXLOG_INFO("[cluster] {} scene[{}] '{}' content={:#x}", tag, index,
                CStr(base, U32(base, scene + 308)), content);
    return;
  }
  const uint32_t materials = U32(base, content + 20);
  const uint32_t count = U32(base, content + 28);
  REXLOG_INFO("[cluster] {} scene[{}] '{}' geometries={} materials={}", tag, index,
              CStr(base, U32(base, scene + 308)), U32(base, scene + 104), count);
  if (!Plausible(materials) || count > 256) {
    return;
  }
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t material = U32(base, materials + 4 * i);
    if (!Plausible(material)) {
      continue;
    }
    std::string name = "?";
    const uint32_t shader = U32(base, material + 12);
    if (Plausible(shader)) {
      name = CStr(base, CallGuest(ctx, base, U32(base, U32(base, shader) + 16), shader));
    }
    std::string slots;
    for (uint32_t k = 0; k < 3; ++k) {
      const uint32_t param = CallGuest(ctx, base, kMaterialFindParam, material, 12, kSlotNames[k], 1);
      if (param == 0) {
        slots += " -";
        continue;
      }
      const uint32_t value = CallGuest(ctx, base, U32(base, U32(base, material) + 16), material, param);
      const uint32_t texture = Plausible(value) ? U32(base, value) : 0;
      // The texture wrapper keeps its D3D texture header at +36; the header's
      // fetch constant is at +28: word 1 base, word 2 size, word 5 mip base.
      uint32_t d3d = Plausible(texture) ? U32(base, texture + 36) : 0;
      uint32_t guest_base = 0, size = 0, mips = 0;
      if (Plausible(d3d)) {
        guest_base = U32(base, d3d + 32) & 0xFFFFF000u;
        size = U32(base, d3d + 36);
        mips = U32(base, d3d + 48) & 0xFFFFF000u;
      }
      slots += fmt::format(" {:#x}(base={:#x} {}x{}x{} mips={:#x})", texture, guest_base,
                           (size & 0x1FFF) + 1, ((size >> 13) & 0x1FFF) + 1, ((size >> 26) & 0x3F) + 1,
                           mips);
    }
    REXLOG_INFO("[cluster] {}   material[{}] {:#x} '{}' diffuse/spec/normal:{}", tag, i, material,
                name, slots);
  }
}

inline std::string SceneHandleState(uint8_t* base, uint32_t handle) {
  if (!Plausible(handle)) {
    return "nohandle";
  }
  const uint32_t holder = U32(base, handle);
  if (!Plausible(holder)) {
    return fmt::format("holder={:#x}", holder);
  }
  const uint32_t scene = U32(base, holder + 12);
  if (!Plausible(scene)) {
    return "unresolved";
  }
  return fmt::format("'{}' loaded={}", CStr(base, U32(base, scene + 308)), U8(base, scene + 452));
}

}  // namespace ncaa14::cluster

namespace ncaa14::cluster {

// Finds every committed guest word with (word & mask) == needle, logging each
// hit with its neighbourhood. Returns the hit addresses, up to a cap.
inline std::vector<uint32_t> ScanForWord(uint8_t* base, uint32_t needle, uint32_t mask,
                                         const char* why, size_t cap = 32, uint32_t range_hi = 0) {
  std::vector<uint32_t> hits;
  if (g_memory == nullptr) {
    return hits;
  }
  // With range_hi set, a word matches when needle <= word <= range_hi instead.
  const uint32_t needle_raw = std::byteswap(needle & mask);
  const uint32_t mask_raw = std::byteswap(mask);
  uint32_t total = 0;
  uint64_t scanned = 0;
  const auto start = std::chrono::steady_clock::now();
  // Physical memory first, where loaded assets live, then the virtual heaps.
  // Regions without read access are skipped; nothing need back them.
  const uint32_t ranges[5][2] = {{0xA0000000u, 0xC0000000u}, {0xC0000000u, 0xE0000000u}, {0xE0000000u, 0xFFFF0000u},
                                 {0x10000u, 0x40000000u}, {0x40000000u, 0x7F000000u}};
  for (const auto& range : ranges) {
  uint32_t address = range[0];
  while (address < range[1]) {
    auto* heap = g_memory->LookupHeap(address);
    if (heap == nullptr) {
      address += 0x10000;
      continue;
    }
    rex::memory::HeapAllocationInfo info{};
    if (!heap->QueryRegionInfo(address, &info) || info.region_size == 0) {
      address += 0x1000;
      continue;
    }
    uint32_t end = info.base_address + info.region_size;
    if (end > range[1] || end <= address) {
      end = range[1];
    }
    const bool readable = (info.state & rex::memory::kMemoryAllocationCommit) != 0 &&
                          (info.protect & rex::memory::kMemoryProtectRead) != 0;
    if (readable) {
      const uint32_t* words = reinterpret_cast<const uint32_t*>(base + address);
      const uint32_t count = (end - address) / 4;
      scanned += count;
      for (uint32_t i = 0; i < count; ++i) {
        if (range_hi != 0) {
          const uint32_t value = std::byteswap(words[i]);
          if (value < needle || value > range_hi) {
            continue;
          }
        } else if ((words[i] & mask_raw) != needle_raw) {
          continue;
        }
        const uint32_t hit = address + 4 * i;
        if (++total <= cap) {
          hits.push_back(hit);
          std::string around;
          for (int k = -8; k <= 7; ++k) {
            const uint32_t a = hit + 4 * k;
            around += fmt::format("{}{:08x}", k == 0 ? " [" : " ", a >= address && a < end ? U32(base, a) : 0);
            if (k == 0) {
              around += "]";
            }
          }
          REXLOG_INFO("[cluster] {}: {:#x} at {:#x}:{}", why, U32(base, hit), hit, around);
        }
      }
    }
    address = end;
  }
  }
  const auto ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  REXLOG_INFO("[cluster] scan {} for {:#x}/{:#x}: {} hits in {} MB, {} ms", why, needle, mask, total,
              (scanned * 4) >> 20, ms);
  return hits;
}

// A texture wrapper in one line: its header's base address, dimensions and
// level count, or "-" if the word is not a wrapper.
inline std::string DescribeWrapper(uint8_t* base, uint32_t wrapper) {
  if (!Plausible(wrapper)) {
    return "-";
  }
  const uint32_t header = U32(base, wrapper + 36);
  if (!Plausible(header) || U32(base, wrapper + 40) != 0x82279F3Cu) {
    return "-";
  }
  const uint32_t size = U32(base, header + 36);
  return fmt::format("{:#x}(base={:#x} {}x{}x{} levels={})", wrapper, U32(base, header + 32) & 0x1FFFF000u,
                     (size & 0x1FFF) + 1, ((size >> 13) & 0x1FFF) + 1, ((size >> 26) & 0x3F) + 1,
                     U8(base, wrapper + 29));
}

// Names the materials whose parameter block is `block`: a material keeps the
// block pointer at +20 and its shader object at +12.
inline void NameMaterialsOfBlock(PPCContext& ctx, uint8_t* base, uint32_t block) {
  // The texture slot's offset inside its block is unknown, so any pointer into
  // the preceding block-sized window is a candidate block start.
  const auto owners = ScanForWord(base, block - 0x150, 0xFFFFFFFFu, "pointer into parameter block", 12, block);
  for (const uint32_t slot : owners) {
    if (slot < 20) {
      continue;
    }
    const uint32_t material = slot - 20;
    if (!Plausible(U32(base, material)) || !Plausible(U32(base, material + 12))) {
      continue;
    }
    const uint32_t shader = U32(base, material + 12);
    std::string name = "?";
    if (Plausible(shader) && Plausible(U32(base, shader))) {
      name = CStr(base, CallGuest(ctx, base, U32(base, U32(base, shader) + 16), shader));
    }
    REXLOG_INFO("[cluster]   material {:#x} '{}' owns parameter block {:#x}", material, name, block);
  }
}

// Walks from a texture's header in guest memory to the wrappers pointing at
// it, and on to the materials whose parameter blocks hold them.
inline void ScanTextureReferences(PPCContext& ctx, uint8_t* base, const char* why) {
  const auto words = ScanForWord(base, TargetTextureBase(), 0x1FFFF000u, "target base word", 160);
  size_t headers_scanned = 0;
  for (const uint32_t word : words) {
    const uint32_t value = U32(base, word);
    if (word < 32 || (value & 0xE0000000u) == 0 || (value & 0xFFF) != 0x486 || ++headers_scanned > 3) {
      continue;
    }
    const uint32_t header = word - 32;
    const auto wrappers = ScanForWord(base, header, 0xFFFFFFFFu, "pointer to target header", 8);
    size_t wrappers_scanned = 0;
    for (const uint32_t slot : wrappers) {
      if (slot < 36 || ++wrappers_scanned > 3) {
        continue;
      }
      const uint32_t wrapper = slot - 36;
      const auto refs = ScanForWord(base, wrapper, 0xFFFFFFFFu,
                                    fmt::format("pointer to wrapper {:#x} ({})", wrapper, why).c_str(), 48);
      size_t blocks_scanned = 0;
      for (const uint32_t ref : refs) {
        // The asset registry lists wrappers with their names; anything else is
        // taken as a material parameter block with the texture slot at +32.
        if (U32(base, ref + 28) == 0x2E585052u) {
          REXLOG_INFO("[cluster]   registry entry at {:#x}: names before '{}' after '{}'", ref,
                      CStr(base, U32(base, ref - 12)), CStr(base, U32(base, ref + 20)));
          continue;
        }
        std::string others;
        for (int k = -8; k <= 8; ++k) {
          const std::string d = DescribeWrapper(base, U32(base, ref + 4 * k));
          if (d != "-") {
            others += fmt::format(" [{:+}]{}", k, d);
          }
        }
        REXLOG_INFO("[cluster]   block around {:#x}: textures{}", ref, others);
        if (ref >= 0x150 && ++blocks_scanned <= 6) {
          NameMaterialsOfBlock(ctx, base, ref);
        }
      }
    }
  }
}

}  // namespace ncaa14::cluster

REX_HOOK_RAW(ncaa14_cluster_texture_create) {
  const uint32_t wrapper = ctx.r3.u32;
  __imp__sub_836B73B0(ctx, base);
  using namespace ncaa14::cluster;
  const uint32_t d3d = U32(base, wrapper + 36);
  if (!Plausible(d3d)) {
    return;
  }
  const uint32_t guest_base = U32(base, d3d + 32) & 0xFFFFF000u;
  const uint32_t size = U32(base, d3d + 36);
  const uint32_t depth = ((size >> 26) & 0x3F) + 1;
  if (TargetTextureBase() != 0 && guest_base == TargetTextureBase()) {
    REXLOG_INFO("[cluster] texture wrapper {:#x} d3d={:#x} base={:#x} {}x{}x{} levels={} flags={:#x} caller={:#x}",
                wrapper, d3d, guest_base, (size & 0x1FFF) + 1, ((size >> 13) & 0x1FFF) + 1, depth,
                U8(base, wrapper + 29), U32(base, wrapper + 24), static_cast<uint32_t>(ctx.lr));
  }
}

REX_HOOK_RAW(ncaa14_cluster_debug_print) {
  using namespace ncaa14::cluster;
  const std::string message =
      fmt::format("[cluster] rna: {}", GuestFormat(base, ctx.r4.u32, ctx.r5.u32));
  if (throttle().Allow(0x52454E41u, message, std::chrono::milliseconds(500))) {
    REXLOG_INFO("{}", message);
  }
}

REX_HOOK_RAW(ncaa14_cluster_renderer_tick) {
  const uint32_t renderer = ctx.r3.u32;
  __imp__sub_8248D310(ctx, base);
  using namespace ncaa14::cluster;
  const uint32_t mgr = U32(base, renderer + 16);
  if (!Plausible(mgr)) {
    return;
  }
  const uint32_t count = U32(base, mgr + 12);
  const uint32_t list = U32(base, mgr + 4);
  if (!Plausible(list) || count > 4096) {
    return;
  }
  std::string pending;
  uint32_t pending_count = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t obj = U32(base, list + 4 * i);
    if (!Plausible(obj) || U8(base, obj + 104) != 0) {
      continue;
    }
    ++pending_count;
    if (pending_count <= 12) {
      pending += fmt::format(" {:#x}(vt {:#x})", obj, U32(base, obj));
    }
  }
  const std::string message =
      fmt::format("[cluster] render objects={} not-init-complete={} immediate={}:{}", count,
                  pending_count, U8(base, mgr + 121), pending);
  if (throttle().Allow(mgr, message, std::chrono::milliseconds(2000))) {
    REXLOG_INFO("{}", message);
  }
  // Two scans for references to the target texture: just after the sideline
  // manager finishes, and again once the pregame scene is built.
  if (TargetTextureBase() != 0 && g_init_complete_at != std::chrono::steady_clock::time_point{}) {
    const auto since = std::chrono::steady_clock::now() - g_init_complete_at;
    const int done = g_scans_done.load();
    if ((done == 0 && since > std::chrono::seconds(5)) || (done == 1 && since > std::chrono::seconds(25))) {
      g_scans_done.store(done + 1);
      ScanTextureReferences(ctx, base, done == 0 ? "after sideline init" : "pregame");
    }
  }
}

REX_HOOK_RAW(ncaa14_cluster_mgr_create) {
  __imp__sub_82B30C30(ctx, base);
  REXLOG_INFO("[cluster] SecondaryCharMgrObj created at {:#x}", ctx.r3.u32);
}

REX_HOOK_RAW(ncaa14_cluster_mgr_is_loaded) {
  const uint32_t obj = ctx.r3.u32;
  __imp__sub_82ADE298(ctx, base);
  using namespace ncaa14::cluster;
  const uint32_t loaded = ctx.r3.u32 & 0xFF;
  std::string detail;
  const uint32_t scenes = U32(base, obj + 116);
  const uint32_t scene_count = U32(base, obj + 124);
  if (Plausible(scenes) && scene_count <= 64) {
    for (uint32_t i = 0; i < scene_count; ++i) {
      const uint32_t entry = scenes + 72 * i;
      detail += fmt::format(" scene[{}]={} compositor-scene={}", i, SceneHandleState(base, entry),
                            U8(base, entry + 68));
      const uint32_t subs = U32(base, entry + 4);
      const uint32_t sub_count = U32(base, entry + 12);
      if (Plausible(subs) && sub_count <= 16) {
        for (uint32_t j = 0; j < sub_count; ++j) {
          detail += fmt::format(" sub[{}.{}]={}", i, j, SceneHandleState(base, subs + 12 * j + 4));
        }
      }
      detail += fmt::format(" arrays[{}]={}", i, U32(base, entry + 60));
    }
  }
  const uint32_t compositors = U32(base, obj + 284);
  const uint32_t compositor_count = U32(base, obj + 292);
  if (Plausible(compositors) && compositor_count <= 32) {
    for (uint32_t i = 0; i < compositor_count; ++i) {
      const uint32_t c = U32(base, compositors + 4 * i);
      if (Plausible(c)) {
        detail += " " + CompositorSummary(base, c);
      }
    }
  }
  const std::string message =
      fmt::format("[cluster] SecondaryCharMgrObj {:#x} loaded={} state={}{}", obj, loaded,
                  U32(base, obj + 300), detail);
  if (throttle().Allow(obj, message, std::chrono::milliseconds(2000))) {
    REXLOG_INFO("{}", message);
  }
}

REX_HOOK_RAW(ncaa14_cluster_mgr_init_complete) {
  const uint32_t obj = ctx.r3.u32;
  using namespace ncaa14::cluster;
  REXLOG_INFO("[cluster] SecondaryCharMgrObj {:#x} init-complete step enter", obj);
  const uint32_t scenes = U32(base, obj + 116);
  const uint32_t scene_count = U32(base, obj + 124);
  if (Plausible(scenes) && scene_count <= 64) {
    for (uint32_t i = 0; i < scene_count; ++i) {
      const uint32_t entry = scenes + 72 * i;
      DumpSceneMaterials(ctx, base, "before", i, entry);
      const uint32_t subs = U32(base, entry + 4);
      const uint32_t sub_count = U32(base, entry + 12);
      if (Plausible(subs) && sub_count <= 16) {
        for (uint32_t j = 0; j < sub_count; ++j) {
          DumpSceneMaterials(ctx, base, "before-sub", i * 16 + j, subs + 12 * j + 4);
        }
      }
    }
  }
  __imp__sub_82B29620(ctx, base);
  std::string detail;
  if (Plausible(scenes) && scene_count <= 64) {
    for (uint32_t i = 0; i < scene_count; ++i) {
      DumpSceneMaterials(ctx, base, "after", i, scenes + 72 * i);
    }
  }
  if (Plausible(scenes) && scene_count <= 64) {
    for (uint32_t i = 0; i < scene_count; ++i) {
      const uint32_t entry = scenes + 72 * i;
      const uint32_t arrays = U32(base, entry + 52);
      const uint32_t array_count = U32(base, entry + 60);
      detail += fmt::format(" scene[{}] arrays={}", i, array_count);
      if (Plausible(arrays) && array_count <= 8) {
        for (uint32_t j = 0; j < array_count; ++j) {
          detail += fmt::format(" {:#x}", U32(base, arrays + 4 * j));
        }
      }
    }
  }
  REXLOG_INFO("[cluster] SecondaryCharMgrObj {:#x} init-complete step exit state={}{}", obj,
              U32(base, obj + 300), detail);
  g_init_complete_at = std::chrono::steady_clock::now();
}

REX_HOOK_RAW(ncaa14_cluster_compositor_tick) {
  const uint32_t compositor = ctx.r3.u32;
  using namespace ncaa14::cluster;
  const uint32_t before = U32(base, compositor + 1208);
  __imp__sub_83281558(ctx, base);
  const std::string message =
      fmt::format("[cluster] {} tick {}->{} done={}", CompositorSummary(base, compositor), before,
                  U32(base, compositor + 1208), ctx.r3.u32 & 0xFF);
  if (throttle().Allow(compositor, message, std::chrono::milliseconds(2000))) {
    REXLOG_INFO("{}", message);
  }
}

REX_HOOK_RAW(ncaa14_cluster_compositor_process) {
  const uint32_t compositor = ctx.r3.u32 - 8;
  const uint32_t flag = ctx.r4.u32 & 0xFF;
  __imp__sub_82488040(ctx, base);
  using namespace ncaa14::cluster;
  const std::string message = fmt::format("[cluster] {} process flag={} {}",
                                          CompositorSummary(base, compositor), flag,
                                          CompositorItems(base, compositor));
  if (throttle().Allow(compositor ^ 0x1, message, std::chrono::milliseconds(2000))) {
    REXLOG_INFO("{}", message);
  }
}

namespace ncaa14::cluster {

inline bool Install(rex::runtime::FunctionDispatcher* dispatcher, rex::memory::Memory* memory) {
  if (!Enabled()) {
    return true;
  }
  g_dispatcher = dispatcher;
  g_memory = memory;
  bool ok = true;
  ok &= dispatcher->SetFunction(kTextureWrapperCreate, &ncaa14_cluster_texture_create);
  ok &= dispatcher->SetFunction(kRendererTick, &ncaa14_cluster_renderer_tick);
  ok &= dispatcher->SetFunction(kSecondaryCharMgrCreate, &ncaa14_cluster_mgr_create);
  ok &= dispatcher->SetFunction(kSecondaryCharMgrIsLoaded, &ncaa14_cluster_mgr_is_loaded);
  ok &= dispatcher->SetFunction(kSecondaryCharMgrInitComplete, &ncaa14_cluster_mgr_init_complete);
  ok &= dispatcher->SetFunction(kCompositorTick, &ncaa14_cluster_compositor_tick);
  ok &= dispatcher->SetFunction(kCompositorProcess, &ncaa14_cluster_compositor_process);
  ok &= dispatcher->SetFunction(kRenderDebugPrintSink, &ncaa14_cluster_debug_print);
  REXLOG_WARN("REX_NCAA_TRACE_CLUSTER set; sideline texture build trace {}",
              ok ? "installed" : "INCOMPLETE");
  return ok;
}

}  // namespace ncaa14::cluster
