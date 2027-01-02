import assert from "node:assert/strict";
import { type ChildProcess, execFileSync, spawn } from "node:child_process";
import { once } from "node:events";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { createInterface } from "node:readline";
import type { TestContext } from "node:test";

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
    clipboardFile = path.join(dir, "clipboard");
    for (const program of ["pbpaste", "pbcopy", "xclip"]) {
      fs.writeFileSync(path.join(dir, program), `#!/bin/sh
        case "$0 $*" in *pbpaste*|*-out*) cat "${clipboardFile}";; *) cat > "${clipboardFile}";; esac`, { mode: 0o700 });
    }
    return { PATH: `${dir}:${process.env.PATH}`, WAYLAND_DISPLAY: "" };
  },
  read: () => fs.readFileSync(clipboardFile, "utf8"),
  write: (text) => fs.writeFileSync(clipboardFile, text),
} : {
  skip: !process.env.BRIDGE_CLIPBOARD && "Set BRIDGE_CLIPBOARD=1 to let this test replace your clipboard.",
  env: () => ({}),
  read: () => powershell("[Console]::Write((Get-Clipboard -Raw))"),
  write: (text) => { powershell("Set-Clipboard -Value ([Console]::In.ReadToEnd())", text); },
};

/** One extension in a folder of its own, and a host that runs it. */
export function extension(t: TestContext, sources: Record<string, string>, manifest: object = {}, env: Record<string, string> = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "bridge-"));
  const root = path.join(dir, "extensions");
  const src = path.join(root, "sample", "src");
  const state = path.join(dir, "state", "sample");
  fs.mkdirSync(src, { recursive: true });
  for (const [file, source] of Object.entries(sources)) fs.writeFileSync(path.join(src, file), source);
  fs.writeFileSync(path.join(root, "sample", "package.json"), JSON.stringify({
    name: "sample", title: "Sample", author: "tester",
    commands: Object.keys(sources).map((file) => ({
      name: path.parse(file).name, title: file, mode: file.endsWith("tsx") ? "view" : "no-view",
    })),
    ...manifest,
  }));
  const host = spawn(command, args(root, path.join(dir, "state")), {
    cwd: dir, stdio: ["pipe", "pipe", "inherit"], env: { ...process.env, ...clipboard.env(dir), ...env },
  });
  const lines = linesOf(host);
  t.after(() => clean(dir, host));
  const send = (request: object) => { host.stdin.write(`${JSON.stringify(request)}\n`); };
  /** The first reply that fits. The ones before it are dropped. */
  async function until(accept: (reply: Reply) => unknown): Promise<Reply> {
    for (;;) {
      const { value, done } = await lines.next();
      assert.ok(!done, "host stopped");
      const reply = parse(value);
      if (accept(reply)) return { ...reply, view: reply.view && JSON.parse(reply.view) };
    }
  }
  return {
    dir, state, send, until,
    topic: (name: string) => until((reply) => reply.topic === name),
    page: () => until((reply) => reply.view && !reply.topic),
    done: () => until((reply) => reply.done),
    run: (name: string, options: object = {}) => send({ op: "run", id: `sample/${name}`, ...options }),
    act: (action = 0, index = 0) => send({ op: "action", index, action }),
  };
}

/** Waits for a file another process writes. */
export async function written(file: string, patience = 5000): Promise<string> {
  for (const end = Date.now() + patience; Date.now() < end;) {
    if (fs.existsSync(file)) return fs.readFileSync(file, "utf8");
    await new Promise((resolve) => setTimeout(resolve, 20));
  }
  return assert.fail(`${path.basename(file)} was never written`);
}
