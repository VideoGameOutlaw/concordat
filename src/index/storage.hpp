// Storage under the index. The index issues whole-file writes, fsyncs, renames, removes and directory fsyncs; the
// simulated directory can stop at any one of them and hand back every state a real disk might be left in.
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/bytes.hpp"
#include "core/rng.hpp"

namespace cc {

struct Directory {
  virtual ~Directory() = default;
  virtual void write(const std::string& name, Span data) = 0;
  virtual void sync(const std::string& name) = 0;
  virtual void rename(const std::string& from, const std::string& to) = 0;
  virtual void remove(const std::string& name) = 0;
  virtual void sync_dir() = 0;
  virtual std::vector<std::string> list() = 0;  // sorted
  virtual Bytes read(const std::string& name) = 0;
};

struct IoError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

class FsDirectory : public Directory {
 public:
  explicit FsDirectory(std::string path, bool create = true);
  void write(const std::string& name, Span data) override;
  void sync(const std::string& name) override;
  void rename(const std::string& from, const std::string& to) override;
  void remove(const std::string& name) override;
  void sync_dir() override;
  std::vector<std::string> list() override;
  Bytes read(const std::string& name) override;

 private:
  std::string path_;
};

struct SimCrash {};

// Power-loss model: file data is durable only after sync, names only after sync_dir. On a crash every un-synced name
// operation independently may or may not have happened, and an un-synced file holds any prefix of its data, possibly
// with garbage in it.
class SimDirectory : public Directory {
 public:
  void write(const std::string& name, Span data) override;
  void sync(const std::string& name) override;
  void rename(const std::string& from, const std::string& to) override;
  void remove(const std::string& name) override;
  void sync_dir() override;
  std::vector<std::string> list() override;
  Bytes read(const std::string& name) override;
  long ops = 0;
  long crash_at = -1;  // throw SimCrash when this operation starts
  std::shared_ptr<SimDirectory> after_crash(Rng& r) const;

 private:
  struct Inode { Bytes data; bool synced = false; };
  struct Op { char kind; std::string a, b; std::shared_ptr<Inode> node; };
  void tick();
  std::map<std::string, std::shared_ptr<Inode>> names_, durable_;
  std::vector<Op> pending_;
};

}  // namespace cc
