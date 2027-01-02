if (process.argv[2] === "worker") {
  // The host sends the job right away, which can be before the code that reads it has loaded.
  const early: unknown[] = [];
  const keep = (message: unknown) => { early.push(message); };
  process.on("message", keep);
  const { work } = await import("./src/worker.ts");
  process.off("message", keep);
  work(early);
} else {
  await import("./src/host.ts");
}

export {};
