// pi/engine/tests/fat_card.cpp - see fat_card.h.
#include "fat_card.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <set>

#include "core_port.h"
#include "platform.h"
#include "ff.h"
#include "diskio.h"
#include "../fat_twin.h"

static std::vector<uint8_t> g_disk;
static int64_t g_cut = -1;
static int64_t g_bad = -1, g_badw = -1;
static int g_badn = 0;
static uint64_t g_refused = 0;
static uint64_t g_writes = 0, g_reads = 0;
static FATFS g_fs;

extern "C" {
DSTATUS disk_status(BYTE) { return 0; }
DSTATUS disk_initialize(BYTE) { return 0; }
DRESULT disk_read(BYTE, BYTE* b, LBA_t s, UINT n) {
  if ((s + n) * 512 > g_disk.size()) return RES_PARERR;
  ++g_reads;
  if (g_bad >= 0 && g_bad-- == 0) return RES_ERROR;
  return memcpy(b, &g_disk[s * 512], n * 512), RES_OK;
}
DRESULT disk_write(BYTE, const BYTE* b, LBA_t s, UINT n) {
  if ((s + n) * 512 > g_disk.size()) return RES_PARERR;
  for (UINT i = 0; i < n; ++i) {
    if (g_cut == 0) return ++g_refused, RES_ERROR;
    if (g_badw >= 0 && g_badw-- == 0) return g_badw = --g_badn > 0 ? 0 : -1, RES_ERROR;
    if (g_cut > 0) --g_cut;
    ++g_writes;
    memcpy(&g_disk[(s + i) * 512], b + i * 512, 512);
  }
  return RES_OK;
}
DRESULT disk_ioctl(BYTE, BYTE c, void* p) {
  if (c == GET_SECTOR_COUNT) *(LBA_t*)p = g_disk.size() / 512;
  if (c == GET_SECTOR_SIZE) *(WORD*)p = 512;
  if (c == GET_BLOCK_SIZE) *(DWORD*)p = 1;
  return RES_OK;
}
}

namespace fat {
namespace {
[[noreturn]] void stop(const char* what, int r) { fprintf(stderr, "fat_card: %s (%d)\n", what, r), exit(1); }
std::string sd(const std::string& p) { return "SD:" + p; }

bool g_guard = true;
int g_dropped = 0;

struct Card : core::HostFat {
  int stat(const char* p, Info* o) override {
    FILINFO fi;
    const FRESULT r = f_stat(sd(p).c_str(), &fi);
    if (r != FR_OK) return r == FR_NO_FILE || r == FR_NO_PATH ? 0 : -1;
    *o = {(fi.fattrib & AM_DIR) != 0, fi.fsize, fi.fdate, fi.ftime};
    return 1;
  }
  bool list(const char* p, std::vector<std::string>* n) override {
    DIR d;
    FILINFO fi;
    if (f_opendir(&d, sd(p).c_str()) != FR_OK) return false;
    FRESULT r;
    while ((r = f_readdir(&d, &fi)) == FR_OK && fi.fname[0]) n->push_back(fi.fname);
    return f_closedir(&d) == FR_OK && r == FR_OK;
  }
  void* open(const char* p, int mode) override {
    static const BYTE k[] = {FA_READ, FA_WRITE | FA_CREATE_ALWAYS, FA_WRITE | FA_OPEN_ALWAYS, FA_READ | FA_WRITE | FA_CREATE_ALWAYS, FA_READ | FA_WRITE};
    FIL* f = new FIL;
    if (f_open(f, sd(p).c_str(), k[mode]) == FR_OK) return f;
    delete f;
    return nullptr;
  }
  bool close(void* f) override {
    const bool ok = f_close((FIL*)f) == FR_OK;
    delete (FIL*)f;
    return ok;
  }
  int read(void* f, uint64_t at, void* b, size_t n) override {
    UINT k = 0;
    return f_lseek((FIL*)f, at) == FR_OK && f_read((FIL*)f, b, (UINT)n, &k) == FR_OK ? (int)k : -1;
  }
  size_t write(void* f, uint64_t at, const void* b, size_t n) override {   // (platform_pi.cpp: a sync after each)
    UINT k = 0;
    if (f_lseek((FIL*)f, at) != FR_OK || f_write((FIL*)f, b, (UINT)n, &k) != FR_OK || f_sync((FIL*)f) != FR_OK) return 0;
    return k;
  }
  bool mkdir(const char* p) override { return f_mkdir(sd(p).c_str()) == FR_OK; }
  bool rename(const char* a, const char* b) override { return f_rename(sd(a).c_str(), b) == FR_OK; }
  bool remove(const char* p) override { return f_unlink(sd(p).c_str()) == FR_OK; }
  int unname(const char* a, const char* b) override { return fat::unname(a, b); }
  uint64_t free_bytes() override {
    DWORD n;
    FATFS* fs;
    return f_getfree("SD:", &n, &fs) == FR_OK ? (uint64_t)n * fs->csize * 512 : 0;
  }
};
Card g_card;

uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
}  // namespace

void guard(bool on) { g_guard = on; }
int dropped() { return g_dropped; }
int unname(const char* a, const char* b) {
  const int r = g_guard ? fat_twin::drop(sd(a).c_str(), sd(b).c_str()) : 0;
  return g_dropped += r > 0, r;
}
void format(unsigned mb, bool fat16) {
  static BYTE work[65536];
  g_disk.assign((size_t)mb << 20, 0);
  g_cut = -1;
  MKFS_PARM m = {(BYTE)(fat16 ? FM_FAT : FM_FAT32), 1, 0, 0, fat16 ? 2048u : 512u};
  if (const int r = f_mkfs("SD:", &m, work, sizeof work)) stop("f_mkfs", r);
  if (!boot() || g_fs.fs_type != (fat16 ? FS_FAT16 : FS_FAT32)) stop("not the FAT asked for", g_fs.fs_type);
}
void attach(bool on) { core::host_set_fat(on ? &g_card : nullptr); }
std::vector<uint8_t> image() { return g_disk; }
void load(const std::vector<uint8_t>& im) { g_disk = im, g_cut = -1, boot(); }
void cut_after(int64_t n) { g_cut = n; }
void fail_write(int64_t n, int many) { g_badw = n, g_badn = many; }
void fail_read(int64_t n) { g_bad = n; }
uint64_t refused() { return g_refused; }
uint64_t writes() { return g_writes; }
uint64_t reads() { return g_reads; }
bool boot() {
  g_cut = -1;
  f_mount(nullptr, "SD:", 0);
  return f_mount(&g_fs, "SD:", 1) == FR_OK;
}
void put(const std::string& path, const std::string& text) {
  for (size_t i = 1; (i = path.find('/', i)) != std::string::npos; ++i) f_mkdir(sd(path.substr(0, i)).c_str());
  FIL f;
  UINT n = 0;
  int r = f_open(&f, sd(path).c_str(), FA_WRITE | FA_CREATE_ALWAYS);
  if (!r) r = f_write(&f, text.data(), (UINT)text.size(), &n);
  if (!r) r = f_close(&f);
  if (r || n != text.size()) stop(path.c_str(), r);
}
std::string get(const std::string& path) {
  FIL f;
  UINT n = 0;
  if (f_open(&f, sd(path).c_str(), FA_READ)) return "<none>";
  std::string s(f_size(&f), 0);
  const bool ok = f_read(&f, &s[0], (UINT)s.size(), &n) == FR_OK && n == s.size();
  f_close(&f);
  return ok ? s : "<unreadable>";
}
std::map<std::string, std::string> tree(const std::string& at) {
  std::map<std::string, std::string> t;
  DIR d;
  FILINFO fi;
  if (f_opendir(&d, sd(at.empty() ? "/" : at).c_str()) != FR_OK) return t;
  while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
    const std::string p = at + "/" + fi.fname;
    if (fi.fattrib & AM_DIR) {
      for (auto& x : tree(p)) t[x.first] = x.second;
    } else {
      t[p] = get(p);
    }
  }
  f_closedir(&d);
  return t;
}
// the image read without FatFs: every entry's chain (short names too: what a half removed long name leaves)
bool check(std::string* why) {
  const bool f16 = g_fs.fs_type == FS_FAT16;
  const uint32_t csize = g_fs.csize * 512u, root = f16 ? 0 : (uint32_t)g_fs.dirbase, top = g_fs.n_fatent;
  const uint8_t* ft = &g_disk[g_fs.fatbase * 512];
  const uint8_t* data = &g_disk[g_fs.database * 512];
  std::map<uint32_t, std::string> owner;
  bool ok = true;
  auto bad = [&](const std::string& s) { ok = false; if (why) *why += s + "\n"; };
  struct Dir { uint32_t c; std::string name; };
  std::vector<Dir> todo = {{root, ""}};
  auto next = [&](uint32_t c) {
    if (!f16) return le32(ft + c * 4) & 0x0FFFFFFF;
    const uint32_t v = (uint32_t)(ft[c * 2] | ft[c * 2 + 1] << 8);
    return v >= 0xFFF7 ? 0x0FFFFFF7 : v;
  };
  auto chain = [&](uint32_t c, const std::string& name) {
    std::vector<uint32_t> v;
    for (; c >= 2 && c < top; c = next(c)) {
      if (owner.count(c)) { bad(name + " and " + owner[c] + " have the same cluster"); break; }
      owner[c] = name, v.push_back(c);
      if (!next(c)) { bad(name + ": a cluster the FAT calls free"); break; }
    }
    return v;
  };
  while (!todo.empty()) {
    const Dir d = todo.back();
    todo.pop_back();
    bool end = false;
    std::vector<std::pair<const uint8_t*, uint32_t>> parts;
    if (!d.c) parts.push_back({&g_disk[g_fs.dirbase * 512], g_fs.n_rootdir * 32u});
    else
      for (uint32_t c : chain(d.c, d.name + "/")) parts.push_back({data + (size_t)(c - 2) * csize, csize});
    for (auto& part : parts)
      for (uint32_t i = 0; i < part.second && !end; i += 32) {
        const uint8_t* e = part.first + i;
        if (!e[0]) { end = true; break; }
        if (e[0] == 0xE5 || e[0] == '.' || (e[11] & 0x3F) == 0x0F || (e[11] & 8)) continue;
        const std::string n = d.name + "/" + std::string((const char*)e, 11);
        const uint32_t cl = (uint32_t)(e[26] | e[27] << 8) | (f16 ? 0 : (uint32_t)(e[20] | e[21] << 8) << 16);
        if (e[11] & 0x10) todo.push_back({cl, n});
        else if (cl) chain(cl, n);
        else if (le32(e + 28)) bad(n + ": bytes and no cluster");
      }
  }
  return ok;
}
}  // namespace fat
