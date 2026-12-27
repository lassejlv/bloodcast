const { execFileSync } = require("node:child_process");
const { once } = require("node:events");
const fs = require("node:fs");
const path = require("node:path");

// Set BRIDGE to a compiled bridge to run these tests against it.
const [command, ...entry] = process.env.BRIDGE ? [process.env.BRIDGE] : [process.execPath, path.resolve(__dirname, "../bridge.cjs")];
const bundled = path.resolve(__dirname, "../store");

// Windows can't remove a folder that a stopping process still uses.
async function clean(dir, child) {
  if (child && child.exitCode === null && child.signalCode === null) {
    const stopped = once(child, "exit");
    child.kill();
    await stopped;
  }
  for (let left = 100; ; left--) {
    try {
      return fs.rmSync(dir, { recursive: true, force: true });
    } catch (error) {
      if (!left || !["EBUSY", "EPERM", "ENOTEMPTY"].includes(error.code)) throw error;
      await new Promise((resolve) => setTimeout(resolve, 50));
    }
  }
}

// Windows has no program to stand in for, so these tests use the real clipboard there, and only when asked to.
const clipboard = process.platform !== "win32" ? {
  skip: false,
  env(dir) {
    for (const program of ["pbpaste", "pbcopy", "xclip"]) {
      fs.writeFileSync(path.join(dir, program), `#!/bin/sh
        case "$0 $*" in *pbpaste*|*-out*) cat "$TEST_CLIP";; *) cat > "$TEST_CLIP";; esac`, { mode: 0o700 });
    }
    this.file = path.join(dir, "clipboard");
    return { PATH: `${dir}:${process.env.PATH}`, TEST_CLIP: this.file, WAYLAND_DISPLAY: "" };
  },
  read() { return fs.readFileSync(this.file, "utf8"); },
  write(text) { fs.writeFileSync(this.file, text); },
} : {
  skip: !process.env.BRIDGE_CLIPBOARD && "Set BRIDGE_CLIPBOARD=1 to let this test replace your clipboard.",
  env: () => ({}),
  run(script, input) {
    const encoding = "[Console]::InputEncoding = [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false); ";
    return execFileSync("powershell.exe", ["-NoProfile", "-NonInteractive", "-Command", encoding + script], { input, encoding: "utf8" });
  },
  read() { return this.run("[Console]::Write((Get-Clipboard -Raw))"); },
  write(text) { this.run("Set-Clipboard -Value ([Console]::In.ReadToEnd())", text); },
};

module.exports = { clipboard, command, args: (root, state) => [...entry, root, state, bundled], worker: [...entry, "worker"], clean };
