const { renamed } = require("./renamed.cjs");

function openEntry(account, service = "Cuebar Extensions") {
  const { Entry } = require("@napi-rs/keyring");
  if (process.platform === "win32") return splitEntry((part) => new Entry(service, part), account);
  return new Entry(service, account, { linux: { store: "secret-service" } });
}

const openSaved = (account, connect) => renamed(connect(account), [connect(account, "Bloodcast Extensions")], "Password");

// Windows keeps at most 2560 bytes per credential, and sign-in tokens are often longer.
// Longer values are spread over numbered credentials, and the main one says how many there are.
const partBytes = 2400;
// The marker is part of what's stored, so it keeps the app's old name.
const marker = "bloodcast-parts:";

function splitEntry(open, account) {
  const entry = open(account);
  const part = (i) => open(`${account}:part${i}`);
  const read = () => {
    const bytes = entry.getSecret();
    return bytes ? Buffer.from(bytes) : undefined;
  };
  const parts = (bytes) => bytes?.subarray(0, marker.length).toString() === marker ? Number(bytes.subarray(marker.length).toString()) : 0;
  const erase = (from, to) => { for (let i = from; i < to; i++) part(i).deleteCredential(); };
  return {
    getPassword() {
      const bytes = read();
      if (!bytes) return null;
      const count = parts(bytes);
      if (!count) return bytes.toString();
      return Buffer.concat(Array.from({ length: count }, (_, i) => Buffer.from(part(i).getSecret()))).toString();
    },
    setPassword(value) {
      const old = parts(read());
      const bytes = Buffer.from(value);
      const count = bytes.length > partBytes ? Math.ceil(bytes.length / partBytes) : 0;
      for (let i = 0; i < count; i++) part(i).setSecret(bytes.subarray(i * partBytes, (i + 1) * partBytes));
      entry.setSecret(count ? Buffer.from(marker + count) : bytes);
      erase(count, old);
    },
    deleteCredential() {
      erase(0, parts(read()));
      return entry.deleteCredential();
    },
  };
}

// Sign-ins of one extension, kept in the system keyring. Without a keyring they last for one run.
function tokenStore(account, connect = openEntry) {
  let entry;
  let saved = {};
  if (account) {
    try {
      entry = openSaved(account, connect);
      const value = JSON.parse(entry.getPassword() ?? "{}");
      if (value && typeof value === "object" && !Array.isArray(value)) saved = value;
    } catch {}
  }
  const tokens = new Map(Object.entries(saved));
  function save() {
    try {
      if (tokens.size) entry?.setPassword(JSON.stringify(Object.fromEntries(tokens)));
      else entry?.deleteCredential();
    } catch {}
  }
  return {
    get: (id) => tokens.get(id),
    set(id, value) { tokens.set(id, value); save(); },
    delete(id) { if (tokens.delete(id)) save(); },
    entries: () => [...tokens],
  };
}

// Password preferences. Saving fails loudly, because there is no plain text fallback.
function secretStore(account, connect = openEntry) {
  let known = account ? undefined : {};
  const entry = () => openSaved(`${account}:preferences`, connect);
  return {
    load() {
      if (known) return known;
      try {
        const value = JSON.parse(entry().getPassword() ?? "{}");
        known = value && typeof value === "object" && !Array.isArray(value) ? value : {};
      } catch {
        known = {};
      }
      return known;
    },
    save(values) {
      try {
        if (!account) {}
        else if (Object.keys(values).length) entry().setPassword(JSON.stringify(values));
        else entry().deleteCredential();
      } catch {
        throw new Error("Couldn’t save to the system keyring. Unlock it and try again.");
      }
      known = values;
    },
  };
}

async function revoke({ revocationEndpoint, clientId, refreshToken, accessToken }) {
  if (!revocationEndpoint || !clientId) return;
  const url = new URL(revocationEndpoint);
  if (url.protocol !== "https:" || url.username || url.password || url.hash) return;
  await fetch(url, {
    method: "POST", redirect: "error", signal: AbortSignal.timeout(10_000),
    body: new URLSearchParams({
      token: refreshToken ?? accessToken, token_type_hint: refreshToken ? "refresh_token" : "access_token", client_id: clientId,
    }),
  });
}

module.exports = { revoke, secretStore, splitEntry, tokenStore };
