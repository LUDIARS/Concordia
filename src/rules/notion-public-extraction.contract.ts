import type { PublicExtraction } from "./notion-source-public.js";

export default {
  post(result: PublicExtraction, html: string): boolean {
    if (typeof result.title !== "string" || typeof result.text !== "string") return false;
    if (new Set(result.links).size !== result.links.length) return false;
    if (html === "<body><p>&#1114112; &#x110000; &#x1F600;</p></body>") {
      return result.text === "&#1114112; &#x110000; 😀";
    }
    return true;
  },
};
