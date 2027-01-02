import os from "node:os";

// What an extension throws can hold anything. This keeps the sentence its author wrote for people, and leaves out the rest.

const longest = 140;
const hidden = "•••";

// Folder names can have spaces inside them, but not at their ends, which tells "/help or /quit" from a path.
const name = String.raw`[^\s\\/:"'<>|,;()]`;
const folder = String.raw`${name}(?:[^\\/:"'<>|,;()\n]*${name})?`;
const filePath = new RegExp(String.raw`(?<![\w.])(?:file:\/\/|~|[A-Za-z]:|\\)?[\\/](?:${folder}[\\/])+(${name}*)`, "g");

const address = /\b([a-z][a-z0-9+.-]*):\/\/(?:[^\s/@"']*@)?([^\s/?#"'<>)]+)[^\s"'<>)]*/gi;
const credentials = [
  /\b(Bearer)\s+[\w+/=.~-]{8,}/gi,
  /\b(Basic|Token)\s+(?=\S*\d)[\w+/=.~-]{8,}/gi,
  /\b([\w-]*(?:api[-_ ]?key|access[-_ ]?key|token|secret|password|passwd|passphrase|authorization|credential)s?)(["']?\s*[:=]\s*)(?:"[^"]*"|'[^']*'|[^\s,;&]+)/gi,
  /\b(?:sk|pk|rk|gh[opsur]|github_pat|glpat|xox[abeoprs]|AKIA|ASIA|AIza|eyJ)[-_\w][\w.-]{10,}/g,
];
/** A long run of letters and digits is a key or a hash, and neither helps anyone. */
const random = /(?<![\w-])(?=[\w+/=-]*\d)(?=[\w+/=-]*[A-Za-z])[\w+/=-]{24,}/g;

function textOf(error: unknown): string {
  if (typeof error === "string") return error;
  if (typeof error !== "object" || error === null || !("message" in error) || typeof error.message !== "string") return "";
  // Node repeats the whole command line, which can hold a password, and then what the program said.
  if ("cmd" in error && typeof error.cmd === "string") return error.message.replace(error.cmd, "").replace(/^Command failed:\s*/, "Command failed: ");
  return error.message;
}

/** The first sentence or two of an error as plain text for a toast. Nothing when there's none to show. */
export function reason(error: unknown, secrets: ReadonlyArray<string> = []): string | undefined {
  let text = textOf(error).slice(0, 4000);
  for (const secret of secrets) if (secret.length > 2) text = text.replaceAll(secret, hidden);
  text = text.replace(/\x1b\[[\d;?]*[ -/]*[@-~]/g, "").replace(/\r/g, "\n");
  const lines = text.split("\n").map((line) => line.trim());
  const trace = lines.findIndex((line) => /^at\s.+[:(]/.test(line));
  text = lines.slice(0, trace < 0 ? undefined : trace).filter(Boolean).slice(0, 2).join(" ");
  text = text.replace(address, (whole, scheme: string, host: string) => scheme.toLowerCase() === "file" ? whole : host);
  for (const pattern of credentials) {
    text = text.replace(pattern, (_, label: unknown, between: unknown) =>
      typeof label !== "string" ? hidden : typeof between === "string" ? label + between + hidden : `${label} ${hidden}`);
  }
  text = text.replaceAll(os.homedir(), "~").replace(filePath, (_, file: string) => file || "a folder").replace(random, hidden);
  // Anything left that isn't for reading, such as control and direction marks.
  text = text.replace(/[\p{Cc}\p{Cf}]/gu, " ").replace(/\s+/g, " ").trim();
  if (!/[\p{L}\p{N}]/u.test(text)) return undefined;
  if (text.length <= longest) return text;
  const cut = text.slice(0, longest);
  return `${cut.slice(0, Math.max(cut.lastIndexOf(" "), longest - 30)).replace(/[\s,;:.\ud800-\udbff]+$/, "")}…`;
}
