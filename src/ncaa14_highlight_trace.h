// Diagnostic, REX_NCAA_TRACE_HIGHLIGHT=1: which steps of the highlight video
// export ran, from the capture tick to the JPEG encoder and AVI writer.

#pragma once

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstdint>
#include <cstring>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/system/function_dispatcher.h>

// VideoEncoder_Jpeg::Encode(encoder, frame): a frame is {width, height, pitch,
// pixels}; the encoder's size is at +36/+40, its frame count at +56.
REX_EXTERN(__imp__sub_83218F68);
// The encode job the capture tick queues on the worker pool.
REX_EXTERN(__imp__sub_824BCEB8);
// The renderer's per-frame tick, a place to sample the recorder's state.
REX_EXTERN(__imp__sub_8248D310);
// A media record's field setter, which allocates the record's metadata slot
// in the manager on first use; and the AVI writer's completion callback.
REX_EXTERN(__imp__sub_827ECA90);
REX_EXTERN(__imp__sub_824BCD60);

namespace ncaa14::highlight {

constexpr uint32_t kJpegEncodeFrame = 0x83218F68;
constexpr uint32_t kEncodeJob = 0x824BCEB8;
constexpr uint32_t kRendererTick = 0x8248D310;
constexpr uint32_t kMediaSetField = 0x827ECA90;
constexpr uint32_t kWriterDone = 0x824BCD60;

// Recorder globals (base disc 0.0.0.2).
constexpr uint32_t kWriter = 0x83E47944;        // AVI writer, non-zero while recording
constexpr uint32_t kEncoder = 0x83E47948;       // VideoEncoder_Jpeg
constexpr uint32_t kFrameBuffer = 0x83E47940;   // 512x288 BGRA
constexpr uint32_t kGrabber = 0x83E47C34;       // screen grabber; vtable +64 ready?, +72 copy
constexpr uint32_t kLastCaptureTime = 0x83E47950;  // double, seconds
constexpr uint32_t kState = 0x83E47BE0;
constexpr uint32_t kOutputFile = 0x83E473C4;
constexpr uint32_t kSemaphore = 0x83E47C20;     // EA semaphore: handle, count, ..., fast flag at +16
constexpr uint32_t kMetaDataManager = 0x83E5DBAC;  // MediaMetaDataMgr singleton
constexpr uint32_t kMetaDataSlots = 20024;         // fifteen play metadata slots
constexpr uint32_t kMetaDataLoaded = 20260;        // the play metadata loaded for a save
constexpr uint32_t kClockTable = 0x83E9CBF0;    // pointer to the game clock array; clock 0 has seconds at +48

inline bool Enabled() {
  static const bool enabled = std::getenv("REX_NCAA_TRACE_HIGHLIGHT") != nullptr;
  return enabled;
}

inline std::atomic<uint32_t> g_encode_calls{0};
inline std::atomic<uint32_t> g_job_runs{0};

inline uint32_t Load32(uint8_t* base, uint32_t address) {
  return address ? rex::memory::load_and_swap<uint32_t>(base + address) : 0;
}

inline double LoadF64(uint8_t* base, uint32_t address) {
  const uint64_t bits = rex::memory::load_and_swap<uint64_t>(base + address);
  double value;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

}  // namespace ncaa14::highlight

REX_HOOK_RAW(ncaa14_highlight_encode_frame) {
  using namespace ncaa14::highlight;
  const uint32_t encoder = ctx.r3.u32;
  const uint32_t frame = ctx.r4.u32;
  const uint32_t frame_width = Load32(base, frame);
  const uint32_t frame_height = Load32(base, frame + 4);
  const uint32_t frame_pitch = Load32(base, frame + 8);
  const uint32_t frame_pixels = Load32(base, frame + 12);
  const uint32_t encoder_width = Load32(base, encoder + 36);
  const uint32_t encoder_height = Load32(base, encoder + 40);
  const uint32_t frames_before = Load32(base, encoder + 56);
  const uint32_t call = g_encode_calls.fetch_add(1) + 1;
  __imp__sub_83218F68(ctx, base);
  const uint32_t frames_after = Load32(base, encoder + 56);
  // Every call while the count is small, then one in sixty: a clip is a few
  // hundred frames and the question is whether any of them get through.
  if (call <= 8 || call % 60 == 0 || frames_after == frames_before) {
    REXLOG_INFO(
        "[highlight] encode call {}: frame {}x{} pitch {} pixels {:08X}, encoder {}x{}, frames "
        "{} -> {}{}",
        call, frame_width, frame_height, frame_pitch, frame_pixels, encoder_width, encoder_height,
        frames_before, frames_after, frames_after == frames_before ? " REJECTED" : "");
  }
}

REX_HOOK_RAW(ncaa14_highlight_encode_job) {
  using namespace ncaa14::highlight;
  const uint32_t run = g_job_runs.fetch_add(1) + 1;
  if (run <= 4 || run % 60 == 0) {
    REXLOG_INFO("[highlight] encode job run {}", run);
  }
  __imp__sub_824BCEB8(ctx, base);
}

REX_HOOK_RAW(ncaa14_highlight_media_set_field) {
  using namespace ncaa14::highlight;
  static std::atomic<uint32_t> calls{0};
  const uint32_t record = ctx.r3.u32;
  const uint32_t before = Load32(base, record + 1404);
  const uint32_t a2 = ctx.r4.u32, a3 = ctx.r5.u32, a4 = ctx.r6.u32, a5 = ctx.r7.u32;
  __imp__sub_827ECA90(ctx, base);
  const uint32_t call = calls.fetch_add(1) + 1;
  const uint32_t after = Load32(base, record + 1404);
  if (call <= 20 || before != after) {
    REXLOG_INFO("[highlight] media set-field call {}: record {:08X} args {:08X} {:08X} {:08X} {:08X} "
                "metadata {:08X} -> {:08X} result {:08X}",
                call, record, a2, a3, a4, a5, before, after, ctx.r3.u32);
  }
}

REX_HOOK_RAW(ncaa14_highlight_writer_done) {
  using namespace ncaa14::highlight;
  REXLOG_INFO("[highlight] writer completion callback: r3={:08X} r4={:08X} r5={:08X}", ctx.r3.u32,
              ctx.r4.u32, ctx.r5.u32);
  __imp__sub_824BCD60(ctx, base);
}

REX_HOOK_RAW(ncaa14_highlight_renderer_tick) {
  __imp__sub_8248D310(ctx, base);
  using namespace ncaa14::highlight;
  // The per-game highlight xml is written only when one of the manager's
  // fifteen metadata slots holds a loaded play; report every change.
  {
    static uint32_t last_filled = UINT32_MAX;
    const uint32_t manager = Load32(base, kMetaDataManager);
    uint32_t filled = 0;
    if (manager) {
      for (uint32_t slot = 0; slot < 15; ++slot) {
        filled += Load32(base, manager + kMetaDataSlots + slot * 4) != 0;
      }
    }
    if (filled != last_filled) {
      last_filled = filled;
      REXLOG_INFO("[highlight] metadata manager {:08X}: {} of 15 slots filled, loaded={:08X}",
                  manager, filled, manager ? Load32(base, manager + kMetaDataLoaded) : 0);
    }
  }
  // Once a second while a recording is open: the recorder's state, the grabber
  // and the addresses of its ready and copy entry points.
  static std::chrono::steady_clock::time_point last{};
  static bool was_recording = false;
  const uint32_t writer = Load32(base, kWriter);
  const bool recording = writer != 0;
  const auto now = std::chrono::steady_clock::now();
  if (recording != was_recording || (recording && now - last > std::chrono::seconds(1))) {
    last = now;
    was_recording = recording;
    const uint32_t grabber = Load32(base, kGrabber);
    const uint32_t grabber_vtable = Load32(base, grabber);
    // The capture gate compares the first game clock's seconds against the
    // last capture time: manager -> clock array -> clock 0 -> seconds at +48.
    const uint32_t clock_manager = Load32(base, kClockTable);
    const uint32_t clock_array = Load32(base, clock_manager);
    const uint32_t clock0 = Load32(base, clock_array);
    const double clock_seconds = clock0 ? LoadF64(base, clock0 + 48) : 0.0;
    REXLOG_INFO(
        "[highlight] recorder: writer={:08X} encoder={:08X} frame_buffer={:08X} state={} "
        "file={:08X} last_capture={:.3f} clock0={:08X} seconds={} semaphore handle={:08X} "
        "count={} fast={} grabber={:08X} vtable={:08X} ready_fn={:08X} copy_fn={:08X} jobs={} "
        "encodes={}",
        writer, Load32(base, kEncoder), Load32(base, kFrameBuffer), Load32(base, kState),
        Load32(base, kOutputFile), LoadF64(base, kLastCaptureTime), clock0, clock_seconds,
        Load32(base, kSemaphore), int32_t(Load32(base, kSemaphore + 4)),
        uint32_t(base[kSemaphore + 16]), grabber, grabber_vtable,
        grabber_vtable ? Load32(base, grabber_vtable + 64) : 0,
        grabber_vtable ? Load32(base, grabber_vtable + 72) : 0, g_job_runs.load(),
        g_encode_calls.load());
  }
}

namespace ncaa14::highlight {

inline bool Install(rex::runtime::FunctionDispatcher* dispatcher) {
  if (!Enabled()) {
    return true;
  }
  bool ok = dispatcher->SetFunction(kJpegEncodeFrame, &ncaa14_highlight_encode_frame);
  ok &= dispatcher->SetFunction(kEncodeJob, &ncaa14_highlight_encode_job);
  ok &= dispatcher->SetFunction(kRendererTick, &ncaa14_highlight_renderer_tick);
  ok &= dispatcher->SetFunction(kMediaSetField, &ncaa14_highlight_media_set_field);
  ok &= dispatcher->SetFunction(kWriterDone, &ncaa14_highlight_writer_done);
  REXLOG_INFO("[highlight] trace installed: {}", ok ? "ok" : "FAILED");
  return ok;
}

}  // namespace ncaa14::highlight
