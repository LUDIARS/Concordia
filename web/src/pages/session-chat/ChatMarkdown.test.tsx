// @vitest-environment jsdom
import { afterEach, describe, expect, it } from "vitest";
import { cleanup, render, screen } from "@testing-library/react";
import { ChatMarkdown, UntrustedChatContent } from "./ChatMarkdown.js";

afterEach(cleanup);

describe("chat Markdown rendering", () => {
  it("renders GFM tables in a keyboard-accessible scrolling region, with headings and lists", () => {
    render(<ChatMarkdown content={"## 結果\n\n| 項目 | 状態 |\n| --- | --- |\n| A | **完了** |\n\n- 確認済み"} />);
    expect(screen.getByRole("heading", { name: "結果" })).toBeTruthy();
    expect(screen.getByRole("table").closest('[role="region"]')?.getAttribute("tabindex")).toBe("0");
    expect(screen.getByRole("columnheader", { name: "項目" })).toBeTruthy();
    expect(screen.getByRole("cell", { name: "完了" }).querySelector("strong")).toBeTruthy();
    expect(screen.getByRole("listitem").textContent).toBe("確認済み");
  });

  it("preserves code indentation and keeps raw HTML and unsafe links inert", () => {
    const view = render(<ChatMarkdown content={'```ts\n  const answer = "<tag>";\n```\n\n<script>alert(1)</script>\n\n[unsafe](javascript:alert%281%29)\n\n[safe](https://example.com)'} />);
    expect(view.container.querySelector("pre code")?.textContent).toBe('  const answer = "<tag>";\n');
    expect(view.container.querySelector("script")).toBeNull();
    expect(screen.getByText("unsafe").getAttribute("href")).not.toMatch(/^javascript:/i);
    expect(screen.getByRole("link", { name: "safe" }).getAttribute("rel")).toContain("noopener");
  });

  it("does not load images and only links to absolute http(s) addresses, showing where they go, for untrusted content", () => {
    const content = "![追跡](https://evil.example/p.png)\n\n[設定](/settings) [外](https://evil.example/a) [書く](mailto:a@example.com)\n\n<img src=x onerror=alert(1)>";
    const view = render(<UntrustedChatContent.Provider value={true}><ChatMarkdown content={content} /></UntrustedChatContent.Provider>);
    expect(view.container.querySelector("img")).toBeNull();
    expect(view.container.textContent).toContain("[画像: 追跡 (表示しません)]");
    const links = screen.getAllByRole("link");
    expect(links).toHaveLength(1);
    expect(links[0].getAttribute("href")).toBe("https://evil.example/a");
    expect(links[0].textContent).toBe("外 (evil.example)");
  });
});
