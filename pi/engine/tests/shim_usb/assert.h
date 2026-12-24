// shim_usb/assert.h - Circle's assert on the host: on the Pi a failed one halts all cores with no line in the black box
#pragma once
extern "C" void usb_assert_failed (const char *pExpr, const char *pFile, unsigned nLine);
#undef assert
#define assert(e) ((e) ? (void) 0 : usb_assert_failed (#e, __FILE__, __LINE__))
#define ASSERT_STATIC(e) static_assert (e, #e)
