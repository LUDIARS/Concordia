import type { AvatarState } from "./ioApi.js";

export const AVATAR_LABEL: Record<AvatarState, string> = {
  sleeping: "眠っています",
  listening: "聞いています",
  thinking: "考えています",
  speaking: "話しています",
  confirming: "確認しています",
  unavailable: "声の入口がありません",
};

/** イオの状態を示す簡易な顔。見た目の絵は人が決めるまでこれを使う (Io spec/feature/avatar.md §9)。 */
export function AvatarFace({ state }: { state: AvatarState | null }) {
  const current = state ?? "unavailable";
  const closed = current === "sleeping";
  const eyeY = current === "thinking" ? 34 : 40;
  return (
    <svg role="img" aria-label={`イオ: ${AVATAR_LABEL[current]}`} viewBox="0 0 100 100" className="h-32 w-32">
      <circle cx="50" cy="50" r="44" className="fill-surface stroke-border" strokeWidth="3" />
      {closed ? (
        <>
          <line x1="28" y1="42" x2="40" y2="42" stroke="currentColor" strokeWidth="3" strokeLinecap="round" />
          <line x1="60" y1="42" x2="72" y2="42" stroke="currentColor" strokeWidth="3" strokeLinecap="round" />
        </>
      ) : (
        <>
          <circle cx="34" cy={eyeY} r="5" fill="currentColor" className={current === "thinking" ? "animate-pulse" : undefined} />
          <circle cx="66" cy={eyeY} r="5" fill="currentColor" className={current === "thinking" ? "animate-pulse" : undefined} />
        </>
      )}
      {current === "speaking" ? (
        <ellipse cx="50" cy="68" rx="10" ry="7" fill="currentColor" className="animate-pulse" />
      ) : current === "unavailable" ? (
        <path d="M36 72 Q50 62 64 72" fill="none" stroke="currentColor" strokeWidth="3" strokeLinecap="round" />
      ) : (
        <path d="M36 66 Q50 76 64 66" fill="none" stroke="currentColor" strokeWidth="3" strokeLinecap="round" />
      )}
    </svg>
  );
}
