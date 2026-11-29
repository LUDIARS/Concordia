import type { DiscussionPost, EvaluationPost, LinkMaterial, AttachmentMaterial } from "./evidence-policy.js";

export default {
  post(result: EvaluationPost, post: DiscussionPost, links: LinkMaterial[], attachments: AttachmentMaterial[]): boolean {
    return result.id === post.id && result.content === post.content
      && JSON.stringify(result.links ?? []) === JSON.stringify(links)
      && JSON.stringify(result.attachments ?? []) === JSON.stringify(attachments);
  },
};
