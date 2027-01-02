import os from "node:os";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import * as Effect from "effect/Effect";
import * as Schema from "effect/Schema";
import { type Boundary, Thrown } from "./boundary.ts";
import { Files } from "./files.ts";
import { Processes } from "./processes.ts";
import { Launcher } from "./protocol.ts";
import { loose } from "./schemas.ts";

const mac = process.platform === "darwin";
const windows = process.platform === "win32";

export class NativeError extends Schema.TaggedError<NativeError>()("NativeError", { message: Schema.String }) {}

const fail = (message: string) => new NativeError({ message });

const invoke = Effect.fn("Native.invoke")(function* (program: string, args: ReadonlyArray<string>, input?: string, read = false) {
  const processes = yield* Processes;
  const { code, output, errors, cutShort } = yield* processes.run(program, args, {
    timeout: 15_000, output: read, errors: read, ...(input === undefined ? {} : { input }),
  }).pipe(Effect.mapError(({ reason }) => fail(`${program} ${reason === "timeout" ? "failed" : "unavailable"}`)));
  if (code === 0 && !cutShort) return output;
  if (read && /target .* not available|nothing is copied|no selection/i.test(errors)) return undefined;
  return yield* fail(`${program} failed`);
});

// Text goes through stdin and stdout, so nothing of it ends up in the script or the command line.
function powershell(script: string, input?: string, read = false) {
  const encoding = "[Console]::InputEncoding = [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false); ";
  return invoke("powershell.exe", ["-NoProfile", "-NonInteractive", "-Command", encoding + script], input, read);
}

/** Replaces the text on the clipboard, or reads it when there's no input. */
const clipboard = Effect.fn("Native.clipboard")(function* (input?: string) {
  const read = input === undefined;
  if (mac) return yield* invoke(read ? "pbpaste" : "pbcopy", [], input, read);
  if (windows) {
    // Another program can hold the clipboard for a moment.
    const patient = (step: string) => `for ($left = 20; ; $left--) { try { ${step}; break } catch { if (!$left) { exit 1 }; Start-Sleep -Milliseconds 50 } }`;
    return yield* powershell(read ? patient("$text = Get-Clipboard -Raw -ErrorAction Stop") + "; [Console]::Write($text)"
      : "$text = [Console]::In.ReadToEnd(); if (!$text) { $text = $null }; " + patient("Set-Clipboard -Value $text -ErrorAction Stop"), input, read);
  }
  if (process.env.WAYLAND_DISPLAY) return yield* invoke(read ? "wl-paste" : "wl-copy", read ? ["--no-newline"] : [], input, read);
  return yield* invoke("xclip", ["-selection", "clipboard", read ? "-out" : "-in"], input, read);
});

// The launcher puts files on the clipboard, the way it does for its own history.
const sendFile = Effect.fn("Native.sendFile")(function* (topic: "copy-file" | "paste-file", file: string) {
  const files = yield* Files;
  const launcher = yield* Launcher;
  const found = yield* Effect.try({ try: () => path.resolve(/^file:/.test(file) ? fileURLToPath(file) : file), catch: (cause) => new Thrown({ cause }) });
  const exists = !found.includes("\n") && (yield* files.stat(found).pipe(Effect.orElseSucceed(() => undefined)));
  if (!exists) return yield* fail("File not found.");
  yield* launcher.send({ topic, text: found });
});

/** The primary selection on Linux. The app reads the selected text on the other systems. */
export const selection = Effect.fn("Native.selection")(function* () {
  if (process.platform !== "linux") return undefined;
  return yield* process.env.WAYLAND_DISPLAY ? invoke("wl-paste", ["--primary", "--no-newline"], undefined, true)
    : invoke("xclip", ["-selection", "primary", "-out"], undefined, true);
});

/** What extensions put on the clipboard: text, a number, or an object with `text` or `file`. */
type Content = string | number | { readonly text?: unknown; readonly file?: unknown } | null | undefined;

const part = (content: Content, name: "text" | "file") => typeof content === "object" ? content?.[name] : undefined;
const textOf = (content: Content) => typeof content === "string" || typeof content === "number" ? String(content) : part(content, "text");

const copy = Effect.fn("Native.copy")(function* (content: Content, options?: { concealed?: unknown; transient?: unknown }) {
  if (options?.concealed || options?.transient) return yield* fail("Concealed clipboard not supported.");
  const file = part(content, "file");
  if (file) return yield* sendFile("copy-file", String(file));
  const text = textOf(content);
  if (typeof text !== "string") return yield* fail("Only text and files can be copied.");
  yield* clipboard(text);
});

const paste = Effect.fn("Native.paste")(function* (content: Content) {
  const file = part(content, "file");
  if (file) return yield* sendFile("paste-file", String(file));
  const text = textOf(content);
  if (typeof text !== "string" || !text || text.length > 1048576) return yield* fail("Expected clipboard text.");
  const launcher = yield* Launcher;
  yield* launcher.send({ topic: "paste", text });
});

// Match the launcher's two-level scan, including Safari's hidden symlink.
// NSWorkspace handles file and URL associations independently of those roots.
// A root can be missing, like ~/Applications on a fresh account, so skip it instead of failing the whole scan.
const applicationQuery = String.raw`
ObjC.import("AppKit");
function run() {
  const input = $.NSFileHandle.fileHandleWithStandardInput.readDataToEndOfFile;
  const fm = $.NSFileManager.defaultManager;
  const urls = [];
  const { url: value, roots } = JSON.parse($.NSString.alloc.initWithDataEncoding(input, $.NSUTF8StringEncoding).js);
  if (value) {
    const target = $.NSURL.URLWithString(value);
    if (target.isNil()) return "[]";
    const handlers = $.NSWorkspace.sharedWorkspace.URLsForApplicationsToOpenURL(target);
    for (let i = 0; i < handlers.count; i++) urls.push(handlers.objectAtIndex(i));
  } else {
    urls.push($.NSURL.fileURLWithPath("/System/Library/CoreServices/Finder.app"));
    for (const dir of roots) {
      if (!fm.fileExistsAtPath(dir)) continue;
      const entries = fm.enumeratorAtURLIncludingPropertiesForKeysOptionsErrorHandler(
        $.NSURL.fileURLWithPath(dir), [], 0, $());
      if (!entries || entries.isNil()) continue;
      while (true) {
        const url = entries.nextObject;
        if (url.isNil()) break;
        const name = url.lastPathComponent.js;
        const app = /\.app$/i.test(name);
        if (app || entries.level >= 2 || name.startsWith(".")) entries.skipDescendants;
        if (app && !name.startsWith(".")) urls.push(url);
      }
    }
  }
  const apps = [];
  for (const url of urls) {
    const bundle = $.NSBundle.bundleWithURL(url);
    if (bundle.isNil()) continue;
    const path = url.path.js;
    const name = bundle.infoDictionary.objectForKey("CFBundleDisplayName").js ||
      bundle.infoDictionary.objectForKey("CFBundleName").js || url.lastPathComponent.stringByDeletingPathExtension.js;
    const localizedName = fm.displayNameAtPath(path).js.replace(/\.app$/i, "");
    apps.push({name, path, bundleId: bundle.bundleIdentifier.js, localizedName});
  }
  return JSON.stringify(apps);
}
`;

const Applications = Schema.fromJsonString(Schema.Array(Schema.Struct({
  name: loose(Schema.String), path: loose(Schema.String), bundleId: loose(Schema.String), localizedName: loose(Schema.String),
})));

/** The installed Mac apps, or the ones that open a file or URL. */
export const getApplications = Effect.fn("Native.getApplications")(function* (target?: unknown) {
  if (!mac) return [];
  const value = target === undefined ? "" : String(target);
  const url = target === undefined ? "" : yield* Effect.try({
    try: () => /^[a-z][a-z0-9+.-]*:/i.test(value) ? new URL(value).href : pathToFileURL(value).href,
    catch: (cause) => new Thrown({ cause }),
  });
  const roots = [path.join(os.homedir(), "Applications"), "/Applications",
    "/System/Applications", "/System/Library/CoreServices/Applications"];
  // URLs can contain secrets. Keep them out of the process list.
  const found = yield* invoke("/usr/bin/osascript", ["-l", "JavaScript", "-e", applicationQuery], JSON.stringify({ url, roots }), true);
  return yield* Schema.decodeUnknownEffect(Applications)(found).pipe(Effect.mapError(() => fail("/usr/bin/osascript failed")));
});

type Application = string | { readonly path?: string } | null | undefined;

export const open = Effect.fn("Native.open")(function* (target: unknown, application?: Application) {
  if (typeof target !== "string" || !target || target.startsWith("-")) return yield* fail("Invalid target.");
  const name = typeof application === "string" ? application : application?.path;
  if (mac) {
    yield* invoke("open", name ? ["-a", name, "--", target] : ["--", target]);
  } else if (windows) {
    if (target.startsWith("/")) return yield* fail("Invalid Windows target.");
    // Explorer reports failure even when it works, and splits addresses at commas.
    if (name) yield* powershell("$name, $target = [Console]::In.ReadToEnd() -split \"`0\"; Start-Process -FilePath $name -ArgumentList ('\"' + $target + '\"')", `${name}\0${target.replaceAll('"', "%22")}`);
    else yield* invoke("rundll32.exe", ["url.dll,FileProtocolHandler", target]);
  } else {
    yield* invoke("xdg-open", [target]);
  }
});

const showInFinder = Effect.fn("Native.showInFinder")(function* (file: string) {
  if (mac) {
    yield* invoke("open", ["-R", "--", file]);
  } else if (windows) {
    const files = yield* Files;
    const found = path.resolve(file);
    if (!(yield* files.stat(found).pipe(Effect.orElseSucceed(() => undefined)))) return yield* fail("File not found.");
    yield* invoke("explorer.exe", [`/select,${found}`]).pipe(Effect.ignore);
  } else {
    yield* open(path.dirname(path.resolve(file)));
  }
});

export const trash = Effect.fn("Native.trash")(function* (paths: unknown) {
  const files = [paths].flat().map((file) => path.resolve(String(file)));
  if (!files.length) return;
  if (windows) {
    yield* powershell(`$ErrorActionPreference = 'Stop'; Add-Type -AssemblyName Microsoft.VisualBasic
      foreach ($file in [Console]::In.ReadToEnd() -split "\`0") {
        $kind = if ([IO.Directory]::Exists($file)) { 'DeleteDirectory' } else { 'DeleteFile' }
        [Microsoft.VisualBasic.FileIO.FileSystem]::$kind($file, 'OnlyErrorDialogs', 'SendToRecycleBin')
      }`, files.join("\0"));
    return;
  }
  yield* invoke(mac ? "/usr/bin/trash" : "gio", mac ? files : ["trash", "--", ...files]);
});

/** The part of Raycast's API that reaches into the system. */
export const createNative = ({ promise }: Boundary<Files | Processes | Launcher>) => ({
  Clipboard: {
    copy: (content: Content, options?: { concealed?: unknown; transient?: unknown }) => promise(copy(content, options)),
    readText: () => promise(clipboard()),
    read: async () => ({ text: await promise(clipboard()) }),
    clear: () => promise(Effect.asVoid(clipboard(""))),
    paste: (content: Content) => promise(paste(content)),
  },
  getApplications: (target?: unknown) => promise(getApplications(target)),
  open: (target: unknown, application?: Application) => promise(open(target, application)),
  selection: () => promise(selection()),
  showInFinder: (file: string) => promise(showInFinder(file)),
  trash: (paths: unknown) => promise(trash(paths)),
});
export type Native = ReturnType<typeof createNative>;
