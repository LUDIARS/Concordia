/**
 * 依頼者メモの公開ページを Cc が読み、 技術レベルを判定して依頼者メモへ保存するユースケース
 * (spec/feature/tech-consultation.md §3.2)。 相談セッションの権限は使わない。
 * 読んだ本文・URL・判定はログへ出さない (CC-DLG-INV-04)。
 *
 * @implements SPEC-CONSULT-SKILL-SOURCE
 */

import type { RequesterIdentity, RequesterProfileRow, RequesterProfilesRepo } from "../db/requester-profiles-repo.js";
import { githubUserOf, type ProfileUrls } from "../dialogue/profile-urls.js";
import { buildSkillAssessmentPrompt, parseSkillAssessment } from "../dialogue/skill-assessment.js";
import { createDiscussionLinkReader } from "../team-discussion-conversation/discussion-link-reader.js";
import { runClaude } from "../rules/claude-runner.js";
import { readGitHubPublicMaterial } from "./github-public-material.js";

export interface RequesterSkillAssessorPorts {
  profiles: Pick<RequesterProfilesRepo, "find" | "upsert">;
  readGitHub?(user: string): Promise<string | null>;
  /** 公開ページ 1 枚の本文。 読めなければ null。 */
  readPage?(url: string): Promise<string | null>;
  /** ツール無しの会話専用モデル。 失敗は null。 */
  runModel?(prompt: string): Promise<string | null>;
  warn?(message: string): void;
}

export interface RequesterSkillAssessor {
  /**
   * 渡した URL を依頼者メモに登録し、 判定が無ければ公開ページを読んで判定する。 級を返し、
   * 級が無い (URL が無い・読めない・判定しない) なら null。 例外は投げない。
   * onReading は公開ページを読み始めるときに 1 回呼ぶ (待たせる前の一言に使う)。
   */
  assess(identity: RequesterIdentity, urls?: ProfileUrls, onReading?: () => void): Promise<string | null>;
}

const MODEL_TIMEOUT_MS = 90_000;
const PAGE_TIMEOUT_MS = 15_000;

// 同じ人の同じ URL を Bot と API から同時に読まない。
const inFlight = new Map<string, Promise<void>>();

export function createRequesterSkillAssessor(ports: RequesterSkillAssessorPorts): RequesterSkillAssessor {
  const readGitHub = ports.readGitHub ?? ((user: string) => readGitHubPublicMaterial(user));
  const readPage = ports.readPage ?? readPublicPage;
  const runModel = ports.runModel ?? runConversationModel;

  const judge = async (identity: RequesterIdentity, target: RequesterProfileRow, onReading?: () => void) => {
    onReading?.();
    const parts: Array<{ source: "public_code" | "portfolio"; text: string }> = [];
    const user = target.github_url ? githubUserOf(target.github_url) : null;
    const read = async (source: "public_code" | "portfolio", load: () => Promise<string | null>) => {
      try {
        const text = await load();
        if (text) parts.push({ source, text });
      } catch (error) {
        // 理由の種類だけを残す (URL や本文を含む例外文は出さない)。
        ports.warn?.(`requester skill source unavailable source=${source} error=${(error as Error).name}`);
      }
    };
    if (user) await read("public_code", () => readGitHub(user));
    if (target.portfolio_url) await read("portfolio", () => readPage(target.portfolio_url));
    if (parts.length === 0) return;
    const output = await runModel(buildSkillAssessmentPrompt(parts.map((part) => part.text).join("\n\n")));
    const assessment = output ? parseSkillAssessment(output) : null;
    if (!assessment) {
      ports.warn?.("requester skill assessment unavailable");
      return;
    }
    // 読んでいる間に URL が替わった・判定が入ったときは、 古い読みで上書きしない。
    const current = ports.profiles.find(identity);
    if (!current || current.assessed_at !== null || current.github_url !== target.github_url
      || current.portfolio_url !== target.portfolio_url) return;
    ports.profiles.upsert(identity, {
      assessed_level: assessment.level,
      assessment_strengths: assessment.strengths,
      assessment_concerns: assessment.concerns,
      assessment_ai_assistance: assessment.aiAssistance,
      assessment_basis: assessment.basis,
      assessment_source: parts[0]!.source,
    });
  };

  return {
    async assess(identity, urls, onReading) {
      try {
        const given = {
          ...(urls?.github ? { github_url: urls.github } : {}),
          ...(urls?.portfolio ? { portfolio_url: urls.portfolio } : {}),
        };
        const profile = Object.keys(given).length > 0
          ? ports.profiles.upsert(identity, given)
          : ports.profiles.find(identity);
        if (!profile) return null;
        if (profile.assessed_at === null && (profile.github_url || profile.portfolio_url)) {
          const key = JSON.stringify([profile.id, profile.github_url, profile.portfolio_url]);
          let running = inFlight.get(key);
          if (!running) {
            running = judge(identity, profile, onReading).finally(() => inFlight.delete(key));
            inFlight.set(key, running);
          }
          await running;
        }
        return ports.profiles.find(identity)?.assessed_level || null;
      } catch (error) {
        ports.warn?.(`requester skill assessment failed error=${(error as Error).name}`);
        return null;
      }
    },
  };
}

async function readPublicPage(url: string): Promise<string | null> {
  const read = await createDiscussionLinkReader({ timeoutMs: PAGE_TIMEOUT_MS })(url, AbortSignal.timeout(PAGE_TIMEOUT_MS));
  return read.status === "read" ? read.text : null;
}

async function runConversationModel(prompt: string): Promise<string | null> {
  const result = await runClaude(prompt, {
    model: "sonnet", conversationOnly: true, recordPrompt: false, timeoutMs: MODEL_TIMEOUT_MS,
  });
  return result.ok ? result.stdout : null;
}
