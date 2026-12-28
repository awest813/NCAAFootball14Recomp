// Windows-specific runtime polish: high-resolution timer & EcoQoS opt-out,
// display sleep prevention during gamepad play, dark title bar, and a friendly
// crash dialog pointing to the log file. No-op on non-Windows platforms.

#pragma once

#ifdef _WIN32

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

#include <windows.h>
#include <timeapi.h>

#include <rex/logging.h>

namespace ncaa14::win {

inline bool g_timer_period_set = false;
inline bool g_exec_state_set = false;
inline LPTOP_LEVEL_EXCEPTION_FILTER g_prev_exception_filter = nullptr;

// Opt out of Windows 11 EcoQoS timer-resolution throttling and execution-speed
// throttling so 60 FPS frame pacing stays rock-solid on laptops and when
// windows briefly lose focus.
inline void DisablePowerThrottling() {
  struct PowerThrottlingState {
    ULONG Version;
    ULONG ControlMask;
    ULONG StateMask;
  };
  constexpr ULONG kCurrentVersion = 1;
  constexpr ULONG kExecutionSpeed = 0x1;
  constexpr ULONG kIgnoreTimerResolution = 0x4;

  // Disable execution-speed throttling (ControlMask=1, StateMask=0) and
  // opt out of timer-resolution ignoring (ControlMask=4, StateMask=0 -> wait:
  // on Win11 IGNORE_TIMER_RESOLUTION StateMask=0 keeps our 1ms timer active).
  PowerThrottlingState state{};
  state.Version = kCurrentVersion;
  state.ControlMask = kExecutionSpeed | kIgnoreTimerResolution;
  state.StateMask = 0;
  SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
}

inline void ApplyProcessOptimizations() {
  if (!g_timer_period_set && timeBeginPeriod(1) == TIMERR_NOERROR) {
    g_timer_period_set = true;
  }
  DisablePowerThrottling();
  // Prevent display dimming / sleep during controller-only sessions.
  if (SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED) != 0) {
    g_exec_state_set = true;
  }
}

inline void RestoreProcessOptimizations() {
  if (g_exec_state_set) {
    SetThreadExecutionState(ES_CONTINUOUS);
    g_exec_state_set = false;
  }
  if (g_timer_period_set) {
    timeEndPeriod(1);
    g_timer_period_set = false;
  }
}

// Enable Windows 10/11 dark title bar on all top-level windows belonging to
// the current process (dynamically loaded so there is no hard dwmapi link).
inline void ApplyDarkTitleBar() {
  HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
  if (!dwm) return;
  using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
  auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(GetProcAddress(dwm, "DwmSetWindowAttribute"));
  if (fn) {
    struct Ctx {
      DWORD pid;
      DwmSetWindowAttributeFn fn;
    } ctx{GetCurrentProcessId(), fn};
    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
          auto* c = reinterpret_cast<Ctx*>(lp);
          DWORD pid = 0;
          GetWindowThreadProcessId(hwnd, &pid);
          if (pid == c->pid && IsWindowVisible(hwnd)) {
            BOOL dark = TRUE;
            // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (Win10 20H1+ / Win11),
            // 19 = pre-20H1 undocumented attribute.
            if (FAILED(c->fn(hwnd, 20, &dark, sizeof(dark)))) {
              c->fn(hwnd, 19, &dark, sizeof(dark));
            }
          }
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
  }
  FreeLibrary(dwm);
}

inline LONG WINAPI UnhandledCrashFilter(EXCEPTION_POINTERS* info) {
  const DWORD code = (info && info->ExceptionRecord) ? info->ExceptionRecord->ExceptionCode : 0;
  const void* addr = (info && info->ExceptionRecord) ? info->ExceptionRecord->ExceptionAddress : nullptr;

  std::wstring dir;
  if (const wchar_t* local_app = _wgetenv(L"LOCALAPPDATA"); local_app && *local_app) {
    dir = std::wstring(local_app) + L"\\ncaafootball14";
    CreateDirectoryW(dir.c_str(), nullptr);
  }
  std::wstring crash_path = dir.empty() ? L"ncaafootball14_crash.txt" : (dir + L"\\ncaafootball14_crash.txt");

  if (FILE* f = _wfopen(crash_path.c_str(), L"wb")) {
    std::fprintf(f, "NCAA Football 14 Recompiled crashed unexpectedly.\n");
    std::fprintf(f, "Exception code: 0x%08lX\n", static_cast<unsigned long>(code));
    std::fprintf(f, "Fault address:  0x%p\n", addr);
    std::fclose(f);
  }

  wchar_t msg[1024];
  std::swprintf(
      msg, sizeof(msg) / sizeof(msg[0]),
      L"NCAA Football 14 Recompiled encountered an unexpected error and needs to close.\n\n"
      L"Exception: 0x%08lX at 0x%p\n\n"
      L"Crash details were saved to:\n%ls\n\n"
      L"Session logs are in:\n%%LOCALAPPDATA%%\\ncaafootball14\\\n\n"
      L"Tip: If this happened after changing graphics settings, try switching between Vulkan and "
      L"D3D12 or lowering SCALE in the launcher.",
      static_cast<unsigned long>(code), addr, crash_path.c_str());
  MessageBoxW(nullptr, msg, L"NCAA Football 14 Recompiled", MB_OK | MB_ICONERROR | MB_TOPMOST);

  if (g_prev_exception_filter) {
    return g_prev_exception_filter(info);
  }
  return EXCEPTION_EXECUTE_HANDLER;
}

inline void InstallCrashDialog() {
  if (IsDebuggerPresent()) return;
  if (std::getenv("NCAA14_INPUT_FILE") != nullptr) return;
  if (std::getenv("NCAA14_NO_CRASH_DIALOG") != nullptr) return;
  g_prev_exception_filter = SetUnhandledExceptionFilter(&UnhandledCrashFilter);
}

}  // namespace ncaa14::win

#else

namespace ncaa14::win {
inline void ApplyProcessOptimizations() {}
inline void RestoreProcessOptimizations() {}
inline void ApplyDarkTitleBar() {}
inline void InstallCrashDialog() {}
}  // namespace ncaa14::win

#endif
