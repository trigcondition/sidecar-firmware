// core/host/core_port.h - the Mac's (POSIX) port of the engine core (core/platform.h), for the tests and
// sim/coreengine.py. The card is a folder (host_set_card); paths are the card's ("/Samples/x.wav").
// Directory entries come in name order, each entry's dirIndex() its place in that order.
#pragma once
#include <stdint.h>
#include <stdio.h>

#include <string>
#include <vector>

#define CORE_COLD
#define CORE_RAM2
#define CORE_STR(s) (s)
// sniprintf as glibc's snprintf behaves when the destination is also a "%s" argument: it empties the destination
// first, so a copy of a string onto itself gives "". newlib (the Teensy) and macOS's libc happen to copy it, which hid
// two such copies until the core ran on Linux (pool/pcache.cpp enqueue, bundle/prjslot.cpp kPhSwitch, 2026-12-11).
// With this the Mac's tests see what glibc does. vsniprintf stays vsnprintf.
#define sniprintf core::host_sniprintf
#define vsniprintf vsnprintf
#include <stdarg.h>
#include <stddef.h>
namespace core {
// inline: a test that includes core headers links it without platform_host.cpp
inline int host_sniprintf(char* buf, size_t n, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
inline int host_sniprintf(char* buf, size_t n, const char* fmt, ...) {
  if (n) buf[0] = 0;
  va_list ap;
  va_start(ap, fmt);
  int r = vsnprintf(buf, n, fmt, ap);
  va_end(ap);
  return r;
}
}  // namespace core

namespace core {

constexpr int kRead = 0, kWrite = 1, kAppend = 2, kReadWrite = 3;

// Tests: a real file system under File / Fs instead of the host's folder (pi/engine/tests/fat_card.h: Circle's FatFs on a FAT32
// image, the power cut between two sector writes). Paths are the card's.
struct HostFat {
  virtual ~HostFat() = default;
  struct Info { bool dir; uint64_t size; uint16_t date, time; };
  virtual int stat(const char* path, Info* out) = 0;   // 1 there, 0 not there, -1 an error
  virtual bool list(const char* path, std::vector<std::string>* names) = 0;
  virtual void* open(const char* path, int mode) = 0;  // a file, not a folder; kReopen as platform_host.cpp's
  virtual bool close(void* f) = 0;
  virtual int read(void* f, uint64_t at, void* buf, size_t n) = 0;
  virtual size_t write(void* f, uint64_t at, const void* buf, size_t n) = 0;
  virtual bool mkdir(const char* path) = 0;            // one folder
  virtual bool rename(const char* from, const char* to) = 0;
  virtual bool remove(const char* path) = 0;
  virtual int unname(const char* a, const char* b) = 0;   // Fs::unname
  virtual uint64_t free_bytes() = 0;
};
void host_set_fat(HostFat* f);                         // null: the folder again

class File {
 public:
  File() = default;
  File(const File& o) { *this = o; }
  File& operator=(const File& o);
  ~File() { close(); }
  bool open(const char* path, int mode);
  bool open(File* dir, uint32_t index, int mode);
  bool openNext(File* dir, int mode);
  bool close();
  bool isOpen() const { return fp_ || fat_ || dir_; }
  bool isDir() const { return dir_; }
  size_t getName(char* out, size_t n) const;
  uint32_t dirIndex() const { return index_; }
  uint64_t fileSize() const { return size_; }
  int read(void* buf, size_t n);
  int read();
  size_t write(const void* buf, size_t n);
  size_t write(uint8_t b) { return write(&b, 1); }
  bool seekSet(uint64_t pos);
  uint64_t curPosition() const { return pos_; }
  int available() const { return dir_ || pos_ >= size_ ? 0 : (int)(size_ - pos_); }
  void rewind() { seekSet(0); next_ = 0; }
  bool isContiguous() const { return true; }
  bool contiguousRange(uint32_t* first, uint32_t* last) const { *first = *last = 0; return false; }
  bool getModifyDateTime(uint16_t* date, uint16_t* time) const;   // FAT encoding of the file's mtime
  // a folder's next entry without opening it (core/platform.h): false at the end; shares openNext's place
  bool nextEntry(char* name, size_t n, bool* dir, uint64_t* size, uint16_t* fat_date, uint16_t* fat_time);
  bool nextFailed() const { return rd_err_; }   // the last nextEntry's false was an error (host_fail_readdir)

 private:
  bool open_full(const std::string& card_path, int mode, uint32_t index);
  std::string path_;                 // the card's path
  FILE* fp_ = nullptr;
  void* fat_ = nullptr;              // HostFat's file
  bool dir_ = false;
  std::vector<std::string> names_;   // a directory's entries ('.' and '..' left out), sorted
  uint32_t next_ = 0, index_ = 0;
  uint64_t size_ = 0, pos_ = 0;
  uint64_t wrote_ = 0;               // the card model: bytes written since the open (charged at the close)
  uint64_t rsec_ = ~0ull;            // the card model: the sector FatFs holds (a read inside it costs no card time)
  int mode_ = kRead;
  bool rd_err_ = false;
};

class Fs {
 public:
  bool begin();
  bool mkdir(const char* path);
  bool rename(const char* from, const char* to);
  bool remove(const char* path);
  // b may be a second name of a's file: a power cut inside a rename leaves both (docs/STORAGE.md). unname: when it is, a's name
  // goes and the bytes stay b's: 1. 0: it is not, nothing changed. -1: it is, and the card refused. remove(a, b): unname, else remove
  int unname(const char* a, const char* b);
  bool remove(const char* a, const char* b) { const int r = unname(a, b); return r ? r > 0 : remove(a); }
  bool exists(const char* path);
  int lookup(const char* path);   // 1 there, 0 not there, -1 an error (core/platform.h; host_fail_lookup)
  uint64_t tree_hash(const char* path, uint32_t* entries, uint32_t* hidden);
  const char* type_name() const { return "posix"; }
};

void host_set_card(const char* dir);                      // the folder standing in for the card
void host_fake_time(bool on, uint64_t us);                // tests: now_us / now_ms read us (off: the real clock)
void host_set_log_sink(void (*sink)(const char* line, int n));   // default: stderr
std::string host_path(const char* card_path);              // card path -> Mac path
// tests: a removable volume (the Pi's USB:, USB2:, ... - docs/STORAGE.md) as a folder: paths "USB:/x" map to dir/x.
// dir null or "": pulled - every path on it fails, and files left open on it fail their next read / write.
void host_set_volume(const char* drive, const char* dir);
// tests: a model of the Pi's card time (Circle's EMMC by PIO with busy-waits, FatFs's volume lock held for a whole
// call): with it on, each file operation adds its modeled time to host_card_us(), charged to whichever core the test
// says runs it (host_card_core). Off (the default): nothing counted. The figures: platform_host.cpp, "card model".
void host_card_model(bool on);
void host_card_core(int core);                             // 0 the card core, 3 the control core (the default)
uint64_t host_card_us(int core);                           // modeled card time charged to that core so far
// tests: the volume's lock held by core 0 for us at every call (0: off): each file call that takes FatFs's lock on the Pi and
// is made on the control core (host_card_core 3) while it is on waits - counted, and a fake clock goes on by us.
// host_card_waits: how many since host_card_hold; what: the first one's name. The control core must have none while playing.
void host_card_hold(uint32_t us);
uint32_t host_card_waits(const char** what = nullptr);
// tests: a power cut - after `after` more changes to the card (an open for writing, a write, a rename, a remove, a
// mkdir) every further change fails, as if the card had lost power (reads still work: the test's "after the
// reboot" is host_power_cut(-1)). host_changes(): the changes made so far.
void host_power_cut(int64_t after);
// tests: opening this card path fails (a card error on a file that is there), until set off
void host_fail_open(const char* card_path, bool on);
// tests: Fs::remove of this card path is refused, until set to null
void host_fail_remove(const char* card_path);
void host_short_write(int bytes);                          // the next write stops after this many bytes (a full card)
void host_fail_close(const char* path, bool on);   // that file's close() false (FatFs's f_close failed), closed anyway
// tests: listing this card folder (File::nextEntry) fails after `after` entries - nextFailed() true - until set off
void host_fail_readdir(const char* card_path, int after, bool on);
void host_fail_read(const char* card_path, uint64_t at, bool on);   // reads of the file fail from byte at
// tests: Fs::lookup / exists of this card path is a card error (-1 / false), until set off
void host_fail_lookup(const char* card_path, bool on);
uint64_t host_changes();

}  // namespace core
