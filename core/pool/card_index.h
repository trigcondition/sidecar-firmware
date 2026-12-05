// The engine's index of the card's /Samples (docs/sampler-plan.md, "The card index"), on core::File / core::Fs
// (core/platform.h). At boot the board's fingerprint of /Samples (core::Fs::tree_hash: the Teensy hashes the raw
// FAT32 / exFAT entries, 0.7 s on a 449-folder FAT32 card, 81 ms on 75 exFAT folders; other boards their own
// listing) is compared with /.rytm/env; if it matches, the stored index is used, else the index is rebuilt (one
// full scan reading every .wav's header) and written to /.rytm/ - the only writes to the card. The index lives
// at the card's root, outside /Samples, so writing it does not change the
// listing it checks.
//
//   /.rytm/folders.bin  Folder records, breadth first (a folder's subfolders
//                       are consecutive), folder 0 = /Samples
//   /.rytm/files.bin    FileRec records, each folder's .wav files consecutive,
//                       in name order (sorted when built: version 3); integer PCM
//                       16/24/32-bit only (version 4: float WAVs, format tag 3 or
//                       extensible float, are left out - they decoded as noise)
//   /.rytm/env          "hash=<16 hex>\nversion=4\nfolders=N\nfiles=N\n",
//                       written last (a half-written index has no env; another
//                       version's index is rebuilt, never read)
//
// FAT32 and exFAT. Folders and files are found again by their entry's position
// in their folder (dir index; exFAT has no 8.3 names), opened down from
// /Samples. macOS "._" files and anything starting with "." are left out.
#pragma once
#include "../platform.h"

namespace card {

const int kMaxFolders = 1024;
const int kName = 40;

struct Folder {           // 68 bytes
  char name[kName];       // long name (cut), "" for the root
  uint32_t dir_index;     // its entry's position in its parent folder
  uint8_t pad[10];
  int16_t parent;
  uint16_t nsub, first_sub;
  uint16_t nfiles;
  uint32_t first_file;
};

struct FileRec {          // 84 bytes
  char name[kName];
  uint32_t dir_index;     // its entry's position in its folder
  uint8_t pad0[8];
  uint8_t format;         // the WAV format tag (1: integer PCM, the only one indexed)
  uint8_t channels, bits, contiguous;
  uint32_t size;
  uint32_t first_sector;  // of the file, when contiguous (raw reads)
  uint32_t data_offset, data_len, rate;
  uint32_t pad[2];
};
// folders.bin/files.bin hold these as they are: the on-card format must be the same on every board.
static_assert(sizeof(Folder) == 68 && sizeof(FileRec) == 84, "card index records changed size");

typedef void (*log_fn)(const char* fmt, ...);

class Index {
 public:
  // folders made after boot have numbers from here (CORE_MSAMP: add_folder): below 0x3fff (the Rytm's 14 table: no file),
  // above every boot folder and preset folder (folders() + JUNO + DX7: core/pool/pool.h)
  static constexpr int kAddedBase = 0x3000;
  // Mount the card and get an index (stored or rebuilt). false: no card, not
  // FAT32, or no /Samples. scratch: RAM for a rebuild's sorting (a folder's
  // records at a time; one with more files than fit is sorted in runs).
  bool begin(log_fn log, void* scratch, uint32_t scratch_bytes);

  int folders() const { return nfolders_; }
#if CORE_MSAMP
  bool is_folder(int f) const { return (f >= 0 && f < nfolders_) || (f >= kAddedBase && f < kAddedBase + nadded_dirs_); }
#else
  bool is_folder(int f) const { return f >= 0 && f < nfolders_; }
#endif
#if CORE_MSAMP
  // (a folder made after boot: add_folder; a number that is no folder: an empty record, never out of the tables)
  const Folder& folder(int i) const {
    static const Folder none = {};
    return i >= 0 && i < nfolders_ ? folders_[i] : i >= kAddedBase && i < kAddedBase + nadded_dirs_ ? added_dirs_[i - kAddedBase] : none;
  }
#else
  const Folder& folder(int i) const { return folders_[i]; }
#endif
  // Subfolders of folder f holding .wav files below (wavs_below_ > 0), as
  // folder indices sorted by name; returns how many (up to max).
  int subfolders(int f, uint16_t* out, int max) const;
  // Open file record r of folder f (by dir index, down from /Samples).
  bool open(int f, const FileRec& r, core::File* out);
  // File i of folder f in name order (0..nfiles-1), from files.bin (sorted
  // when the index is built: no sorting while the voices play); CORE_MSAMP (the Pi, the Mac): from its copy in RAM,
  // read at begin() - no card time, so the control core may call it (loadstall, 0.3.0).
  bool file(int f, int i, FileRec* r);
#if CORE_MSAMP
  // sedit-050: a file written after boot (the sample editor's saved copy) made known in folder f, after the folder's
  // own nfiles (file(f, nfiles + k) is the k-th added there), until the next boot's index has it; its open is by path
  // (the card core's), never by dir_index. Returns the file's index in f; -1: the table is full or f is not a folder.
  // A file deleted after it was added stays until the next boot (its open by path fails: silent, no harm).
  // Control core only: add_file and file() on the table are not synchronised with the card core (no card-core path
  // calls cards.file today); begin() empties it at boot.
  int add_file(int f, const FileRec& r);
  int files_in(int f) const;   // folder f's files, the added ones included
  // A folder made after boot (an upload's, an import's): known as a child of `parent` under an index of its own range
  // (kAddedBase + k: folders() and the indices below it stay the boot's, and so do the preset folders counted from
  // folders() on, core/pool/pool.h). It is in no folder listing (subfolders()) until the next boot's index has it;
  // its files are added ones (add_file), opened by path. Returns its index (the one it has when it is known already,
  // a boot's folder too); -1: the table is full, the name too long for the index, or parent is not a folder.
  // Control core only, as add_file.
  int add_folder(int parent, const char* name);
  // The child of `parent` named name[0..len): a boot's folder, else an added one; -1 none
  int find_sub(int parent, const char* name, int len) const;
  // File `name` of folder f among the files added after boot: its index in f (as file() takes it), -1 none. One pass.
  int find_added(int f, const char* name, bool nocase = false) const;   // (nocase: the card's names are case-blind)
  uint32_t added_files() const { return (uint32_t)nadded_; }
  static constexpr int kAddedMax = 512;   // files added after boot
  // A WAV's head read as the index's build reads it (the format tag, channels, bits, rate, the data chunk's place and
  // length; "fmt " and "data" within the first 4 KB): for a file written after boot, before add_file. The card core's.
  static bool probe(core::File& f, FileRec* r) { return parse_wav(f, r); }
#endif
  uint64_t hash() const { return hash_; }
  core::Fs& sd() { return sd_; }

 private:
  uint32_t walked_ = 0, hidden_ = 0;   // entries the last tree_hash hashed, and left out ('.')
  bool load(uint64_t h);
  bool build(uint64_t h);
  bool open_folder(int f, core::File* out);
  static bool parse_wav(core::File& f, FileRec* r);
  void flush_sorted(core::File& out, FileRec* recs, int n);
  FileRec* scratch_ = nullptr;
  uint32_t scratch_n_ = 0;   // FileRecs it holds

  core::Fs sd_;
  core::File files_;
  FileRec* ram_ = nullptr;   // CORE_MSAMP: files.bin's first nram_ records (begin; file() reads them, no card)
  uint32_t nram_ = 0;
  static constexpr uint32_t kRamFiles = 131072;   // 11 MB at most
#if CORE_MSAMP
  static constexpr int kAdded = kAddedMax;   // files added after boot (add_file): 512 x 86 bytes (a bundle import's samples)
  static constexpr int kAddedDirs = 32;   // folders added after boot (add_folder)
  Folder added_dirs_[kAddedDirs];
  int nadded_dirs_ = 0;
  bool path_of(int f, const char* name, char* out, int cap) const;   // "/Samples/<folders>/<name>"; false: too long
  struct Added {
    int16_t folder;
    FileRec r;
  };
  Added added_[kAdded];
  int nadded_ = 0;
#endif
  Folder* folders_ = nullptr;
  uint32_t* wavs_below_ = nullptr;
  int nfolders_ = 0;
  uint32_t nfiles_ = 0;
  uint64_t hash_ = 0;
  log_fn log_ = nullptr;
};

}  // namespace card
