// Standalone check of the launcher's mod installer:
//   mod_install_test <source folder> <stock game dir> <mods root>
#include <chrono>
#include <cstdio>
#include <thread>

#include <rex/logging.h>

#include "ncaa14_launcher.h"

int main(int argc, char** argv) {
  if (argc != 4) {
    std::fprintf(stderr, "usage: %s <source> <stock game> <mods root>\n", argv[0]);
    return 2;
  }
  // Unbuffered, so a crash later cannot swallow what was already reported.
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  rex::InitLoggingEarly();
  const std::filesystem::path source = argv[1], stock = argv[2], mods = argv[3];
  const auto archives = ncaa14::launcher::InstallJob::Archives(source, stock);
  std::printf("%zu archive(s) offered\n", archives.size());
  for (const auto& [from, name] : archives) std::printf("  %s -> %s\n", from.filename().string().c_str(), name.c_str());
  ncaa14::launcher::InstallJob job;
  const std::filesystem::path root = mods / "CFB Revamped";
  job.Start(source, stock, root);
  const auto start = std::chrono::steady_clock::now();
  while (job.running()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    std::printf("%5.1f s  %llu / %llu  %s\n",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(),
                static_cast<unsigned long long>(job.done()), static_cast<unsigned long long>(job.total()),
                job.message().c_str());
  }
  std::printf("%s: %s\n", job.succeeded() ? "OK" : "FAILED", job.message().c_str());

  return job.succeeded() ? 0 : 1;
}
