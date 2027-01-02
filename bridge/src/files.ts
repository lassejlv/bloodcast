import { Database } from "bun:sqlite";
import fs from "node:fs";
import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import * as Layer from "effect/Layer";
import * as Schema from "effect/Schema";

export class FileError extends Schema.TaggedError<FileError>()("FileError", {
  operation: Schema.String,
  path: Schema.String,
  cause: Schema.Defect(),
}) {
  get code(): unknown {
    return this.cause instanceof Error && "code" in this.cause ? this.cause.code : undefined;
  }
}

export interface WriteOptions {
  /** Fails when the file exists already. */
  readonly fresh?: boolean;
  /** Waits until the data is on the disk. */
  readonly flush?: boolean;
}

/** Where a folder is on the disk. Receipts hold these numbers, so they stay exact. */
export interface Identity {
  readonly dev: bigint;
  readonly ino: bigint;
  readonly folder: boolean;
}

/**
 * The file operations the bridge needs. Effect's own FileSystem is asynchronous and leaves out what the install checks
 * depend on: opening without following links, comparing an open file with its path, and exact inode numbers.
 * These run at once, so nothing else in the bridge happens between a check and the step it guards.
 */
export class Files extends Context.Service<Files, {
  /** What is at a path after following links, or nothing. */
  readonly stat: (file: string) => Effect.Effect<fs.Stats | undefined, FileError>;
  /** What is at a path without following links, or nothing. */
  readonly lstat: (file: string) => Effect.Effect<fs.Stats | undefined, FileError>;
  readonly identity: (dir: string) => Effect.Effect<Identity, FileError>;
  readonly realpath: (file: string) => Effect.Effect<string, FileError>;
  readonly entries: (dir: string) => Effect.Effect<ReadonlyArray<fs.Dirent>, FileError>;
  readonly names: (dir: string) => Effect.Effect<ReadonlyArray<string>, FileError>;
  readonly read: (file: string) => Effect.Effect<Buffer, FileError>;
  readonly readText: (file: string) => Effect.Effect<string, FileError>;
  /** Reads a regular file with a single link, and refuses one that is swapped or grows past the limit meanwhile. */
  readonly readOwned: (file: string, limit: number) => Effect.Effect<Buffer, FileError>;
  // Files and folders made here are private to the user.
  readonly write: (file: string, data: string | Uint8Array, options?: WriteOptions) => Effect.Effect<void, FileError>;
  /** Lets a file start as a program. */
  readonly allowRunning: (file: string) => Effect.Effect<void, FileError>;
  /** Makes a folder and the ones above it. */
  readonly makeFolder: (dir: string) => Effect.Effect<void, FileError>;
  /** Makes one folder, and fails when it exists already. */
  readonly makeFreshFolder: (dir: string) => Effect.Effect<void, FileError>;
  readonly makeStaging: (prefix: string) => Effect.Effect<string, FileError>;
  readonly rename: (from: string, to: string) => Effect.Effect<void, FileError>;
  /** Puts a file in the place of another one. Windows refuses for a moment while another process reads that one. */
  readonly replace: (from: string, to: string) => Effect.Effect<void, FileError>;
  /** Renames a folder. Windows keeps one in place while a command that just stopped is still leaving it. */
  readonly moveFolder: (from: string, to: string) => Effect.Effect<void, FileError>;
  /** Removes a file. A missing one is fine. */
  readonly remove: (file: string) => Effect.Effect<void, FileError>;
  /** Removes a folder and everything in it. A missing one is fine. */
  readonly removeFolder: (dir: string) => Effect.Effect<void, FileError>;
  readonly removeEmptyFolder: (dir: string) => Effect.Effect<void, FileError>;
  /** Runs a step that no other process runs at the same time with the same lock file. */
  readonly alone: <A, E, R>(lock: string, step: Effect.Effect<A, E, R>) => Effect.Effect<A, E | FileError, R>;
}>()("@cuebar/Files") {
  static readonly layer = Layer.sync(Files, () => {
    const attempt = <A>(operation: string, file: string, run: () => A) =>
      Effect.try({ try: run, catch: (cause) => new FileError({ operation, path: file, cause }) });

    const readOwned = (file: string, limit: number) => {
      const refuse = (reason: string) => new FileError({ operation: "readOwned", path: file, cause: new Error(reason) });
      return Effect.gen(function* () {
        const info = yield* attempt("readOwned", file, () => fs.lstatSync(file));
        if (!info.isFile() || info.nlink !== 1 || info.size > limit) return yield* refuse("Unexpected file");
        return yield* Effect.acquireUseRelease(
          attempt("readOwned", file, () => fs.openSync(file, fs.constants.O_RDONLY | (fs.constants.O_NOFOLLOW ?? 0))),
          (fd) => Effect.gen(function* () {
            const actual = yield* attempt("readOwned", file, () => fs.fstatSync(fd));
            if (info.dev !== actual.dev || info.ino !== actual.ino || actual.size > limit) return yield* refuse("File changed");
            return yield* attempt("readOwned", file, () => fs.readFileSync(fd));
          }),
          (fd) => Effect.sync(() => fs.closeSync(fd)),
        );
      });
    };
    const rename = (from: string, to: string) => attempt("rename", from, () => fs.renameSync(from, to));
    // These wait in place instead of through a schedule, because uninstalling is one uninterrupted step and a cache answers at once.
    const patiently = (operation: string, pause: number) => (from: string, to: string) => attempt(operation, from, () => {
      for (let left = process.platform === "win32" ? 2000 / pause : 0; ; left--) {
        try {
          return fs.renameSync(from, to);
        } catch (error) {
          const code = error instanceof Error && "code" in error ? String(error.code) : "";
          if (!left || !["EBUSY", "EPERM", "EACCES"].includes(code)) throw error;
          Bun.sleepSync(pause);
        }
      }
    });

    // SQLite locks the file through the system, which lets go even when a process is killed halfway. Nothing is stored in it.
    const locks = new Map<string, Database>();
    const openLock = (file: string) => {
      const known = locks.get(file);
      if (known) return known;
      const database = new Database(file, { create: true });
      database.run("PRAGMA busy_timeout = 5000");
      locks.set(file, database);
      return database;
    };

    return Files.of({
      alone: (lock, step) => Effect.acquireUseRelease(
        attempt("alone", lock, () => {
          const database = openLock(lock);
          database.run("BEGIN IMMEDIATE");
          return database;
        }),
        () => step,
        (database) => Effect.sync(() => { database.run("ROLLBACK"); }),
      ),
      stat: (file) => attempt("stat", file, () => fs.statSync(file, { throwIfNoEntry: false })),
      lstat: (file) => attempt("lstat", file, () => fs.lstatSync(file, { throwIfNoEntry: false })),
      identity: (dir) => attempt("identity", dir, () => {
        const info = fs.lstatSync(dir, { bigint: true });
        return { dev: info.dev, ino: info.ino, folder: info.isDirectory() };
      }),
      realpath: (file) => attempt("realpath", file, () => fs.realpathSync(file)),
      entries: (dir) => attempt("entries", dir, () => fs.readdirSync(dir, { withFileTypes: true })),
      names: (dir) => attempt("names", dir, () => fs.readdirSync(dir)),
      read: (file) => attempt("read", file, () => fs.readFileSync(file)),
      readText: (file) => attempt("readText", file, () => fs.readFileSync(file, "utf8")),
      readOwned,
      write: (file, data, { fresh = false, flush = false } = {}) => attempt("write", file, () =>
        fs.writeFileSync(file, data, { mode: 0o600, flag: fresh ? "wx" : "w", flush })),
      allowRunning: (file) => attempt("allowRunning", file, () => fs.chmodSync(file, 0o700)),
      makeFolder: (dir) => attempt("makeFolder", dir, () => { fs.mkdirSync(dir, { recursive: true, mode: 0o700 }); }),
      makeFreshFolder: (dir) => attempt("makeFreshFolder", dir, () => fs.mkdirSync(dir, { mode: 0o700 })),
      makeStaging: (prefix) => attempt("makeStaging", prefix, () => fs.mkdtempSync(prefix)),
      rename,
      replace: patiently("replace", 5),
      moveFolder: patiently("moveFolder", 50),
      remove: (file) => attempt("remove", file, () => fs.rmSync(file, { force: true })),
      removeFolder: (dir) => attempt("removeFolder", dir, () => fs.rmSync(dir, { recursive: true, force: true })),
      removeEmptyFolder: (dir) => attempt("removeEmptyFolder", dir, () => fs.rmdirSync(dir)),
    });
  });
}
