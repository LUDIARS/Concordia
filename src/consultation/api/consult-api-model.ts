/**
 * 相談をどの API・どのモデルで動かすかを決める (純関数)。
 *
 * 役職の振り分けは従来どおり (consult-model.ts の consultModelForRole): デザイナー・サウンドは Astra、 それ以外は Opus。
 * - Opus → Anthropic Messages API。 モデルは `claude-opus-5-5` (claude-api スキルの現行 Opus、 2026-12-06 確認)。
 *   env `CONCORDIA_CONSULT_ANTHROPIC_MODEL` で差し替えられる。
 * - Astra → OpenAI Responses API。 モデルは役割表の codex `astra` (相談が従来使っていたモデル)。
 *   env `CONCORDIA_CONSULT_OPENAI_MODEL` で差し替えられる。 役割表で決まらなければ起動しない。
 * - OpenAI の経路は実キーでの確認が済むまで設定で閉じる (既定。 CONCORDIA_CONSULT_OPENAI_ENABLED)。 閉じている間、
 *   役職で Astra になる相談は Anthropic で動かし、 起動要求が codex を明示したら起動しない (503)。
 * effort は従来どおり medium。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §5
 */
import { consultModelForRole, CONSULT_EFFORT } from "../consult-model.js";

export type ConsultApiVendor = "anthropic" | "openai";

export interface ConsultApiTarget {
  vendor: ConsultApiVendor;
  model: string;
  effort: typeof CONSULT_EFFORT;
}

export const CONSULT_ANTHROPIC_MODEL_ENV = "CONCORDIA_CONSULT_ANTHROPIC_MODEL";
export const CONSULT_OPENAI_MODEL_ENV = "CONCORDIA_CONSULT_OPENAI_MODEL";
/** Anthropic の相談の既定モデル (claude-api スキルの現行 Opus。 日付の接尾辞は付けない)。 */
export const CONSULT_ANTHROPIC_DEFAULT_MODEL = "claude-opus-5-5";
/** モデルが決まらないときの識別子 (503)。 */
export const CONSULT_API_MODEL_UNAVAILABLE = "consult_api_model_unavailable";

const MODEL_ID = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,127}$/;

function usableModel(value: string | null | undefined): string | null {
  const trimmed = value?.trim() ?? "";
  return MODEL_ID.test(trimmed) ? trimmed : null;
}

/** OpenAI の経路を閉じているときに codex を明示した起動の識別子 (503)。 */
export const CONSULT_API_OPENAI_DISABLED = "consult_api_openai_disabled";

/** 起動要求が provider / モデルを明示したときの識別子 (400)。 Claude・Codex 以外は API で動かせない。 */
export const CONSULT_API_PROVIDER_UNSUPPORTED = "consult_api_provider_unsupported";

/**
 * 起動要求 (フォーラムのモデル選択・テンプレート) が provider とモデルを明示したときの呼び出し先。
 * claude → Anthropic、 codex → OpenAI。 モデル ID は呼び出し側が役割表で解決したもの (`[1m]` は CLI だけの接尾辞なので外す)。
 */
export function explicitConsultApiTarget(input: {
  provider: string;
  modelId: string | null;
}): { ok: true; target: ConsultApiTarget } | { ok: false; error: string } {
  const model = usableModel(input.modelId?.replace(/\[1m\]$/i, ""));
  if (input.provider === "claude") {
    return { ok: true, target: { vendor: "anthropic", model: model ?? CONSULT_ANTHROPIC_DEFAULT_MODEL, effort: CONSULT_EFFORT } };
  }
  if (input.provider === "codex") {
    if (!model) return { ok: false, error: CONSULT_API_MODEL_UNAVAILABLE };
    return { ok: true, target: { vendor: "openai", model, effort: CONSULT_EFFORT } };
  }
  return { ok: false, error: `${CONSULT_API_PROVIDER_UNSUPPORTED}: ${input.provider}` };
}

export function resolveConsultApiTarget(input: {
  roleTitle: string | null | undefined;
  env: Readonly<Record<string, string | undefined>>;
  /** 役割表の codex `astra` のモデル ID (決まらなければ null)。 */
  astraModel: string | null;
  /** OpenAI の経路を開けているか。 */
  openAiEnabled: boolean;
}): { ok: true; target: ConsultApiTarget } | { ok: false; error: string } {
  if (input.openAiEnabled && consultModelForRole(input.roleTitle) === "astra") {
    const model = usableModel(input.env[CONSULT_OPENAI_MODEL_ENV]) ?? usableModel(input.astraModel);
    if (!model) return { ok: false, error: CONSULT_API_MODEL_UNAVAILABLE };
    return { ok: true, target: { vendor: "openai", model, effort: CONSULT_EFFORT } };
  }
  const model = usableModel(input.env[CONSULT_ANTHROPIC_MODEL_ENV]) ?? CONSULT_ANTHROPIC_DEFAULT_MODEL;
  return { ok: true, target: { vendor: "anthropic", model, effort: CONSULT_EFFORT } };
}
