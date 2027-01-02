import assert from "node:assert/strict";
import { type ChildProcess, execFileSync } from "node:child_process";
import { once } from "node:events";
import fs from "node:fs";
import path from "node:path";
import { createInterface } from "node:readline";

// Set BRIDGE to a compiled bridge to run these tests against it.
const entry = process.env.BRIDGE ? [] : [path.resolve(import.meta.dir, "../bridge.ts")];
const bundled = path.resolve(import.meta.dir, "../store");
export const command = process.env.BRIDGE ?? process.execPath;
export const args = (root: string, state: string) => [...entry, root, state, bundled];
export const worker = [...entry, "worker"];

/** A message as it came in. Tests look into it freely, and a wrong shape fails their assertions. */
export type Reply = Record<string, any>;
export const parse = (line: string): Reply => JSON.parse(line);

/** The replies of a host, line by line. */
export function linesOf(child: ChildProcess): AsyncIterator<string, undefined> {
  assert.ok(child.stdout);
  return createInterface({ input: child.stdout })[Symbol.asyncIterator]();
}

export async function stop(child: ChildProcess) {
  if (child.exitCode !== null || child.signalCode !== null) return;
  const stopped = once(child, "exit");
  child.kill();
  await stopped;
}

// Windows can't remove a folder that a stopping process still uses.
export async function clean(dir: string, child?: ChildProcess) {
  if (child) await stop(child);
  for (let left = 100; ; left--) {
    try {
      return fs.rmSync(dir, { recursive: true, force: true });
    } catch (error) {
      if (!left || !(error instanceof Error && "code" in error && ["EBUSY", "EPERM", "ENOTEMPTY"].includes(String(error.code)))) throw error;
      await new Promise((resolve) => setTimeout(resolve, 50));
    }
  }
}

// Windows has no program to stand in for, so these tests use the real clipboard there, and only when asked to.
interface Clipboard {
  readonly skip: string | false;
  /** The environment that points programs at it. */
  readonly env: (dir: string) => Record<string, string>;
  readonly read: () => string;
  readonly write: (text: string) => void;
}

let clipboardFile = "";
const powershell = (script: string, input?: string) => {
  const encoding = "[Console]::InputEncoding = [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false); ";
  return execFileSync("powershell.exe", ["-NoProfile", "-NonInteractive", "-Command", encoding + script], { input, encoding: "utf8" });
};
export const clipboard: Clipboard = process.platform !== "win32" ? {
  skip: false,
  env(dir) {
    for (const program of ["pbpaste", "pbcopy", "xclip"]) {
      fs.writeFileSync(path.join(dir, program), `#!/bin/sh
        case "$0 $*" in *pbpaste*|*-out*) cat "$TEST_CLIP";; *) cat > "$TEST_CLIP";; esac`, { mode: 0o700 });
    }
    clipboardFile = path.join(dir, "clipboard");
    return { PATH: `${dir}:${process.env.PATH}`, TEST_CLIP: clipboardFile, WAYLAND_DISPLAY: "" };
  },
  read: () => fs.readFileSync(clipboardFile, "utf8"),
  write: (text) => fs.writeFileSync(clipboardFile, text),
} : {
  skip: !process.env.BRIDGE_CLIPBOARD && "Set BRIDGE_CLIPBOARD=1 to let this test replace your clipboard.",
  env: () => ({}),
  read: () => powershell("[Console]::Write((Get-Clipboard -Raw))"),
  write: (text) => { powershell("Set-Clipboard -Value ([Console]::In.ReadToEnd())", text); },
};
