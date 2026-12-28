const { execFile } = require("node:child_process");

const maxBytes = 4 * 1024 * 1024;
const pngHeader = Buffer.from("89504e470d0a1a0a0000000d49484452", "hex");

async function ocr(request, run = execFile) {
  const encoded = request?.png;
  if (typeof encoded !== "string" || encoded.length > Math.ceil(maxBytes / 3) * 4) {
    return { error: "Choose a PNG image up to 4 MiB." };
  }
  const png = Buffer.from(encoded, "base64");
  if (png.length < 45 || png.length > maxBytes || png.toString("base64") !== encoded
    || !png.subarray(0, pngHeader.length).equals(pngHeader)) {
    return { error: "Choose a PNG image up to 4 MiB." };
  }
  const width = png.readUInt32BE(16);
  const height = png.readUInt32BE(20);
  if (!width || !height || width > 32767 || height > 32767 || width * height > 32 * 1024 * 1024) {
    return { error: "Choose a smaller image for text recognition." };
  }

  return new Promise((resolve) => {
    const options = { timeout: 15000, killSignal: "SIGKILL", maxBuffer: 256 * 1024, windowsHide: true };
    const child = run("tesseract", ["stdin", "stdout"], options, (error, stdout) => {
      if (error?.code === "ENOENT") return resolve({ error: "Install Tesseract to read text from images." });
      if (error?.code === "ERR_CHILD_PROCESS_STDIO_MAXBUFFER") {
        return resolve({ error: "Too much text in this image. Try a smaller selection." });
      }
      if (error) return resolve({ error: "Couldn’t read text from this image." });
      const text = stdout.trim();
      resolve(text ? { text } : { error: "No text found in this image." });
    });
    child.stdin.on("error", () => child.kill("SIGKILL"));
    child.stdin.end(png);
  }).catch(() => ({ error: "Couldn’t start Tesseract." }));
}

module.exports = { ocr };
