/**
 * 相談者本人の公開ページ (GitHub / ポートフォリオ) の URL を受付の文から読む — 純関数。
 *
 * 投稿の本文に貼られた参考リンクを本人のものにしないため、 本文では項目の指定がある行だけを読む。
 * 技術レベルを聞いたあとの返信では指定が無い URL も読む (spec/feature/tech-consultation.md §3.2)。
 *
 * @implements SPEC-CONSULT-SKILL-SOURCE
 */

export interface ProfileUrls {
  github?: string;
  portfolio?: string;
}

export const MAX_PROFILE_URL_CHARS = 500;

// scheme 付きの URL と、 scheme を省いた github.com/<user>。 日本語の区切り・括弧は URL に含めない。
const URL_PATTERN = /(?:https?:\/\/|(?<![\w./-])(?:www\.)?github\.com\/)[^\s<>"'`、。，（）()「」【】［］\[\]]+/giu;
/** URL の直前にあれば「本人の URL」の指定とみなす語 (間に助詞や記号が少し挟まってよい)。 */
const URL_LABEL = /(?:github|ギットハブ|ポートフォリオ|portfolio|(?:技術者?)?レベル)[^、。,\n]{0,12}$/iu;
/** URL を除いたあとに指定の語だけが残った部分は捨てる。 */
const BARE_LABEL = /(?:github|ギットハブ|ポートフォリオ|portfolio)(?:\s*の?\s*(?:url|アカウント))?\s*(?:[:：]|は)?/giu;
const GITHUB_USER = /^[A-Za-z0-9](?:[A-Za-z0-9-]{0,38})$/;
const GITHUB_RESERVED = new Set([
  "about", "apps", "collections", "enterprise", "explore", "features", "login", "marketplace", "new",
  "notifications", "orgs", "pricing", "search", "settings", "signup", "sponsors", "topics", "trending",
]);

/** URL 1 本を本人の公開ページとして読めれば、 種類と保存する形を返す。 */
export function normalizeProfileUrl(raw: string): { kind: keyof ProfileUrls; url: string } | null {
  const trimmed = raw.trim().replace(/[.,;:!?]+$/, "");
  if (!trimmed || trimmed.length > MAX_PROFILE_URL_CHARS) return null;
  let url: URL;
  try { url = new URL(/^https?:\/\//i.test(trimmed) ? trimmed : `https://${trimmed}`); }
  catch { return null; }
  if (!["https:", "http:"].includes(url.protocol) || url.username || url.password || url.port || !url.hostname.includes(".")) {
    return null;
  }
  if (/^(?:www\.)?github\.com$/i.test(url.hostname)) {
    const user = url.pathname.split("/").filter(Boolean)[0] ?? "";
    if (!GITHUB_USER.test(user) || GITHUB_RESERVED.has(user.toLowerCase())) return null;
    return { kind: "github", url: `https://github.com/${user}` };
  }
  return { kind: "portfolio", url: url.href };
}

/** `normalizeProfileUrl` が返した GitHub の URL からユーザー名を読む。 */
export function githubUserOf(url: string): string | null {
  const normalized = normalizeProfileUrl(url);
  return normalized?.kind === "github" ? normalized.url.slice("https://github.com/".length) : null;
}

/**
 * 文から本人の URL を取り出し、 取り出した URL を除いた残りの文を返す。
 * `unlabelled` が false なら指定のある URL だけ。 種類ごとに最初の 1 本を使う。
 */
export function extractProfileUrls(text: string, options: { unlabelled: boolean }): { urls: ProfileUrls; rest: string } {
  const urls: ProfileUrls = {};
  const lines = text.split(/\r?\n/).map((line) => {
    let rest = "";
    let from = 0;
    let used = false;
    for (const match of line.matchAll(URL_PATTERN)) {
      const before = line.slice(from, match.index);
      const found = normalizeProfileUrl(match[0]);
      if (!found || (!options.unlabelled && !URL_LABEL.test(before.replace(/<$/, "")))) continue;
      urls[found.kind] ??= found.url;
      rest += before.replace(/<$/, "");
      from = match.index + match[0].length;
      if (line[from] === ">") from += 1;
      used = true;
    }
    if (!used) return line;
    rest += line.slice(from);
    return rest.replace(BARE_LABEL, "").replace(/(?:技術者?)?レベル\s*(?:[:：]|は)(?=\s*$)/u, "")
      .replace(/^[\s、,，。・\-*/]+|[\s、,，。・/]+$/gu, "");
  });
  return { urls, rest: lines.join("\n") };
}
