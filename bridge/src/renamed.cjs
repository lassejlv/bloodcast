// Cuebar was called Bloodcast up to version 0.5. What that kept in the system keyring moves to the new name the first
// time it's read. The old copy goes only once the new one is saved.
function renamed(entry, earlier, kind) {
  const [get, set] = [`get${kind}`, `set${kind}`];
  return {
    [get]() {
      const value = entry[get]();
      if (value != null) return value;
      for (const old of earlier) {
        const kept = old[get]();
        if (kept == null) continue;
        try {
          entry[set](typeof kept === "string" ? kept : Uint8Array.from(kept));
          old.deleteCredential();
        } catch {}
        return kept;
      }
      return value;
    },
    [set]: (value) => entry[set](value),
    deleteCredential() {
      for (const old of earlier) old.deleteCredential();
      return entry.deleteCredential();
    },
  };
}

module.exports = { renamed };
