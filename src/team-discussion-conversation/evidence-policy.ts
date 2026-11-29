import { contract } from './ontime-runtime.js'; /* augur-inject:import:de243bb1 */
import augurContract_714fe782 from './evidence-policy.contract.js'; /* augur-inject:contract-predicate:5e4dbabd */
export interface DiscussionPost {
  id: string;
  content: string;
  attachmentsJson: string;
}

export type LinkRead = { status: "read"; text: string } | { status: "unverified"; reason: string };
export type LinkMaterial = { url: string } & LinkRead;
export type AttachmentMaterial = { name: string } & (
  { status: "image"; image: number } | { status: "unverified"; reason: string }
);
export interface EvaluationPost {
  id: string;
  content: string;
  links?: LinkMaterial[];
  attachments?: AttachmentMaterial[];
}

export interface AttachmentMetadata {
  id: string;
  name: string;
  size: number;
  kind: "image" | "file";
}

export const MAX_DISCUSSION_LINKS = 5;
export const MAX_DISCUSSION_IMAGES = 4;
export const MAX_DISCUSSION_IMAGE_BYTES = 3 * 1024 * 1024;

export function discussionLinks(content: string): Array<{ url: string; target: string | null }> {
  const seen = new Map<string, { url: string; target: string | null }>();
  for (const [match] of content.matchAll(/https?:\/\/[^\s<>"`\u3000\u3001\u3002]+/giu)) {
    let candidate = match.replace(/[.,!?;:]+$/, "");
    for (const [open, close] of [["(", ")"], ["[", "]"], ["{", "}"]] as const) {
      while (candidate.endsWith(close) && candidate.split(close).length > candidate.split(open).length) {
        candidate = candidate.slice(0, -1);
      }
    }
    try {
      const url = new URL(candidate);
      url.hash = "";
      const label = url.origin + url.pathname;
      const target = url.username || url.password || url.href.length > 2048 ? null : url.href;
      seen.set(target ?? label, { url: label, target });
    } catch {
      // Malformed URLs remain visible in the original post.
    }
  }
  return [...seen.values()];
}

export function discussionAttachments(value: string): AttachmentMetadata[] | null {
  try {
    const data: unknown = JSON.parse(value);
    if (!Array.isArray(data) || !data.every(isAttachmentMetadata)) return null;
    return data;
  } catch {
    return null;
  }
}

function isAttachmentMetadata(value: unknown): value is AttachmentMetadata {
  if (!value || typeof value !== "object") return false;
  const item = value as Partial<AttachmentMetadata>;
  return typeof item.id === "string" && typeof item.name === "string" && typeof item.size === "number"
    && (item.kind === "image" || item.kind === "file");
}

export function assembleDiscussionPost(
  post: DiscussionPost, links: LinkMaterial[], attachments: AttachmentMaterial[],
): EvaluationPost {
  return {
    id: post.id,
    content: post.content,
    ...(links.length ? { links } : {}),
    ...(attachments.length ? { attachments } : {}),
  };
}
// @ts-expect-error augur-inject
assembleDiscussionPost = contract(assembleDiscussionPost, { ...augurContract_714fe782, contractId: 'team-discussion-evidence-C-207', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/evidence-policy.ts:72', rule: 'contract-wrap', id: '714fe782' }); /* augur-inject:contract-wrap:714fe782 */

export function markDiscussionImagesUnverified(posts: EvaluationPost[]): EvaluationPost[] {
  return posts.map(post => {
    if (!post.attachments) return post;
    return {
      ...post,
      attachments: post.attachments.map(attachment => attachment.status === "image"
        ? { name: attachment.name, status: "unverified", reason: "評価ランナーが画像入力に対応していません" }
        : attachment),
    };
  });
}
