// test_panic_out.cpp - pi/engine/panic_out.h on the Mac: the exception dump's first line, the stack's code addresses
// and the polled writer (CRLF, a full FIFO waited out, a wedged UART given up on at once).
#include "../panic_out.h"
#include "check.h"
#include <cstring>
#include <string>

static void summary_line (void)
{
	char b[256];
	// the rc2 tester's address as the LR: an RP1 IRQ handler's return into CSouthbridge::InterruptHandler
	size_t n = panic_out::summary (b, sizeof b, 0, "Synchronous exception", 0x96000005ull, 0x4abc1cull, 0xdeadbeefull,
				       0x6a7ff0ull, 0x4c27a0ull, 0x3c5ull);
	CHECK (n == strlen (b));
	CHECK (strcmp (b, "except: core 0: Synchronous exception PC 0x4ABC1C ESR 0x96000005 (EC 0x25 ISS 0x5) FAR 0xDEADBEEF "
			  "SP 0x6A7FF0 LR 0x4C27A0 SPSR 0x3C5\n") == 0);
	// cut at the buffer's end, never past it, still terminated
	char s[20];
	memset (s, 'x', sizeof s);
	n = panic_out::summary (s, 16, 3, "System error", 0, 0, 0, 0, 0, 0);
	CHECK (n == 15 && s[15] == 0 && s[16] == 'x' && strncmp (s, "except: core 3:", 15) == 0);
	n = panic_out::summary (b, sizeof b, 1, 0, 0, 0, 0, 0, 0, 0);
	CHECK (strstr (b, "core 1: ? PC 0x0 ") != 0);
}

static void stack (void)
{
	const uint64_t lo = 0x80000, hi = 0x660000;
	uint64_t w[64] = {};
	w[0] = 0x6a8040;	// a saved frame pointer (a stack address: not code)
	w[1] = 0x4c27a0;	// the saved LR
	w[2] = 0x4c27a2;	// not 4-aligned
	w[3] = 0x7fff00;	// past _etext
	w[9] = 0x4c06e4;
	for (int i = 20; i < 30; i++) w[i] = 0x100000 + 4 * i;
	std::string out;
	unsigned lines = 0;
	unsigned found = panic_out::stack_lines (w, 64, lo, hi, [&] (const char *p, size_t n) { out.append (p, n); lines++; });
	CHECK (found == 12);
	CHECK (lines == 2);		// six a line
	CHECK (out.rfind ("except: stack 1:0x4C27A0 9:0x4C06E4 20:0x100050 ", 0) == 0);
	CHECK (out.find (" 3:0x") == std::string::npos && out.find (" 2:0x") == std::string::npos);	// (not aligned, past _etext)
	CHECK (out.back () == '\n');
	// nothing found: one line that says so (the dump still shows it looked)
	uint64_t z[8] = {};
	out.clear ();
	found = panic_out::stack_lines (z, 8, lo, hi, [&] (const char *p, size_t n) { out.append (p, n); });
	CHECK (found == 0 && out == "except: stack: no code address in 8 words\n");
}

struct FakeUart
{
	bool dead = false;
	unsigned full = 0;		// polls that still see the FIFO full before it drains (each character)
	unsigned left = 0;
	unsigned stuck_after = ~0u;	// from this character on the FIFO never drains
	std::string sent;
	bool txff (void)
	{
		if (sent.size () >= stuck_after) return true;
		if (left) { left--; return true; }
		return false;
	}
	void put (char c) { sent += c; left = full; }
};

static void writer (void)
{
	FakeUart u;
	u.full = 3;
	const char *s = "a\nb\n";
	size_t k = panic_out::write (u, s, 4, 100);
	CHECK (k == 4 && u.sent == "a\r\nb\r\n" && !u.dead);
	// wedged after 2 characters: given up on at once, later calls write nothing
	FakeUart w;
	w.stuck_after = 2;
	k = panic_out::write (w, "xyz", 3, 50);
	CHECK (w.dead && w.sent == "xy" && k == 2);
	k = panic_out::write (w, "more", 4, 50);
	CHECK (k == 0 && w.sent == "xy");
	// wedged between the CR and the LF of a newline: that character does not count
	FakeUart v;
	v.stuck_after = 2;
	k = panic_out::write (v, "a\n", 2, 50);
	CHECK (v.dead && v.sent == "a\r" && k == 1);
}

int main (void)
{
	summary_line ();
	stack ();
	writer ();
	// stack_readable: 64 words from sp inside [lo, hi), sp 8-aligned (a bad SP is not read: it would fault again)
	{
		const uint64_t lo = 0x80000, hi = 0x40000000ULL - 512;
		CHECK (panic_out::stack_readable (0x200000, 64, lo, hi));
		CHECK (panic_out::stack_readable (hi - 512, 64, lo, hi));		// the last 64 words end exactly at hi
		CHECK (!panic_out::stack_readable (hi - 504, 64, lo, hi));		// one word past
		CHECK (!panic_out::stack_readable (0x200004, 64, lo, hi));		// not 8-aligned
		CHECK (!panic_out::stack_readable (0x1000, 64, lo, hi));		// below the kernel
		CHECK (!panic_out::stack_readable (0xFFFFFFFFFFFFFFF8ULL, 64, lo, hi));	// garbage: no wrap-around
		CHECK (!panic_out::stack_readable (0x1F00030000ULL, 64, lo, hi));	// an MMIO address
		CHECK (!panic_out::stack_readable (0x200000, 64, lo, 0));		// no RAM end known
		CHECK (!panic_out::stack_readable (lo, 64, lo, lo + 100));		// a range smaller than the read
	}
	printf ("test_panic_out: OK\n");
	return 0;
}
