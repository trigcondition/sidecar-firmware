// pi/engine/tests/fat_card.h - the core's card on Circle's own FatFs over a FAT32 image in RAM: File and Fs of the core's Mac port
// go through it (core/host/core_port.h HostFat), and the power can go between any two SECTOR writes. The Mac port's own model
// (host_power_cut) has a rename in one piece; FatFs writes the new name before it removes the old one, in two sectors.
//   fat::format();  fat::attach();     a fresh FAT32 image, and the core's File / Fs on it
//   auto a = fat::image();  fat::load(a);
//   fat::cut_after(n);                 after n more sector writes nothing reaches the image (-1: the power stays)
//   fat::boot();                       the image mounted anew, as a start does (what is open is gone)
//   fat::guard(false)                  removals as 0.6.0's: Fs::unname finds nothing
//   fat::check(&why)                   what a card check would say: no cluster with two names, none that a name has and the FAT calls free
#pragma once
#include <stdint.h>

#include <map>
#include <string>
#include <vector>

namespace fat {
void format(unsigned mb = 40, bool fat16 = false);
void attach(bool on = true);
std::vector<uint8_t> image();
void load(const std::vector<uint8_t>& im);
void cut_after(int64_t n);
uint64_t writes();
uint64_t refused();   // writes the card did not take
void fail_write(int64_t n, int many = 1);   // the write after n more fails, and the ones after it, many in all; then the card works again
void fail_read(int64_t n);   // the read after n more fails, once (-1: none)
uint64_t reads();   // calls, of any number of sectors
bool boot();
void guard(bool on);
int unname(const char* a, const char* b);   // fat_twin::drop of the card's paths, 0 with the guard off
int dropped();   // names taken away so far
bool check(std::string* why);
void put(const std::string& path, const std::string& text);
std::string get(const std::string& path);   // "<none>", "<unreadable>"
std::map<std::string, std::string> tree(const std::string& at = "");
}  // namespace fat
