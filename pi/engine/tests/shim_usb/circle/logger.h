#pragma once
#include <circle/device.h>
#include <circle/stdarg.h>
#include <circle/timer.h>
#include <circle/types.h>
enum TLogSeverity { LogPanic, LogError, LogWarning, LogNotice, LogDebug, LogTrace };
class CLogger {
 public:
  static CLogger *Get (void) { static CLogger l; return &l; }
  void Write (const char *pSource, TLogSeverity Severity, const char *pMessage, ...);
  void WriteV (const char *pSource, TLogSeverity Severity, const char *pMessage, va_list Args);
};
