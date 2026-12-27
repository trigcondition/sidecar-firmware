// core/pool/pool.cpp - see pool.h.
#include "pool.h"

#include <string.h>
#include <strings.h>

#include "../fmt/fmt.h"
#include "../hooks.h"
#include "../sysex.h"
#include "../ui/remote.h"
#include "../voices.h"
#include "../lfo.h"
#include "../seq/seq.h"
#include "../song/song.h"
#include "../fx/insert.h"
#include "../mod/scene.h"
#include "../mod/rytm_store.h"
#include "../mod/scmode.h"
#include "../mod/xypad.h"
#if CORE_MSAMP
#include "../bundle/kits.h"
#include "../bundle/prjslot.h"
#include "../bundle/projects.h"
#include "../bundle/rename.h"
#include "../granular/granular.h"
#include "../lib/library.h"
#include "../lib/pools.h"
#include "../lib/srclib.h"
#include "../store/store.h"
#include "../msamp/cardq.h"
#include "../samp/sedit.h"
#include "../presets/preset_index.h"
#include "pcache.h"
#endif

namespace core {

card::Index cards;
bool card_ok = false;
jlib::Lib junolib;
dx7::Lib dxlib;
CORE_RAM2 PoolEntry pool[kPoolLines];
#ifdef CORE_HEAP_BUFFERS
File* pool_files = nullptr;   // heap_buffers_place (core/heap_buffers.h)
#else
CORE_RAM2 File pool_files[kPoolLines];
#endif
CORE_RAM2 card::FileRec pool_recs[kPoolLines];
bool pool_open[kPoolLines];
int npool = 0;
char project[24] = "";
char project_name[24] = "";   // 2026-10-27: the Rytm's name for it (slot mode: project is the slot key)
static char g_next_name[24] = "";   // project_switch_named's name for the coming switch_to

CORE_COLD int pool_slot(float p11) {
#if CORE_MSAMP
  int c = srclib::code_of(p11), row = srclib::index_of(c);
  return row ? srclib::bank_of(c) * kPool + row : 0;
#else
  return (int)p11;
#endif
}

// A line's file closed. A close takes FatFs's lock, so with a card core it is a request: the line goes at once, its File is
// closed a little later (pool_closes_step), and open_on_card waits for that.
#if CORE_MSAMP
static bool g_closing[kPoolLines];
static int g_nclosing = 0;
static int g_close_line = -1;
static cardq::Req g_close_rq;
CORE_COLD void pool_close_file(int line) {
  if (!cardq::worker()) {
    pool_files[line].close();
    return;
  }
  if (g_closing[line]) return;
  g_closing[line] = true;
  ++g_nclosing;
}
CORE_COLD bool pool_closing(int line) { return g_closing[line]; }
CORE_COLD void pool_closes_step() {
  if (!g_nclosing) return;
  if (g_close_line < 0) {
    for (int i = 0; i < kPoolLines && g_close_line < 0; ++i)
      if (g_closing[i]) g_close_line = i;
  }
  if (!cardq::async(&g_close_rq, cardq::kCloseReq, &pool_files[g_close_line], nullptr, 0, nullptr, 0)) return;
  g_closing[g_close_line] = false;
  --g_nclosing;
  g_close_line = -1;
}
#else
CORE_COLD void pool_close_file(int line) { pool_files[line].close(); }
CORE_COLD bool pool_closing(int) { return false; }
CORE_COLD void pool_closes_step() {}
#endif
CORE_COLD void pool_forget(int line) {
  if (pool_open[line]) pool_close_file(line);
  pool_open[line] = false;
}

// The project's pool file, its name made safe for the card.
CORE_COLD void pool_file(char* out, int max) {
  char n[kKeyMax];
  project_key(project, n, sizeof n);
  sniprintf(out, max, "/.rytm/pools/%s.txt", n);
}

// Folder f's path under /Samples ("" for /Samples itself).
CORE_COLD void folder_path(int f, char* out, int max) {
  if (f <= 0) {
    out[0] = 0;
    return;
  }
  folder_path(cards.folder(f).parent, out, max);
  size_t l = strlen(out);
  sniprintf(out + l, max - l, "%s%s", l ? "/" : "", cards.folder(f).name);
}

// A path under /Samples -> its folder and the name's place in path (false: a folder not there)
static CORE_COLD bool find_folder(const char* path, int* folder, const char** leaf) {
  int f = 0;
  const char* p = path;
  for (;;) {
    const char* slash = strchr(p, '/');
    if (!slash) break;
    int len = slash - p, next = -1;
#if CORE_MSAMP
    next = cards.find_sub(f, p, len);   // (a folder made after boot too: cards.add_folder)
#else
    const card::Folder& d = cards.folder(f);
    for (int i = 0; i < d.nsub; ++i) {
      const card::Folder& s = cards.folder(d.first_sub + i);
      if ((int)strlen(s.name) == len && strncmp(s.name, p, len) == 0) {
        next = d.first_sub + i;
        break;
      }
    }
#endif
    if (next < 0) return false;
    f = next;
    p = slash + 1;
  }
  *folder = f, *leaf = p;
  return true;
}

// A path under /Samples -> folder and file (name order); false if not there.
CORE_COLD bool find_path(const char* path, int* folder, int* file) {
  int f;
  const char* p;
  if (!find_folder(path, &f, &p)) return false;
  card::FileRec r;
  const int n = cards.folder(f).nfiles;
#if CORE_MSAMP
  // the files added since boot first (cards.add_file): one there is newer than a scanned file of the same name (a file
  // written again after boot)
  {
    int i = cards.find_added(f, p);
    if (i >= 0) {
      *folder = f;
      *file = i;
      return true;
    }
  }
#endif
  for (int i = 0; i < n; ++i)
    if (cards.file(f, i, &r) && strncmp(r.name, p, card::kName) == 0) {
      *folder = f;
      *file = i;
      return true;
    }
#if CORE_MSAMP
  // not by its exact name: the card's names are case-blind (a file written again as "X.WAV" over "x.wav" is that file)
  {
    int i = cards.find_added(f, p, true);
    if (i >= 0) {
      *folder = f;
      *file = i;
      return true;
    }
  }
  for (int i = 0; i < n; ++i)
    if (cards.file(f, i, &r) && strncasecmp(r.name, p, card::kName) == 0) {
      *folder = f;
      *file = i;
      return true;
    }
#endif
  return false;
}

#if CORE_MSAMP
// sedit-050 #5: a WAV written after boot (/Samples/...: the sample editor's copy) made known to the card index, so a
// pool row on it resolves (pool_sync) and plays, and the WAVE page reads it. A path outside /Samples: nothing to do.
CORE_COLD int pool_card_add(const char* path, int ch, int bits, uint32_t rate, uint32_t frames, uint32_t data_offset) {
  if (!card_ok || cards.folders() <= 0 || strncasecmp(path, "/Samples/", 9)) return 0;
  int f;
  const char* leaf;
  if (!find_folder(path + 9, &f, &leaf)) return -1;
  if (strlen(leaf) >= (size_t)card::kName) return -2;   // (the index cuts names: never found by its path)
  card::FileRec r;
  memset(&r, 0, sizeof r);
  sniprintf(r.name, sizeof r.name, "%s", leaf);
  r.dir_index = 0xFFFFFFFFu;   // (unknown: opened by its path, on the card core)
  r.format = 1, r.channels = (uint8_t)ch, r.bits = (uint8_t)bits, r.contiguous = 0;
  r.data_offset = data_offset, r.data_len = frames * (uint32_t)ch * (uint32_t)(bits / 8), r.rate = rate;
  r.size = r.data_offset + r.data_len;
  return cards.add_file(f, r) >= 0 ? 1 : -1;
}
#endif

#if CORE_MSAMP
// The pools design 3.6, rui1045: DSP SAMPLE's slots are the SAMPLES pool's eight banks (SMP's 14 bits: row N of bank B is
// slot B * 127 + N; bank A's rows are slots 1..127 as before). pool[] mirrors them - a
// sample row its resolved file (folder / file in the card index when it is under /Samples; else folder -1: the 14
// table sends the name only and the slot streams nothing), an input / built-in / empty / missing row an empty slot.
// pool_sync() rebuilds it when the pool list changes (nm::step); the old /.rytm/pools/<PROJECT>.txt is not read.
uint32_t pool_sig_seen = 0;
CORE_COLD void pool_save() {}
CORE_COLD const char* pools_key() {   // the project's key as the pool lists name it
  static char k[kKeyMax];
  project_key(project, k, sizeof k);
  return k;
}
// A /Samples file the card index does not have. The index is built at boot; a WAV written while the engine runs (a web
// upload, a recorder take, a bundle import, a copy over USB) was known to the library only, so it could be previewed
// and set into a SAMPLES row, but the slot had no card index record: EMPTY SLOT on the page and a silent voice until
// the next boot. Two ways in, one job (pool_learn_step, each idle pass, one file at a time):
// - at once when it is written: every writer already tells the library (lib::touched), which passes the path on
//   (pool_card_wrote, any core: a small ring); the file is in the index before a row is set on it;
// - the safety net, on use: a pool line under /Samples with no record (a file that arrived another way, a ring that
//   was full).
// The file's head is read once on the card core by the index's own parse; the index then learns its folders (one
// made after boot too: cards.add_folder) and the file (cards.add_file, as the sample editor's copy through
// pool_card_add), and the pool lines on that path resolve again (a file written again: its new header). A file the
// parse refuses (not integer PCM of 16 / 24 / 32 bits, no "data" within 4 KB) is remembered and not read again.
constexpr int kWrote = 64;
struct Wrote {
  uint8_t st;   // 0 free, 1 being written, 2 ready
  char path[kPath];
};
static Wrote g_wrote[kWrote];
static uint32_t g_wrote_lost = 0, g_wrote_lost_said = 0;
static bool wav_name(const char* p) {
  size_t l = strlen(p);
  return l > 4 && !strcasecmp(p + l - 4, ".wav");
}
void pool_card_wrote(const char* path) {   // any core
  if (!path || strncasecmp(path, "/Samples/", 9) || !wav_name(path) || strlen(path) >= (size_t)kPath) return;
  for (Wrote& w : g_wrote) {
    uint8_t free = 0;
    if (!__atomic_compare_exchange_n(&w.st, &free, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) continue;
    memcpy(w.path, path, strlen(path) + 1);
    __atomic_store_n(&w.st, 2, __ATOMIC_RELEASE);
    return;
  }
  __atomic_fetch_add(&g_wrote_lost, 1, __ATOMIC_RELAXED);   // (full: the safety net takes it when a row uses it)
}
// The files not to read again (rel: under /Samples): refused by the parse, a name the index cannot hold, not on the
// card, or no room in the index. A small ring; a path the writers report again (written again) leaves it.
constexpr int kBad = 16;
constexpr uint32_t kGoneMs = 10000;   // a file that was not on the card: looked for again this much later (it may
                                       // arrive with no word from a writer: a copy another way)
static char g_learn_bad[kBad][kPath];
static uint32_t g_learn_bad_ms[kBad];   // 0: refused for good; else when it was not there (| 1)
static int g_learn_bad_at = 0;
static bool bad(const char* rel) {
  for (int i = 0; i < kBad; ++i) {
    if (!g_learn_bad[i][0] || strcmp(g_learn_bad[i], rel)) continue;
    if (g_learn_bad_ms[i] && now_ms() - g_learn_bad_ms[i] >= kGoneMs) {
      g_learn_bad[i][0] = 0;
      return false;
    }
    return true;
  }
  return false;
}
static void bad_add(const char* rel, bool gone) {
  if (bad(rel)) return;
  sniprintf(g_learn_bad[g_learn_bad_at], kPath, "%s", rel);
  g_learn_bad_ms[g_learn_bad_at] = gone ? (now_ms() | 1) : 0;
  g_learn_bad_at = (g_learn_bad_at + 1) % kBad;
}
// the gone files already said (their look is repeated, their line in the log is not)
static char g_learn_said[kBad][kPath];
static int g_learn_said_at = 0;
static bool bad_known(const char* rel) {
  for (int i = 0; i < kBad; ++i)
    if (!strcmp(g_learn_said[i], rel)) return true;
  sniprintf(g_learn_said[g_learn_said_at], kPath, "%s", rel);
  g_learn_said_at = (g_learn_said_at + 1) % kBad;
  return false;
}
static void bad_drop(const char* rel) {
  for (int i = 0; i < kBad; ++i) {
    if (!strcmp(g_learn_bad[i], rel)) g_learn_bad[i][0] = 0;
    if (!strcmp(g_learn_said[i], rel)) g_learn_said[i][0] = 0;
  }
}
static cardq::Req g_learn_rq;
static char g_learn_path[cardq::kPathMax] = "";   // the file being read ("" none)
static bool g_learn_used = false;                 // ... picked by the safety net (a pool line), not reported by a writer
static card::FileRec g_learn_rec;
static bool g_learn_ok = false, g_learn_there = false;
static uint32_t g_learn_reads = 0;
uint32_t pool_learn_reads() { return g_learn_reads; }
static void learn_card(cardq::Req*) {   // the card core
  File f;
  g_learn_ok = g_learn_there = false;
  memset(&g_learn_rec, 0, sizeof g_learn_rec);
  if (!f.open(g_learn_path, kRead)) return;
  g_learn_there = true;
  g_learn_ok = card::Index::probe(f, &g_learn_rec);
  uint64_t sz = f.fileSize();
  g_learn_rec.size = sz > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)sz;
  f.close();
}
// rel's names fit the index (each folder's and the file's: under card::kName characters, as the boot's index keeps them)
static CORE_COLD bool learn_names_fit(const char* rel) {
  const char* p = rel;
  for (;;) {
    const char* slash = strchr(p, '/');
    int len = slash ? (int)(slash - p) : (int)strlen(p);
    if (len <= 0 || len >= card::kName) return false;
    if (!slash) return true;
    p = slash + 1;
  }
}
// rel's folders in the index, the ones made after boot added: the folder's index and the name's place; false: the
// folder table is full
static CORE_COLD bool learn_folders(const char* rel, int* folder, const char** leaf) {
  int f = 0;
  const char* p = rel;
  for (;;) {
    const char* slash = strchr(p, '/');
    if (!slash) break;
    char name[card::kName];
    int len = slash - p;
    memcpy(name, p, len), name[len] = 0;
    f = cards.add_folder(f, name);
    if (f < 0) return false;
    p = slash + 1;
  }
  *folder = f, *leaf = p;
  return true;
}
// the pool's lines on rel: their file looked up again and forgotten (its record is new, or its content: the line's open
// file and its header are the old ones), the voices prepare again
static CORE_COLD void pool_refind(const char* rel) {
  bool changed = false;
  for (int i = 0; i < npool; ++i) {
    PoolEntry& pe = pool[i];
    int fo, fi;
    if (!pe.path[0] || pe.path[0] == '/' || strcmp(pe.path, rel) || !find_path(pe.path, &fo, &fi)) continue;
    pool_forget(i);
    pe.folder = (int16_t)fo, pe.file = (uint16_t)fi;
    changed = true;
  }
  if (!changed) return;
  {   // the pool RAM's copy of the file as it was (a file written again): dropped, loaded again when a voice wants it
    char full[kPath + 16];
    lib::Ref r;
    sniprintf(full, sizeof full, "/Samples/%s", rel);
    lib::ref_for_path(full, &r);
    pcache::forget(r);
  }
  for (int i = 0; i < 8; ++i) prepared[i][0] = -2;   // voices: prepare again
  if (hooks.pool_changed) hooks.pool_changed(-1);
  send_pool();
}
static CORE_COLD void learn_done() {   // the head's read is back
  const char* rel = g_learn_path + 9;
  int f = -1;
  const char* leaf = rel;
  const card::FileRec& r = g_learn_rec;
  const char* why = nullptr;   // why not, said once (the path is not read again)
  if (!g_learn_there) why = g_learn_used ? "is not on the card" : "";   // (a writer's report of a file gone: nothing to say)
  else if (!g_learn_ok || r.format != 1 || (r.bits != 16 && r.bits != 24 && r.bits != 32) || !r.channels)
    why = "is not a WAV the engine plays (integer PCM of 16, 24 or 32 bits, its data within the first 4 KB)";
  else if (!learn_names_fit(rel)) why = "has a file or folder name of 40 characters or more: the card index cannot hold it (rename it)";
  else if (cards.added_files() >= (uint32_t)card::Index::kAddedMax && !find_folder(rel, &f, &leaf)) why = "cannot be added: the index is full of new files until the next start";
  else if (!learn_folders(rel, &f, &leaf)) why = "cannot be added: too many new folders until the next start";
  else {
    card::FileRec a = r;
    sniprintf(a.name, sizeof a.name, "%s", leaf);
    a.dir_index = 0xFFFFFFFFu;   // (unknown: opened by its path, on the card core)
    a.contiguous = 0, a.first_sector = 0;
    if (cards.add_file(f, a) < 0) why = "cannot be added: the index is full of new files until the next start";
  }
  char done[kPath];
  sniprintf(done, sizeof done, "%s", rel);
  if (!why) {
    log(CORE_STR("pool: %s is new on the card: in the index (%d ch, %d bit, %lu Hz)"), g_learn_path, (int)r.channels, (int)r.bits, (unsigned long)r.rate);
  } else {
    const bool said = bad_known(done);   // (a file not there, looked for again and still not there: said once)
    bad_add(done, !g_learn_there);
    if (why[0] && !said) log(CORE_STR("pool: %s %s: no slot plays it"), g_learn_path, why);
  }
  g_learn_path[0] = 0;
  if (!why) pool_refind(done);
}
CORE_COLD void pool_learn_step() {
  if (!card_ok || cards.folders() <= 0) return;
  uint32_t lost = __atomic_load_n(&g_wrote_lost, __ATOMIC_RELAXED);
  if (lost != g_wrote_lost_said) {
    log(CORE_STR("pool: %lu new files not taken into the index at once (many written together): each when a slot uses it"), (unsigned long)(lost - g_wrote_lost_said));
    g_wrote_lost_said = lost;
  }
  if (!g_learn_path[0]) {   // the next file: one a writer reported, else (the safety net) a pool line without its file
    for (Wrote& w : g_wrote) {
      if (__atomic_load_n(&w.st, __ATOMIC_ACQUIRE) != 2) continue;
      sniprintf(g_learn_path, sizeof g_learn_path, "%s", w.path);
      __atomic_store_n(&w.st, 0, __ATOMIC_RELEASE);
      g_learn_used = false;
      bad_drop(g_learn_path + 9);   // (written again: looked at again)
      break;
    }
    for (int i = 0; i < npool && !g_learn_path[0]; ++i) {
      const PoolEntry& pe = pool[i];
      if (pe.folder >= 0 || !pe.path[0] || pe.path[0] == '/' || bad(pe.path)) continue;
      if (sniprintf(g_learn_path, sizeof g_learn_path, "/Samples/%s", pe.path) >= (int)sizeof g_learn_path) {
        g_learn_path[0] = 0;
        bad_add(pe.path, false);
        continue;
      }
      g_learn_used = true;
    }
    if (!g_learn_path[0]) return;
    ++g_learn_reads;
  }
  g_learn_rq.fn = learn_card;   // its head's read: posted, or on its way, or done
  if (!cardq::async(&g_learn_rq, cardq::kFnReq, nullptr, nullptr, 0, nullptr, 0)) return;
  learn_done();
}
CORE_COLD void pool_sync(bool force, bool send) {
  uint32_t sg = pools::sig(pools::kSamples);
  if (!force && sg == pool_sig_seen) return;
  pool_sig_seen = sg;
  bool rd = pools::ready() && !strcmp(pools::project(), pools_key());   // (the lists of this project: else empty)
  int n = 0, used = 0, outside = 0;
  bool changed = false;
  for (int i = 0; i < kPoolLines; ++i) {
    const pools::Entry& e = pools::at(pools::kSamples, pools::code(i / kPool, i % kPool + 1));
    char rel[kPath] = "";
    const char* path = rd && e.type == pools::kSample && pools::playable(e) ? e.path : "";
    if (path[0]) {
      if (!strncasecmp(path, "/Samples/", 9)) sniprintf(rel, sizeof rel, "%s", path + 9);
      else sniprintf(rel, sizeof rel, "%s", path), ++outside;
    }
    PoolEntry& pe = pool[i];
    if (strcmp(pe.path, rel)) {
      changed = true;
      pool_forget(i);
      sniprintf(pe.path, sizeof pe.path, "%s", rel);
      pe.folder = -1, pe.file = 0;
      int fo, fi;
      if (rel[0] && rel[0] != '/' && card_ok && cards.folders() > 0 && find_path(rel, &fo, &fi)) pe.folder = (int16_t)fo, pe.file = (uint16_t)fi;
      const char* base = strrchr(path, '/');
      strncpy(pe.name, base ? base + 1 : path, card::kName);
    }
    if (rel[0]) n = i + 1, ++used;
    else pe.folder = -1;
  }
  if (!force && !changed && npool == n) return;
  npool = n;
  if (rd) log(CORE_STR("pool %s: DSP SAMPLE: %d samples (%d outside /Samples: RAM only)"), project[0] ? project : "_default", used, outside);
  for (int i = 0; i < 8; ++i) prepared[i][0] = -2;   // voices: prepare again
  if (hooks.pool_changed) hooks.pool_changed(-1);   // plugin voices too
  if (send) send_pool();
}
CORE_COLD void pool_load() {   // a project change: empty until its SAMPLES pool is read (set_project sends the 14)
  for (int i = 0; i < kPoolLines; ++i) pool_forget(i), pool[i].path[0] = 0, pool[i].folder = -1;
  npool = 0;
  pool_sync(true, false);
}
#else
// 1042 (data safety): the project's pool file is there but could not be opened, or has a line longer than a path this
// build keeps: never written over (before: a failed open loaded an empty pool and the next LOAD TO PROJ saved one slot
// over the whole pool; a long line was written back cut short). The slots still change in memory.
bool pool_locked = false;
CORE_COLD void pool_save() {
  char fn[48];
  pool_file(fn, sizeof fn);
  if (pool_locked) {
    log(CORE_STR("pool: %s not written: it could not be read whole (kept as it is)"), fn);
    return;
  }
  cards.sd().mkdir("/.rytm/pools");
  File f;
  if (!f.open(fn, kWrite)) {
    log(CORE_STR("pool: cannot write %s"), fn);
    return;
  }
  for (int i = 0; i < npool; ++i) {
    f.write(pool[i].path, strlen(pool[i].path));
    f.write('\n');
  }
  f.close();
}

CORE_COLD void pool_load() {
  char fn[48];
  pool_file(fn, sizeof fn);
  for (int i = 0; i < kPool; ++i) pool_forget(i);
  npool = 0;
  pool_locked = false;
  File f;
  if (f.open(fn, kRead)) {
    char line[kPath];
    int n = 0, missing = 0, used = 0, cut = 0;
    for (;;) {
      int c = f.read();
      if (c < 0 && n == 0) break;
      if (c < 0 || c == '\n') {
        if (npool >= kPool) break;
        while (n && line[n - 1] == '\r') --n;
        line[n] = 0;
        PoolEntry& e = pool[npool++];
        strncpy(e.path, line, kPath);
        e.folder = -1;
        e.file = 0;
        const char* base = strrchr(line, '/');
        strncpy(e.name, base ? base + 1 : line, card::kName);
        int fo, fi;
        if (line[0] && find_path(line, &fo, &fi)) {
          e.folder = fo;
          e.file = fi;
          ++used;
        } else if (line[0]) {
          ++missing;
        }
        n = 0;
        if (c < 0) break;
      } else if (n < kPath - 1) {
        line[n++] = c;
      } else {
        ++cut;
      }
    }
    f.close();
    if (cut) pool_locked = true;
    while (npool && !pool[npool - 1].path[0]) --npool;   // trailing empty slots
    if (pool_locked) log(CORE_STR("pool %s: a line longer than %d characters: the file kept as it is (not written)"), fn, kPath - 1);
    log(CORE_STR("pool %s: %d slots, %d samples, %d not on the card"), fn, npool, used, missing);
  } else if (cards.sd().exists(fn)) {
    pool_locked = true;
    log(CORE_STR("pool %s: cannot be read: empty for now, the file kept as it is"), fn);
  } else {
    log(CORE_STR("pool %s: empty"), fn);
  }
  for (int i = 0; i < 8; ++i) prepared[i][0] = -2;   // voices: prepare again
  if (hooks.pool_changed) hooks.pool_changed(-1);   // plugin voices too
  if (psram) {   // the new project's samples into free PSRAM, in slot order
    for (int i = 0; i < 8; ++i)
      if (!from_ram[i]) ram_release(i);   // a sounding note keeps its sample
    psram->clear_prefetch();
    for (int i = 0; i < npool; ++i) psram->want(pool[i].folder, pool[i].file, true);
  }
}

#endif

bool project_dirty = false;

// The project's name to /.rytm/project, so the Teensy starts with its pool. 0.3.0 power-cut safety: posted to the
// card core as one atomic write (fmt.h), so a cut never leaves half a name here - the Sidecar would boot into a
// project that does not exist.
CORE_COLD void project_save() {
  uint32_t n = (uint32_t)strlen(project);
  char* t = fmt::post_begin();
  if (!t || n > fmt::kPostMax) return;   // another settings write is in flight: at a later pass (still dirty)
  memcpy(t, project, n);
  if (fmt::post_end("/.rytm/project", n)) project_dirty = false;
}

// 10 <name>: the Rytm's project; its pool from now on. The table goes to the
// Rytm on the first 10 since start and when the project changes, not on the
// repeats the Rytm sends every few seconds.
bool project_seen = false;

#if CORE_MSAMP
// 7z (2026-10-31): the project's JUNO and FM lists read by the card core, a bounded piece a request, into a copy: the list file,
// 16 banks' MD5s, a slot's voice from the card. Until the copy is whole the old project's lists stay (and their file names: an
// edit made then is held or refused, lists_busy); taken in at once with the voices on their PAT and the names to the Rytm.
namespace {
enum : uint8_t { kLsIdle, kLsJuno, kLsFm, kLsBanks, kLsVoices };
uint8_t g_ls = kLsIdle;
bool g_ls_again = false;
int g_ls_k = 0;
cardq::Req g_lrq;
char g_lj_file[48], g_lf_file[48];
jlib::Patch g_lj[jlib::kMaxList];
dx7::Slot g_lf[dx7::kMaxList];
uint8_t g_lv[dx7::kMaxList][128];
bool g_lc[dx7::kMaxList];
int g_lj_n = 0, g_lf_n = 0;
bool g_lf_old = false;   // voices read from their banks: a list from before 0.4.0, written again with them
bool g_lf_whole = true;  // ... unless its read failed: a part of a list is never written over the file
struct HeldAdd { int folder, file; };
HeldAdd g_held_add[4];
int g_nheld_add = 0;
constexpr int kBanksAPiece = 16;
void lists_card(cardq::Req*) {   // the card core
  if (g_ls == kLsJuno) jlib::Lib::read_list(g_lj_file, g_lj, &g_lj_n);
  else if (g_ls == kLsFm) g_lf_whole = dx7::Lib::read_list(g_lf_file, g_lf, &g_lf_n, g_lv, g_lc);
  else if (g_ls == kLsBanks) dxlib.resolve(g_lf, g_lf_n, g_ls_k, g_ls_k + kBanksAPiece);
  else
    for (; g_ls_k < g_lf_n; ++g_ls_k)   // (voices the file holds, ROM voices: no card time; up to the next card read)
      if (!g_lc[g_ls_k] && dxlib.cache(g_lf, g_lf_n, g_ls_k, g_lv[g_ls_k], &g_lc[g_ls_k])) {
        g_lf_old = true;
        break;
      }
}
void lists_begin() {
  jlib::Lib::list_path(project, g_lj_file, sizeof g_lj_file);
  dx7::Lib::list_path(project, g_lf_file, sizeof g_lf_file);
  if (g_ls) g_ls_again = true;
  else g_ls = kLsJuno;
}
void lists_done() {
  g_ls = kLsIdle;
  junolib.take_list(g_lj_file, g_lj, g_lj_n);
  juno_relist(true);
  dxlib.take_list(g_lf_file, g_lf, g_lf_n, g_lv, g_lc);
  if (g_lf_old && g_lf_whole) dxlib.resave();
  g_lf_old = false;
  fm_relist();
  send_juno_names();
  send_fm_names();
  for (int i = 0; i < g_nheld_add; ++i) pool_add(g_held_add[i].folder, g_held_add[i].file);
  g_nheld_add = 0;
}
}  // namespace
bool lists_busy() { return g_ls != kLsIdle; }
// the project moved to another key during the read (core/bundle/prjslot.cpp rekey_all): read again there, take_list then keeps it
CORE_COLD void project_lists_rekey(const char* key) {
  if (!g_ls) return;
  jlib::Lib::list_path(key, g_lj_file, sizeof g_lj_file);
  dx7::Lib::list_path(key, g_lf_file, sizeof g_lf_file);
  g_ls_again = true;
}
CORE_COLD void project_lists_step() {
  junolib.save_owed(), dxlib.save_owed();
  if (!g_ls) return;
  if (g_lrq.state == cardq::kFree) {   // (the list's save on its way: it lands first)
    if (g_ls == kLsJuno && fmt::pending(g_lj_file)) return;
    if (g_ls == kLsFm && fmt::pending(g_lf_file)) return;
  }
  g_lrq.fn = lists_card;
  if (!cardq::async(&g_lrq, cardq::kFnReq, nullptr, nullptr, 0, nullptr, 0)) return;
  if (g_ls_again) {
    g_ls_again = false;
    g_ls = kLsJuno;
  } else if (g_ls == kLsJuno) {
    g_ls = kLsFm;
  } else if (g_ls == kLsFm) {
    g_ls = kLsBanks, g_ls_k = 0;
  } else if (g_ls == kLsBanks) {
    g_ls_k += kBanksAPiece;
    if (g_ls_k >= dxlib.nodes()) g_ls = kLsVoices, g_ls_k = 0;
  } else if (++g_ls_k >= g_lf_n) {
    lists_done();
  }
}
#else
bool lists_busy() { return false; }
void project_lists_rekey(const char*) {}
void project_lists_step() {}
#endif
#if !CORE_MSAMP
void pool_learn_step() {}
void pool_card_wrote(const char*) {}
uint32_t pool_learn_reads() { return 0; }
#endif

#if CORE_MSAMP
static bool g_loading = false;   // a fill begun whose project the LFOs and inserts are not switched to yet
// pool.h edits_hold_step: the per-kit settings in RAM are g_held_key's, a project the Rytm has left (or is leaving)
static bool g_held = false;
static char g_held_key[24] = "";
struct Editable {   // a module whose edits wait a second for their save
  const char* what;
  bool (*dirty)();
  void (*drop)();
  void (*leaving)();   // the edits so far saved
  void (*again)();     // project_changed: the settings of the project loaded, from the store
};
static const Editable kEditable[] = {
    {"an LFO edit", lfo::dirty, lfo::edits_drop, lfo::project_leaving, lfo::project_changed},
#if CORE_POLY
    {"an insert edit", [] { return ins::settings_dirty(nullptr); }, ins::settings_clean, ins::project_leaving, ins::project_changed},
    {"an XY pad edit", xypad::dirty, xypad::edits_drop, xypad::project_leaving, xypad::project_changed},
    {"a morph scene edit", scene::dirty, scene::edits_drop, scene::project_leaving, scene::project_changed},
    {"an offload switch", scmode::dirty, scmode::edits_drop, scmode::project_leaving, scmode::project_changed},
#endif
};
constexpr int kEditables = sizeof kEditable / sizeof kEditable[0];
static uint32_t g_back = 0, g_back_ms = 0;   // the modules with a refused edit still in RAM, since the last one
constexpr uint32_t kBackMs = 300;            // ... put back once the knob rests (a load each, not one a detent)
static bool g_unnamed_edit = false;          // an edit before any project is named (a new card): the first project's load drops it
CORE_COLD static void edits_refuse() {
  for (int i = 0; i < kEditables; ++i) {
    if (!kEditable[i].dirty()) continue;
    kEditable[i].drop();
#if CORE_POLY
    seq::edit_refused(kEditable[i].what, !(g_back >> i & 1));
#endif
    g_back |= 1u << i, g_back_ms = now_ms();
  }
}
CORE_COLD static void edits_back() {
  for (int i = 0; i < kEditables; ++i)
    if (g_back >> i & 1) kEditable[i].again();
  g_back = 0;
}
CORE_COLD static void edits_hold(bool save) {
  if (g_held) return;   // (held already: a switch while a load runs, or after a question - RAM is still that project's)
  for (const Editable& e : kEditable) {
    if (!project[0] && e.dirty()) g_unnamed_edit = true;
    if (save) e.leaving();
  }
  sniprintf(g_held_key, sizeof g_held_key, "%s", project);
  g_held = true;
}
CORE_COLD bool edits_held(const char* key) { return g_held && !strcmp(key, g_held_key); }
CORE_COLD void edits_hold_step() {
  if (g_held) edits_refuse();
  else if (!project[0])
    for (const Editable& e : kEditable) g_unnamed_edit = g_unnamed_edit || e.dirty();
  if (g_loading) return;   // (switch_to began it, project_fill_step ends it: the load puts everything in place)
  // (a rename answered YES: this project under its new name, its edits go along)
  // (nor a first save: this project moves to its slot; moved already, the settings are the next one's)
  const bool waits = ((rename::busy() && !rename::taking()) || (prjslot::switching() && !prjslot::first_saving())) &&
                     !strcmp(lfo::key(), project);
  if (g_back && (!waits || now_ms() - g_back_ms >= kBackMs)) edits_back();
  if (waits) edits_hold(true);
  else g_held = false;
}
#endif

// The switch itself: the old project's unsaved edits into its own files, then the new name's files loaded
CORE_COLD static void switch_to(const char* n) {
#if CORE_POLY
  seq::project_leaving();   // 1042: the old project's unsaved sequence edits, in its own folder (before the name moves)
#endif
#if CORE_MSAMP
  if (strcmp(n, project) && !strcmp(lfo::key(), n)) g_held = false;   // (its files just moved to n: the settings are n's already, an edit is saved under it)
  else edits_hold(strcmp(n, project) != 0);   // the LFOs', inserts', ... likewise (a reload: its files changed under it, not over them)
#endif
  ui::remote_juno_forget();
  if (n != project) sniprintf(project, sizeof project, "%s", n);   // (prjslot's recovery passes project itself)
  sniprintf(project_name, sizeof project_name, "%s", g_next_name[0] ? g_next_name : n);
  g_next_name[0] = 0;
  if (strcmp(project, project_name)) log(CORE_STR("project: %s (%s)"), project, project_name);
  else log(CORE_STR("project: %s"), project);
#if CORE_MSAMP
  junolib.save_owed(), dxlib.save_owed();   // (a move just over: the lists are still the project's that is left)
  sedit::project_changed();   // the sample editor closed first: its edit is the old project's sample (samp/sedit.h)
#endif
  pool_load();
#if CORE_MSAMP
  if (cardq::worker()) {
    lists_begin();
  } else
#endif
  {
    junolib.load_list(project);
    juno_relist(true);
    dxlib.load_list(project);
    fm_relist();
  }
  if (hooks.project_changed) hooks.project_changed();   // the project's machines (the Teensy's plugins)
#if CORE_MSAMP
  // 2026-10-26, the RAM store: the project's LFO, INSERT and sequencer files read into RAM by the card core first; the
  // LFOs, inserts and sequences switch once it is full (project_fill_step, from the idle pass) - until then they are
  // the old project's, its edits saved into its own files
  project_fill_begin();
#else
  lfo::project_changed();   // the project's LFOs (/.rytm/lfo/<project>.txt)
#if CORE_POLY
  seq::project_changed();   // the project's sequences (/.rytm/seq/<project>/)
  ins::project_changed();   // the project's inserts (/.rytm/ins/<project>/, core/fx/insert.h)
#endif
#endif
  project_dirty = true;   // /.rytm/project written from loop() (a 2 ms card write)
}
CORE_COLD static void announce() {   // the Rytm's tables for the project (its first 10, a change)
#if CORE_MSAMP
  projects::note(project, project_name);   // the project index (/.rytm/projects.txt, core/bundle/projects.h): written by idle_save
#endif
  send_pool();
  send_juno_names();
  send_fm_names();
}

static uint32_t g_reported = 0;   // a hash of the last project name the Rytm reported (10, slot switch), even if its switch is held back
static uint32_t g_epoch = 0;      // counts the reloads of a project (a cleared slot loaded again, a restore)
static uint32_t name_hash(const char* c) {
  uint32_t h = 2166136261u;   // FNV-1a
  for (; *c; ++c) h = (h ^ (uint8_t)*c) * 16777619u;
  return h;
}
CORE_COLD uint32_t project_id() { return (name_hash(project) * 16777619u + g_reported) * 16777619u + g_epoch; }

CORE_COLD void set_project(const uint8_t* d, int len) {
  char n[24];
  int k = 0;
  for (int i = 0; i < len && k < 23 && d[i] != 0xf7 && d[i]; ++i) n[k++] = d[i] & 0x7f;
  n[k] = 0;
  if (is_slot_key(n)) n[0] = '_';   // 2026-10-27: a Rytm name never names a slot key (today's key for it)
  g_reported = name_hash(n);   // before any early return below (slot mode, the rename question): the Rytm HAS named this project
#if CORE_MSAMP
  if (prjslot::take_10(n)) return;   // slot mode (core/bundle/prjslot.h): the 4B reports switch, not the 10
  char rk[kKeyMax];
  if (prjslot::resolve(n, rk, sizeof rk)) {   // name mode on a card keyed by slot (older mods): the slot of that name
    bool first = !project_seen;
    project_seen = true;
    if (strcmp(rk, project) != 0) {
      rename::back();
      sniprintf(g_next_name, sizeof g_next_name, "%s", n);
      switch_to(rk);
    } else if (strcmp(project_name, n)) {
      sniprintf(project_name, sizeof project_name, "%s", n);
    } else if (!first) {
      return;
    }
    announce();
    return;
  }
#endif
  bool first = !project_seen;
  project_seen = true;
  if (strcmp(n, project) != 0) {
#if CORE_MSAMP
    if (rename::intercept(project, n)) {   // UX review B1: no files under the new name, some under the old: asked first
      if (first && rename::busy()) announce();   // (the old project's tables meanwhile)
      return;
    }
#endif
    switch_to(n);
  } else {
#if CORE_MSAMP
    rename::back();   // (a question about another name is moot: the Rytm is back on this one)
#endif
    if (!first) return;
  }
  announce();
}

// core/bundle/rename.cpp's answer: the switch the Rytm's 10 asked for, after the files moved (or not)
CORE_COLD void project_switch(const char* n) {
  if (strcmp(n, project) != 0) switch_to(n);
  announce();
}

// 2026-10-27 (core/bundle/prjslot.h): the switch to a slot key with the Rytm's name for it; reload: the same key again
// (its files changed under it: a cleared slot reloaded, a restore). A new name for the same key only renames it.
CORE_COLD void project_switch_named(const char* key, const char* name, bool reload) {
  g_reported = name_hash(name ? name : key);
  if (reload) ++g_epoch;
  project_seen = true;
  if (reload || strcmp(key, project) != 0) {
    sniprintf(g_next_name, sizeof g_next_name, "%s", name ? name : key);
    switch_to(key);
  } else if (name != project_name) {   // (a caller may pass the globals themselves: no copy onto itself)
    sniprintf(project_name, sizeof project_name, "%s", name ? name : key);
  }
  announce();
}

#if CORE_MSAMP
// (a fill still running is abandoned by fill_begin: a switch while one runs reads only the new project's files)
CORE_COLD void project_fill_begin() {
  store::clear();
  lfo::want_files();
  kits::want_files();   // (every kit's saved and kept-aside record: core/bundle/kits.h)
#if CORE_POLY
  ins::want_files();
  scene::want_files();   // (the scenes: core/mod/scene.h)
  xypad::want_files();   // (the XY pad: core/mod/xypad.h)
  scmode::want_files();  // (the offload switches: core/mod/scmode.h)
  seq::want_files();   // (phase 2: tracks.txt, the patterns, their saved states)
  song::want_files();  // (UNDO REPLAY's backup slots: .backups.txt)
  seq::loading_begin();   // (its edits refused until project_changed: they would be lost to the load)
#endif
  store::fill_begin();
  g_loading = true;
}

CORE_COLD bool project_fill_step() {
  if (!g_loading || !store::fill_step()) return false;
  g_loading = false;
  // the old project's unsaved edits into its own files (each project_changed saves before it loads), then the
  // project's, from the store; a kit the Rytm named while it filled (kit_changed: noted only) is the one loaded
  if (g_held) edits_refuse();
#if CORE_POLY
  if (g_unnamed_edit && project[0]) seq::edit_refused("an edit from before the project was named", true);
#endif
  if (project[0]) g_unnamed_edit = false;
  g_back = 0;   // (all loaded anew here)
  lfo::project_changed();
#if CORE_POLY
  ins::project_changed();
  xypad::project_changed();   // (before the scenes: its release puts the fader back first)
  scene::project_changed();
  scmode::project_changed();
  rstore::project_changed();   // (after the switches: it runs only with SAMPLE OFFLOAD on)
  seq::project_changed();   // (the boot's too: seq::init leaves its tracks and A01 to this)
#endif
  g_held = false;
  log(CORE_STR("store: %s loaded: %d files of %d paths, %u bytes"), project, store::present(), store::entries(),
      (unsigned)store::bytes());
  return true;
}

bool project_loading() { return g_loading; }
#endif

CORE_COLD void project_load() {
  File f;
  project[0] = 0;
  fmt::recover("/.rytm/project");   // 0.3.0: a cut between write_atomic's renames - the previous name back (fmt.h)
  if (f.open("/.rytm/project", kRead)) {
    int n = f.read(project, sizeof project - 1);
    project[n > 0 ? n : 0] = 0;
    f.close();
  }
  log(CORE_STR("project: %s"), project[0] ? project : "(none yet)");
  sniprintf(project_name, sizeof project_name, "%s", project);
#if CORE_MSAMP
  projects::load();
  prjslot::load();   // /.rytm/prjslot.txt (slot mode, the trash's counter)
  if (const projects::Info* e = projects::find(project))
    if (e->rytm[0]) sniprintf(project_name, sizeof project_name, "%s", e->rytm);   // (a slot key: the Rytm's name)
#endif
  pool_load();
  junolib.load_list(project);
  dxlib.load_list(project);
}

#if CORE_MSAMP
// 0F / 12 into the SAMPLES pool's bank A (the pool list decides: one entry per hash, a file there already keeps its row)
CORE_COLD void pool_add(int folder, int file) {
  if (g_ls && card_ok && preset_folder(folder)) {   // a JUNO patch or a DX7 voice, the new project's lists on their way
    if (g_nheld_add < (int)(sizeof g_held_add / sizeof g_held_add[0])) g_held_add[g_nheld_add++] = HeldAdd{folder, file};
    return;
  }
  if (card_ok && dx_folder(folder)) {
    presets::seed(presets::kIxFm);   // (an empty list: a saved PAT keeps its preset)
    if (dxlib.add(folder - dx_base(), file) >= 0) {
      send_fm_names();
      fm_relist();
    }
    return;
  }
  if (card_ok && preset_folder(folder)) {
    presets::seed(presets::kIxJuno);
    int j = folder - cards.folders(), s = junolib.add(j, file);
    if (s < 0) {   // no empty row: the highest still its factory patch (the browser asks which)
      jlib::Patch p;
      if ((s = presets::spare_juno()) >= 0 && junolib.patch(j, file, p.name, p.b)) junolib.set_row(s, p.b, p.name);
      else s = -1;
    }
    if (s >= 0) {
      send_juno_names();
      juno_relist();
    }
    return;
  }
  card::FileRec r;
  char path[kPath + 16];
  if (card_ok && cards.file(folder, file, &r)) {
    char rel[kPath];
    folder_path(folder, rel, sizeof rel);
    sniprintf(path, sizeof path, "/Samples/%s%s%s", rel, rel[0] ? "/" : "", r.name);
    int out = -1;
    int res = pools::add_file(pools::kSamples, 0, path, &out);
    log(CORE_STR("pool: LOAD TO PROJ %s: %s"), path, pools::result_text(res));
  }
  pool_sync(true);
}
CORE_COLD void pool_assign(int slot, int folder, int file) {
  card::FileRec r;
  if (card_ok && preset_folder(folder)) {
    log(CORE_STR("pool: assign slot %d <- JUNO/DX7 entry %d/%d: not a sample, ignored"), slot, folder, file);
  } else if (slot < 1 || slot > kPool || !card_ok || !cards.file(folder, file, &r)) {
    log(CORE_STR("pool: assign slot %d <- folder %d file %d: ignored"), slot, folder, file);
  } else {
    char rel[kPath], path[kPath + 16];
    folder_path(folder, rel, sizeof rel);
    sniprintf(path, sizeof path, "/Samples/%s%s%s", rel, rel[0] ? "/" : "", r.name);
    int out = -1;   // the Rytm's own ASSIGN: an explicit choice on its screen (no prompt there): forced
    int res = pools::set_file(pools::kSamples, pools::code(0, slot), path, &out, pools::kForced);
    log(CORE_STR("pool: ASSIGN A%03d %s: %s"), slot, path, pools::result_text(res));
  }
  pool_sync(true);
}
#else
// Pool line `line` (slot line + 1) = folder's file r.
CORE_COLD void pool_set(int line, int folder, int file, const card::FileRec& r) {
  for (; npool <= line; ++npool) {   // the pool grows: empty slots up to it
    pool[npool].path[0] = 0;
    pool[npool].folder = -1;
  }
  PoolEntry& e = pool[line];
  pool_forget(line);
  folder_path(folder, e.path, kPath);
  size_t l = strlen(e.path);
  sniprintf(e.path + l, kPath - l, "%s%s", l ? "/" : "", r.name);
  e.folder = folder;
  e.file = file;
  strncpy(e.name, r.name, card::kName);
  pool_save();
  for (int i = 0; i < 8; ++i) prepared[i][0] = -2;   // voices: prepare again
  if (hooks.pool_changed) hooks.pool_changed(line);   // plugin voices reading this slot (or refused it) too
#if CORE_MSAMP
  gr::rescan();   // GRANULAR lists the pool's files (POOL)
#endif
  log(CORE_STR("pool %s: slot %d = %s"), project[0] ? project : "_default", line + 1, e.path);
}

// 0F <folder> <file>: LOAD TO PROJ - into the first empty slot (not again if
// it is in the pool already); a JUNO patch into the project's JUNO list, a
// DX7 voice into its FM list.
CORE_COLD void pool_add(int folder, int file) {
  if (card_ok && dx_folder(folder)) {
    if (dxlib.add(folder - dx_base(), file) >= 0) {
      send_fm_names();
      fm_relist();   // a voice's PAT may point at the new slot, or the list replaced the ROM's
    }
    return;
  }
  if (card_ok && preset_folder(folder)) {
    if (junolib.add(folder - cards.folders(), file) >= 0) {
      send_juno_names();
      juno_relist();   // a voice's PAT may point at the new slot
    }
    return;
  }
  card::FileRec r;
  if (card_ok && cards.file(folder, file, &r)) {
    bool there = false;
    for (int i = 0; i < npool && !there; ++i) there = pool[i].folder == folder && pool[i].file == file;
    int line = 0;
    while (line < npool && pool[line].path[0]) ++line;   // the first empty slot
    if (!there && line < kPool) pool_set(line, folder, file, r);
  }
  send_pool();
}

// 12 <slot> <folder> <file>: ASSIGN - pool slot 1..127 = that file, whatever
// it held (the file may be in other slots too).
CORE_COLD void pool_assign(int slot, int folder, int file) {
  card::FileRec r;
  if (card_ok && preset_folder(folder))
    log(CORE_STR("pool: assign slot %d <- JUNO/DX7 entry %d/%d: not a sample, ignored"), slot, folder, file);
  else if (slot < 1 || slot > kPool || !card_ok || !cards.file(folder, file, &r))
    log(CORE_STR("pool: assign slot %d <- folder %d file %d: ignored"), slot, folder, file);
  else
    pool_set(slot - 1, folder, file, r);
  send_pool();
}

#endif

// 14 <replace> <count> { <slot> <folder hi lo> <file hi lo> <13 name bytes> }:
// the project's pool table, non-empty slots in order, 6 a message; the first
// replaces the Rytm's table. Name: the file's without extension, printable
// ASCII (else '_'), NUL padded; folder/file 0x3fff when it is not on the card.
CORE_COLD void send_pool() {   // rui1045: bank A only (the Rytm builds before rui1045 show it on DSP SAMPLE's SMP)
  int line = 0, first = 1, end = npool < kPool ? npool : kPool;
  do {
    PoolRow rows[6];
    int count = 0;
    for (; line < end && count < 6; ++line) {
      const PoolEntry& e = pool[line];
      if (!e.path[0]) continue;
      int len = strnlen(e.name, card::kName);   // a long name may fill it, no NUL
      for (int i = len - 1; i > 0; --i)
        if (e.name[i] == '.') { len = i; break; }
      rows[count++] = {(uint8_t)(line + 1), (uint16_t)(e.folder < 0 ? 0x3fff : e.folder),
                       (uint16_t)(e.folder < 0 ? 0x3fff : e.file), e.name, len};
    }
    while (line < end && !pool[line].path[0]) ++line;   // so the last message is not empty
    uint8_t m[8 + 6 * 18];
    to_rytm(m, sysex_pool(m, first, rows, count));
    first = 0;
  } while (line < end);
}

// 16 <replace> <total> { <slot> <13 name bytes> }: the project's JUNO list's
// names, every slot 0..total-1, 8 a message; the first replaces the Rytm's
// list; total 0 (no list): one message, no entries. An empty slot: 13 NULs.
CORE_COLD void send_juno_names() {
  int total = junolib.listed(), s = 0, first = 1;
  do {
    const char* names[8];
    int k = 0, s0 = s;
    for (; k < 8 && s < total; ++k, ++s) {
      const jlib::Patch& p = junolib.slot(s);
      names[k] = p.used ? p.name : nullptr;
    }
    uint8_t m[8 + 8 * 14];
    to_rytm(m, sysex_names(m, 0x16, first, total, s0, names, k));
    first = 0;
  } while (s < total);
}

// 17 <replace> <total> { <slot> <13 name bytes> }: the effective FM list's
// names as 16 - the project's FM list, or Plaits' 96 ROM voices when it is
// empty.
CORE_COLD void send_fm_names() {
  int nl = dxlib.listed(), total = nl ? nl : dx7::kRomVoices, s = 0, first = 1;
  do {
    char rom[8][11];
    const char* names[8];
    int k = 0, s0 = s;
    for (; k < 8 && s < total; ++k, ++s) {
      names[k] = "";
      if (nl) {
        if (dxlib.slot(s).used) names[k] = dxlib.slot(s).name;
      } else {
        dx7::voice_name(dx7::rom_bank(s / 32) + 128 * (s % 32) + 118, rom[k]);
        names[k] = rom[k];
      }
    }
    uint8_t m[8 + 8 * 14];
    to_rytm(m, sysex_names(m, 0x17, first, total, s0, names, k));
    first = 0;
  } while (s < total);
}

// 0D <folder>: the folder's entries for rytm-mods 0023's TEENSY folder in the
// Rytm's file browser: 0E <folder hi lo> <parent hi lo> <first hi lo> <total hi
// lo>, per entry <kind> <id hi lo> <size 4 x 7 bits> <name length> <name>, 6 a
// message. Subfolders (kind 1, id: the index's folder number), then files
// (kind 0, id: position in name order, size in bytes). Folder 0 is /Samples.
// Entry i of TEENSY folder f for send_listing: kind (1 a folder), id, size,
// name. Folders below cards.folders() are /Samples' (the card index); the rest
// /JUNO's (juno_lib.h), shown as a folder JUNO first in /Samples' root.
namespace {

struct Ent { uint8_t kind; uint32_t id, size; char name[24]; };

uint16_t lsub[512];

int lns = 0, lparent = 0;

CORE_COLD int list_folder(int f) {
  int base = cards.folders(), dbase = dx_base();
  if (dx_folder(f)) {   // /DX7: a folder's folders and banks, or a bank's 32 voices
    int k = f - dbase;
    lns = dxlib.children(k, lsub, 512);
    lparent = k ? dbase + dxlib.node(k).parent : 0;
    return lns + (dxlib.node(k).bank ? 32 : 0);
  }
  if (preset_folder(f)) {
    int j = f - base;
    int total = junolib.count(j, lsub, 512, &lns);
    lparent = j ? base + junolib.folder(j).parent : 0;
    return total;
  }
  bool juno = f == 0 && junolib.folders() > 0;
  bool dx = f == 0 && dxlib.nodes() > 0;
  lns = cards.subfolders(f, lsub + juno + dx, 510) + juno + dx;
  if (juno) lsub[0] = 0xffff;   // JUNO
  if (dx) lsub[juno] = 0xfffe;  // DX7
#if CORE_MSAMP
  const int all = cards.files_in(f);   // (the files added since boot too, after the scanned ones)
#else
  const int all = cards.folder(f).nfiles;
#endif
  int nf = all < 512 - lns ? all : 512 - lns;
  lparent = f ? cards.folder(f).parent : 0;
  return lns + nf;
}

CORE_COLD bool list_entry(int f, int i, Ent* e) {
  int base = cards.folders(), dbase = dx_base();
  const char* name;
  char buf[24];
  e->size = 0;
  if (i < lns) {
    e->kind = 1;
    if (dx_folder(f)) {
      e->id = dbase + lsub[i];
      name = dxlib.node(lsub[i]).name;
    } else if (preset_folder(f)) {
      e->id = base + lsub[i];
      name = junolib.folder(lsub[i]).name;
    } else if (lsub[i] == 0xffff) {
      e->id = base;
      name = "JUNO";
    } else if (lsub[i] == 0xfffe) {
      e->id = dbase;
      name = "DX7";
    } else {
      e->id = lsub[i];
      name = cards.folder(lsub[i]).name;
    }
  } else if (dx_folder(f)) {   // a bank's voice: its 10-character name
    char raw[11];
    if (!dxlib.name(f - dbase, i - lns, raw)) return false;
    dx7::voice_name((const uint8_t*)raw, buf);
    if (!buf[0]) sniprintf(buf, sizeof buf, "VOICE %d", i - lns + 1);
    e->kind = 0;
    e->id = i - lns;
    e->size = 128;
    name = buf;
  } else if (preset_folder(f)) {
    if (!junolib.patch(f - base, i - lns, buf, nullptr)) return false;
    e->kind = 0;
    e->id = i - lns;
    e->size = 24;
    name = buf;
  } else {
    card::FileRec r;
    if (!cards.file(f, i - lns, &r)) return false;
    e->kind = 0;
    e->id = i - lns;
    e->size = r.size;
    name = r.name;
  }
  int len = 0;
  for (const char* q = name; *q && len < 23; ++q) e->name[len++] = (*q >= 32 && *q < 127) ? *q : '?';
  if (!e->kind && !preset_folder(f) && len > 4 && strncasecmp(e->name + len - 4, ".wav", 4) == 0) len -= 4;
  e->name[len] = 0;
  return true;
}

}  // namespace

// 0D <folder>: the folder's entries for rytm-mods 0023's TEENSY folder in the
// Rytm's file browser: 0E <folder hi lo> <parent hi lo> <first hi lo> <total hi
// lo>, per entry <kind> <id hi lo> <size 4 x 7 bits> <name length> <name>, 6 a
// message. Subfolders (kind 1, id: the folder number), then files or patches
// (kind 0, id: position in name order, size in bytes). Folder 0 is /Samples.
//
// With no card (the Pi without a Samples folder, or no card index yet) the answer is an empty folder (total 0),
// so the Rytm's UI task, which waits for this answer (0023), is never left waiting for one that does not come.
CORE_COLD void send_listing(int f) {
  if (!card_ok && f >= 0) {
    uint8_t m[32];
    to_rytm(m, sysex_listing(m, f, 0, 0, 0, nullptr, 0));
    return;
  }
  if (!card_ok || f < 0 || (f >= dx_base() + dxlib.nodes() && !cards.is_folder(f))) return;   // (a folder made after boot: its own range)
  int total = list_folder(f);
  int parent = lparent;
  for (int first = 0; first < (total > 1 ? total : 1); first += 6) {
    ListEntry ents[6];
    Ent e[6];
    int count = 0;
    for (int i = first; i < total && i < first + 6; ++i) {
      if (!list_entry(f, i, &e[count])) continue;
      ents[count] = {e[count].kind, e[count].id, e[count].size, e[count].name};
      ++count;
    }
    uint8_t m[256];
    to_rytm(m, sysex_listing(m, f, parent, first, total, ents, count));
  }
}

}  // namespace core
