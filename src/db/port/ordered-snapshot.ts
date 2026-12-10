/**
 * 同期の判定へ値を渡す写しの、 読み直しの順番と定期の読み直し (spec/design/db-port.md §9)。
 *
 * 同期で答える所 (Discord・Slack の受信の振り分けなど) は DB を待てないので、 表を読み直した写しから答える。
 * - 読み直しには順番を付け、 先に始めた遅い読み直しが後から始めた読み直しの結果を上書きしない。
 * - 定期の読み直しは、 前の回が終わっていなければ次の回を飛ばす。 止めるときは走っている回を待つ。
 *
 * SRP: 写しの入れ替えの順番と、 読み直しの周期だけ。 何を読むかは呼ぶ側。
 */

/** `load` の結果を `apply` で写しへ当てる読み直し。 後から始めた読み直しの結果だけが残る。 */
export function orderedRefresh<T>(load: () => Promise<T>, apply: (value: T) => void): () => Promise<void> {
  let started = 0;
  let applied = 0;
  return async () => {
    const seq = ++started;
    const value = await load();
    if (seq < applied) return;
    applied = seq;
    apply(value);
  };
}

/**
 * 読み直しを決まった間隔で回す。 前の回が終わっていなければ次の回を飛ばす。 返す関数は周期を止め、
 * 走っている回を待つ (DB を閉じる前に呼ぶ)。
 */
export function startSnapshotRefresh(
  refresh: () => Promise<void>,
  intervalMs: number,
  warn: (message: string) => void,
): () => Promise<void> {
  let running: Promise<void> | null = null;
  const timer = setInterval(() => {
    if (running) return;
    running = refresh()
      .catch((error: unknown) => warn(`snapshot refresh failed: ${error instanceof Error ? error.message : String(error)}`))
      .finally(() => { running = null; });
  }, intervalMs);
  timer.unref?.();
  return async () => {
    clearInterval(timer);
    await running;
  };
}

/** 起動時の読み取り。 待つ側には失敗を返し、 誰も待たないときに未処理の reject にしない。 */
export function settledReady(ready: Promise<void>): Promise<void> {
  ready.catch(() => undefined);
  return ready;
}
