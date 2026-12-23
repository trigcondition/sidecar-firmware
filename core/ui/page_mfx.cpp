// core/ui/page_mfx.cpp - see extra.h: the MASTER page (core/fx/master.h, docs/MASTER-FX.md): the master chain on the Rytm's
// screen. Drawn by the host: no Rytm code at all. On the LEFT / RIGHT ring and in the SIDECAR MENU; no UP key (that takes a
// Rytm mod: sidecar-mods 0026's T1..T13 are taken). Cold. CORE_POLY builds only.
//
// CHAIN view: the four slots as a strip, then A..D the selected slot's P1..P4, E SLOT, F TYPE (what the slot can take), G MIX
// (a send TYPE) or MODE (AMP: ONE on the sum, L/R a pair), H SRC (RET / MIX). YES: bypass. The footer says what the chain
// holds: with SRC RET the Rytm's own mix is not in it.
// EQ view (RIGHT; LEFT or NO back, as on the INSERT page): the chain's POST EQ, A HPF, B LPF, C LOW, D HIGH, H LEV.
#include <string.h>

#include "fx/insert.h"
#include "fx/master.h"
#include "mod/mod.h"
#include "ui/extra.h"
#include "ui/remote.h"
#include "ui/widgets.h"

namespace core {
namespace ui {

#if CORE_POLY
namespace {

constexpr int kRow0 = 28, kRow1 = 43, kStripY = 12, kStripH = 13;

struct MfxPage {
  bool eq = false, sc = false;   // 0.5.0: the SIDECHAIN view (DOWN on the EQ view; YES: M1 / M2)
  int mch = 0;
  int slot = 0;
  int touched = -1;
  bool full = false;   // 0.5.0: F skipped the send TYPEs for want of room (the buses share it: master.h kFxSlots)
};
CORE_RAM2 MfxPage mp;

CORE_COLD int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

CORE_COLD void strip(Canvas& c) {
  for (int i = 0; i < master::kSlots; ++i) {
    Rect r{(int16_t)(i * 21), (int16_t)kStripY, 19, (int16_t)kStripH};
    bool set = ins::control.type[master::chain(i)][master::slot(i)] != 0, sel = i == mp.slot && !mp.eq;
    if (sel) c.fill(r, kOn);
    else c.rect(r, kOn);
    char b[4];
    sniprintf(b, sizeof b, CORE_STR("%d%s"), i + 1, set ? "*" : "");
    c.put_text(kSlotFree + i, kRSmall, r.x + 9, kStripY + 4, b, kAlignCentre | (sel ? kTextInvert : 0));
  }
  char b[20];
  sniprintf(b, sizeof b, CORE_STR("%s %s"), master::control.src == master::kMix ? "MIX" : "RET", !master::on() ? "OFF" : master::control.byp ? "BYP" : "ON");
  c.put_text(kSlotFree + 4, kRSmall, 127, kStripY + 4, b, kAlignRight);
}

CORE_COLD void cells(Canvas& c, char (*lab)[6], char (*val)[8]) {
  for (int e = 0; e < 8; ++e) {
    int x = (e & 3) * kCellW + kCellW / 2, y = e < 4 ? kRow0 : kRow1;
    c.put_text(kSlotLabels + e, kRSmall, x, y, lab[e], kAlignCentre);
    c.put_text(kSlotCells + e, kRSmall, x, y + 6, val[e], kAlignCentre);
  }
  c.hline(0, kW - 1, kRow1 - 2, kDither);
}

CORE_COLD void mfx_draw(Canvas& c, int page, int npages, uint32_t ms) {
  (void)ms;
  c.clear();
  char lab[8][6], val[8][8], b[kTextLen + 1];
  int e = mp.touched;
  if (mp.sc) return sc_view_draw(c, page, npages, ins::kM0 + mp.mch, "MASTER SC", mp.mch ? "M2" : "M1", "YES: M1 M2  T1: MON");
  if (mp.eq) {
    header(c, "MASTER EQ", page, npages, "");
    strip(c);
    const ins::Labels& L = ins::eq_labels();
    for (int k = 0; k < 8; ++k) sniprintf(lab[k], 6, "-"), sniprintf(val[k], 8, "-");
    for (int k = 0; k < ins::kEqParams; ++k) {
      sniprintf(lab[k], 6, "%s", L.label[k]);
      ins::eq_value_text(k, ins::eq_param(master::kEqChain, k), val[k], 8);
    }
    sniprintf(lab[7], 6, "LEV");
    sniprintf(val[7], 8, CORE_STR("%d"), master::control.lev);
    cells(c, lab, val);
    if (e >= 0 && e < ins::kEqParams) {
      sniprintf(b, sizeof b, CORE_STR("EQ %s:%s"), lab[e], val[e]);
      footer(c, b, ins::eq_param(master::kEqChain, e));
    } else {
      footer(c, "LEFT: BACK  H: LEV");
    }
    return;
  }
  const int ch = master::chain(mp.slot), s = master::slot(mp.slot), t = ins::control.type[ch][s];
  const ins::Labels& L = ins::labels(t);
  header(c, "MASTER", page, npages, master::control.byp ? "BYPASS" : "");
  strip(c);
  for (int k = 0; k < 4; ++k) {
    sniprintf(lab[k], 6, "%s", t ? L.label[k] : "-");
    if (t) ins::slot_value_text(ch, s, k, ins::param(ch, s, k), val[k], 8);
    else sniprintf(val[k], 8, "-");
  }
  sniprintf(lab[4], 6, "SLOT");
  sniprintf(val[4], 8, CORE_STR("%d"), mp.slot + 1);
  sniprintf(lab[5], 6, "TYPE");
  sniprintf(val[5], 8, "%.7s", ins::type_name(t));
  if (master::send_type(t)) {
    sniprintf(lab[6], 6, "MIX");
    sniprintf(val[6], 8, CORE_STR("%d"), master::control.mix[mp.slot]);
  } else if (t == ins::kAmp) {
    sniprintf(lab[6], 6, "MODE");
    sniprintf(val[6], 8, "%s", master::pair(mp.slot) ? "L/R" : "ONE");
  } else {
    sniprintf(lab[6], 6, "-"), sniprintf(val[6], 8, "-");
  }
  sniprintf(lab[7], 6, "SRC");
  sniprintf(val[7], 8, "%s", master::control.src == master::kMix ? "MIX" : "RET");
  cells(c, lab, val);
  if (e >= 0 && e < 4 && t) {
    sniprintf(b, sizeof b, CORE_STR("%d %s:%s"), mp.slot + 1, L.label[e], val[e]);
    footer(c, b, ins::param(ch, s, e));
  } else if (e == 5 && mp.full) {
    sniprintf(b, sizeof b, CORE_STR("SEND FX INSERTS: %d IN USE"), master::kFxSlots);
    footer(c, b);
  } else if (master::control.src == master::kMix) {
    const int on = master::stems_on_main();
    if (on) sniprintf(b, sizeof b, CORE_STR("%d VOICES STILL ON MAIN"), on);
    footer(c, on ? b : master::control.known ? "THROUGH: PANS FROM THE RYTM" : "MONO: TRACKS OFF MAIN");
  } else {
    footer(c, "RYTM MIX NOT IN THE CHAIN");
  }
}

CORE_COLD void mfx_enc(int e, int d, bool func) {
  if (!d) return;
  mp.touched = e;
  const int st = func ? 8 : 1, l = list_turn(e, d);   // the slot, type and switches: lists; the rest values
  // the values: a unit per kDialCounts counts (0.6.1, page.h), the counts the parameter's (F8: the view and slot); F6: a
  // report with no unit changes nothing, holds no morph
  const int dv = dial_turn(e, d, detent_tag(0x2000 + (mp.sc ? 0x100 + mp.mch : mp.eq ? 0x200 : mp.slot)));
  if (mp.sc) return sc_view_enc(ins::kM0 + mp.mch, e, dv, func, l);
  if (mp.eq) {
    if (e < ins::kEqParams) {
      if (!dv) return;
      const int cur = ins::eq_param(master::kEqChain, e);   // LOW / HIGH: 64 is flat, the detent
      ins::set_eq(master::kEqChain, e, e >= 2 ? detent_step(e, detent_tag(0x400 + e), cur, dv * st, 64, func) : cur + dv * st), mod::manual_knob(mod::tid(mod::kIns, master::kEqChain, 8 + e));
    }
    else if (e == 7 && dv) master::set_lev(master::control.lev + dv * st), mod::manual_knob(mod::tid(mod::kMfx, 0, 0));
    return;
  }
  const int ch = master::chain(mp.slot), s = master::slot(mp.slot), t = ins::control.type[ch][s];
  if (e < 4) {
    if (t && dv) {
      const int cur = ins::param(ch, s, e);   // AMP / SAT TONE (P3): 64 is flat, the detent
      ins::set_param(ch, s, e, e == 2 && (t == ins::kAmp || t == ins::kSat) ? detent_step(e, detent_tag(0x500 + ch * 8 + s), cur, dv * st, 64, func) : cur + dv * st);
      mod::manual_knob(mod::tid(mod::kIns, ch, s * 4 + e));
    }
  } else if (e == 4) {
    mp.slot = clampi(mp.slot + l, 0, master::kSlots - 1);
  } else if (e == 5) {
    if (l) {
      const int n = master::next_type(mp.slot, t, l);
      mp.full = false;
      if (!master::room(mp.slot))   // a send TYPE passed over on the way: the room is full
        for (int k = (t + l + ins::kAllTypes) % ins::kAllTypes; k != n; k = (k + l + ins::kAllTypes) % ins::kAllTypes)
          mp.full |= master::send_type(k);
      ins::set_type(ch, s, n);
    }
  } else if (e == 6) {
    if (master::send_type(t)) {
      if (dv) master::set_mix(mp.slot, master::control.mix[mp.slot] + dv * st), mod::manual_knob(mod::tid(mod::kMfx, 0, 1 + mp.slot));
    } else if (t == ins::kAmp && l) master::set_pair(mp.slot, l > 0);
  } else if (e == 7) {
    if (l) master::set_src(l > 0 ? master::kMix : master::kRet);
  }
}

// 0.5.0 (EDIT): the target mfx_enc's turn of e edits now, as its mod::manual_knob names it (0 none)
CORE_COLD uint16_t mfx_enc_tid(int e) {
  if (mp.sc) return sc_view_tid(ins::kM0 + mp.mch, e);
  if (mp.eq) return e < ins::kEqParams ? mod::tid(mod::kIns, master::kEqChain, 8 + e) : e == 7 ? mod::tid(mod::kMfx, 0, 0) : 0;
  const int ch = master::chain(mp.slot), s = master::slot(mp.slot), t = ins::control.type[ch][s];
  if (e < 4) return t ? mod::tid(mod::kIns, ch, s * 4 + e) : 0;
  if (e == 6 && master::send_type(t)) return mod::tid(mod::kMfx, 0, 1 + mp.slot);
  return 0;
}

CORE_COLD bool mfx_key(int code) {
  if (code == 0x43 && mp.eq && !mp.sc) return mp.sc = true, mp.touched = -1, true;   // DOWN on the EQ view: the SIDECHAIN view
  if (mp.sc && sc_view_key(ins::kM0 + mp.mch, code)) return true;                     // 0.5.2 T1: MON
  if ((code == 0x40 || code == 0x43) && mp.sc) return ins::sc_mon_off_all(), mp.sc = false, mp.touched = -1, true;   // LEFT, DOWN: back to the EQ view
  if (code == 0x44 && mp.sc) return ins::sc_mon_off_all(), mp.mch ^= 1, true;         // YES: M1 <-> M2
  if (code == 0x45 && mp.sc) return ins::sc_mon_off_all(), mp.sc = mp.eq = false, mp.touched = -1, true;     // NO: out
  if (code == 0x41 && !mp.eq) return mp.eq = true, mp.touched = -1, true;    // RIGHT: the EQ view
  if ((code == 0x40 || code == 0x45) && mp.eq) return mp.eq = false, mp.touched = -1, true;   // LEFT, NO: back
  if (code == 0x44) return master::set_byp(!master::control.byp), true;      // YES: bypass
  return false;
}

// as the INSERT page: a track on a Sidecar machine, or a chain set
CORE_COLD bool mfx_shown() {
  if (master::on()) return true;
  for (int t = 0; t < 12; ++t) {
    int vb = remote_track_machine(t);
    if (vb >= 0 && vb != 0x7F) return true;
  }
  return false;
}

}  // namespace

CORE_COLD uint16_t mfx_trigs() { return mp.sc ? sc_view_trigs(ins::kM0 + mp.mch) : 0; }   // 0.5.2: T1 is MON's in the SIDECHAIN view
CORE_COLD bool mfx_leds(uint8_t c[16]) { return mp.sc && sc_view_leds(ins::kM0 + mp.mch, c); }

UI_ROM const ExtraPage kMasterPage = {"MASTER", mfx_shown, mfx_draw, mfx_enc, mfx_key, 0xFF, false, nullptr, mfx_trigs, mfx_leds,
                                      false, nullptr, mfx_enc_tid};

#if CORE_UI_TOOLS
void mfx_page_set(int slot, bool eq) { mp.slot = slot, mp.eq = eq, mp.touched = -1; }   // tests
#endif
#endif

}  // namespace ui
}  // namespace core
