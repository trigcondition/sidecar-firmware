// pi/engine/fat_twin.cpp - see fat_twin.h. FatFs has no call that tells an entry's place, nor one that removes a name and leaves its
// chain: the two folders' sectors are read here, under the volume's lock. The FATFS and DIR fields used are ff.h's own.
#include "fat_twin.h"
#if __has_include(<fatfs/diskio.h>)
#include <fatfs/diskio.h>
#else
#include "diskio.h"
#endif

#ifdef SIDECAR_PI5_TESTMODE
extern bool g_bCardGuard;	// card_guard.cpp (testcard=1: another system's card, FatFs's own calls are looked at there)
#endif

namespace fat_twin {

namespace {

typedef unsigned char u8t;
typedef unsigned u32t;

const int kParts = 20;		// a long name's parts at most

struct Place { LBA_t sect; unsigned at; };
struct Found {
	Place e;		// the entry
	Place part[kParts];	// its long name's parts, the ones right before it
	int nparts;
	u8t raw[32];
};

u32t le16 (const u8t *p) { return (u32t) p[0] | (u32t) p[1] << 8; }
u32t le32 (const u8t *p) { return le16 (p) | le16 (p + 2) << 16; }
u32t length (const TCHAR *s) { u32t n = 0; while (s[n]) n++; return n; }

struct Look {
	FATFS *fs;
	alignas (64) u8t buf[512], fat[512];
	LBA_t bufsect, fatsect;
	bool bad;			// a read error

	bool in (u32t c) const { return c >= 2 && c < fs->n_fatent; }
	u32t cluster (const u8t *e) const { return le16 (e + 26) | (fs->fs_type == FS_FAT32 ? le16 (e + 20) << 16 : 0); }
	// a sector as it is now: FatFs may hold a newer one than the card has
	bool read (LBA_t s, u8t *p)
	{
		if (s != fs->winsect)
		{
			if (disk_read (fs->pdrv, p, s, 1) == RES_OK) return true;
			bad = true;
			return false;
		}
		for (int i = 0; i < 512; i++) p[i] = fs->win[i];
		return true;
	}
	bool load (LBA_t s)
	{
		if (s == bufsect) return true;
		bufsect = 0;
		if (!read (s, buf)) return false;
		bufsect = s;
		return true;
	}
	bool next (u32t *c)	// false: a read error, or the chain ends or goes nowhere
	{
		const u32t w = fs->fs_type == FS_FAT32 ? 4 : 2;
		const LBA_t s = fs->fatbase + *c / (512 / w);
		if (s != fatsect)
		{
			fatsect = 0;
			if (!read (s, fat)) return false;
			fatsect = s;
		}
		const u8t *p = fat + *c % (512 / w) * w;
		*c = w == 4 ? le32 (p) & 0x0FFFFFFF : le16 (p);
		return in (*c);
	}
	// the entry with the short name in the folder that begins at cluster dir (0: the root of FAT16)
	bool find (u32t dir, const u8t *name, Found *f)
	{
		const bool root16 = dir == 0;
		const u32t per = root16 ? (fs->n_rootdir + 15u) / 16 : fs->csize;
		u32t c = dir;
		f->nparts = 0;
		for (u32t seen = 0; seen < 4096; )		// (2 MB: a FAT folder's most, FatFs's own limit)
		{
			for (u32t i = 0; i < per; i++, seen++)
			{
				const LBA_t s = (root16 ? fs->dirbase : fs->database + (LBA_t) (c - 2) * fs->csize) + i;
				if (!load (s)) return false;
				for (unsigned at = 0; at < 512; at += 32)
				{
					const u8t *e = buf + at;
					if (e[0] == 0) return false;		// the folder's end
					if (e[0] == 0xE5) { f->nparts = 0; continue; }
					if ((e[11] & 0x3F) == 0x0F)
					{
						if (e[0] & 0x40) f->nparts = 0;
						if (f->nparts < kParts) f->part[f->nparts].sect = s, f->part[f->nparts++].at = at;
						continue;
					}
					bool same = !(e[11] & 0x08);
					for (int k = 0; k < 11 && same; k++) same = e[k] == name[k];
					if (same)
					{
						f->e.sect = s, f->e.at = at;
						for (int k = 0; k < 32; k++) f->raw[k] = e[k];
						return true;
					}
					f->nparts = 0;
				}
			}
			if (root16 || !next (&c)) return false;
		}
		return false;
	}
	bool write (LBA_t s) { return disk_write (fs->pdrv, buf, s, 1) == RES_OK; }
	bool erase (const Place *p, int n)		// n entries of one sector marked deleted, one write
	{
		if (!load (p->sect)) return false;
		const bool held = p->sect == fs->winsect;
		for (int i = 0; i < n; i++)
		{
			buf[p[i].at] = 0xE5;
			if (held) fs->win[p[i].at] = 0xE5;
		}
		return write (p->sect);
	}
};

bool unread (FRESULT r) { return r == FR_DISK_ERR || r == FR_NOT_READY || r == FR_TIMEOUT; }
// path's folder (its first cluster) and its short name as the entry has it; dir: a folder itself. false: not there, or no plain answer
// (bad: a read error)
bool where (const TCHAR *path, FATFS **fs, u32t *parent, u8t *name, bool *dir, bool *bad)
{
	FILINFO fi;
	FRESULT r = f_stat (path, &fi);
	if (r != FR_OK) { *bad = unread (r); return false; }
	*dir = (fi.fattrib & AM_DIR) != 0;
	const TCHAR *n = fi.altname[0] ? fi.altname : fi.fname;
	int k = 0;
	for (int i = 0; i < 11; i++) name[i] = ' ';
	for (; *n; n++)
	{
		if (*n == '.') { if (k > 8) return false; k = 8; continue; }
		if (k >= 11 || (u8t) *n >= 0x80) return false;
		name[k++] = (u8t) (*n >= 'a' && *n <= 'z' ? *n - 32 : *n);
	}
	TCHAR up[280];
	u32t l = length (path);
	while (l && path[l - 1] != '/') l--;
	if (l == 0 || l >= sizeof up / sizeof up[0]) return false;
	for (u32t i = 0; i < l; i++) up[i] = path[i];
	if (l > 1 && up[l - 2] != ':') l--;			// "SD:/.rytm/" without its slash, "SD:/" with it
	up[l] = 0;
	DIR d;
	r = f_opendir (&d, up);
	if (r != FR_OK) { *bad = unread (r); return false; }
	*fs = d.obj.fs, *parent = d.obj.sclust;
	if (*parent == 0 && d.obj.fs->fs_type == FS_FAT32) *parent = (u32t) d.obj.fs->dirbase;
	return f_closedir (&d) == FR_OK;
}

bool twins (Look &l, u32t pa, const u8t *na, u32t pb, const u8t *nb, bool dir, Found *fa, LBA_t *own)
{
	Found fb;
	if (!l.find (pa, na, fa) || !l.find (pb, nb, &fb)) return false;
	if (fa->e.sect == fb.e.sect && fa->e.at == fb.e.at) return false;	// (one entry, not two)
	if ((fa->raw[11] ^ fb.raw[11]) & AM_DIR) return false;
	if (fa->raw[11] & AM_RDO) return false;					// (f_unlink refuses it)
	for (int i = 13; i < 32; i++) if (fa->raw[i] != fb.raw[i]) return false;
	const u32t c = l.cluster (fa->raw);
	if (!l.in (c)) return false;						// (a file without bytes has no chain)
	if (!dir) return true;
	// a folder: only when it is one
	*own = l.fs->database + (LBA_t) (c - 2) * l.fs->csize;
	if (!l.load (*own)) return false;
	return l.buf[0] == '.' && l.buf[1] == ' ' && l.buf[32] == '.' && l.buf[33] == '.' && l.buf[34] == ' ' && l.cluster (l.buf) == c;
}

// a moved folder's "..": f_rename corrects it between its two steps, the power may have gone before that
bool up_right (Look &l, LBA_t own, u32t pa, u32t pb)
{
	const u32t root = l.fs->fs_type == FS_FAT32 ? (u32t) l.fs->dirbase : 0;
	const u32t was = pa == root ? 0 : pa, is = pb == root ? 0 : pb;		// (0: the root, as f_rename writes it)
	if (!l.load (own)) return false;
	u8t *e = l.buf + 32;
	if (was == is || l.cluster (e) != was) return true;
	const u8t v[4] = {(u8t) is, (u8t) (is >> 8), (u8t) (is >> 16), (u8t) (is >> 24)};
	const bool held = own == l.fs->winsect;
	for (int i = 0; i < 4; i++)
	{
		const int at = i < 2 ? 26 + i : 18 + i;
		if (i >= 2 && l.fs->fs_type != FS_FAT32) break;
		e[at] = v[i];
		if (held) l.fs->win[32 + at] = v[i];
	}
	return l.write (own);
}

}	// namespace

int drop (const TCHAR *a, const TCHAR *b)
{
#ifdef SIDECAR_PI5_TESTMODE
	if (g_bCardGuard) return 0;
#endif
	FATFS *fa = 0, *fb = 0;
	u32t pa, pb;
	u8t na[11], nb[11];
	bool da, db;
	bool bad = false;
	if (!where (b, &fb, &pb, nb, &db, &bad) || !where (a, &fa, &pa, na, &da, &bad)) return bad ? -1 : 0;
	if (fa != fb || da != db) return 0;
	if (fa->fs_type != FS_FAT32 && fa->fs_type != FS_FAT16) return 0;
	Look l;
	Found f;
	LBA_t own = 0;
#if FF_FS_REENTRANT
	if (!ff_mutex_take (fa->ldrv)) return -1;
#endif
	l.fs = fa, l.bufsect = l.fatsect = 0, l.bad = false;
	bool ok = twins (l, pa, na, pb, nb, da, &f, &own);
	int r = ok ? 1 : l.bad ? -1 : 0;
	if (ok && da && !up_right (l, own, pa, pb)) ok = false, r = -1;
	if (ok)
	{
		// the parts of the name that stand in the entry's own sector go in the same write
		Place p[kParts + 1];
		int n = 0;
		p[n++] = f.e;
		for (int i = 0; i < f.nparts; i++) if (f.part[i].sect == f.e.sect) p[n++] = f.part[i];
		ok = l.erase (p, n);
		if (!ok) r = -1;
		for (int i = 0; ok && i < f.nparts; )		// the others: no name any more
		{
			if (f.part[i].sect == f.e.sect) { i++; continue; }
			for (n = 0; i < f.nparts && f.part[i].sect != f.e.sect && (n == 0 || f.part[i].sect == p[0].sect); i++) p[n++] = f.part[i];
			if (!l.erase (p, n)) break;
		}
	}
#if FF_FS_REENTRANT
	ff_mutex_give (fa->ldrv);
#endif
	return r;
}

}	// namespace fat_twin
