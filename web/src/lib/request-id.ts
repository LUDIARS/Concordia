/** 書く要求に付ける印。サーバーは同じ印の要求を 1 度だけ行う。 */
export function newRequestId(): string {
  if (typeof crypto.randomUUID === "function") return crypto.randomUUID();
  // https でも localhost でもない画面 (tailnet の http) には randomUUID が無い。
  return Array.from(crypto.getRandomValues(new Uint8Array(16)), (byte) => byte.toString(16).padStart(2, "0")).join("");
}

/** これより後に同じ内容を送ったら、送り直しではなく新しい要求と見る。 */
const KEEP_MS = 2 * 60_000;

/**
 * 届いたか分からない要求を人が送り直したとき、同じ印を使うための控え。
 * 印が同じなら、前の要求が届いていても 2 度は行われない。
 */
export class RequestIds {
  private readonly open = new Map<string, { id: string; at: number }>();

  take(key: string): string {
    const kept = this.open.get(key);
    if (kept && Date.now() - kept.at < KEEP_MS) return kept.id;
    const id = newRequestId();
    this.open.set(key, { id, at: Date.now() });
    return id;
  }

  /** 結果がはっきりした。次に同じ内容を送るときは新しい印にする。 */
  settle(key: string): void {
    this.open.delete(key);
  }
}
