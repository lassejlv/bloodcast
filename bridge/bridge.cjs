if (process.argv[2] === "worker") require("./src/worker.cjs");
else require("./src/host.cjs");
