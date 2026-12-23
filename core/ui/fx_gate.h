// core/ui/fx_gate.h - X5's gate for a control of a feature that the Rytm time FX OFFLOAD frees pays for (sidecar notes
// x5-gate.md; offload plan X5, Q10: no real feature is gated yet). The one state is scmode::extras(): the project's FX
// OFFLOAD bit and the Rytm's confirmed closed gate (mod::fx_room(), latched through a drop). A gated control asks
// fx_gate first: false while FX OFFLOAD is off, with NEEDS FX OFFLOAD in the page's note (its bottom bar, as the other
// refusals: "FX OFFLOAD: STOP FIRST"), and then does nothing. On true the note is left as it was: the page clears its note
// at each key as it does for its other words (page_project.cpp: P.note[0] = 0 first). The Pi draws the page; 0026 shows it on the Rytm's screen.
#pragma once
#include "mod/scmode.h"

namespace core {
namespace ui {

inline constexpr char kNeedsFxOffload[] = "NEEDS FX OFFLOAD";

inline bool fx_gate(char* note, unsigned cap) {
  if (scmode::extras()) return true;
  unsigned i = 0;
  for (; note && i + 1 < cap && kNeedsFxOffload[i]; ++i) note[i] = kNeedsFxOffload[i];
  if (note && cap) note[i] = 0;
  return false;
}

}  // namespace ui
}  // namespace core
