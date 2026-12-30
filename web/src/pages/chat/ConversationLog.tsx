import { useEffect, useRef, type ReactNode } from "react";
import { UntrustedChatContent } from "../session-chat/ChatMarkdown.js";

const NEAR_BOTTOM_PX = 80;

/**
 * 会話の文を並べる枠。中の文はどれも信用しない物として描く。
 * 一番下を見ている間だけ、新しい文に合わせて下へ送る (読み返している途中で飛ばさない)。
 */
export function ConversationLog({ version, children }: { version: unknown; children: ReactNode }) {
  const box = useRef<HTMLDivElement>(null);
  const following = useRef(true);
  useEffect(() => {
    if (following.current && box.current) box.current.scrollTop = box.current.scrollHeight;
  }, [version]);
  return (
    <div ref={box} role="log" aria-label="会話" className="min-h-0 min-w-0 flex-1 overflow-y-auto overscroll-contain px-3 py-5 sm:px-6"
      onScroll={(event) => {
        const { scrollHeight, scrollTop, clientHeight } = event.currentTarget;
        following.current = scrollHeight - scrollTop - clientHeight < NEAR_BOTTOM_PX;
      }}>
      <div className="mx-auto max-w-4xl space-y-4">
        <UntrustedChatContent.Provider value={true}>{children}</UntrustedChatContent.Provider>
      </div>
    </div>
  );
}
