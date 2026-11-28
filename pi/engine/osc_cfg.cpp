// pi/engine/osc_cfg.cpp - see osc_cfg.h (hosted: it formats with snprintf, which the Circle-side files do not have).
#include "osc_cfg.h"

#include "osc_fmt.h"

namespace osc_cfg {

int format_state (const Settings &s, char *out, int cap)
{
	char t[40] = "off";
	if (s.has_target) OSC_FMT (t, sizeof t, "%u.%u.%u.%u:%u", s.ip[0], s.ip[1], s.ip[2], s.ip[3], s.tport);
	char l[24] = "off";
	if (s.lanes)
	{
		int n = 0;
		for (int k = 0; k < 8; k++) if (s.lanes >> k & 1) n += OSC_FMT (l + n, sizeof l - (size_t) n, "%s%d", n ? "," : "", k + 1);
	}
	return OSC_FMT (out, (size_t) cap, "osc=%s in:%u port:%u rate:%u lead:%u timeout:%u hold:%s%u target:%s lanes:%s", s.on ? "on" : "off",
			 s.listen, s.port, s.rate, s.lead_ms, s.timeout_s, s.hold ? "on:" : "off:", s.hold_ms, t, l);
}

// osc.txt: one key=value a line
int format (const Settings &s, char *out, int cap)
{
	char t[40] = "";
	if (s.has_target) OSC_FMT (t, sizeof t, "%u.%u.%u.%u:%u", s.ip[0], s.ip[1], s.ip[2], s.ip[3], s.tport);
	char l[24] = "";
	int nl = 0;
	for (int k = 0; k < 8; k++) if (s.lanes >> k & 1) nl += OSC_FMT (l + nl, sizeof l - (size_t) nl, "%s%d", nl ? "," : "", k + 1);
	return OSC_FMT (out, (size_t) cap, "#sidecar osc 1\non=%d\nin=%u\nport=%u\nrate=%u\nlead=%u\ntimeout=%u\nhold=%d\nholdms=%u\ntarget=%s\nlanes=%s\n",
			 s.on ? 1 : 0, s.listen, s.port, s.rate, s.lead_ms, s.timeout_s, s.hold ? 1 : 0, s.hold_ms, t, l);
}


// The console's `osc`: "osc" prints the state; "osc=on|off", "osc=in:PORT", "port:", "target:IP:PORT|off", "rate:", "lead:", "timeout:", "hold:on[:MS]|off", "lanes:1,4".
// pCmd is the whole word ("osc" or "osc=...").
Cmd command (Settings &s, const char *pCmd, char *reply, int cap)
{
	if (strncmp (pCmd, "osc", 3) != 0) return kNotOurs;
	if (pCmd[3] == 0) { format_state (s, reply, cap); return kShow; }
	if (pCmd[3] != '=') return kNotOurs;
	const char *a = pCmd + 4;
	char key[12];
	const char *colon = strchr (a, ':');
	if (strcmp (a, "on") == 0 || strcmp (a, "off") == 0 || strcmp (a, "1") == 0 || strcmp (a, "0") == 0) { strcpy (key, "on"); colon = a - 1; }
	else
	{
		if (colon == 0 || colon - a >= (int) sizeof key) { OSC_FMT (reply, (size_t) cap, "osc: on|off, in:PORT, port:PORT, target:IP:PORT|off, rate:HZ, lead:MS, timeout:S, hold:on[:MS]|off, lanes:1,4"); return kBad; }
		memcpy (key, a, (size_t) (colon - a));
		key[colon - a] = 0;
	}
	if (!set (s, key, colon + 1)) { OSC_FMT (reply, (size_t) cap, "osc: bad value for %s", key); return kBad; }
	format_state (s, reply, cap);
	return kChanged;
}


void Store::load (const char *pFileText, const char *pOsc, const char *pOscIn)
{
	file = Settings ();
	if (pFileText) osc_cfg::load (file, pFileText);
	live = file;
	from_cmdline (live, pOsc, pOscIn, &forced_on);
}

Cmd Store::command (const char *pCmd, char *reply, int cap)
{
	Cmd r = osc_cfg::command (live, pCmd, reply, cap);
	if (r == kChanged)
	{
		char ignored[200];
		osc_cfg::command (file, pCmd, ignored, sizeof ignored);
	}
	return r;
}

int Store::file_text (char *out, int cap) const { return format (file, out, cap); }

}	// namespace osc_cfg
