const crypto = require("node:crypto");
const fs = require("node:fs");
const path = require("node:path");
const { renamed } = require("./renamed.cjs");

const maxBytes = 32 * 1024 * 1024;
const version = Buffer.from("BCH1");
const ivBytes = 12;
const tagBytes = 16;
const headerBytes = version.length + ivBytes + tagBytes;

function openEntry(account, service = "Cuebar Clipboard") {
  const { Entry } = require("@napi-rs/keyring");
  return new Entry(service, account, { linux: { store: "secret-service" } });
}

const accountOf = (file) => crypto.createHash("sha256").update(file).digest("hex");

// The account is the path of the file, and the app moves ~/.bloodcast to ~/.cuebar.
function openKey(file, connect) {
  const folder = path.dirname(path.dirname(file));
  const earlier = [connect(accountOf(file), "Bloodcast Clipboard")];
  if (path.basename(folder) === ".cuebar") {
    const account = accountOf(path.join(path.dirname(folder), ".bloodcast", path.relative(folder, file)));
    earlier.push(connect(account, "Bloodcast Clipboard"), connect(account));
  }
  return renamed(connect(accountOf(file)), earlier, "Secret");
}

function save(file, key, payload) {
  const iv = crypto.randomBytes(ivBytes);
  const cipher = crypto.createCipheriv("aes-256-gcm", key, iv);
  cipher.setAAD(version);
  const ciphertext = cipher.update(payload, "utf8");
  const end = cipher.final();
  const data = Buffer.concat([version, iv, cipher.getAuthTag(), ciphertext, end]);
  const tmp = `${file}.tmp`;
  fs.rmSync(tmp, { force: true });
  try {
    fs.writeFileSync(tmp, data, { flag: "wx", mode: 0o600, flush: true });
    fs.renameSync(tmp, file);
  } finally {
    fs.rmSync(tmp, { force: true });
  }
}

function load(file, key) {
  const data = fs.readFileSync(file);
  if (!data.subarray(0, version.length).equals(version)) throw new Error();
  const iv = data.subarray(version.length, version.length + ivBytes);
  const tag = data.subarray(version.length + ivBytes, headerBytes);
  const decipher = crypto.createDecipheriv("aes-256-gcm", key, iv, { authTagLength: tagBytes });
  decipher.setAAD(version);
  decipher.setAuthTag(tag);
  const plaintext = decipher.update(data.subarray(headerBytes));
  decipher.final();
  return plaintext.toString("utf8");
}

function vault(stateDir, request, connect = openEntry) {
  const op = request?.op;
  if (!["vault-load", "vault-save", "vault-clear"].includes(op)) {
    return { error: "Unknown clipboard history operation." };
  }
  if (op === "vault-save" && (typeof request.payload !== "string" || !request.payload.isWellFormed()
    || Buffer.byteLength(request.payload) > maxBytes)) {
    return { error: "Clipboard history must be UTF-8 text up to 32 MiB." };
  }

  let key;
  let error = "Couldn’t access the clipboard history file.";
  try {
    const file = path.resolve(stateDir, "clipboard.vault");
    if (op === "vault-clear") {
      fs.rmSync(file, { force: true });
      fs.rmSync(`${file}.tmp`, { force: true });
      error = "Couldn’t remove the clipboard history key. Unlock the system keyring and try again.";
      openKey(file, connect).deleteCredential();
      return {};
    }

    const stat = fs.lstatSync(file, { throwIfNoEntry: false });
    if (!stat && op === "vault-load") return {};
    if (stat && (!stat.isFile() || stat.size < headerBytes || stat.size > headerBytes + maxBytes)) {
      return { error: "Invalid clipboard history file." };
    }
    if (!stat) fs.mkdirSync(stateDir, { recursive: true, mode: 0o700 });

    error = "Couldn’t access the system keyring. Make sure it’s available and unlocked.";
    const entry = openKey(file, connect);
    const secret = entry.getSecret();
    if (secret === null && !stat) {
      key = crypto.randomBytes(32);
      entry.setSecret(key);
    } else {
      if (secret?.length !== 32) return { error: "The clipboard history key is missing or invalid." };
      key = Buffer.from(secret);
      secret.fill(0);
    }

    if (op === "vault-load") {
      error = "Couldn’t decrypt clipboard history.";
      return { payload: load(file, key) };
    }
    error = "Couldn’t save encrypted clipboard history.";
    save(file, key, request.payload);
    return {};
  } catch {
    return { error };
  } finally {
    key?.fill(0);
  }
}

module.exports = { vault };
