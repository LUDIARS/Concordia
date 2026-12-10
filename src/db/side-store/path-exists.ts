/**
 * パスがあるか (イベントループを止めない版の `existsSync`)。 別の保管庫を作らずに開くかの判断に使う。
 *
 * SRP: 有無の確認だけ。
 */

import { access } from "node:fs/promises";

export async function pathExists(path: string): Promise<boolean> {
  try {
    await access(path);
    return true;
  } catch {
    return false;
  }
}
