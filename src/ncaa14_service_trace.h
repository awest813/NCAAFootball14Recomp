// Diagnostic, REX_NCAA_TRACE_SERVICES=1: when and on what threads the title
// queues, constructs and reads its services. Base disc 0.0.0.2 only.

#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/xthread.h>

REX_EXTERN(__imp__sub_82836FD0);
REX_EXTERN(__imp__sub_82837750);
REX_EXTERN(__imp__sub_82835178);
REX_EXTERN(__imp__sub_82B639B0);
REX_EXTERN(__imp__sub_82B61CA0);
REX_EXTERN(__imp__sub_827C41F0);
REX_EXTERN(__imp__sub_82872B28);
REX_EXTERN(__imp__sub_83C51450);
REX_EXTERN(__imp__sub_83908F98);
REX_EXTERN(__imp__sub_83C504A0);
REX_EXTERN(__imp__sub_83908F78);
REX_EXTERN(__imp__sub_82885AB0);

namespace ncaa14::trace {

// The pregame state's Update drains the service queue through this object,
// and its Enter does not; the drain needs this receiver either way.
constexpr uint32_t kFlowDrainReceiverPtr = 0x83DD1A38;

// The flow step that asks for the in-game services. It only queues them.
constexpr uint32_t kStartInGameServicesStep = 0x82836FD0;
// The flow step that drains that queue, constructing whatever it holds.
constexpr uint32_t kDrainServicesStep = 0x82837750;
// The flow step whose listener chain reads GameIDMgr without a null check and
// faults when the drain has not run yet.
constexpr uint32_t kPregameSnapshotStep = 0x82835178;
// Queue a (group, factory) pair onto the service host's pending list.
constexpr uint32_t kServiceEnqueue = 0x82B639B0;
// Dependency test the drain applies to one pending entry.
constexpr uint32_t kServiceReady = 0x82B61CA0;
// Lazily construct the audio service, which owns the GameIDMgr singleton.
constexpr uint32_t kCreateAudioService = 0x827C41F0;
// A data provider that reads GameIDMgr without checking it.
constexpr uint32_t kGameIdProvider = 0x82872B28;

// The deferred game-event queue: posts write a ring, the sim tick dispatches
// it. The thunks are the same methods through the interface at this+8.
constexpr uint32_t kEventPost = 0x83C51450;
constexpr uint32_t kEventPostThunk = 0x83908F98;
constexpr uint32_t kEventRingDispatch = 0x83C504A0;
constexpr uint32_t kEventRingDispatchThunk = 0x83908F78;
// The listener whose class-2 id-51 handler publishes GameIDMgr lookups.
constexpr uint32_t kPregameEventSink = 0x82885AB0;
// Descriptor index the sink tests for; ids ride in the event at +8.
constexpr uint32_t kGameEventClass = 2;

constexpr uint32_t kSimServiceHostPtr = 0x83E5D5B8;
constexpr uint32_t kGameIdMgrPtr = 0x83E51888;

// A drain pass tests every pending entry, so the trace is capped; it stops and
// says so rather than truncating silently.
constexpr uint32_t kMaxLines = 30000;

inline std::atomic<uint32_t> g_lines{0};

inline bool Enabled() {
  static const bool enabled = std::getenv("REX_NCAA_TRACE_SERVICES") != nullptr;
  return enabled;
}

inline bool Budget() {
  const uint32_t n = g_lines.fetch_add(1);
  if (n < kMaxLines) {
    return true;
  }
  if (n == kMaxLines) {
    REXLOG_WARN("[svc] trace budget of {} lines reached; no further service trace", kMaxLines);
  }
  return false;
}

inline uint32_t GuestU32(uint8_t* base, uint32_t address) {
  return rex::memory::load_and_swap<uint32_t>(base + address);
}

// Both are read at every trace point: the whole question is when the singleton
// becomes non-null relative to the queue draining.
inline void State(uint8_t* base, uint32_t* game_id_mgr, bool* queue_empty) {
  *game_id_mgr = GuestU32(base, kGameIdMgrPtr);
  const uint32_t host = GuestU32(base, kSimServiceHostPtr);
  *queue_empty = host == 0 || GuestU32(base, host + 48) == host + 48;
}

// Which host CPU the calling guest thread is on and which it may use: two flow
// steps can only race if their affinity masks overlap.
inline std::string ThreadTag() {
  std::string name = "?";
  uint32_t id = 0;
  if (auto* thread = rex::system::XThread::GetCurrentThread()) {
    name = thread->thread_name();
    id = thread->thread_id();
  }
#if defined(__linux__)
  uint64_t mask = 0;
  cpu_set_t set;
  CPU_ZERO(&set);
  if (pthread_getaffinity_np(pthread_self(), sizeof(set), &set) == 0) {
    for (int cpu = 0; cpu < 64 && cpu < CPU_SETSIZE; ++cpu) {
      if (CPU_ISSET(cpu, &set)) {
        mask |= uint64_t(1) << cpu;
      }
    }
  }
  return fmt::format("{}/{:04X} cpu={:<2} mask={:X}", name, id, sched_getcpu(), mask);
#else
  return fmt::format("{}/{:04X}", name, id);
#endif
}

// A flow step returns whether it has finished, and the walker never runs it
// again; for the drain step that latch is the point of no return.
inline void MarkDone(uint8_t* base, const char* what, uint32_t r3) {
  if (!Budget()) {
    return;
  }
  uint32_t game_id_mgr = 0;
  bool queue_empty = false;
  State(base, &game_id_mgr, &queue_empty);
  REXLOG_INFO("[svc] {:<22} queue={} GameIDMgr={:08X} done={} {}", what,
              queue_empty ? "empty" : "pending", game_id_mgr, (r3 & 0xFF) != 0 ? 1 : 0,
              ThreadTag());
}

inline void Mark(uint8_t* base, const char* what, uint32_t caller = 0, uint32_t self = 0) {
  if (!Budget()) {
    return;
  }
  uint32_t game_id_mgr = 0;
  bool queue_empty = false;
  State(base, &game_id_mgr, &queue_empty);
  if (caller != 0) {
    REXLOG_INFO("[svc] {:<22} queue={} GameIDMgr={:08X} caller={:08X} this={:08X} {}", what,
                queue_empty ? "empty" : "pending", game_id_mgr, caller, self, ThreadTag());
  } else {
    REXLOG_INFO("[svc] {:<22} queue={} GameIDMgr={:08X} {}", what,
                queue_empty ? "empty" : "pending", game_id_mgr, ThreadTag());
  }
}

// Filters null and obviously-bad pointers before a probe dereferences guest
// memory; the title's heaps sit both below and above the image.
inline bool GuestReadable(uint32_t address) {
  return address >= 0x1000u && address < 0xC0000000u;
}

inline void MarkSink(uint8_t* base, uint32_t cls, uint32_t id, uint32_t self, uint32_t caller) {
  if (!Budget()) {
    return;
  }
  uint32_t game_id_mgr = 0;
  bool queue_empty = false;
  State(base, &game_id_mgr, &queue_empty);
  REXLOG_INFO("[svc] evt-sink               cls={} id={} this={:08X} GameIDMgr={:08X} caller={:08X} {}",
              cls, id, self, game_id_mgr, caller, ThreadTag());
}

}  // namespace ncaa14::trace

// The event probes sit in the generated bodies of their targets: a dispatcher
// entry cannot divert the direct and tail calls that reach them.

// Entry of the ring dispatch (sub_83C504A0): every deferred-event delivery
// pass starts here, whichever route called it.
extern "C" void ncaa14_trace_ring_dispatch_entry(PPCContext& ctx, uint8_t* base) {
  if (!ncaa14::trace::Enabled()) {
    return;
  }
  const uint32_t queue = ctx.r3.u32;
  if (!ncaa14::trace::GuestReadable(queue)) {
    return;
  }
  const uint32_t read = ncaa14::trace::GuestU32(base, queue + 104);
  const uint32_t write = ncaa14::trace::GuestU32(base, queue + 108);
  if (read == write) {
    // The empty per-tick cadence would drown the budget; keep enough of them
    // to prove the probe is alive.
    static std::atomic<uint32_t> empty_logged{0};
    if (empty_logged.fetch_add(1) >= 30 || !ncaa14::trace::Budget()) {
      return;
    }
    REXLOG_INFO("[svc] evt-ring entry         queue={:08X} empty caller={:08X} {}", queue,
                ctx.lr, ncaa14::trace::ThreadTag());
    return;
  }
  if (!ncaa14::trace::Budget()) {
    return;
  }
  const uint32_t capacity = ncaa14::trace::GuestU32(base, queue + 100);
  const uint32_t pending = capacity != 0 ? (write + capacity - read) % capacity : 0;
  uint32_t game_id_mgr = 0;
  bool queue_empty = false;
  ncaa14::trace::State(base, &game_id_mgr, &queue_empty);
  REXLOG_INFO("[svc] evt-ring entry         queue={:08X} n={} GameIDMgr={:08X} caller={:08X} {}",
              queue, pending, game_id_mgr, ctx.lr, ncaa14::trace::ThreadTag());
}

// Entry of the ring post (sub_83C51450), the only base-class writer of the
// ring. Class-2 posts are the ones the faulting listener receives.
extern "C" void ncaa14_trace_ring_post(PPCContext& ctx, uint8_t* base) {
  if (!ncaa14::trace::Enabled()) {
    return;
  }
  const uint32_t queue = ctx.r3.u32;
  const uint32_t event = ctx.r4.u32;
  if (!ncaa14::trace::GuestReadable(event)) {
    return;
  }
  const uint32_t descriptor = ncaa14::trace::GuestU32(base, event + 4);
  if (!ncaa14::trace::GuestReadable(descriptor)) {
    return;
  }
  const uint32_t cls = ncaa14::trace::GuestU32(base, descriptor) & 0x7FFFFFFF;
  if (cls != ncaa14::trace::kGameEventClass) {
    static std::atomic<uint32_t> other_logged{0};
    if (other_logged.fetch_add(1) >= 50 || !ncaa14::trace::Budget()) {
      return;
    }
  } else if (!ncaa14::trace::Budget()) {
    return;
  }
  const uint32_t id = rex::memory::load_and_swap<uint16_t>(base + event + 8);
  uint32_t game_id_mgr = 0;
  bool queue_empty = false;
  ncaa14::trace::State(base, &game_id_mgr, &queue_empty);
  REXLOG_INFO("[svc] evt-ring post          cls={} id={} queue={:08X} GameIDMgr={:08X} caller={:08X} {}",
              cls, id, queue, game_id_mgr, ctx.lr, ncaa14::trace::ThreadTag());
}

// Entry of the ring deserializer (sub_83C50918): a loaded snapshot can hand
// the ring a backlog no post ever wrote.
extern "C" void ncaa14_trace_ring_load(PPCContext& ctx, uint8_t* base) {
  if (!ncaa14::trace::Enabled() || !ncaa14::trace::Budget()) {
    return;
  }
  REXLOG_INFO("[svc] evt-ring load          queue={:08X} src={:08X} caller={:08X} {}", ctx.r3.u32,
              ctx.r4.u32, ctx.lr, ncaa14::trace::ThreadTag());
}

// Planted after the flow walker's step call (sub_82B68040, guest 0x82B680D0):
// logs each node the walker has just seen complete.
extern "C" void ncaa14_trace_flow_step(PPCContext& ctx, uint8_t* base) {
  if (!ncaa14::trace::Enabled() || (ctx.r3.u32 & 0xFF) != 1) {
    return;
  }
  const uint32_t node = ctx.r31.u32;
  uint32_t step = 0;
  if (ncaa14::trace::GuestReadable(node)) {
    const uint32_t vtable = ncaa14::trace::GuestU32(base, node);
    if (ncaa14::trace::GuestReadable(vtable)) {
      step = ncaa14::trace::GuestU32(base, vtable + 28);
    }
  }
  if (!ncaa14::trace::Budget()) {
    return;
  }
  REXLOG_INFO("[svc] flow-node done         node={:08X} step={:08X} {}", node, step,
              ncaa14::trace::ThreadTag());
}

// Exit of the group-readiness poll (sub_82B5B058), result in r3; a zero is the
// gate actually holding something.
extern "C" void ncaa14_trace_group2_ready(PPCContext& ctx, uint8_t* base) {
  if (!ncaa14::trace::Enabled()) {
    return;
  }
  const uint32_t ready = ctx.r3.u32 & 0xFF;
  if (ready != 0) {
    static std::atomic<uint32_t> ones_logged{0};
    if (ones_logged.fetch_add(1) >= 20) {
      return;
    }
  }
  if (!ncaa14::trace::Budget()) {
    return;
  }
  uint32_t game_id_mgr = 0;
  bool queue_empty = false;
  ncaa14::trace::State(base, &game_id_mgr, &queue_empty);
  REXLOG_INFO("[svc] group2-ready          ready={} queue={} GameIDMgr={:08X} {}", ready,
              queue_empty ? "empty" : "pending", game_id_mgr, ncaa14::trace::ThreadTag());
}

// Entry of the raise helper (sub_83909B88): the one site whose link register
// still names the code that decided to raise. Arguments are logged raw.
extern "C" void ncaa14_trace_raise_helper(PPCContext& ctx, uint8_t* base) {
  if (!ncaa14::trace::Enabled() || !ncaa14::trace::Budget()) {
    return;
  }
  REXLOG_INFO("[svc] evt-raise-from         caller={:08X} r3={:08X} r4={:08X} r5={:08X} r6={:08X} r7={:08X} {}",
              ctx.lr, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
              ncaa14::trace::ThreadTag());
}

// Target of the probe in the synchronous dispatcher (sub_83C50A50), which
// every raise enters, including ones delivering another thread's events.
extern "C" void ncaa14_trace_sync_raise(PPCContext& ctx, uint8_t* base) {
  if (!ncaa14::trace::Enabled()) {
    return;
  }
  const uint32_t event = ctx.r4.u32;
  if (!ncaa14::trace::GuestReadable(event)) {
    return;
  }
  const uint32_t descriptor = ncaa14::trace::GuestU32(base, event + 4);
  if (!ncaa14::trace::GuestReadable(descriptor)) {
    return;
  }
  const uint32_t cls = ncaa14::trace::GuestU32(base, descriptor) & 0x7FFFFFFF;
  if (cls != ncaa14::trace::kGameEventClass) {
    return;
  }
  const uint32_t id = rex::memory::load_and_swap<uint16_t>(base + event + 8);
  if (!ncaa14::trace::Budget()) {
    return;
  }
  uint32_t game_id_mgr = 0;
  bool queue_empty = false;
  ncaa14::trace::State(base, &game_id_mgr, &queue_empty);
  REXLOG_INFO("[svc] evt-raise              cls={} id={} mgr={:08X} GameIDMgr={:08X} caller={:08X} {}",
              cls, id, ctx.r3.u32, game_id_mgr, ctx.lr, ncaa14::trace::ThreadTag());
}

// No exit mark: the id-51 fault happens inside, and the missing exit line is
// the signal, exactly as with the snapshot step.
REX_HOOK_RAW(ncaa14_trace_pregame_event_sink) {
  ncaa14::trace::MarkSink(base, ctx.r4.u32, ctx.r5.u32, ctx.r3.u32, ctx.lr);
  __imp__sub_82885AB0(ctx, base);
}

REX_HOOK_RAW(ncaa14_trace_drain_step) {
  ncaa14::trace::Mark(base, "drain-step enter", ctx.lr, ctx.r3.u32);
  __imp__sub_82837750(ctx, base);
  ncaa14::trace::MarkDone(base, "drain-step exit", ctx.r3.u32);
}

// No exit mark: when this faults it does so inside, so a missing exit line
// means it read the singleton before the drain step ran.
REX_HOOK_RAW(ncaa14_trace_snapshot_step) {
  ncaa14::trace::Mark(base, "SNAPSHOT enter", ctx.lr, ctx.r3.u32);
  __imp__sub_82835178(ctx, base);
  ncaa14::trace::Mark(base, "SNAPSHOT exit");
}

REX_HOOK_RAW(ncaa14_trace_service_enqueue) {
  const uint32_t group = ctx.r4.u32;
  const uint32_t factory = ctx.r5.u32;
  __imp__sub_82B639B0(ctx, base);
  if (ncaa14::trace::Budget()) {
    REXLOG_INFO("[svc] enqueue                group={} factory={:08X}", group, factory);
  }
}

REX_HOOK_RAW(ncaa14_trace_service_ready) {
  const uint32_t item = ctx.r4.u32;
  __imp__sub_82B61CA0(ctx, base);
  if (ncaa14::trace::Budget()) {
    REXLOG_INFO("[svc] dependency-test        item={:08X} ready={}", item,
                (ctx.r3.u32 & 0xFF) != 0 ? "yes" : "NO");
  }
}

REX_HOOK_RAW(ncaa14_trace_create_audio_service) {
  ncaa14::trace::Mark(base, "audio-service enter");
  __imp__sub_827C41F0(ctx, base);
  ncaa14::trace::Mark(base, "audio-service exit");
}

// This provider is queried constantly once a game is running, so only queries
// that arrive while the singleton is still null are logged.
REX_HOOK_RAW(ncaa14_trace_game_id_provider) {
  if (ncaa14::trace::GuestU32(base, ncaa14::trace::kGameIdMgrPtr) == 0) {
    ncaa14::trace::Mark(base, "provider84 NULL READ", ctx.lr, ctx.r3.u32);
  }
  __imp__sub_82872B28(ctx, base);
}

namespace ncaa14::trace {

// Returns false only when the trace was requested and could not be installed,
// so a run never silently produces a trace with holes in it.
inline bool Install(rex::runtime::FunctionDispatcher* dispatcher) {
  if (!Enabled()) {
    return true;
  }
  struct Point {
    uint32_t address;
    ::PPCFunc* hook;
    const char* name;
  };
  // The app's always-on interposition of the start-services step emits that
  // step's trace lines itself, so it is not in this list.
  const Point points[] = {
      {kDrainServicesStep, &ncaa14_trace_drain_step, "drain-step"},
      {kPregameSnapshotStep, &ncaa14_trace_snapshot_step, "snapshot-step"},
      {kServiceEnqueue, &ncaa14_trace_service_enqueue, "enqueue"},
      {kServiceReady, &ncaa14_trace_service_ready, "dependency-test"},
      {kCreateAudioService, &ncaa14_trace_create_audio_service, "audio-service"},
      {kGameIdProvider, &ncaa14_trace_game_id_provider, "provider84"},
      {kPregameEventSink, &ncaa14_trace_pregame_event_sink, "evt-sink"},
  };
  bool all = true;
  for (const auto& point : points) {
    if (!dispatcher->SetFunction(point.address, point.hook)) {
      REXLOG_ERROR("[svc] could not interpose {} at {:08X}", point.name, point.address);
      all = false;
    }
  }
  if (all) {
    REXLOG_WARN("[svc] REX_NCAA_TRACE_SERVICES set; service construction trace active");
  }
  return all;
}

}  // namespace ncaa14::trace
