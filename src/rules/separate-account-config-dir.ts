/**
 * 別アカウントで起動する `claude -p` の設定フォルダを起動ごとに作る (adapter)。
 *
 * 子の `CLAUDE_CONFIG_DIR` に渡す空のフォルダ。 利用者の ~/.claude (ログイン情報・設定の env・hooks) を
 * 読ませないために使う。 終了したら消す (会話は `--no-session-persistence` で残さないが、 CLI が書く
 * 作業用のファイルも残さない)。
 *
 * @implements spec/feature/separate-account-one-shot.md (SPEC-CC-SEPARATE-ACCOUNT-ONESHOT)
 */
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";

export interface SeparateAccountConfigDir {
  path: string;
  dispose(): Promise<void>;
}

export async function createSeparateAccountConfigDir(): Promise<SeparateAccountConfigDir> {
  const path = await mkdtemp(join(tmpdir(), "cc-oneshot-claude-"));
  return {
    path,
    dispose: async () => {
      try {
        await rm(path, { recursive: true, force: true, maxRetries: 3 });
      } catch {
        // 片付けの失敗で呼び出し側の結果を変えない (中身は空の設定と CLI の作業用ファイルだけ)。
      }
    },
  };
}
