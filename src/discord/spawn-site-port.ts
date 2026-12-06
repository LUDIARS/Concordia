/**
 * `/spawn site:` と Session forum の担当拠点起動が共有する、 連合への起動の口と失敗文言。
 *
 * `command-port.ts` (コマンド依存) ・ `forum-spawn.ts` ・ `commands/spawn-site.ts` の三者が
 * 使う。 どれか一方に置くと三者の import が循環するので、 依存を持たないここへ分ける。
 * 公開名は元のモジュールからも再エクスポートする。
 */

/** 拠点へ起動を渡せなかった理由。 後半は操作した人の照合 (SPEC-FED-OWNER-CHECK)。 */
export type SiteSpawnFailureReason =
  | "unknown_site" | "inactive_site" | "ambiguous_site" | "listener_unavailable"
  | import("../federation/site-actor.js").SiteActorDenial;

/** `/spawn site:` が使う連合の口 (federation runtime の listSpawnSites / routeSiteSpawn)。 */
export interface SpawnSitePort {
  list(): Array<{ siteId: string; name: string }>;
  /** project を担当する有効な拠点 (空なら本社で起動)。 */
  forProject(project: string): Array<{ siteId: string; name: string }>;
  route(input: {
    site: string; guildId: string; channelId: string; authorId: string | null; title: string; body: string;
    options: import("../federation/remote-session-payload.js").RemoteSpawnOptions;
    runtimeRules?: readonly string[];
  }): { ok: true; siteId: string; siteName: string } | { ok: false; reason: SiteSpawnFailureReason };
  /** 投稿 (スレッド) を作る前に、 起動先と操作した人を確かめる。 何も積まない。 */
  check?(input: { site: string; authorId: string | null }): { ok: true; siteId: string; siteName: string } | { ok: false; reason: SiteSpawnFailureReason };
}

export function siteSpawnFailureMessage(reason: SiteSpawnFailureReason): string {
  switch (reason) {
    case "unknown_site": return "指定した拠点が見つかりません。拠点 ID か表示名を指定してください。";
    case "inactive_site": return "指定した拠点は失効しています。";
    case "ambiguous_site": return "同じ名前の拠点が複数あります。拠点 ID で指定してください。";
    case "listener_unavailable": return "本社の連合 listener が停止しているため、拠点へ起動を渡せません。";
    case "actor_missing":
    case "actor_mismatch": return "操作した人を確かめられないため、拠点へ起動を渡していません。";
    case "not_site_owner": return "拠点の持ち主ではないため、拠点へ起動を渡していません。拠点での起動は、その拠点の持ち主だけができます。";
    case "site_owner_unknown": return "拠点の持ち主を確かめられないため、拠点へ起動を渡していません (拠点の Cc が古いか、未接続です)。";
    case "unsupported_platform": return "Discord 以外からの操作は拠点へ渡せません。";
    case "expired": return "起動の依頼が期限を過ぎたため、拠点へ渡していません。";
  }
}
