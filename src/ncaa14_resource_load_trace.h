// Diagnostic, REX_NCAA_TRACE_RESLOAD=1: the asynchronous path a file-backed
// resource storage takes to read one file, and how far it gets.

#pragma once

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/xthread.h>

// FileStorage::LoadResourceData(index, buffer, size, access).
REX_EXTERN(__imp__sub_8367DD18);
// The storage's asynchronous-file listener: (event, status, ?, op, file).
// Event 1 is "opened" and issues the read, event 2 is "read".
REX_EXTERN(__imp__sub_8367DC00);
// The operation's completion callbacks, success and failure.
REX_EXTERN(__imp__sub_8367BCE0);
REX_EXTERN(__imp__sub_8367BD98);
// The filesystem device: Open(path, flags), GetSize(file), Read(file, buffer,
// length), Close(file).
REX_EXTERN(__imp__sub_8364D310);
REX_EXTERN(__imp__sub_8364B460);
REX_EXTERN(__imp__sub_8364B1E8);
REX_EXTERN(__imp__sub_8364B190);

namespace ncaa14::resload {

constexpr uint32_t kLoadResourceData = 0x8367DD18;
constexpr uint32_t kAsyncListener = 0x8367DC00;
constexpr uint32_t kOpSucceeded = 0x8367BCE0;
constexpr uint32_t kOpFailed = 0x8367BD98;
constexpr uint32_t kDeviceOpen = 0x8364D310;
constexpr uint32_t kDeviceSize = 0x8364B460;
constexpr uint32_t kDeviceRead = 0x8364B1E8;
constexpr uint32_t kDeviceClose = 0x8364B190;

inline bool Enabled() {
  static const bool enabled = std::getenv("REX_NCAA_TRACE_RESLOAD") != nullptr;
  return enabled;
}

inline uint32_t Load32(uint8_t* base, uint32_t address) {
  return address ? rex::memory::load_and_swap<uint32_t>(base + address) : 0;
}

inline std::string GuestString(uint8_t* base, uint32_t address) {
  if (address < 0x1000u || address >= 0xC0000000u) {
    return "?";
  }
  std::string s;
  for (uint32_t i = 0; i < 256; ++i) {
    const char c = static_cast<char>(base[address + i]);
    if (!c) break;
    s.push_back(c);
  }
  return s;
}

// The device serves every file the title opens; only files whose path
// contains "xml" are followed, so the trace stays readable through a game.
inline bool Followed(const std::string& path) {
  std::string lowered = path;
  for (char& c : lowered) c = char(std::tolower(uint8_t(c)));
  return lowered.find("xml") != std::string::npos;
}

inline std::mutex g_files_mutex;
inline std::unordered_set<uint32_t> g_files;

inline void Follow(uint32_t file) {
  std::lock_guard<std::mutex> lock(g_files_mutex);
  g_files.insert(file);
}

inline bool IsFollowed(uint32_t file) {
  std::lock_guard<std::mutex> lock(g_files_mutex);
  return g_files.count(file) != 0;
}

inline void Unfollow(uint32_t file) {
  std::lock_guard<std::mutex> lock(g_files_mutex);
  g_files.erase(file);
}

inline std::string Thread() {
  if (auto* thread = rex::system::XThread::GetCurrentThread()) {
    return thread->thread_name() + "#" + std::to_string(thread->thread_id());
  }
  return "host";
}

// The operation record: buffer at +12, callback at +24, size at +44,
// state bytes at +84.. +89.
inline std::string Op(uint8_t* base, uint32_t op) {
  if (op < 0x1000u || op >= 0xC0000000u) {
    return "op=?";
  }
  std::string flags;
  for (uint32_t i = 84; i <= 89; ++i) {
    flags.push_back(base[op + i] ? '1' : '0');
  }
  char text[160];
  std::snprintf(text, sizeof(text), "op=%08X buffer=%08X size=%u callback=%08X flags=%s", op,
                Load32(base, op + 12), Load32(base, op + 44), Load32(base, op + 24),
                flags.c_str());
  return text;
}

}  // namespace ncaa14::resload

REX_HOOK_RAW(ncaa14_resload_load_resource_data) {
  using namespace ncaa14::resload;
  const uint32_t storage = ctx.r3.u32, index = ctx.r4.u32, buffer = ctx.r5.u32,
                 size = ctx.r6.u32, access = ctx.r7.u32;
  REXLOG_INFO("[resload] load-data storage={:08X} index={} buffer={:08X} size={} access={:08X} {}",
              storage, index, buffer, size, access, Thread());
  __imp__sub_8367DD18(ctx, base);
  REXLOG_INFO("[resload] load-data returned {} (0 = pending)", int32_t(ctx.r3.u32));
}

REX_HOOK_RAW(ncaa14_resload_async_listener) {
  using namespace ncaa14::resload;
  const uint32_t event = ctx.r4.u32, status = ctx.r5.u32, extra = ctx.r6.u32, op = ctx.r7.u32,
                 file = ctx.r8.u32;
  REXLOG_INFO("[resload] listener event={} status={} extra={:08X} file={:08X} {} caller={:08X} {}",
              event, int32_t(status), extra, file, Op(base, op), uint32_t(ctx.lr), Thread());
  __imp__sub_8367DC00(ctx, base);
}

REX_HOOK_RAW(ncaa14_resload_op_succeeded) {
  using namespace ncaa14::resload;
  REXLOG_INFO("[resload] op completed: {} {}", Op(base, ctx.r3.u32), Thread());
  __imp__sub_8367BCE0(ctx, base);
}

REX_HOOK_RAW(ncaa14_resload_op_failed) {
  using namespace ncaa14::resload;
  REXLOG_INFO("[resload] op FAILED: {} {}", Op(base, ctx.r3.u32), Thread());
  __imp__sub_8367BD98(ctx, base);
}

REX_HOOK_RAW(ncaa14_resload_device_open) {
  using namespace ncaa14::resload;
  const std::string path = GuestString(base, ctx.r4.u32);
  const uint32_t flags = ctx.r5.u32;
  __imp__sub_8364D310(ctx, base);
  const uint32_t file = ctx.r3.u32;
  if (!Followed(path)) {
    return;
  }
  if (file) {
    Follow(file);
  }
  REXLOG_INFO("[resload] device open '{}' flags={:#x} -> file={:08X} handle={:08X} {}", path, flags,
              file, file ? Load32(base, file) : 0, Thread());
}

REX_HOOK_RAW(ncaa14_resload_device_size) {
  using namespace ncaa14::resload;
  const uint32_t file = ctx.r4.u32;
  __imp__sub_8364B460(ctx, base);
  if (!IsFollowed(file)) {
    return;
  }
  REXLOG_INFO("[resload] device size file={:08X} handle={:08X} -> {} {}", file, Load32(base, file),
              ctx.r3.u32, Thread());
}

REX_HOOK_RAW(ncaa14_resload_device_read) {
  using namespace ncaa14::resload;
  const uint32_t file = ctx.r4.u32, buffer = ctx.r5.u32, length = ctx.r6.u32;
  __imp__sub_8364B1E8(ctx, base);
  if (!IsFollowed(file)) {
    return;
  }
  REXLOG_INFO("[resload] device read file={:08X} handle={:08X} buffer={:08X} length={} -> {} {}",
              file, Load32(base, file), buffer, length, ctx.r3.u32, Thread());
}

REX_HOOK_RAW(ncaa14_resload_device_close) {
  using namespace ncaa14::resload;
  const uint32_t file = ctx.r4.u32;
  if (IsFollowed(file)) {
    Unfollow(file);
    REXLOG_INFO("[resload] device close file={:08X} handle={:08X} {}", file, Load32(base, file),
                Thread());
  }
  __imp__sub_8364B190(ctx, base);
}

namespace ncaa14::resload {

inline bool Install(rex::runtime::FunctionDispatcher* dispatcher) {
  if (!Enabled()) {
    return true;
  }
  bool ok = dispatcher->SetFunction(kLoadResourceData, &ncaa14_resload_load_resource_data);
  ok &= dispatcher->SetFunction(kAsyncListener, &ncaa14_resload_async_listener);
  ok &= dispatcher->SetFunction(kOpSucceeded, &ncaa14_resload_op_succeeded);
  ok &= dispatcher->SetFunction(kOpFailed, &ncaa14_resload_op_failed);
  ok &= dispatcher->SetFunction(kDeviceOpen, &ncaa14_resload_device_open);
  ok &= dispatcher->SetFunction(kDeviceSize, &ncaa14_resload_device_size);
  ok &= dispatcher->SetFunction(kDeviceRead, &ncaa14_resload_device_read);
  ok &= dispatcher->SetFunction(kDeviceClose, &ncaa14_resload_device_close);
  REXLOG_INFO("[resload] trace installed: {}", ok ? "ok" : "FAILED");
  return ok;
}

}  // namespace ncaa14::resload
