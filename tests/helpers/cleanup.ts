/**
 * テストリソースの後始末レジストリ.
 *
 * makeTestDb / makeTestApp が生成した DB ハンドル・tmpdir・env 退避を登録し、
 * tests/helpers/setup.ts (vitest setupFiles) の afterEach が毎テスト後に
 * LIFO で flush する。テストファイル側に後始末コードを書かなくても
 * リークしないことを保証するための仕組み。
 */

const cleanups: Array<() => unknown> = [];

/** 後始末を登録する。 Promise を返すもの (未書き込みの列を書き切ってから閉じる repo など) は、 次の後始末の前に待つ。 */
export function registerCleanup(fn: () => unknown): void {
  cleanups.push(fn);
}

export async function flushCleanups(): Promise<void> {
  while (cleanups.length > 0) {
    const fn = cleanups.pop()!;
    try {
      await fn();
    } catch {
      // 後始末の失敗でテスト結果を汚さない (close 済み DB の二重 close 等)
    }
  }
}
