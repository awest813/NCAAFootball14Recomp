// Standalone check of the launcher's mod installer:
//   mod_install_test <source folder> <stock game dir> <mods root>
// Exit 3 when the folder is refused, 1 when the install fails.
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
  const std::filesystem::path source = ncaa14::launcher::PathFromUtf8(argv[1]);
  const std::filesystem::path stock = ncaa14::launcher::PathFromUtf8(argv[2]);
  const std::filesystem::path mods = ncaa14::launcher::PathFromUtf8(argv[3]);
  const auto check = ncaa14::launcher::InstallJob::Inspect(source, stock);
  std::printf("%zu archive(s) offered (from %s)\n", check.archives.size(),
              ncaa14::launcher::PathToUtf8(check.source_dir).c_str());
  for (const auto& [from, name] : check.archives) {
    std::printf("  %s -> %s\n", ncaa14::launcher::PathToUtf8(from.filename()).c_str(), name.c_str());
  }
  std::printf("%zu package(s) in %s\n", check.packages.size(),
              check.dlc.empty() ? "(no dlc folder)" : ncaa14::launcher::PathToUtf8(check.dlc).c_str());
  if (!check.complete()) {
    std::printf("REFUSED: %s\n", check.problem.c_str());
    return 3;
  }
  ncaa14::launcher::InstallJob job;
  const std::filesystem::path root = mods / "CFB Revamped";
  job.Start(source, stock, root);
  const auto start = std::chrono::steady_clock::now();
  // A folder of alternatives is answered with its first entry, as a player
  // pressing Enter on the panel would.
  while (job.running() || job.waiting()) {
    if (job.waiting()) {
      const auto choice = job.choice();
      std::printf("choice in '%s': %zu options\n", choice.folder.c_str(), choice.options.size());
      if (choice.options.empty()) {
        std::fprintf(stderr, "FAILED: choice '%s' had no options\n", choice.folder.c_str());
        return 1;
      }
      for (const auto& option : choice.options) std::printf("  %s\n", option.filename().string().c_str());
      job.Choose(choice.options.front());
      continue;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    std::printf("%5.1f s  %llu / %llu  %s\n",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(),
                static_cast<unsigned long long>(job.done()), static_cast<unsigned long long>(job.total()),
                job.message().c_str());
  }
  std::printf("%s: %s\n", job.succeeded() ? "OK" : "FAILED", job.message().c_str());

  return job.succeeded() ? 0 : 1;
}
