/**
 * 各自の Nexus の設定を認める口 (`/v1/nexus/settings`)。文はどれも Cc のサーバーが作る。
 * @implements spec/feature/nexus-cc-settings.md — 人が見て認める
 */
import { ccRequest } from "../../lib/cc-request.js";
import type { ControlCardView } from "../control/controlApi.js";

const PATH = "/v1/nexus/settings";
const CARD_PREFIX = "nexus-settings:";

export interface NexusSettingsSite {
  siteId: string;
  siteName: string;
  ownerUserId: string | null;
  revision: number;
  approved: string[];
  approvedAt: string | null;
  receivedAt: string | null;
  /** 認めを待っている変更。added は足される物の全部、removed は認めると外れるモデル。 */
  request: { requestId: string; state: "waiting" | "declined"; since: string; added: string[]; removed: string[] } | null;
  /** 見ている人が、この拠点の持ち主か。 */
  canDecide: boolean;
}
export interface NexusSettingsList { enabled: boolean; sites: NexusSettingsSite[] }

export const NEXUS_SETTINGS_ERRORS: Record<string, string> = {
  owner_only: "この Nexus の持ち主本人だけが選べます。持ち主でサインインした公開の画面から選んでください。",
  request_changed: "見ている間に中身が変わりました。もう一度、中身を確かめてください。",
  nexus_settings_disabled: "この Cc では、Nexus の設定を認める機能を切ってあります (CONCORDIA_NEXUS_SETTINGS)。",
  nexus_settings_unavailable: "この Cc では、Nexus の設定を認められません。",
  site_not_found: "この Nexus からは、まだ設定が届いていません。",
};

/** Nexus の設定のカードなら、拠点の ID。 */
export function settingsCardSite(card: ControlCardView): string | null {
  return card.state === "open" && card.source_kind.startsWith(CARD_PREFIX) ? card.source_kind.slice(CARD_PREFIX.length) : null;
}

export const nexusSettingsApi = {
  list: (signal?: AbortSignal) => ccRequest<NexusSettingsList>(PATH, { signal, admin: "saved" }),
  decide: (siteId: string, action: "approve" | "decline", requestId: string) =>
    ccRequest<{ site: NexusSettingsSite }>(`${PATH}/${encodeURIComponent(siteId)}/${action}`, { method: "POST", body: { requestId } }),
  /** 持ち主はそのまま、ほかの管理者は管理トークンで取り消す。 */
  revoke: (site: NexusSettingsSite) =>
    ccRequest<{ site: NexusSettingsSite }>(`${PATH}/${encodeURIComponent(site.siteId)}/revoke`, { method: "POST", body: {}, admin: site.canDecide ? undefined : "ask" }),
};
