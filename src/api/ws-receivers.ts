/**
 * セッションごとに「今開いている WebSocket」の数をプロセス内で数える。
 *
 * sessions.ws_clients (DB) は起動時の resetAllWsClients と再接続が競合すると
 * 接続中でも 0 になりうるし、 プロセスが落ちると古い値が残る。 inject を
 * 実際に受け取れる相手がいるかは、 この Concordia プロセスが今持っている
 * socket だけが正しく答えられるので、 ここを正本にする。
 *
 * 2026-11-30: Lictor の WebSocket が切れたままのセッションへ Discord の指示が
 * 送られ、 Concordia は「inject ok」と記録して黙って捨てていた。
 */
export class WsReceiverRegistry {
  private readonly counts = new Map<string, number>();

  /** socket が session を名乗って接続できたときに呼ぶ。 */
  opened(sessionId: string): void {
    this.counts.set(sessionId, (this.counts.get(sessionId) ?? 0) + 1);
  }

  /** opened() 済みの socket が閉じたときに呼ぶ。 */
  closed(sessionId: string): void {
    const next = (this.counts.get(sessionId) ?? 0) - 1;
    if (next > 0) this.counts.set(sessionId, next);
    else this.counts.delete(sessionId);
  }

  count(sessionId: string): number {
    return this.counts.get(sessionId) ?? 0;
  }

  has(sessionId: string): boolean {
    return this.count(sessionId) > 0;
  }

  /** 接続中の session と socket 数の一覧 (起動時の ws_clients 書き戻し用)。 */
  entries(): Array<[string, number]> {
    return [...this.counts.entries()];
  }

  clear(): void {
    this.counts.clear();
  }
}

export const wsReceivers = new WsReceiverRegistry();
