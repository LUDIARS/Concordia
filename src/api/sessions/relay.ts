import { ADMIN_TOKEN_HEADER, decideAdminActor } from "../../admin/admin-actor.js";
import { httpInjectSourceRefusal, WEB_UI_INJECT_SOURCE } from "../../personal-contract/inject-origin.js";
import { INTERNAL_ACTOR_TOKEN_HEADER, internalActorVerified } from "../../shared/internal-actor-token.js";
import { WIDGET_CALLER_TOKEN_HEADER, widgetCallerVerified } from "../../shared/widget-caller-token.js";
import { ENTER_KEY_TEXT } from "../../platform/enter-key.js";
import type { Hono } from "hono";
import { HUMAN_CONVERSATION_KEY } from "../../control/inject-context-presence.js";
import { withRevisorContinuation } from "../../shared/revisor-terminal-notice.js";
import { requestStartupPolicyRefresh } from "./startup-policy-check.js";
import type { ProcessManager } from "../../processes/manager.js";
import type { ProviderName, SessionStatus } from "../../shared/types.js";
import type { SessionsApiDeps } from "./deps.js";
import type { ConcordiaEvent } from "../../events.js";
import { eventBus, runCompaction, makeCompactionIO, collectRecentContext, generateHandoff, runClaude, resolveLictorTarget, fetchFromLictor, LICTOR_SLOW_FETCH_TIMEOUT_MS, spawnSession, claimPendingDelegationSpawn, recordPendingRelictor, claimPendingRelictor, runSessionEndFlow, stopSessionByLictorPid, isPidAlive, parseLictorPid, parseAgentClientPid, emitAutoSessionEndInject, pickSessionEndInjectText, AUTO_SESSION_END_INJECT_SOURCE, lastHumanRequester, prefixRequesterTag, parseGoalInput, readGoalFromMetadata, mergeGoalIntoMetadata, buildCollaborationContextPacket, parseInjectSource, log, PROMPT_LOG_PREVIEW_CHARS, FORCE_EXIT_GRACE_MS, RELICTOR_INJECT_SOURCE, RELICTOR_REINJECT_HEADER, StartSchema, PatchSchema, EventSchema, InjectSchema, GoalSchema, TranscriptFrameSchema, PermissionRequestSchema, PermissionResponseSchema, TitleSuggestionSchema, TitleSetSchema, PendingQuestionSchema, AnswerQuestionSchema, ForkSchema, toSpawnProvider, buildAdvisory, serializeSession, syntheticPurgedSession, proxyGet, nowSec, logInactiveTranscriptPost, safeParse, parseMeta } from "./runtime.js";
import { withinTeardownGrace } from "../../platform/session-teardown-grace.js";
import { resolveInstructor } from "../../staff/instructor.js";
import { recordHumanInjectFragments } from "./inject-fragments.js";
import { decideInjectReceiver, SESSION_NOT_CONNECTED_ERROR } from "./inject-receiver-policy.js";
import { captureAgyUsageBinding } from "./agy-usage-binding.js";
import { buildConsultationRefusalFrame } from "./consultation-refusal-frame.js";

function assistantTextOf(kind: string, payload: unknown): string | null {
  if (kind !== "text" || !payload || typeof payload !== "object") return null;
  const value = payload as { role?: unknown; text?: unknown };
  return value.role === "assistant" && typeof value.text === "string" ? value.text : null;
}

export function registerRelayRoutes(app: Hono, deps: SessionsApiDeps): void {
  const agyBindingRequests = new Set<string>();
  app.post("/:id/transcript-frame", async (c) => {
    const id = c.req.param("id");
    const session = await deps.repo.findSession(id);
    if (!session) return c.json({ error: "not_found" }, 404);
    const body = await c.req.json().catch(() => null);
    const parsed = TranscriptFrameSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: parsed.error.message }, 400);
    const content = parsed.data.payload as { role?: unknown; text?: unknown } | null;
    if (session.provider === "antigravity-cli" && session.status === "active" && !agyBindingRequests.has(id)
        && parsed.data.kind === "text" && (content?.role === "user" || content?.role === "assistant")) {
      agyBindingRequests.add(id);
      void captureAgyUsageBinding(deps.repo, session)
        .catch(() => log.debug({ session_id: id }, "agy usage binding unavailable; retry on next text frame"))
        .finally(() => agyBindingRequests.delete(id));
    }
    if (!(parsed.data.kind === "text" && content?.role === "user") && deps.consultationSafety) {
      const safety = await deps.consultationSafety.check({ sessionId: id, phase: "output", text: JSON.stringify(parsed.data.payload) });
      if (safety.blocked) {
        // Replace before every persistence/projection/relay path, so refusal is visible without copying content.
        const refusal = buildConsultationRefusalFrame(parsed.data.kind, parsed.data.payload);
        parsed.data.kind = refusal.kind;
        parsed.data.payload = refusal.payload;
      }
    }
    // thinking は既定で Concordia の DB / WebUI / 中継へ載せない。保持先は provider
    // 自身のローカル transcript に限り、設定を明示的に有効化したときだけ流通させる。
    const relayThinking = parsed.data.kind !== "thinking" || await deps.isThinkingEnabled?.(id) === true;
    const ts = nowSec();
    if (session.status === "active") await deps.repo.updateHeartbeat(id, ts);
    const discordRow = await deps.channelDirectory.findSessionChannel(id);
    // teardown 猶予: DELETE /v1/sessions/:id は status を即 "ended" にするが、
    // 子プロセス exit 直後の最終応答 frame はその数秒後に届く。 厳密 active 判定だと
    // ユーザから見て「返事が来ない」になるため、 ended 直後は broadcast を許す
    // (egress 側の isActiveRelayTarget と同じ窓)。
    const activeRelayTarget =
      discordRow?.status === "active" &&
      (session.status === "active" ||
        withinTeardownGrace(session.status, session.ended_at ?? null, ts));

    // 永続化: 失敗してもログ流通は止めず、 続けて WS broadcast に進む
    // (永続化失敗は dispatcher / 監視への副作用が無いため安全)
    let persisted = false;
    if (relayThinking) {
      try {
        persisted = deps.transcriptLogs.insert({
          session_id: id,
          seq: parsed.data.seq,
          ts,
          kind: parsed.data.kind,
          payload: parsed.data.payload,
        });
      } catch (err) {
        log.warn(
          { session_id: id, seq: parsed.data.seq, err: (err as Error).message },
          "transcript_logs insert failed; falling back to WS-only broadcast",
        );
      }
    }

    // 親の発言の repo-brief ブロックをリポ担当の依頼として受け取る (session-auto-succession.md §3.3)。
    // provider によらず Lictor が transcript を送るので、 ここが Claude / Codex 共通の受け口。
    const repoBriefText = assistantTextOf(parsed.data.kind, parsed.data.payload);
    // 同じ frame が再送されても、 担当の状態遷移 (requested→spawning は 1 回だけ) が二重 spawn を防ぐ。
    if (repoBriefText && deps.repoAgents && session.status === "active") {
      void deps.repoAgents.onAssistantText(id, repoBriefText).catch((err: unknown) => {
        // frame の受信 (ログ流通) を担当の起動失敗で止めない。 失敗はログで観測する。
        log.warn({ session_id: id, err: (err as Error).message }, "repo-brief handling failed");
      });
    }

    const transcriptEvent = {
      type: "transcript.frame",
      target_session_id: id,
      seq: parsed.data.seq,
      kind: parsed.data.kind,
      payload: parsed.data.payload,
      ts,
    } satisfies Extract<ConcordiaEvent, { type: "transcript.frame" }>;

    // ユーザ指示テキスト (kind="text" + payload.role="user") を構造化ログに残す.
    // Lictor → Concordia 転送経路の「いま何を頼まれて動いているか」 を後追いできるようにする目的.
    if (!activeRelayTarget) {
      // External relay suppression must not suppress the canonical internal work stream.
      // Active relay targets reach the same projector through eventBus below.
      // 投影し終えてから応答する (同じセッションの後続 frame と順序が入れ替わらないように)。
      if (relayThinking) await deps.projectSessionEvent(transcriptEvent);
      logInactiveTranscriptPost(id, parsed.data.seq, parsed.data.kind, {
        sessionStatus: session.status,
        discordStatus: discordRow?.status ?? null,
        persisted,
      });
      return c.json({ ok: true, persisted, inactive: true, suppressed: !relayThinking });
    }

    if (parsed.data.kind === "text") {
      const p = parsed.data.payload as { role?: unknown; text?: unknown } | null;
      if (p && p.role === "user" && typeof p.text === "string") {
        const fullLen = p.text.length;
        const preview = p.text.length > PROMPT_LOG_PREVIEW_CHARS
          ? p.text.slice(0, PROMPT_LOG_PREVIEW_CHARS) + "…"
          : p.text;
        log.info(
          { session_id: id, seq: parsed.data.seq, length: fullLen, text: preview },
          "user prompt forwarded via transcript",
        );
      }
    }
    if (relayThinking) eventBus.emit(transcriptEvent);
    return c.json({ ok: true, persisted, suppressed: !relayThinking });
  });

app.get("/:id/discord-channels", async (c) => {
    const id = c.req.param("id");
    if (!await deps.repo.findSession(id)) return c.json({ error: "not_found" }, 404);
    const row = await deps.channelDirectory.findSessionChannel(id);
    const meta = deps.channelDirectory.listMetaChannels();
    return c.json({
      ok: true,
      session_channel_id: row?.channel_id ?? null,
      session_channel_status: row?.status ?? null,
      meta_channels: meta,
    });
  });

app.get("/:id/transcript", async (c) => {
    const id = c.req.param("id");
    const q = c.req.query();
    const sinceId = q.since_id ? Number(q.since_id) : undefined;
    const hasSince = Number.isFinite(sinceId);
    const total = await deps.transcriptLogs.countBySession(id);
    if (!await deps.repo.findSession(id) && total === 0) {
      return c.json({ error: "not_found" }, 404);
    }
    const limit = q.limit ? Number(q.limit) : undefined;
    // tail は opt-in. 数千 frame あるセッションを開いたとき先頭(起動直後の raw)ではなく
    // 直近を見せたい viewer が ?tail=1 を付ける. since_id 指定時は前方ページングなので無効.
    const tail = !hasSince && (q.tail === "1" || q.tail === "true");
    const entries = await deps.transcriptLogs.listBySession(id, {
      since_id: hasSince ? sinceId : undefined,
      limit: Number.isFinite(limit) ? limit : undefined,
      tail,
    });
    return c.json({
      session_id: id,
      total,
      entries,
      // 連続 pull したい client 向けに、 次回 since_id に使える highest id を返す.
      next_since_id: entries.length > 0 ? entries[entries.length - 1].id : sinceId ?? 0,
    });
  });

app.get("/:id/fs/read", async (c) => {
    const target = await resolveLictorTarget(deps.repo, c.req.param("id"));
    if ("error" in target) return c.json({ error: target.error }, 404);
    return await proxyGet(c, target.port, `/v1/fs/read?${c.req.url.split("?")[1] ?? ""}`);
  });

app.get("/:id/fs/list", async (c) => {
    const target = await resolveLictorTarget(deps.repo, c.req.param("id"));
    if ("error" in target) return c.json({ error: target.error }, 404);
    return await proxyGet(c, target.port, `/v1/fs/list?${c.req.url.split("?")[1] ?? ""}`);
  });

app.get("/:id/fs/grep", async (c) => {
    const target = await resolveLictorTarget(deps.repo, c.req.param("id"));
    if ("error" in target) return c.json({ error: target.error }, 404);
    // grep は ripgrep が大きな木を走ることがあるので既定より長く取る。
    return await proxyGet(
      c,
      target.port,
      `/v1/fs/grep?${c.req.url.split("?")[1] ?? ""}`,
      LICTOR_SLOW_FETCH_TIMEOUT_MS,
    );
  });

app.post("/:id/inject", async (c) => {
    const id = c.req.param("id");
    const target = await deps.repo.findSession(id);
    if (!target) return c.json({ error: "not_found" }, 404);
    const body = await c.req.json().catch(() => null);
    const parsed = InjectSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: parsed.error.message }, 400);
    if (deps.injectReceivers && decideInjectReceiver({
      metadata: target.metadata, hasReceiver: deps.injectReceivers.has(id),
    }) === "not_connected") {
      log.warn({ session_id: id, source: parsed.data.source ?? null }, "inject refused: session has no live WebSocket");
      return c.json({ error: SESSION_NOT_CONNECTED_ERROR }, 409);
    }
    const ts = nowSec();
    const src = parsed.data.source ?? null;
    // WebUI の入力 (source "web-ui") は個人契約のセッションへ持ち主の入力として届く出所なので、管理トークンが
    // 一致したときだけ名乗れる (spec/feature/personal-contract-auto-stop.md)。
    if (src === WEB_UI_INJECT_SOURCE) {
      const token = decideAdminActor(c.req.header(ADMIN_TOKEN_HEADER)?.trim() || null, deps.adminActorToken ?? null);
      if (!token.allowed) {
        if (token.reason === "missing") return c.json({ error: "admin_token_required" }, 401);
        if (token.reason === "mismatch") return c.json({ error: "admin_token_mismatch" }, 403);
        return c.json({ error: "admin_token_not_configured" }, 403);
      }
    }
    // 出所の自己申告を塞ぐ (spec/feature/personal-contract-auto-stop.md)。Enter キー・持ち主の発言 (discord:/slack:)・
    // プロセス内の出所は、内部トークンを付けた Bot・chat-worker の要求だけが名乗れる。Enter キーは本文が Enter キーのときだけ。
    const sourceRefusal = httpInjectSourceRefusal({
      source: src,
      text: parsed.data.text,
      enterKeyText: ENTER_KEY_TEXT,
      internalActorVerified: internalActorVerified(c.req.header(INTERNAL_ACTOR_TOKEN_HEADER), deps.internalActorToken),
      widgetCallerVerified: widgetCallerVerified(c.req.header(WIDGET_CALLER_TOKEN_HEADER), deps.widgetCallerToken),
    });
    if (sourceRefusal) return c.json({ error: sourceRefusal.error }, sourceRefusal.status);
    if (deps.consultationSafety) {
      const safety = await deps.consultationSafety.check({ sessionId: id, phase: "prompt", text: parsed.data.text });
      if (safety.blocked) return c.json({ error: "consultation_policy_blocked", reason: safety.reason }, 403);
    }
    // 人間メッセージ (source="discord:<uid>:…" / "slack:<uid>:…") なら発言者名を session.inject に
    // 載せて、相手プラットフォームのミラーで「誰の発言か」を出せるようにする。
    // 発言者を名簿 (participants) へ自動登録することはしない (目的の限定。spec/data/log-retention.md §5)。
    // /enter 等の制御 inject (source 例 "discord-enter") はコロン区切りでないため除外。
    let authorLabel: string | null = null;
    // 複数名同時利用に備え、人間 inject は本文に「誰の指示か」を前置して AI に起因者を
    // 明示する。AskUserQuestion の @メンションは後追いで source(=uid 埋め込み) を読む。
    let injectText = withRevisorContinuation(src, parsed.data.text);
    const sourceInfo = parseInjectSource(src);
    const givenAuthorLabel = parsed.data.author_label?.trim();
    if (sourceInfo.platform && sourceInfo.userId && givenAuthorLabel) {
      authorLabel = givenAuthorLabel;
      injectText = prefixRequesterTag(authorLabel, parsed.data.text);
    }
    eventBus.emit({
      type: "session.inject",
      target_session_id: id,
      text: injectText,
      source: src,
      author_label: authorLabel,
      ...(parsed.data.provenance ? { provenance: parsed.data.provenance } : {}),
      ts,
    });
    await deps.repo.appendEvent({
      session_id: id,
      ts,
      kind: "inject",
      // 指示者は source の ID を持ち主の判定器で引き直して決める (表示名などの自己申告は使わない)。
      payload: { text: injectText, source: src, instructor: resolveInstructor(src, deps.inputAuthority) },
    });
    if (sourceInfo.platform && sourceInfo.userId) {
      await deps.repo.mergeMetadata(id, { [HUMAN_CONVERSATION_KEY]: true });
      requestStartupPolicyRefresh(deps, id);
    }
    await recordHumanInjectFragments(deps, id, { source: src, ts, authorLabel, text: parsed.data.text });
    return c.json({ ok: true, ts });
  });
}
