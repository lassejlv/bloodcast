import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import test from "node:test";
import * as Context from "effect/Context";
import * as Effect from "effect/Effect";
import { type RunOptions, Processes } from "../src/processes.ts";
import { ocr as read } from "../src/ocr.ts";
import { boundary, services } from "./effects.ts";

const live = Context.get(services, Processes);
const ocr = ({ png }: { png: unknown }, run: typeof live.run = live.run): Promise<{ text?: string; error?: string }> =>
  boundary.promise(read(png).pipe(Effect.provideService(Processes, Processes.of({ run }))));

const png = "iVBORw0KGgoAAAANSUhEUgAAAPAAAAA8AQAAAABwBArwAAABL0lEQVR42u2UQU7DMBREn9uKZlEpuUF6kApypJ6AesG9SAsSLHuEhBM4CAlXSjMsgrANUnZISDQrJ8/znZlv24ipZ8YF/yY2YdhWdBkAUg055J7cQimhgaWskaSg9ngATjDQg2xS3O1C8fKWpavH4vI75dJeT3KS/Fb9rtG9v5EU8IPe5STJ6Swn9WWy9iNZsJPZcdm/EWoff/YwrBN8ncjsOD1gVRF14CtgMb52ptwfEvmpUKIuYnkL87T4imPABzhHHcvVzGsf/9nYscj3JljTAlZNiuc2jDN+tiQ4Hwow7htehwTXk5n7ahI7O4nb6YYeAKW45iVKBUuR4CN1nEo9pOpX3X3ZzuD5LdoOnSk0yz47OaMz9lRUibqiSLaLSc/YhibG2ysAc7lT/xX+AL49jEfEaqyrAAAAAElFTkSuQmCC";

test("invalid, oversized and excessive-pixel images never reach the executable", async () => {
  const large = Buffer.from(png, "base64");
  large.writeUInt32BE(32000, 16);
  large.writeUInt32BE(32000, 20);
  const oversized = Buffer.alloc(4 * 1024 * 1024 + 1);
  Buffer.from(png, "base64").copy(oversized);
  let starts = 0;
  for (const value of [null, "junk", `${png}!`, large.toString("base64"), oversized.toString("base64")]) {
    const result = await ocr({ png: value }, (...call) => { starts++; return live.run(...call); });
    assert.ok(result.error);
  }
  assert.equal(starts, 0);
});

test("only stdin carries the image and recognition preserves multiline text", async () => {
  const result = await ocr({ png }, (name, args, options: RunOptions) => {
    assert.equal(name, "tesseract");
    assert.deepEqual(args, ["stdin", "stdout"]);
    assert.ok(options.timeout > 0);
    const script = `if (require("node:fs").readFileSync(0).length !== ${Buffer.from(png, "base64").length}) process.exit(1);
      process.stdout.write("line one\\nline two\\n");`;
    return live.run(process.execPath, ["-e", script], options);
  });
  assert.deepEqual(result, { text: "line one\nline two" });
});

test("recognition errors and oversized output never reveal partial results or diagnostics", async () => {
  for (const script of [
    'console.error("private"); console.log("private"); process.exitCode = 1;',
    'process.stdout.write("private".repeat(100000));',
  ]) {
    const result = await ocr({ png }, (_, __, options) => live.run(process.execPath, ["-e", script], options));
    assert.ok(result.error && !result.error.includes("private"));
    assert.equal(result.text, undefined);
  }
});

test("local Tesseract recognizes a synthetic PNG", async (t) => {
  const languages = spawnSync("tesseract", ["--list-langs"], { encoding: "utf8", timeout: 5000, windowsHide: true });
  if (!/^eng\s*$/m.test(languages.stdout)) return t.skip("Install Tesseract with English data.");
  assert.deepEqual(await ocr({ png }), { text: "TEST 123" });
});
