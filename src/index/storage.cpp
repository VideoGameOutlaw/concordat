#include "index/storage.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>

namespace cc {

namespace {
[[noreturn]] void fail(const std::string& what, const std::string& p) { throw IoError(what + " " + p + ": " + std::strerror(errno)); }
// On macOS fsync leaves data in the drive's cache; F_FULLFSYNC asks the drive to write it out.
bool flush_fd(int fd) {
#ifdef F_FULLFSYNC
  if (::fcntl(fd, F_FULLFSYNC) == 0) return true;
#endif
  return ::fsync(fd) == 0;
}
struct Fd {
  int fd;
  ~Fd() { if (fd >= 0) ::close(fd); }
};
}  // namespace

FsDirectory::FsDirectory(std::string path, bool create) : path_(std::move(path)) {
  struct stat st{};
  if (::stat(path_.c_str(), &st) == 0) {
    if (!S_ISDIR(st.st_mode)) throw IoError(path_ + " is not a directory");
    return;
  }
  if (!create) throw IoError("no index at " + path_);
  if (::mkdir(path_.c_str(), 0777) != 0) fail("cannot create", path_);
}

void FsDirectory::write(const std::string& name, Span data) {
  std::string p = path_ + "/" + name;
  Fd f{::open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666)};
  if (f.fd < 0) fail("cannot create", p);
  for (size_t at = 0; at < data.n;) {
    ssize_t k = ::write(f.fd, data.p + at, std::min<size_t>(data.n - at, 1 << 20));
    if (k < 0 && errno == EINTR) continue;
    if (k <= 0) fail("cannot write", p);
    at += size_t(k);
  }
}

void FsDirectory::sync(const std::string& name) {
  std::string p = path_ + "/" + name;
  Fd f{::open(p.c_str(), O_RDONLY)};
  if (f.fd < 0 || !flush_fd(f.fd)) fail("cannot sync", p);
}

void FsDirectory::rename(const std::string& a, const std::string& b) {
  if (std::rename((path_ + "/" + a).c_str(), (path_ + "/" + b).c_str()) != 0) fail("cannot rename", a);
}

void FsDirectory::remove(const std::string& name) {
  if (::unlink((path_ + "/" + name).c_str()) != 0 && errno != ENOENT) fail("cannot remove", name);
}

void FsDirectory::sync_dir() {
  Fd f{::open(path_.c_str(), O_RDONLY)};
  if (f.fd < 0 || !flush_fd(f.fd)) fail("cannot sync", path_);
}

std::vector<std::string> FsDirectory::list() {
  std::vector<std::string> o;
  DIR* d = ::opendir(path_.c_str());
  if (!d) fail("cannot list", path_);
  while (dirent* e = ::readdir(d))
    if (e->d_name[0] != '.') o.push_back(e->d_name);
  ::closedir(d);
  std::sort(o.begin(), o.end());
  return o;
}

Bytes FsDirectory::read(const std::string& name) {
  std::string p = path_ + "/" + name;
  Fd f{::open(p.c_str(), O_RDONLY)};
  if (f.fd < 0) fail("cannot open", p);
  Bytes b;
  struct stat st{};
  if (::fstat(f.fd, &st) == 0) b.reserve(size_t(st.st_size));
  uint8_t buf[65536];
  for (;;) {
    ssize_t k = ::read(f.fd, buf, sizeof buf);
    if (k < 0 && errno == EINTR) continue;
    if (k < 0) fail("cannot read", p);
    if (k == 0) return b;
    b.insert(b.end(), buf, buf + k);
  }
}

void SimDirectory::tick() {
  if (ops++ == crash_at) throw SimCrash{};
}

void SimDirectory::write(const std::string& name, Span data) {
  auto n = std::make_shared<Inode>();
  n->data.assign(data.p, data.p + data.n);
  names_[name] = n;
  pending_.push_back({'c', name, "", n});
  tick();  // the write itself may be cut short
}

void SimDirectory::sync(const std::string& name) {
  tick();
  auto it = names_.find(name);
  if (it == names_.end()) throw IoError("cannot sync " + name);
  it->second->synced = true;
}

void SimDirectory::rename(const std::string& a, const std::string& b) {
  tick();
  auto it = names_.find(a);
  if (it == names_.end()) throw IoError("cannot rename " + a);
  auto n = it->second;
  names_.erase(it);
  names_[b] = n;
  pending_.push_back({'r', a, b, n});
}

void SimDirectory::remove(const std::string& name) {
  tick();
  names_.erase(name);
  pending_.push_back({'d', name, "", nullptr});
}

void SimDirectory::sync_dir() {
  tick();
  durable_ = names_;
  pending_.clear();
}

std::vector<std::string> SimDirectory::list() {
  std::vector<std::string> o;
  for (auto& [n, i] : names_) o.push_back(n);
  return o;
}

Bytes SimDirectory::read(const std::string& name) {
  auto it = names_.find(name);
  if (it == names_.end()) throw IoError("cannot open " + name);
  return it->second->data;
}

std::shared_ptr<SimDirectory> SimDirectory::after_crash(Rng& r) const {
  auto d = std::make_shared<SimDirectory>();
  auto names = durable_;
  for (auto& o : pending_) {
    if (r.chance(0.5)) continue;
    if (o.kind == 'c') names[o.a] = o.node;
    if (o.kind == 'r') { names.erase(o.a); names[o.b] = o.node; }
    if (o.kind == 'd') names.erase(o.a);
  }
  for (auto& [n, node] : names) {
    auto c = std::make_shared<Inode>(*node);
    if (!c->synced) {
      if (r.chance(0.7)) c->data.resize(size_t(r.below(c->data.size() + 1)));
      if (!c->data.empty() && r.chance(0.3)) c->data[size_t(r.below(c->data.size()))] ^= uint8_t(1 + r.below(255));
    }
    c->synced = true;
    d->names_[n] = c;
  }
  d->durable_ = d->names_;
  return d;
}

}  // namespace cc
