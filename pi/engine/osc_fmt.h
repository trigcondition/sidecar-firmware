// pi/engine/osc_fmt.h - the one snprintf OSC OUT's hosted files use: the Pi's kernel has no snprintf (platform_pi.cpp's core_snprintf, no floats), the Mac's tests have
// the library's. SIDECAR_PI is defined by pi/engine/Makefile.
#ifndef _osc_fmt_h
#define _osc_fmt_h
#include <stddef.h>
#ifdef SIDECAR_PI
extern "C" int core_snprintf (char *out, size_t n, const char *fmt, ...);
#define OSC_FMT core_snprintf
#else
#include <stdio.h>
#define OSC_FMT snprintf
#endif
#endif
