import { createContext, useContext } from "react";
import Markdown, { type Components } from "react-markdown";
import remarkGfm from "remark-gfm";
import "./chat-markdown.css";

/** true の中では、文を信用しない物として描く (画像を読み込まない・リンクは http(s) だけで行き先を見せる)。 */
export const UntrustedChatContent = createContext(false);

const COMPONENTS: Components = {
  table: ({ children }) => (
    <div className="chat-markdown-table" role="region" aria-label="表（横スクロール可能）" tabIndex={0}>
      <table>{children}</table>
    </div>
  ),
  a: ({ children, href, title }) => <a href={href} title={title} target="_blank" rel="noopener noreferrer">{children}</a>,
  img: ({ src, alt, title }) => <img src={src} alt={alt ?? ""} title={title} loading="lazy" />,
};

/** 行き先の全体が書いてある http(s) だけ。相対の道は Cc 自身の口を指せるので、リンクにしない。 */
function externalLink(href: string | undefined): URL | null {
  if (!href || !/^https?:\/\//i.test(href)) return null;
  try { return new URL(href); } catch { return null; }
}

const UNTRUSTED_COMPONENTS: Components = {
  ...COMPONENTS,
  a: ({ children, href }) => {
    const url = externalLink(href);
    if (!url) return <span>{children}</span>;
    return <a href={url.href} title={url.href} target="_blank" rel="noopener noreferrer nofollow">{children} ({url.host})</a>;
  },
  img: ({ alt }) => <span className="text-subtle">[画像: {alt || "説明なし"} (表示しません)]</span>,
};

/** GFM tables and code retain structure; raw HTML stays text and default safe URL handling is preserved. */
export function ChatMarkdown({ content }: { content: string }) {
  const untrusted = useContext(UntrustedChatContent);
  return <div className="chat-markdown"><Markdown remarkPlugins={[remarkGfm]} components={untrusted ? UNTRUSTED_COMPONENTS : COMPONENTS}>{content}</Markdown></div>;
}
