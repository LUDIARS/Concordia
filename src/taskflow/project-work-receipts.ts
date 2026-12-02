import { createHash, randomUUID } from "node:crypto";
import { mkdir, readFile, rename, rm, writeFile } from "node:fs/promises";
import { join } from "node:path";
import { z } from "zod";
import type { WorkReceipt } from "./project-work-delivery.js";

const receiptSchema = z.object({
  destination: z.string().min(1),
  revision: z.number().int().nonnegative(),
  delivered: z.boolean(),
});

export class WorkReceiptFile {
  private readonly directory: string;
  private readonly file: string;

  constructor(configPath: string, private readonly source: string) {
    this.directory = configPath + ".receipts";
    this.file = join(this.directory, createHash("sha256").update(source).digest("hex"));
  }

  async read(): Promise<WorkReceipt | "legacy" | null> {
    try {
      const record = await readFile(this.file, "utf8");
      return record === this.source ? "legacy" : receiptSchema.parse(JSON.parse(record));
    } catch (error) {
      if ((error as NodeJS.ErrnoException).code === "ENOENT") return null;
      throw error;
    }
  }

  async reserve(receipt: WorkReceipt): Promise<void> {
    await mkdir(this.directory, { recursive: true });
    await writeFile(this.file, JSON.stringify(receipt), { flag: "wx", mode: 0o600 });
  }

  async replace(receipt: WorkReceipt): Promise<void> {
    const temporary = this.file + "." + randomUUID() + ".tmp";
    try {
      await writeFile(temporary, JSON.stringify(receipt), { flag: "wx", mode: 0o600 });
      await rename(temporary, this.file);
    } finally {
      await rm(temporary, { force: true });
    }
  }
}
