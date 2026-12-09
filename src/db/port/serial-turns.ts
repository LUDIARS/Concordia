/**
 * 呼び出しを 1 本ずつ通す順番待ち。 先の呼び出しが失敗しても後ろは止めない。
 *
 * 1 本の接続を共有する driver (better-sqlite3) で、 トランザクションの途中に別の呼び出しの SQL が
 * 割り込まないようにする (割り込むと、 その SQL が他人のトランザクションの中で走る)。
 *
 * SRP: 順番待ちだけ。
 */
export class SerialTurns {
  #tail: Promise<void> = Promise.resolve();

  run<T>(operation: () => Promise<T> | T): Promise<T> {
    const result = this.#tail.then(operation);
    this.#tail = result.then(() => undefined, () => undefined);
    return result;
  }
}
