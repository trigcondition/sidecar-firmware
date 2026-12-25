// pi/engine/fat_twin.h - the guarded delete: two names of one file, after a power cut inside a rename.
//
// FatFs's f_rename writes the new name to the card, then removes the old one: two sectors. The power gone between them leaves both
// names on one cluster chain. A clean-up that then removes one of them with f_unlink frees the chain, and the other name's bytes
// are gone: the file is lost, the old text and the new one.
//
// So whoever removes a name A and knows the name B that A was being renamed to or from asks here first. The same file (the same
// first cluster, and bytes 13 to 31 of the two directory entries equal: f_rename copies them): only A's entry goes, the chain stays
// B's. Anything else, or a card that does not make sense: 0, nothing is changed, and the caller goes on as it always did. A read error:
// -1, and the caller does not remove A now. No other name
// is looked for, nothing is read but the two folders' entries (and a folder's own first sector).
//
// A's entry goes with one sector write, complete in itself; the parts of its long name in an earlier sector after it (a cut before
// that leaves parts that belong to no name: FatFs and every computer pass over them). A moved folder whose ".." still names A's
// folder gets B's first, as f_rename does.
#ifndef _pi_engine_fat_twin_h
#define _pi_engine_fat_twin_h

#if __has_include(<fatfs/ff.h>)
#include <fatfs/ff.h>
#else
#include "ff.h"
#endif

namespace fat_twin {

// a, b: FatFs paths on one volume ("SD:/x"), files or folders. 1: they were two names of one file, a's is gone, b has the bytes.
// 0: they are not, or one is not there: nothing changed. -1: a read error, or they are and the card refused the write: a must not
// be removed
int drop (const TCHAR *a, const TCHAR *b);

}	// namespace fat_twin

#endif
