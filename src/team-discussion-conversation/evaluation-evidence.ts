import {
  assembleDiscussionPost, discussionAttachments, discussionLinks, MAX_DISCUSSION_IMAGES,
  MAX_DISCUSSION_IMAGE_BYTES, MAX_DISCUSSION_LINKS, type AttachmentMaterial, type DiscussionPost, type EvaluationPost,
  type LinkMaterial, type LinkRead,
} from "./evidence-policy.js";
import type { DiscussionScope } from "./repository.js";

export interface EvaluationImage {
  mediaType: "image/jpeg" | "image/png" | "image/gif" | "image/webp";
  data: string;
}

export type ImageRead = EvaluationImage | { reason: string };

export interface EvaluationEvidencePorts {
  readLink: (target: string, signal: AbortSignal) => Promise<LinkRead>;
  readImages?: (scope: DiscussionScope, postId: string, ids: readonly string[], signal: AbortSignal) =>
    Promise<ReadonlyMap<string, ImageRead>>;
  cache: {
    get(teamId: string, postId: string, target: string): Promise<LinkRead | undefined>;
    put(teamId: string, postId: string, target: string, value: LinkRead): Promise<LinkRead>;
  };
}

export async function prepareEvaluationEvidence(
  scope: DiscussionScope, posts: readonly DiscussionPost[], ports: EvaluationEvidencePorts,
  signal: AbortSignal, ownsTeam: (teamId: string) => boolean,
): Promise<{ posts: EvaluationPost[]; images: EvaluationImage[] }> {
  let linksRemaining = MAX_DISCUSSION_LINKS;
  let imagesRemaining = MAX_DISCUSSION_IMAGES;
  const images: EvaluationImage[] = [];
  const materials: EvaluationPost[] = [];
  const assertActive = () => {
    signal.throwIfAborted();
    if (!ownsTeam(scope.teamId)) throw new Error("Discussion ownership lost");
  };

  for (const post of posts) {
    const links: LinkMaterial[] = [];
    for (const { url, target } of discussionLinks(post.content)) {
      let result: LinkRead;
      if (!target) result = unverified("取得に対応していない URL です");
      else if (linksRemaining === 0) result = unverified("評価範囲のリンク件数上限を超えました");
      else {
        linksRemaining--;
        assertActive();
        const cached = await ports.cache.get(scope.teamId, post.id, target);
        if (cached) result = cached;
        else {
          const receipt = await ports.readLink(target, signal);
          assertActive();
          result = await ports.cache.put(scope.teamId, post.id, target, receipt);
        }
      }
      links.push({ url, ...result });
    }

    const attachments = discussionAttachments(post.attachmentsJson);
    const attachmentMaterials: AttachmentMaterial[] = [];
    if (!attachments) attachmentMaterials.push({ name: "添付", ...unverified("添付の記録を読み取れませんでした") });
    else {
      const selected = new Set<string>();
      const reasons = new Map<string, string>();
      for (const attachment of attachments) {
        const reason = attachment.kind !== "image" ? "画像以外の添付形式には対応していません"
          : !ports.readImages ? "評価ランナーが画像入力に対応していません"
          : attachment.size > MAX_DISCUSSION_IMAGE_BYTES ? "画像入力のサイズ上限を超えました"
          : imagesRemaining === 0 ? "評価範囲の画像件数上限を超えました" : null;
        if (reason) reasons.set(attachment.id, reason);
        else {
          selected.add(attachment.id);
          imagesRemaining--;
        }
      }

      let found: ReadonlyMap<string, ImageRead> | undefined;
      if (ports.readImages && selected.size > 0) {
        assertActive();
        found = await ports.readImages(scope, post.id, [...selected], signal);
        assertActive();
      }
      for (const { id, name } of attachments) {
        const image = found?.get(id);
        if (image && "data" in image) {
          images.push(image);
          attachmentMaterials.push({ name, status: "image", image: images.length });
        } else {
          attachmentMaterials.push({ name, ...unverified(reasons.get(id) ?? image?.reason ?? "元の Discord 投稿で画像を確認できませんでした") });
        }
      }
    }
    materials.push(assembleDiscussionPost(post, links, attachmentMaterials));
  }
  assertActive();
  return { posts: materials, images };
}

function unverified(reason: string): { status: "unverified"; reason: string } {
  return { status: "unverified", reason };
}
