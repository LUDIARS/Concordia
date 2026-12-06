/**
 * 管理トークン (admin-actor.ts) を env から取り出す adapter。
 *
 * 取り出したら Cc 自身の env から消す。 Cc が起動する子プロセス (Lictor 経由の AI セッション、
 * headless の claude など) は Cc の env をほぼそのまま受け継ぐので、 残しておくと AI セッションが
 * トークンを読んで管理操作を行えてしまう。 起動の早い段階 (子プロセスを作る前) で 1 度だけ呼ぶ。
 */

/** 管理トークンを与える env の名前。 */
export const ADMIN_TOKEN_ENV = "CONCORDIA_ADMIN_TOKEN";

/**
 * env から管理トークンを読み、 env から消す。 空文字・空白だけは未設定として扱う。
 * Windows の env 名は大文字小文字を区別しないので、 名前を正規化して全ての写しを消す。
 */
export function takeAdminTokenFromEnv(env: NodeJS.ProcessEnv = process.env): string | null {
  let token: string | null = null;
  for (const key of Object.keys(env)) {
    if (key.toUpperCase() !== ADMIN_TOKEN_ENV) continue;
    const value = env[key]?.trim();
    if (value && token === null) token = value;
    delete env[key];
  }
  return token;
}
