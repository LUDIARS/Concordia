/**
 * 持ち主でない人の操作を、 持ち主への依頼として伝える (spec/setup/owner-principal.md)。
 *
 * 起動などを持ち主以外が求めたとき、 Cc は実行せずに「持ち主に依頼として伝えた」と返し、
 * 持ち主へ通知を出す (設計 v0.3 第 3 部「操作の権限」)。 ここは platform に依らない
 * 文言の組み立てと、 宛先ごとの送信の束ね方だけを持つ。 実際の送信 (Discord の DM・
 * Slack の DM) は呼び出し側が `send` として渡す。
 */

import type { OwnerPlatform } from "./owner-principal.js";

export interface OwnerRequestNotice {
  platform: OwnerPlatform;
  /** 依頼した人の platform ユーザー ID。 */
  requesterId: string;
  /** 求められた操作の短い説明 (例: "Session フォーラムでの起動")。 */
  action: string;
  /** 依頼が出た場所 (チャンネル / スレッドの ID)。 */
  whereId?: string | null;
  /** 依頼の中身 (投稿の題名・コマンド引数など)。 他者の文章なのでデータとして引用する。 */
  detail?: string | null;
}

/** 通知を出せたときに依頼者へ返す文言。 */
export const OWNER_REQUEST_FORWARDED_REPLY =
  "この操作はこの Cc の持ち主だけが行えます。持ち主に依頼として伝えました。";

/** 持ち主へ伝えられなかったとき (持ち主の未設定・送信失敗) に返す文言。 */
export const OWNER_REQUEST_UNDELIVERED_REPLY =
  "この操作はこの Cc の持ち主だけが行えます。持ち主に伝えられなかったため、持ち主へ直接依頼してください。";

/** 持ち主だけが行える操作を、 持ち主以外が試したときの文言 (依頼としては伝えない操作用)。 */
export const OWNER_ONLY_REPLY = "この操作はこの Cc の持ち主だけが行えます。";

const MAX_DETAIL_LENGTH = 500;

function quote(text: string): string {
  const trimmed = text.trim().slice(0, MAX_DETAIL_LENGTH);
  return trimmed.split(/\r?\n/).map((line) => `> ${line}`).join("\n");
}

/** 持ち主へ送る本文。 Discord と Slack はどちらも `<@id>` / `<#id>` で表記する。 */
export function formatOwnerRequestNotice(notice: OwnerRequestNotice): string {
  const lines = [
    `Cc: <@${notice.requesterId}> さんから「${notice.action}」の依頼がありました。持ち主ではないため実行していません。`,
  ];
  if (notice.whereId) lines.push(`場所: <#${notice.whereId}>`);
  const detail = notice.detail?.trim();
  if (detail) lines.push("依頼の内容 (依頼者の文章):", quote(detail));
  lines.push("実行するかどうかは持ち主が決めてください。");
  return lines.join("\n");
}

export interface OwnerRequestDelivery {
  ownerIds: readonly string[];
  send: (ownerId: string, text: string) => Promise<void>;
  log: { warn: (message: string) => void };
}

/**
 * 持ち主全員へ通知する。 1 人にでも届いたら true。 誰にも届かなければ false
 * (呼び出し側は「伝えた」と返さない)。
 */
export async function deliverOwnerRequestNotice(
  delivery: OwnerRequestDelivery,
  notice: OwnerRequestNotice,
): Promise<boolean> {
  if (delivery.ownerIds.length === 0) {
    delivery.log.warn(`owner request not forwarded: no owner configured platform=${notice.platform}`);
    return false;
  }
  const text = formatOwnerRequestNotice(notice);
  let delivered = false;
  for (const ownerId of delivery.ownerIds) {
    try {
      await delivery.send(ownerId, text);
      delivered = true;
    } catch (error) {
      delivery.log.warn(
        `owner request notice failed platform=${notice.platform} owner=${ownerId}: ${(error as Error).message}`,
      );
    }
  }
  return delivered;
}

/** 通知の結果に応じて依頼者へ返す文言。 */
export function ownerRequestReply(delivered: boolean): string {
  return delivered ? OWNER_REQUEST_FORWARDED_REPLY : OWNER_REQUEST_UNDELIVERED_REPLY;
}
