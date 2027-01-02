import * as Effect from "effect/Effect";
import { Processes } from "./processes.ts";

const maxBytes = 4 * 1024 * 1024;
const pngHeader = Buffer.from("89504e470d0a1a0a0000000d49484452", "hex");

export type Recognized = { readonly text: string } | { readonly error: string };

/** The image, or why Tesseract shouldn't see it. */
function decode(encoded: unknown): Buffer | string {
  const wrong = "Choose a PNG image up to 4 MiB.";
  if (typeof encoded !== "string" || encoded.length > Math.ceil(maxBytes / 3) * 4) return wrong;
  const png = Buffer.from(encoded, "base64");
  if (png.length < 45 || png.length > maxBytes || png.toString("base64") !== encoded
    || !png.subarray(0, pngHeader.length).equals(pngHeader)) return wrong;
  const width = png.readUInt32BE(16);
  const height = png.readUInt32BE(20);
  if (!width || !height || width > 32767 || height > 32767 || width * height > 32 * 1024 * 1024) {
    return "Choose a smaller image for text recognition.";
  }
  return png;
}

const unreadable: Recognized = { error: "Couldn’t read text from this image." };

/** Reads the text in a base64 PNG with Tesseract. The image only goes through stdin. */
export const ocr = Effect.fn("Ocr.read")(function* (encoded: unknown) {
  const png = decode(encoded);
  if (typeof png === "string") return { error: png } satisfies Recognized;
  const processes = yield* Processes;
  return yield* processes.run("tesseract", ["stdin", "stdout"], {
    input: png, output: true, limit: 256 * 1024, timeout: 15_000, signal: "SIGKILL",
  }).pipe(Effect.match({
    onSuccess: ({ code, output, cutShort }): Recognized => {
      if (code !== 0 || cutShort) return unreadable;
      const text = output.trim();
      return text ? { text } : { error: "No text found in this image." };
    },
    onFailure: ({ reason }): Recognized => {
      switch (reason) {
        case "missing": return { error: "Install Tesseract to read text from images." };
        case "refused": return { error: "Couldn’t start Tesseract." };
        case "too-much-output": return { error: "Too much text in this image. Try a smaller selection." };
        default: return unreadable;
      }
    },
  }));
});
