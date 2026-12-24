// web-next/src/lib/clip.ts - copy text to the clipboard from any page. Over plain http (the Sidecar's own address) the
// browser gives the page no navigator.clipboard (the Clipboard API needs a secure context), so: the API when there is
// one, else a hidden textarea and the copy command, else "manual": the caller shows the text in a CopyBox to copy by hand.
export type CopyHow = "clipboard" | "command" | "manual";

function viaCommand(text: string): boolean {
  if (typeof document === "undefined" || !document.body) return false;
  const ta = document.createElement("textarea");
  ta.value = text;
  ta.setAttribute("readonly", "");
  ta.setAttribute("aria-hidden", "true");
  ta.style.position = "fixed";
  ta.style.top = "0";
  ta.style.left = "-9999px";
  document.body.appendChild(ta);
  try {
    ta.focus();
    ta.select();
    ta.setSelectionRange?.(0, text.length);
    return document.execCommand("copy");
  } catch {
    return false;
  } finally {
    document.body.removeChild(ta);
  }
}

export async function copyText(text: string): Promise<CopyHow> {
  if (typeof navigator !== "undefined" && navigator.clipboard?.writeText) {
    try {
      await navigator.clipboard.writeText(text);
      return "clipboard";
    } catch {
      // refused (permission, focus): the copy command may still work
    }
  }
  return viaCommand(text) ? "command" : "manual";
}
