/**
 * 持ち主の識別 (spec/setup/owner-principal.md) の env 設定。
 *
 * 誰がこの Cc を操作できるかを決める値なので env だけで指定し、 設定画面・API・
 * AI セッションからは変えない (editable: false、 DB キーなし)。 反映は再起動。
 * 未設定なら誰も持ち主にならず、 会話以外の操作はすべて止まる (fail-closed)。
 */

import type { SettingDefinition } from "../types.js";

export const OWNER_PRINCIPAL_SETTINGS: readonly SettingDefinition[] = [
  {
    key: "management.owner_discord_ids", section: "management",
    label: "持ち主: Discord ユーザ ID",
    description: "この Cc の持ち主の Discord ユーザ ID (カンマ区切り)。 起動・運用操作・マージ・ツールの許可・AI の質問への回答は持ち主だけが行える。 未設定なら誰も操作できない。 反映は再起動。",
    kind: "string", envName: "CONCORDIA_OWNER_DISCORD_IDS", dbKey: null, defaultValue: null, editable: false,
  },
  {
    key: "management.owner_slack_ids", section: "management",
    label: "持ち主: Slack ユーザ ID",
    description: "この Cc の持ち主の Slack ユーザ ID (カンマ区切り)。 Discord の持ち主とは別に指定する。 未設定なら Slack からは誰も操作できない。 反映は再起動。",
    kind: "string", envName: "CONCORDIA_OWNER_SLACK_IDS", dbKey: null, defaultValue: null, editable: false,
  },
  {
    key: "management.trusted_input_discord_ids", section: "management",
    label: "持ち主が許した相手: Discord ユーザ ID",
    description: "持ち主が許した相手の Discord ユーザ ID (カンマ区切り)。 保留を飛ばせるのは組織の API キーで動くセッションへの入力だけで、 持ち主の個人契約のセッションへの入力は保留して持ち主が採る。 起動・承認・回答・操作はできない。 反映は再起動。",
    kind: "string", envName: "CONCORDIA_TRUSTED_INPUT_DISCORD_IDS", dbKey: null, defaultValue: null, editable: false,
  },
  {
    key: "management.trusted_input_slack_ids", section: "management",
    label: "持ち主が許した相手: Slack ユーザ ID",
    description: "持ち主が許した相手の Slack ユーザ ID (カンマ区切り)。 保留を飛ばせるのは組織の API キーで動くセッションへの入力だけで、 持ち主の個人契約のセッションへの入力は保留して持ち主が採る。 起動・承認・回答・操作はできない。 反映は再起動。",
    kind: "string", envName: "CONCORDIA_TRUSTED_INPUT_SLACK_IDS", dbKey: null, defaultValue: null, editable: false,
  },
];
