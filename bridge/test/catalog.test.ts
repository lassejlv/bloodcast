import test from "node:test";
import * as bridge from "./bridge.ts";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { spawn } from "node:child_process";
import { store } from "./effects.ts";

test("installed calculators, converters and reference commands run offline", {
  timeout: 60000, skip: bridge.clipboard.skip,
}, async (t) => {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), "cuebar-catalog-"));
  const root = path.join(dir, "extensions");
  const state = path.join(dir, "state");
  const { clipboard } = bridge;
  for (const id of [
    "climbing-grade-converter", "code-review-emojis", "decimal-2-time", "dice-and-coin",
    "json-format", "list-randomizer", "percentage-calculator", "playback-duration-calculator",
    "reading-time", "strftime-cheatsheet", "thermo-convert", "tip-calculator",
  ]) {
    const result = store(root, { op: "install", id });
    assert.ok(result.items.some((item) => item.id === id && item.managed), `${id}: ${result.error}`);
  }
  const host = spawn(bridge.command, bridge.args(root, state), {
    env: { ...process.env, ...clipboard.env(dir) },
  });
  t.after(() => bridge.clean(dir, host));
  const lines = bridge.linesOf(host);
  async function send(command: { op: string; id?: string; [key: string]: unknown }, ready: (reply: bridge.Reply) => unknown = () => true) {
    host.stdin.write(`${JSON.stringify(command)}\n`);
    for (;;) {
      const line = await lines.next();
      assert.ok(!line.done, "Host exited early");
      const response = bridge.parse(line.value);
      assert.ok(!response.error, `${command.id ?? command.op}: ${response.error}`);
      if (ready(response)) return response;
    }
  }
  const exercised = new Set<string>();
  function run(id: string, args = {}, ready?: (reply: bridge.Reply) => unknown) {
    exercised.add(id);
    return send({ op: "run", id, args }, ready);
  }
  const search = (text: string) => send({ op: "search", text });
  const read = () => clipboard.read();
  const write = (text: string) => clipboard.write(text);
  async function copy(expected: string, index = 0, action = 0) {
    write("pending");
    await send({ op: "action", index, action }, (result) => result.done);
    assert.equal(read(), expected);
  }

  const catalog = await send({ op: "list" });
  for (const item of catalog.items) assert.ok(fs.existsSync(item.icon));

  await run("climbing-grade-converter/index");
  assert.equal((await search("V5 to font")).items[0].title, "V5 = Font 6c");
  assert.equal((await search("constructor")).items.length, 0);
  await search("7b+");
  await copy("Font 7b+ = V8/V9");

  await run("code-review-emojis/index");
  await search("question");
  await copy("❓");
  await run("strftime-cheatsheet/search-format-codes");
  await search("UTC offset");
  await copy("%z");

  const decimal = await run("decimal-2-time/dectime", { value: "1.5" });
  assert.equal(decimal.items[0].title, "01:30:00");
  assert.equal((await search("01:60")).items.length, 0);
  await search("02:15:00");
  await copy("2.25");

  assert.match((await run("dice-and-coin/toss-coin")).message, /^🪙 (Heads|Tails)!$/);
  assert.match((await run("dice-and-coin/throw-dice")).message, /^🎲 [1-6]$/);
  assert.equal(read(), "2.25");

  write('{"id":9007199254740993,"tags":["a,b","c"]}');
  await run("json-format/formatClipboard");
  assert.equal(read(), '{\n  "id": 9007199254740993,\n  "tags": ["a,b", "c"]\n}');
  write("{invalid:true}");
  assert.match((await run("json-format/formatClipboard")).message, /valid JSON/);
  assert.equal(read(), "{invalid:true}");

  await run("list-randomizer/index");
  await search("red, blue, green, blue");
  const shuffled = await send({ op: "action", index: 0, action: 1 });
  const colors = shuffled.items.map((item: bridge.Reply) => item.title);
  assert.deepEqual([...colors].sort(), ["blue", "blue", "green", "red"]);
  await copy(colors.join(", "));

  const zeros = await run("percentage-calculator/percentage-calculator", { value1: "0", value2: "0" });
  assert.deepEqual(zeros.items.map((item: bridge.Reply) => item.title), ["0.00", "0.00"]);
  const percentages = await run("percentage-calculator/percentage-calculator", { value1: "20", value2: "80" });
  assert.equal(percentages.items[5].title, "300.00% increase");
  await copy("20% of 80: 16.00", 0, 1);

  const playback = "playback-duration-calculator/quick-calculate-duration";
  assert.equal((await run(playback, { duration: "01:30", playbackSpeed: "0" })).items.length, 0);
  const slower = await run(playback, { duration: "01:30", playbackSpeed: "0.5" });
  assert.equal(slower.items[1].subtitle, "Extra time");
  assert.equal(slower.items[1].title, "00:01:30");
  await run(playback, { duration: "01:30:00", playbackSpeed: "1.5x" });
  await copy("01:00:00");

  write("sampletext\n".repeat(201));
  const reading = await run("reading-time/clipboard-reading-time", {}, (result) => result.items.length);
  assert.equal(reading.items[0].title, "1 min 1 sec read");
  assert.ok(!JSON.stringify(reading).includes("sampletext"));
  await copy("201", 1);

  await run("thermo-convert/convert");
  assert.equal((await search("0 C")).items[0].title, "32.00 °F");
  assert.equal((await search("32x")).items.length, 0);
  await search("212°F");
  await copy("100.00 °C");

  const tip = "tip-calculator/calculate-tip";
  assert.equal((await run(tip, { bill: "90", tip: "15", people: "0" })).items.length, 0);
  const split = await run(tip, { bill: "90", tip: "15", people: "3" });
  assert.equal(split.items[1].title, "4.50");
  await copy("34.50");

  assert.deepEqual(exercised, new Set(catalog.items.map((item: bridge.Reply) => item.id)));
});
