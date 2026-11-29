import { mkdtemp, open, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { extname, join } from "node:path";
import type { TeamAttachmentFetcher } from "../shared/team-discussion-attachments.js";
import { MAX_DISCUSSION_IMAGE_BYTES } from "./evidence-policy.js";
import type { EvaluationEvidencePorts, EvaluationImage, ImageRead } from "./evaluation-evidence.js";

const mediaTypes: Readonly<Record<string, EvaluationImage["mediaType"]>> = {
  ".jpg": "image/jpeg", ".png": "image/png", ".gif": "image/gif", ".webp": "image/webp",
};

export function readDiscordEvaluationImages(fetcher: TeamAttachmentFetcher): NonNullable<EvaluationEvidencePorts["readImages"]> {
  return async (scope, postId, ids, ownerSignal) => {
    const signal = AbortSignal.any([ownerSignal, AbortSignal.timeout(25_000)]);
    const images = new Map<string, ImageRead>();
    let inboxRoot: string | undefined;
    try {
      ownerSignal.throwIfAborted();
      inboxRoot = await mkdtemp(join(tmpdir(), "cc-discussion-images-"));
      const result = await fetcher.fetch({ ...scope, messageId: postId, imageIds: ids, inboxRoot, signal });
      ownerSignal.throwIfAborted();
      if (!result.ok) return unreadable(ids, result.error === "store_failed" ? result.detail : "Discord の画像を取得できませんでした");
      for (const attachment of result.attachments) {
        if (!attachment.id || attachment.kind !== "image" || !ids.includes(attachment.id)) continue;
        images.set(attachment.id, await readImage(attachment.path, signal));
      }
      return images;
    } catch {
      ownerSignal.throwIfAborted();
      return unreadable(ids, signal.aborted ? "画像の取得時間の上限を超えました" : "画像を取得または読み取りできませんでした");
    } finally {
      if (inboxRoot) await rm(inboxRoot, { recursive: true, force: true }).catch(() => {
        // The inbox is temporary and may already have been removed.
      });
    }
  };
}

function unreadable(ids: readonly string[], reason: string): Map<string, ImageRead> {
  return new Map(ids.map(id => [id, { reason }]));
}

async function readImage(path: string, signal: AbortSignal): Promise<ImageRead> {
  const mediaType = mediaTypes[extname(path)];
  if (!mediaType) return { reason: "評価ランナーが画像形式に対応していません" };
  signal.throwIfAborted();
  const file = await open(path, "r");
  try {
    const size = (await file.stat()).size;
    if (size > MAX_DISCUSSION_IMAGE_BYTES) return { reason: "画像入力のサイズ上限を超えました" };
    const bytes = await file.readFile({ signal });
    return { mediaType, data: bytes.toString("base64") };
  } finally {
    await file.close();
  }
}
