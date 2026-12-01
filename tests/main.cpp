#include <chrono>
#include <cstdlib>
#include <filesystem>

#include "check.hpp"

std::vector<Case>& cases() {
  static std::vector<Case> c;
  return c;
}
std::atomic<long> checks_run = 0;
static std::atomic<int> failures = 0;

void check_failed(const char* file, int line, const std::string& what) {
  if (failures++ < 30) std::printf("  FAIL %s:%d %s\n", file, line, what.c_str());
}

long scaled(long n) {
  const char* s = std::getenv("CONCORDAT_SCALE");
  long p = s ? std::atol(s) : 100;
  return std::max(1L, n * p / 100);
}

std::string test_dir(const std::string& name) {
  auto p = std::filesystem::temp_directory_path() / ("concordat-" + name + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(p);
  return p.string();
}

int main(int argc, char** argv) {
  int bad = 0, ran = 0;
  for (auto& c : cases()) {
    bool pick = argc < 2;
    for (int i = 1; i < argc; i++) pick |= std::string(c.name).find(argv[i]) != std::string::npos;
    if (!pick) continue;
    int before = failures;
    long cb = checks_run;
    auto t = std::chrono::steady_clock::now();
    try {
      c.f();
    } catch (const std::exception& e) {
      check_failed(c.name, 0, std::string("exception: ") + e.what());
    }
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
    std::printf("%-4s %-38s %10ld checks %7.2fs\n", failures == before ? "ok" : "FAIL", c.name, checks_run.load() - cb, s);
    std::fflush(stdout);
    ran++;
    bad += failures != before;
  }
  std::printf("%d tests, %d failed, %ld checks\n", ran, bad, checks_run.load());
  return bad || !ran ? 1 : 0;
}
