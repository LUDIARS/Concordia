/**
 * 本人の公開ページの URL の読み取り (spec/feature/tech-consultation.md §3.2)。
 */
import { describe, expect, it } from "vitest";
import { extractProfileUrls, githubUserOf, normalizeProfileUrl } from "./profile-urls.js";

describe("normalizeProfileUrl", () => {
  it("GitHub はユーザーのページにそろえる", () => {
    expect(normalizeProfileUrl("https://github.com/some-one/repo/tree/main"))
      .toEqual({ kind: "github", url: "https://github.com/some-one" });
    expect(normalizeProfileUrl("github.com/some-one")).toEqual({ kind: "github", url: "https://github.com/some-one" });
    expect(githubUserOf("https://www.github.com/some-one")).toBe("some-one");
  });

  it("本人のページでないもの・読めないものは受け付けない", () => {
    for (const url of ["https://github.com/orgs/x", "https://github.com/", "ftp://example.com/", "https://user:pass@example.com/",
      "https://example.com:8080/", "http://localhost/", "ただの文"]) {
      expect(normalizeProfileUrl(url), url).toBeNull();
    }
  });
});

describe("extractProfileUrls", () => {
  it("指定のある URL だけを読み、 残りの文に URL と指定の語を残さない", () => {
    const read = extractProfileUrls("質問です https://example.com/doc\nGitHub: <https://github.com/a>", { unlabelled: false });
    expect(read.urls).toEqual({ github: "https://github.com/a" });
    expect(read.rest).toBe("質問です https://example.com/doc\n");
  });

  it("指定なしも読むときは種類ごとに最初の 1 本を使う", () => {
    const read = extractProfileUrls(
      "https://github.com/a と https://example.com/me、https://github.com/b です", { unlabelled: true },
    );
    expect(read.urls).toEqual({ github: "https://github.com/a", portfolio: "https://example.com/me" });
    expect(read.rest).not.toContain("http");
  });
});
