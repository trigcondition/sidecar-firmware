// web-next/src/lib/skipped.ts - the packages the card scan left out, from the /um "plugins" row (core/user/um.cpp publish):
// "over" counts them, "skipped" names the first few with why (over the store's limit, or a copy of a package already there).
import type { UmRow } from "./ufx";

export interface Skipped { total: number; names: string[]; more: number }

export function skippedPackages(rows: UmRow[]): Skipped {
  const i = rows.find((r) => r.t === "plugins");
  const total = i ? Number(i.over) || 0 : 0;
  const names: string[] = i && Array.isArray(i.skipped) ? i.skipped.map(String) : [];
  return { total, names, more: Math.max(0, total - names.length) };
}

// The warning line (plain text; the page prints it as text). The names are missing when the status had to be made
// smaller (the row then keeps only "over"): no dangling "(and N more)" after a colon with nothing in it.
export function skippedText(s: Skipped): string {
  const head = `${s.total} package${s.total === 1 ? "" : "s"} on the card not used`;
  if (!s.names.length) return head;
  return `${head}: ${s.names.join("; ")}${s.more ? ` (and ${s.more} more)` : ""}`;
}

// The status was too long to publish whole and is only the short "clipped" row: no package or slot rows follow.
export const CLIPPED_NOTE = "The list of packages is too long to show here.";
export function listClipped(rows: UmRow[]): boolean {
  const i = rows.find((r) => r.t === "plugins");
  return !!i && i.clipped === true;
}
