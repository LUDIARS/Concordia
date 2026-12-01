/**
 * `/consult` のモーダル (事前ヒアリングの 4 項目) と承認ボタンの面 (spec/feature/tech-consultation.md §3 §4)。
 * 形の組み立てと読み取りだけを持つ。 受付の判断は consult-flow.ts。
 *
 * @implements SPEC-CONSULT-INTAKE
 * @implements SPEC-CONSULT-PRIVATE
 * @implements SPEC-CONSULT-ROLE-SOURCE
 * @implements SPEC-CONSULT-SKILL-SOURCE
 */

import {
  ActionRowBuilder,
  ButtonBuilder,
  ButtonStyle,
  ModalBuilder,
  TextInputBuilder,
  TextInputStyle,
} from "discord.js";
import { findConsultRoleWord } from "../consultation/consult-role.js";
import {
  CONSULT_INTAKE_LABELS,
  MAX_CONSULT_INTAKE_FIELD_CHARS,
  normalizeConsultIntake,
  type ConsultIntake,
  type ConsultIntakeDefaults,
} from "../dialogue/intake.js";

export const CONSULT_CUSTOM_ID_PREFIX = "consult:";
export const CONSULT_MODAL_PREFIX = `${CONSULT_CUSTOM_ID_PREFIX}modal:`;
export const CONSULT_APPROVE_PREFIX = `${CONSULT_CUSTOM_ID_PREFIX}approve:`;
/** 閉じた相談の再開・チャンネル削除 (相談者本人の操作、 tech-consultation.md §7)。 */
export const CONSULT_RESUME_PREFIX = `${CONSULT_CUSTOM_ID_PREFIX}resume:`;
export const CONSULT_DELETE_PREFIX = `${CONSULT_CUSTOM_ID_PREFIX}delete:`;

/** Discord のモーダル題名は 45 文字まで。 */
const MAX_MODAL_TITLE = 45;
/** Discord の短文入力の既定値・上限。 */
const MAX_SHORT_INPUT = 200;
/** 公開 URL の入力欄 (GitHub とポートフォリオを空白区切りで 2 本まで)。 */
const PROFILE_URL_INPUT = "profile_url";
const MAX_PROFILE_URL_INPUT = 1_000;

export function isConsultCustomId(customId: string): boolean {
  return customId.startsWith(CONSULT_CUSTOM_ID_PREFIX);
}

export function buildConsultModal(input: {
  departmentId: string;
  departmentName: string;
  defaults?: ConsultIntakeDefaults | null;
  /** 本人の Discord ロールから決まった役職。 あれば役職の入力欄を出さない (§3.1)。 */
  roleFromDiscord?: string | null;
}): ModalBuilder {
  const field = (id: keyof ConsultIntake, style: TextInputStyle, required: boolean, placeholder: string, value?: string) => {
    const text = new TextInputBuilder()
      .setCustomId(id)
      .setLabel(CONSULT_INTAKE_LABELS[id])
      .setStyle(style)
      .setRequired(required)
      .setPlaceholder(placeholder)
      .setMaxLength(style === TextInputStyle.Short ? MAX_SHORT_INPUT : MAX_CONSULT_INTAKE_FIELD_CHARS);
    const initial = value?.trim().slice(0, MAX_SHORT_INPUT);
    if (initial) text.setValue(initial);
    return new ActionRowBuilder<TextInputBuilder>().addComponents(text);
  };
  // 公開ページからの判定がある人には級を入れておき、 無い人には読む URL を任意で尋ねる (§3.2)。
  const assessed = input.defaults?.assessed_level?.trim() ?? "";
  const profileUrlRow = () => {
    const text = new TextInputBuilder()
      .setCustomId(PROFILE_URL_INPUT)
      .setLabel("GitHub / ポートフォリオの公開 URL")
      .setStyle(TextInputStyle.Short)
      .setRequired(false)
      .setPlaceholder("https://github.com/… (技術レベルの判断に読みます)")
      .setMaxLength(MAX_PROFILE_URL_INPUT);
    const initial = input.defaults?.profile_url?.trim().slice(0, MAX_PROFILE_URL_INPUT);
    if (initial) text.setValue(initial);
    return new ActionRowBuilder<TextInputBuilder>().addComponents(text);
  };
  return new ModalBuilder()
    .setCustomId(`${CONSULT_MODAL_PREFIX}${input.departmentId}`)
    .setTitle(`${input.departmentName}へのプライベート相談`.slice(0, MAX_MODAL_TITLE))
    .addComponents(
      field("topic", TextInputStyle.Paragraph, true, "何について知りたいか"),
      field("skill_level", TextInputStyle.Short, false, assessed ? "初級 / 中級 / 上級、または経験年数" : "初級 / 中級 / 上級 (URL を書くなら空でよい)",
        assessed || input.defaults?.skill_level),
      ...(assessed ? [] : [profileUrlRow()]),
      ...(input.roleFromDiscord ? [] : [
        field("role_title", TextInputStyle.Short, true, "エンジニア / デザイナー / マネージャーなど",
          // 以前の自由記述が残っていても、 既定値には役職語だけを入れる。
          findConsultRoleWord(input.defaults?.role_title)?.title),
      ]),
      field("purpose", TextInputStyle.Paragraph, false, "何のために知りたいか (知ること自体が目的でも構いません)"),
    );
}

/** モーダル送信を読む。 この面のものでなければ null。 */
export function readConsultModal(interaction: {
  customId: string;
  fields: { getTextInputValue(customId: string): string };
}): { departmentId: string; intake: ConsultIntake; profileUrl: string } | null {
  if (!interaction.customId.startsWith(CONSULT_MODAL_PREFIX)) return null;
  const departmentId = interaction.customId.slice(CONSULT_MODAL_PREFIX.length);
  if (!departmentId) return null;
  const read = (id: keyof ConsultIntake | typeof PROFILE_URL_INPUT): string => {
    try {
      return interaction.fields.getTextInputValue(id);
    } catch {
      // 任意項目 (目的) が空で送られたときは入力欄自体が無いことがある。
      return "";
    }
  };
  return {
    departmentId,
    profileUrl: read(PROFILE_URL_INPUT).trim(),
    intake: normalizeConsultIntake({
      topic: read("topic"),
      skill_level: read("skill_level"),
      role_title: read("role_title"),
      purpose: read("purpose"),
    }),
  };
}

export function buildConsultApprovalRow(consultationId: string): ActionRowBuilder<ButtonBuilder> {
  return new ActionRowBuilder<ButtonBuilder>().addComponents(
    new ButtonBuilder()
      .setCustomId(`${CONSULT_APPROVE_PREFIX}${consultationId}`)
      .setLabel("起動を承認")
      .setStyle(ButtonStyle.Primary),
  );
}

export function parseConsultApproval(customId: string): string | null {
  if (!customId.startsWith(CONSULT_APPROVE_PREFIX)) return null;
  return customId.slice(CONSULT_APPROVE_PREFIX.length) || null;
}

export function buildConsultClosedRow(consultationId: string): ActionRowBuilder<ButtonBuilder> {
  return new ActionRowBuilder<ButtonBuilder>().addComponents(
    new ButtonBuilder().setCustomId(`${CONSULT_RESUME_PREFIX}${consultationId}`).setLabel("セッションを再開").setStyle(ButtonStyle.Primary),
    new ButtonBuilder().setCustomId(`${CONSULT_DELETE_PREFIX}${consultationId}`).setLabel("チャンネルを削除").setStyle(ButtonStyle.Danger),
  );
}

export function parseConsultLifecycle(customId: string): { action: "resume" | "delete"; consultationId: string } | null {
  const action = customId.startsWith(CONSULT_RESUME_PREFIX) ? "resume" : customId.startsWith(CONSULT_DELETE_PREFIX) ? "delete" : null;
  if (!action) return null;
  const consultationId = customId.slice((action === "resume" ? CONSULT_RESUME_PREFIX : CONSULT_DELETE_PREFIX).length);
  return consultationId ? { action, consultationId } : null;
}
