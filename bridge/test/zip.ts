import { crc32, deflateRawSync } from "node:zlib";

export type ZipEntry = readonly [file: string, content: string | Buffer, mode?: number];

/** An archive the way Raycast serves them. */
export function zip(entries: ReadonlyArray<ZipEntry>) {
  const files: Buffer[] = [];
  const table: Buffer[] = [];
  let offset = 0;
  for (const [file, content, mode = 0o100644] of entries) {
    const name = Buffer.from(file);
    const bytes = typeof content === "string" ? Buffer.from(content) : content;
    const compressed = deflateRawSync(bytes);
    const header = Buffer.alloc(30);
    header.writeUInt32LE(0x04034b50);
    header.writeUInt16LE(20, 4);
    header.writeUInt16LE(8, 8);
    header.writeUInt32LE(crc32(bytes), 14);
    header.writeUInt32LE(compressed.length, 18);
    header.writeUInt32LE(bytes.length, 22);
    header.writeUInt16LE(name.length, 26);
    const record = Buffer.alloc(46);
    record.writeUInt32LE(0x02014b50);
    record.writeUInt16LE(0x314, 4);
    header.copy(record, 6, 4);
    record.writeUInt32LE(mode * 65536, 38);
    record.writeUInt32LE(offset, 42);
    files.push(header, name, compressed);
    table.push(record, name);
    offset += header.length + name.length + compressed.length;
  }
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50);
  end.writeUInt16LE(entries.length, 8);
  end.writeUInt16LE(entries.length, 10);
  end.writeUInt32LE(Buffer.concat(table).length, 12);
  end.writeUInt32LE(offset, 16);
  return Buffer.concat([...files, ...table, end]);
}

/** Bun's `fetch` also has a `preconnect`, which nothing here uses. */
export const mocked = (answer: () => Promise<Response>) => Object.assign(answer, { preconnect() {} });
