import fs from "node:fs";
import path from "node:path";

// Pages look up an icon for every row they draw, so this reads the disk directly instead of through the Files service.

export function isFile(file: string): boolean {
  try {
    return fs.statSync(file, { throwIfNoEntry: false })?.isFile() ?? false;
  } catch {
    return false;
  }
}

const key = (value: unknown, name: string): unknown =>
  typeof value === "object" && value !== null ? Reflect.get(value, name) : undefined;

/** The file an extension's icon refers to, or nothing for icons that aren't files. */
export function iconPath(assets: string, icon: unknown): string {
  const source = key(icon, "source") ?? icon;
  const file = key(source, "light") ?? key(source, "dark") ?? source;
  if (typeof file !== "string" || !file || file.includes("\0") || file.includes("://")) return "";
  const resolved = path.resolve(assets, file);
  return isFile(resolved) ? resolved : "";
}
