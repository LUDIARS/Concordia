import { INTERNAL_ACTOR_TOKEN_HEADER, internalActorVerified } from "../../shared/internal-actor-token.js";
import type { Hono } from "hono";
import type { ProcessManager } from "../../processes/manager.js";
import type { ProviderName, SessionStatus } from "../../shared/types.js";
import type { SessionsApiDeps } from "./deps.js";
import { eventBus, runCompaction, makeCompactionIO, collectRecentContext, generateHandoff, runClaude, resolveLictorTarget, fetchFromLictor, spawnSession, claimPendingDelegationSpawn, recordPendingRelictor, claimPendingRelictor, runSessionEndFlow, stopSessionByLictorPid, isPidAlive, parseLictorPid, parseAgentClientPid, emitAutoSessionEndInject, pickSessionEndInjectText, AUTO_SESSION_END_INJECT_SOURCE, lastHumanRequester, prefixRequesterTag, parseGoalInput, readGoalFromMetadata, mergeGoalIntoMetadata, buildCollaborationContextPacket, parseInjectSource, log, PROMPT_LOG_PREVIEW_CHARS, FORCE_EXIT_GRACE_MS, RELICTOR_INJECT_SOURCE, RELICTOR_REINJECT_HEADER, StartSchema, PatchSchema, EventSchema, InjectSchema, GoalSchema, TranscriptFrameSchema, PermissionRequestSchema, PermissionResponseSchema, TitleSuggestionSchema, TitleSetSchema, PendingQuestionSchema, AnswerQuestionSchema, EscalateQuestionSchema, ForkSchema, toSpawnProvider, buildAdvisory, serializeSession, syntheticPurgedSession, proxyGet, nowSec, logInactiveTranscriptPost, safeParse, parseMeta } from "./runtime.js";
import { answerPendingQuestion, type AnswerQuestionBody } from "../../control/answer-question.js";
import { buildDelegationQuestionRelayText } from "../../delegation/coordination.js";
import { escalateQuestionToHuman } from "../../control/question-escalation.js";
import { normalizeHumanAction } from "../../control-cards/human-action.js";
import { ADMIN_TOKEN_HEADER } from "../../admin/admin-actor.js";
import { sessionRunsOnPersonalContract } from "../../personal-contract/session-contract.js";
import { qaActorRefusal } from "./qa-actor.js";
import type { Context } from "hono";
import type { SessionRow } from "../../shared/types.js";

export function registerQaRoutes(app: Hono, deps: SessionsApiDeps): void {
  // 許可応答と回答は、WebUI (管理トークン) か Bot (内部トークン) の要求だけを受ける。個人契約のセッションへの Bot の要求は、
  // 押した人が持ち主のときだけ (spec/feature/personal-contract-auto-stop.md §許可応答と回答の受け口)。
  const refuseActor = (c: Context, session: SessionRow, actor: { platform: "discord" | "slack"; user_id: string } | undefined) => {
    const refusal = qaActorRefusal({
      adminToken: c.req.header(ADMIN_TOKEN_HEADER)?.trim() || null,
      adminActorToken: deps.adminActorToken ?? null,
      internalToken: c.req.header(INTERNAL_ACTOR_TOKEN_HEADER) ?? null,
      internalActorToken: deps.internalActorToken,
      targetRunsOnPersonalContract: sessionRunsOnPersonalContract(session),
      actor: actor ?? null,
      authority: deps.inputAuthority,
    });
    return refusal ? c.json({ error: refusal.error }, refusal.status) : null;
  };
  // Inspect structured questions/permissions before their contents reach DB or another session.
  for (const route of ["permission-request", "pending-question", "answer-question", "escalate-question"]) {
    app.use(`/:id/${route}`, async (c, next) => {
      if (c.req.method !== "POST" || !deps.consultationSafety) return next();
      const id = c.req.param("id");
      if (!id || !await deps.repo.findSession(id)) return c.json({ error: "not_found" }, 404);
      const body: unknown = await c.req.json().catch(() => null);
      const decision = await deps.consultationSafety.check({ sessionId: id,
        phase: route === "answer-question" ? "prompt" : "output", text: JSON.stringify(body) });
      if (decision.blocked) return c.json({ error: "consultation_policy_blocked",
        message: "相談の情報保護のため、この操作をブロックしました。", reason: decision.reason }, 403);
      await next();
    });
  }
  app.post("/:id/permission-request", async (c) => {
    const id = c.req.param("id");
    if (!await deps.repo.findSession(id)) return c.json({ error: "not_found" }, 404);
    const body = await c.req.json().catch(() => null);
    const parsed = PermissionRequestSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: parsed.error.message }, 400);
    // Store the transition only. Tool input may contain credentials.
    await deps.repo.appendEvent({ session_id: id, ts: nowSec(), kind: "permission_requested",
      payload: { request_id: parsed.data.request_id } });
    const requester = lastHumanRequester(await deps.repo.recentEvents(id, 50));
    eventBus.emit({
      type: "session.permission_request",
      target_session_id: id,
      request_id: parsed.data.request_id,
      tool_name: parsed.data.tool_name,
      tool_input: parsed.data.tool_input,
      requester_platform: requester?.platform,
      requester_user_id: requester?.userId,
      ts: nowSec(),
    });
    return c.json({ ok: true });
  });

app.post("/:id/permission-response", async (c) => {
    const id = c.req.param("id");
    const body = await c.req.json().catch(() => null);
    const parsed = PermissionResponseSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: parsed.error.message }, 400);
    const session = await deps.repo.findSession(id);
    if (!session) return c.json({ error: "not_found" }, 404);
    const actorRefused = refuseActor(c, session, parsed.data.actor);
    if (actorRefused) return actorRefused;
    const { actor: _actor, ...lictorBody } = parsed.data;
    const target = await resolveLictorTarget(deps.repo, id);
    if ("error" in target) return c.json({ error: target.error }, 404);
    let upstream: Response;
    try {
      upstream = await fetchFromLictor(target.port, "/v1/internal/permission-response", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify(lictorBody),
      });
    } catch (err) {
      return c.json({ error: `lictor unreachable: ${(err as Error).message}` }, 502);
    }
    const text = await upstream.text();
    let json: unknown;
    try { json = JSON.parse(text); } catch { json = { raw: text }; }
    if (upstream.ok && json && typeof json === "object" && "ok" in json && json.ok === true) {
      await deps.repo.appendEvent({ session_id: id, ts: nowSec(), kind: "permission_answered",
        payload: { request_id: parsed.data.request_id } });
    }
    return c.json(json as Record<string, unknown>, upstream.status as 200);
  });

  app.post("/:id/pending-question", async (c) => {
    const id = c.req.param("id");
    if (!await deps.repo.findSession(id)) return c.json({ error: "not_found" }, 404);
    const body = await c.req.json().catch(() => null);
    const parsed = PendingQuestionSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: parsed.error.message }, 400);
    const ts = nowSec();
    // 冪等化: 同一 session で同じ question 文の行が既にあれば、 重複投稿せず
    // その question_id をそのまま返す。 AskUserQuestion は picker-open 時 (Lictor の
    // PreToolUse hook) と transcript-tail (回答後) の 2 経路から POST され得るため、
    // 2 度目は Discord カードを増やさず既存に収束させる (resolve は同一 qid で成立)。
    //   - 未回答行: picker が開いている間の再 POST を弾く。
    //   - 最近回答済行: 早期投稿→回答後に transcript-tail が遅れて再 POST してくる
    //     ケースを弾く。 これが無いと「回答したのに未回答カードが新規に生える」事故になる
    //     (回答は既に確定しているのに重複カードのせいで未送信に見える)。
    const existing = parsed.data.provider_request_id
      ? await deps.channelDirectory.findByProviderRequest(id, parsed.data.provider_request_id)
      : (await deps.channelDirectory.findUnansweredByQuestion(id, parsed.data.question)) ??
        (await deps.channelDirectory.findRecentlyAnsweredByQuestion(id, parsed.data.question, ts - 600));
    if (existing) {
      if (parsed.data.provider_request_id && (existing.kind !== (parsed.data.kind ?? "question")
        || existing.question !== parsed.data.question)) return c.json({ error: "provider_request_conflict" }, 409);
      return c.json({ ok: true, question_id: existing.id, ts: existing.ts, deduped: true });
    }
    // 委託子セッションなら親 (委託元) を解決する。 親がいる質問は **一次受けが親**で、
    // 人間へは配信しない (問題ログ 2026-09-05-delegation-question-relay-bypassed)。
    // 親と人間の両方へ同時配信していたため、 先に答えた方が確定して committed になり、
    // 「委託元として回答してください」と書かれたリレーに従っても already_answered で
    // 弾かれる状態だった。 委託の自律性が成立しない。
    const run = await deps.delegation?.findRunByChildSession(id) ?? null;
    const parentSessionId = run?.parent_session_id ?? undefined;
    const row = await deps.channelDirectory.insert({
      session_id: id,
      kind: parsed.data.kind,
      providerRequestId: parsed.data.provider_request_id,
      question: parsed.data.question,
      human_action: normalizeHumanAction(parsed.data.human_action) ?? undefined,
      options: parsed.data.options,
      multiSelect: parsed.data.multi_select === true,
      parentSessionId: parentSessionId ?? null,
    });
    await deps.repo.appendEvent({
      session_id: id,
      ts,
      kind: "pending_question",
      payload: {
        question_id: row.id,
        kind: row.kind,
        provider_request_id: row.provider_request_id,
        question: row.question,
        options: parsed.data.options,
        multi_select: parsed.data.multi_select === true,
      },
    });
    // 起因者 (直近で指示した人間) を session_events の inject source から後追い解決し、
    // Discord 側で @メンションして気付かせる (複数名同時利用での取りこぼし防止)。
    // 委託子は inject source が delegation:* で人間として解決できないため、 親側の
    // 履歴からもフォールバック解決する (無メンションカードを作らない)。 親がいる質問では
    // 即時配信しないが、 エスカレーション時の宛先として同じ解決を使う。
    const requester = lastHumanRequester(await deps.repo.recentEvents(id, 50))
      ?? (parentSessionId ? lastHumanRequester(await deps.repo.recentEvents(parentSessionId, 50)) : null);
    // 親がいれば人間向け配信 (Discord カード) はしない。 親が裁けないときだけ
    // POST /:id/escalate-question で人間へ上げる。
    if (!parentSessionId) {
      eventBus.emit({
        type: "question.posted",
        kind: parsed.data.kind,
        provider_request_id: parsed.data.provider_request_id,
        target_session_id: id,
        question_id: row.id,
        question: row.question,
        options: parsed.data.options,
        multi_select: parsed.data.multi_select === true,
        parent_session_id: parentSessionId,
        delegation_run_id: run?.id,
        requester_platform: requester?.platform,
        requester_user_id: requester?.userId,
        ts,
      });
    }
    // 親セッションへのリレー: 委託元が自分で回答するか、 人間へ ask で引き継ぐ。
    // persona-context の「親に聞け」を実装で裏付ける経路 (これまで API が無かった)。
    if (run?.parent_session_id) {
      const text = buildDelegationQuestionRelayText({
        runId: run.id,
        childSessionId: id,
        questionId: row.id,
        question: row.question,
        options: parsed.data.options.map((o) => (typeof o === "string" ? o : o.label)),
      });
      const source = `delegation:${run.id}:question`;
      await deps.repo.appendEvent({ session_id: run.parent_session_id, ts, kind: "inject", payload: { text, source } });
      eventBus.emit({ type: "session.inject", target_session_id: run.parent_session_id, text, source, ts });
    }
    return c.json({ ok: true, question_id: row.id, ts });
  });

app.post("/:id/answer-question", async (c) => {
    const id = c.req.param("id");
    const body = await c.req.json().catch(() => null);
    // A retired question cannot accept any answer. Resolve that lifecycle conflict
    // before validating a stale client's answer shape, without exposing other sessions.
    if (body && typeof body === "object" && Number.isSafeInteger(body.question_id) && body.question_id > 0) {
      const question = await deps.channelDirectory.findById(body.question_id);
      if (question?.session_id === id && question.closed_at != null) {
        return c.json({ error: "question_closed" }, 409);
      }
    }
    const parsed = AnswerQuestionSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: parsed.error.message }, 400);
    const session = await deps.repo.findSession(id);
    if (!session) return c.json({ error: "not_found" }, 404);
    const actorRefused = refuseActor(c, session, parsed.data.answerer);
    if (actorRefused) return actorRefused;
    // 回答確定の実体は control/answer-question.ts (embedded Discord bot と共有)。
    // 回答者 (押した人) は、内部トークンを付けた Bot の要求からだけ受ける。無ければ捨てる (回答そのものは受ける。
    // 回答者の無い回答では、質問待ちの委託を持ち主の操作として再開しない。spec/feature/personal-contract-auto-stop.md)。
    const answererTrusted = internalActorVerified(c.req.header(INTERNAL_ACTOR_TOKEN_HEADER), deps.internalActorToken);
    const answerer = parsed.data.answerer && answererTrusted ? { answerer: parsed.data.answerer } : {};
    const normalized: AnswerQuestionBody =
      parsed.data.other_text !== undefined
        ? { question_id: parsed.data.question_id, other_text: parsed.data.other_text, ...answerer }
        : parsed.data.answer_indices !== undefined
          ? { question_id: parsed.data.question_id, answer_indices: parsed.data.answer_indices, ...answerer }
          : { question_id: parsed.data.question_id, answer_index: parsed.data.answer_index!, ...answerer };
    const result = await answerPendingQuestion(
      { sessions: deps.repo, questions: deps.channelDirectory, now: nowSec },
      id,
      normalized,
    );
    if (!result.ok) {
      // 409 のときは確定内容も返す。 委託の親子が同じ質問を裁きにいくと片方は必ず
      // 409 になるので、 受け取った側が異常か正常かを切り分けられるようにする。
      return c.json(
        result.answered
          ? { error: result.error, answered: result.answered }
          : { error: result.error },
        result.status,
      );
    }
    // 旧「起動時ブランチ選択」の回答処理は廃止 (起動フローはゴール起点に刷新)。
    // 通常の AskUserQuestion 回答として answer_text を返すだけ。
    return c.json({ ok: true, answer_text: result.answer_text });
  });

/**
 * 親 (委託元) が裁けない委託質問を人間へ上げる。
 *
 * 委託子の質問は既定で親だけに配信する (人間へ直行させない) ため、 親が判断できない
 * ときの逃げ道が要る。 ask マーカーで人間に聞き直させると **子の質問と人間の回答が
 * 結び付かない** ので、 元の question 行のまま人間へ配信し直すこの API を正規経路にする。
 *
 * 冪等: 既に人間へ上げてある / 既に回答済みなら配信し直さない (カードを増やさない)。
 */
app.post("/:id/escalate-question", async (c) => {
    const id = c.req.param("id");
    if (!await deps.repo.findSession(id)) return c.json({ error: "not_found" }, 404);
    const body = await c.req.json().catch(() => null);
    const parsed = EscalateQuestionSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: parsed.error.message }, 400);
    const row = await deps.channelDirectory.findById(parsed.data.question_id);
    if (!row || row.session_id !== id) return c.json({ error: "not_found" }, 404);
    if (row.closed_at != null) return c.json({ error: "question_closed" }, 409);
    if (row.answered_at !== null) return c.json({ error: "already_answered" }, 409);
    const escalated = await escalateQuestionToHuman(
      { repo: deps.repo, questions: deps.channelDirectory, delegation: deps.delegation, now: nowSec },
      row,
      parsed.data.note ?? null,
    );
    return c.json({ ok: true, question_id: row.id, escalated });
  });

app.post("/:id/pending-question/:qid/resolve", async (c) => {
    const id = c.req.param("id");
    if (!await deps.repo.findSession(id)) return c.json({ error: "not_found" }, 404);
    const qid = Number(c.req.param("qid"));
    if (!Number.isInteger(qid)) return c.json({ error: "invalid_qid" }, 400);
    const row = await deps.channelDirectory.findById(qid);
    if (!row || row.session_id !== id) return c.json({ error: "not_found" }, 404);
    if ((row.answered_at !== null || row.closed_at != null)) return c.json({ ok: true, already: true });
    await deps.channelDirectory.markResolvedLocally(row.id);
    const ts = nowSec();
    eventBus.emit({ type: "question.resolved", target_session_id: id, question_id: row.id, ts });
    await deps.repo.appendEvent({ session_id: id, ts, kind: "question_resolved", payload: { question_id: row.id } });
    return c.json({ ok: true });
  });
}
