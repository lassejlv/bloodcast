const fs = require("node:fs");
const path = require("node:path");
const { createHash } = require("node:crypto");
const { crc32 } = require("node:zlib");
const { moveFolder } = require("./folders.cjs");

// Every installed extension has one, so it keeps the app's old name. So does the one in store.cjs.
const receipt = ".bloodcast-release";
const MiB = 1024 * 1024;
const maxDownload = 24 * MiB;
const maxExpanded = 64 * MiB;
const maxFile = 16 * MiB;
const maxEntries = 2048;
const stat = (file) => fs.lstatSync(file, { throwIfNoEntry: false });
const validName = (name) => typeof name === "string" && /^[\w-][\w.-]{0,127}$/.test(name) && !name.endsWith(".");

function check(condition) {
  if (!condition) throw new Error("Invalid release");
}

function rootPath(input) {
  check(typeof input === "string" && input.length);
  const root = path.resolve(input);
  let dir = path.parse(root).root;
  check(dir !== root);
  for (const name of root.slice(dir.length).split(path.sep)) {
    dir = path.join(dir, name);
    const info = stat(dir);
    if (!info) break;
    if (process.platform === "darwin" && ["/var", "/tmp"].includes(dir) && fs.realpathSync(dir) === `/private${dir}`) continue;
    check(info.isDirectory());
  }
  return root;
}

function validPart(name) {
  return name && name !== "." && name !== ".." && name.length <= 255 &&
    !/[\x00-\x1f\x7f<>:"\\|?*]|[ .]$/.test(name) &&
    !/^(con|prn|aux|nul|com[0-9]|lpt[0-9])(\.|$)/i.test(name) &&
    !name.toLowerCase().startsWith(".bloodcast-");
}

async function bytes(stream, limit) {
  const chunks = [];
  let size = 0;
  for await (const chunk of stream) {
    size += chunk.length;
    check(size <= limit);
    chunks.push(chunk);
  }
  return Buffer.concat(chunks, size);
}

async function download(link) {
  const url = new URL(link);
  check(url.protocol === "https:" && url.host === "extensions.raycast-releases.com" &&
    !url.username && !url.password && !url.hash);
  const response = await fetch(url, { signal: AbortSignal.timeout(30000), redirect: "error", credentials: "omit" });
  if (response.status !== 200 || response.redirected || Number(response.headers.get("content-length")) > maxDownload) {
    await response.body?.cancel();
    throw new Error("Unavailable release");
  }
  return bytes(response.body, maxDownload);
}

async function unpack(data, id) {
  const zip = await require("yauzl").fromBufferPromise(data, { strictFileNames: true, validateEntrySizes: true });
  const files = new Map();
  const names = new Set();
  const directories = new Set();
  let total = 0;
  try {
    check(zip.entryCount <= maxEntries);
    for await (const entry of zip.eachEntry()) {
      const directory = entry.fileName.endsWith("/");
      const mode = (entry.externalFileAttributes >>> 16) & 0o170000;
      check(!entry.isEncrypted() && (!mode || mode === (directory ? 0o040000 : 0o100000)));
      check([0, 8].includes(entry.compressionMethod) && entry.fileName.length <= 1024);
      const parts = entry.fileName.normalize("NFC").split("/");
      if (directory) parts.pop();
      check(parts.shift() === id && parts.length <= 24 && parts.every(validPart));
      const name = parts.join("/");
      const key = name.toLowerCase();
      check(!names.has(key));
      names.add(key);
      for (let i = 1; i < parts.length; i++) directories.add(parts.slice(0, i).join("/"));
      if (directory) {
        check(!entry.uncompressedSize);
        if (name) directories.add(name);
        continue;
      }
      total += entry.uncompressedSize;
      check(name && total <= maxExpanded && entry.uncompressedSize <= maxFile);
      const contents = await bytes(await zip.openReadStreamPromise(entry), entry.uncompressedSize);
      check(contents.length === entry.uncompressedSize && crc32(contents) === entry.crc32);
      files.set(name, contents);
    }
  } finally {
    zip.close();
  }
  check(directories.size + files.size <= maxEntries);
  const paths = [...directories, ...files.keys()].map((name) => name.toLowerCase());
  check(new Set(paths).size === paths.length);
  return { files, directories: [...directories].sort() };
}

function publicURL(raw, hosts) {
  try {
    const url = new URL(raw);
    if (url.protocol === "https:" && hosts.includes(url.hostname)) return url.origin + url.pathname;
  } catch {}
  return "";
}

function metadata(listing, files) {
  const data = files.get("package.json");
  check(data?.length <= MiB);
  const manifest = JSON.parse(data);
  check(manifest.name === listing.name && Array.isArray(manifest.commands));
  const commands = manifest.commands.filter((command) =>
    validName(command?.name) && ["view", "no-view"].includes(command.mode) && files.get(`${command.name}.js`)?.length);
  check(commands.length && commands.length <= 256);
  const text = (value, fallback = "") => typeof value === "string" && value ? value.slice(0, 512) : fallback;
  return {
    id: listing.name,
    title: text(listing.title, listing.name),
    subtitle: text(listing.description),
    author: text(listing.author?.handle ?? listing.author?.name ?? manifest.author),
    source: publicURL(listing.source_url, ["github.com"]),
    storeUrl: publicURL(listing.store_url, ["www.raycast.com", "raycast.com"]),
    commands: commands.map((command) => text(command.title, command.name)),
    icon: text(manifest.icon),
  };
}

function readFile(file, limit) {
  const info = fs.lstatSync(file);
  check(info.isFile() && info.nlink === 1 && info.size <= limit);
  const fd = fs.openSync(file, fs.constants.O_RDONLY | (fs.constants.O_NOFOLLOW ?? 0));
  try {
    const actual = fs.fstatSync(fd);
    check(info.dev === actual.dev && info.ino === actual.ino && actual.size <= limit);
    return fs.readFileSync(fd);
  } finally {
    fs.closeSync(fd);
  }
}

function fingerprint(dir, item) {
  const info = fs.lstatSync(dir, { bigint: true });
  check(info.isDirectory());
  const digest = createHash("sha256").update(JSON.stringify([item, String(info.dev), String(info.ino)]));
  let remaining = maxExpanded;
  let count = 0;
  function visit(folder, depth) {
    check(depth <= 24);
    for (const name of fs.readdirSync(folder).sort()) {
      if (!depth && name === receipt) continue;
      check(++count <= maxEntries && validPart(name));
      const file = path.join(folder, name);
      if (fs.lstatSync(file).isDirectory()) {
        digest.update(JSON.stringify([depth, name, "directory"]));
        visit(file, depth + 1);
      } else {
        const data = readFile(file, Math.min(remaining, maxFile));
        remaining -= data.length;
        digest.update(JSON.stringify([depth, name, data.length])).update(data);
      }
    }
  }
  visit(dir, 0);
  return JSON.stringify({ item, digest: digest.digest("hex") });
}

function inspect(dir, id) {
  try {
    check(fs.lstatSync(dir).isDirectory());
    const raw = readFile(path.join(dir, receipt), MiB).toString();
    const { item } = JSON.parse(raw);
    check(item.id === id && Array.isArray(item.commands));
    try {
      if (raw === fingerprint(dir, item)) return { ...item, managed: true };
    } catch {}
  } catch {}
  return { id, title: id, subtitle: "Modified installation", icon: "", author: "", source: "", storeUrl: "", commands: [], managed: false };
}

function releaseIcon(assets, icon) {
  if (typeof icon !== "string" || !icon || !stat(assets)?.isDirectory()) return "";
  const parts = icon.split("/");
  if (parts.length > 24 || !parts.every(validPart)) return "";
  let file = assets;
  for (const [i, part] of parts.entries()) {
    file = path.join(file, part);
    const info = stat(file);
    if (i === parts.length - 1) return info?.isFile() ? file : "";
    if (!info?.isDirectory()) return "";
  }
  return "";
}

function installed(input) {
  const items = [];
  try {
    const root = rootPath(input);
    for (const folder of fs.readdirSync(root, { withFileTypes: true })) {
      if (!folder.isDirectory() || !validName(folder.name)) continue;
      const dir = path.join(root, folder.name);
      if (!stat(path.join(dir, receipt))) continue;
      const item = inspect(dir, folder.name);
      items.push({ ...item, icon: releaseIcon(path.join(dir, "assets"), item.icon), installed: true, remote: true });
    }
  } catch {}
  return items;
}

async function install(input, listing) {
  let failure = "This release is not available for installation.";
  try {
    const id = listing.name;
    check(validName(id) && validPart(id) && listing.access === "public" && listing.status === "active" && !listing.kill_listed_at);
    const root = rootPath(input);
    const target = path.join(root, id);
    if (stat(target)) return { error: "This extension folder is already occupied." };
    failure = "Download failed. Refresh the store and try again.";
    const archive = await download(listing.download_url);
    failure = "This release is incompatible, unsafe or exceeds the size limit.";
    const { files, directories } = await unpack(archive, id);
    const item = metadata(listing, files);
    check(item.id === id);
    failure = "Could not safely install this extension.";
    rootPath(root);
    fs.mkdirSync(root, { recursive: true, mode: 0o700 });
    const staging = fs.mkdtempSync(path.join(root, ".release-"));
    try {
      for (const folder of directories) fs.mkdirSync(path.join(staging, folder), { mode: 0o700 });
      for (const [name, data] of files) fs.writeFileSync(path.join(staging, name), data, { mode: 0o600, flag: "wx" });
      fs.writeFileSync(path.join(staging, receipt), fingerprint(staging, item), { mode: 0o600, flag: "wx" });
      check(!stat(target));
      fs.renameSync(staging, target);
    } catch (error) {
      fs.rmSync(staging, { recursive: true, force: true });
      throw error;
    }
    return { message: `Installed ${item.title}.` };
  } catch {
    return { error: failure };
  }
}

function uninstall(input, id) {
  try {
    check(validName(id) && validPart(id));
    const root = rootPath(input);
    const target = path.join(root, id);
    const item = inspect(target, id);
    if (!item.managed) return { error: "Only unchanged release installations can be removed." };
    const staging = fs.mkdtempSync(path.join(root, ".remove-release-"));
    const moved = path.join(staging, id);
    try {
      moveFolder(target, moved);
      if (!inspect(moved, id).managed) {
        if (!stat(target)) fs.renameSync(moved, target);
        throw new Error("Changed installation");
      }
      fs.rmSync(moved, { recursive: true });
    } finally {
      fs.rmdirSync(staging);
    }
    return { message: `Uninstalled ${item.title}.` };
  } catch {
    return { error: "Could not safely remove this extension." };
  }
}

module.exports = { install, uninstall, installed, inspect, releaseIcon, receipt };
