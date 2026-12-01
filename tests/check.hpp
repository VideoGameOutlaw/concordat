#pragma once
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

struct Case { const char* name; std::function<void()> f; };
std::vector<Case>& cases();
struct Reg { Reg(const char* n, std::function<void()> f) { cases().push_back({n, std::move(f)}); } };
void check_failed(const char* file, int line, const std::string& what);
extern std::atomic<long> checks_run;
// Scales the randomised tests: CONCORDAT_SCALE percent (default 100).
long scaled(long n);
std::string test_dir(const std::string& name);  // a fresh empty directory

#define TEST(name) static void name(); static Reg reg_##name(#name, name); static void name()
#define CHECK(x) do { checks_run++; if (!(x)) check_failed(__FILE__, __LINE__, #x); } while (0)
#define CHECK_MSG(x, m) do { checks_run++; if (!(x)) check_failed(__FILE__, __LINE__, std::string(#x) + " : " + (m)); } while (0)
#define CHECK_NEAR(a, b, tol) do { checks_run++; double va = (a), vb = (b); if (!(std::fabs(va - vb) <= (tol))) \
  check_failed(__FILE__, __LINE__, std::string(#a " vs " #b ": ") + std::to_string(va) + " vs " + std::to_string(vb)); } while (0)
#define CHECK_THROWS(expr, type) do { checks_run++; bool threw_ = false; try { (void)(expr); } catch (const type&) { threw_ = true; } \
  if (!threw_) check_failed(__FILE__, __LINE__, #expr " should throw " #type); } while (0)
