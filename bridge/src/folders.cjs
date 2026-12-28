const fs = require("node:fs");

// Windows keeps a folder in place while a command that just stopped is still leaving it.
function moveFolder(from, to) {
  for (let left = process.platform === "win32" ? 40 : 0; ; left--) {
    try {
      return fs.renameSync(from, to);
    } catch (error) {
      if (!left || !["EBUSY", "EPERM", "EACCES"].includes(error.code)) throw error;
      Bun.sleepSync(50);
    }
  }
}

module.exports = { moveFolder };
