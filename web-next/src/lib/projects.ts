// web-next/src/lib/projects.ts - Library > Projects.
/** /bundle/status with no job: what a start did with an import that was cut (core/bundle/bundle.cpp end_staging); "" nothing. */
export function startLine(s: { phase?: string; msg?: string } | null): string {
  return s?.phase === "IDLE" && s.msg?.includes("at this start") ? `${s.msg[0]!.toUpperCase()}${s.msg.slice(1)}.` : "";
}
