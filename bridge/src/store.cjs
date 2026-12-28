const fs = require("node:fs");
const path = require("node:path");
const { createHash } = require("node:crypto");
const { moveFolder } = require("./folders.cjs");
const checksums = require("../store/checksums.json");

const revision = "5a64524918e1af26a582bb33d608cf535dd84329";
const receipt = ".bloodcast-install";
const ids = Object.keys(checksums);
const stat = (file) => fs.lstatSync(file, { throwIfNoEntry: false });

function validateRoot(root) {
  let dir = path.parse(root).root;
  for (const name of root.slice(dir.length).split(path.sep)) {
    dir = path.join(dir, name);
    const info = stat(dir);
    if (!info) break;
    if (process.platform === "darwin" && ["/tmp", "/var"].includes(dir) && fs.realpathSync(dir) === `/private${dir}`) continue;
    if (!info.isDirectory()) throw new Error("Unsafe extension directory");
  }
}

function readFile(file) {
  const info = fs.lstatSync(file);
  if (!info.isFile() || info.nlink !== 1 || info.size > 1024 * 1024) throw new Error("Unexpected file");
  const fd = fs.openSync(file, fs.constants.O_RDONLY | fs.constants.O_NOFOLLOW);
  try {
    return fs.readFileSync(fd);
  } finally {
    fs.closeSync(fd);
  }
}

function marker(dir, id) {
  const { dev, ino } = fs.lstatSync(dir, { bigint: true });
  return `${id}:${revision}:${dev}:${ino}\n`;
}

function snapshot(dir, id, installed) {
  const expected = checksums[id];
  const files = new Map();
  function visit(relative) {
    const folder = path.join(dir, relative);
    if (!fs.lstatSync(folder).isDirectory()) throw new Error("Not a directory");
    if (!relative && installed && readFile(path.join(folder, receipt)).toString() !== marker(dir, id)) {
      throw new Error("Not managed");
    }
    for (const name of fs.readdirSync(folder)) {
      const file = relative + name;
      if (installed && file === receipt) continue;
      if (Object.keys(expected).some((key) => key.startsWith(`${file}/`))) {
        visit(`${file}/`);
        continue;
      }
      if (!Object.hasOwn(expected, file)) throw new Error("Unexpected file");
      const data = readFile(path.join(dir, file));
      if (createHash("sha256").update(data).digest("hex") !== expected[file]) throw new Error("File changed");
      files.set(file, data);
    }
  }
  visit("");
  if (files.size !== Object.keys(expected).length) throw new Error("Missing files");
  return files;
}

function managed(dir, id) {
  try {
    snapshot(dir, id, true);
    return true;
  } catch {
    return false;
  }
}

function list(root, bundled) {
  if (!fs.lstatSync(bundled).isDirectory()) throw new Error("Missing extension catalog");
  return ids.map((id) => {
    const source = path.join(bundled, id);
    const manifest = JSON.parse(snapshot(source, id, false).get("package.json"));
    const dir = path.join(root, id);
    const installed = Boolean(stat(dir));
    return {
      id, title: manifest.title, subtitle: manifest.description,
      author: manifest.author, icon: path.join(source, "assets", manifest.icon),
      source: `https://github.com/raycast/extensions/tree/${revision}/extensions/${id}`,
      commands: manifest.commands.map((command) => command.title),
      installed, managed: installed && managed(dir, id),
    };
  });
}

function install(root, id, bundled) {
  const files = snapshot(path.join(bundled, id), id, false);
  fs.mkdirSync(root, { recursive: true, mode: 0o700 });
  const staging = fs.mkdtempSync(path.join(root, ".install-"));
  const target = path.join(root, id);
  try {
    for (const [name, data] of files) {
      const file = path.join(staging, name);
      fs.mkdirSync(path.dirname(file), { recursive: true, mode: 0o700 });
      fs.writeFileSync(file, data, { flag: "wx", mode: 0o600 });
    }
    fs.writeFileSync(path.join(staging, receipt), marker(staging, id), { flag: "wx", mode: 0o600 });
    if (stat(target)) throw new Error("Destination occupied");
    fs.renameSync(staging, target);
  } catch (error) {
    fs.rmSync(staging, { recursive: true, force: true });
    throw error;
  }
}

function uninstall(root, id) {
  const target = path.join(root, id);
  const staging = fs.mkdtempSync(path.join(root, ".remove-"));
  const moved = path.join(staging, id);
  try {
    moveFolder(target, moved);
    if (!managed(moved, id)) {
      if (!stat(target)) fs.renameSync(moved, target);
      throw new Error("Extension changed");
    }
    fs.rmSync(moved, { recursive: true });
  } finally {
    fs.rmdirSync(staging);
  }
}

function store(root, request, bundled = path.join(__dirname, "../store")) {
  let items = [];
  try {
    root = path.resolve(root);
    validateRoot(root);
    items = list(root, bundled);
    if (request?.op === "store") return { items };
    const item = items.find(({ id }) => id === request?.id);
    if (!item) return { items, error: "Unknown store extension." };
    if (request.op === "install") {
      if (item.installed) return { items, error: "An extension or file already occupies this folder." };
      install(root, item.id, bundled);
      return { items: list(root, bundled), message: `Installed ${item.title}.` };
    }
    if (request.op === "uninstall") {
      if (!item.managed) return { items, error: "Only unmodified store installations can be removed." };
      uninstall(root, item.id);
      return { items: list(root, bundled), message: `Uninstalled ${item.title}.` };
    }
    return { items, error: "Unknown store operation." };
  } catch {
    return { items, error: "Check the extension directory and bundled store files." };
  }
}

module.exports = { store };
