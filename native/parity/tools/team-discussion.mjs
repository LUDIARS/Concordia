// チームの議論 (計画の決定 71、P9-11) の期待値を TS 版で書き出す。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/team-discussion.mjs > native/parity/fixtures/team-discussion.json
// 動かすのは TS 版そのもの: src/team-discussion-conversation/* の純関数・文面・検査・保存・判定の進行・返事の進行、src/discord/team-discussion*.ts の
// 記録と配達、src/knowledge-search の語・タグ・順位付け、src/api/team-discussion-attachments.ts の口。
// AI・Notion・Web・Discord は偽物。Discord への書き込みは REST の形に直して並べる。
import { register, syncBuiltinESMExports } from "node:module";
import timers from "node:timers/promises";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
// 送る間隔の待ちは、時計を進めてすぐ終える
const delays = [];
timers.setTimeout = async (delay) => { delays.push(delay); world.now += delay; };
syncBuiltinESMExports();
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb, tableColumns } = await import("./ts-db.mjs");
const policy = await load("team-discussion-conversation/policy.ts");
const { discussionDay } = await load("team-discussion-conversation/daily-window.ts");
const { parseDiscussionQuestion } = await load("team-discussion-conversation/question-policy.ts");
const { isRecentDiscussionPost } = await load("team-discussion-conversation/answer-recovery-policy.ts");
const prompts = await load("team-discussion-conversation/answer-prompts.ts");
const { discussionEvaluationPrompt } = await load("team-discussion-conversation/evaluation-prompt.ts");
const { composeDiscussionAnswer } = await load("team-discussion-conversation/answer-policy.ts");
const settings = await load("team-discussion-conversation/answer-settings.ts");
const { parseDiscussionNotionSearch } = await load("team-discussion-conversation/answer-notion-search.ts");
const { readDiscussionNotionMaterial } = await load("team-discussion-conversation/answer-notion.ts");
const { readDiscussionLocalMaterial } = await load("team-discussion-conversation/answer-local.ts");
const evidencePolicy = await load("team-discussion-conversation/evidence-policy.ts");
const { extractLinkedHtml, linkedDocumentType } = await load("team-discussion-conversation/linked-document.ts");
const { publicAddress } = await load("team-discussion-conversation/public-address.ts");
const { createDiscussionLinkReader } = await load("team-discussion-conversation/discussion-link-reader.ts");
const { discussionFacilitator } = await load("team-discussion-conversation/conversation.ts");
const { DiscussionFacilitationRepository } = await load("team-discussion-conversation/repository.ts");
const { DiscussionDailyRepository } = await load("team-discussion-conversation/daily-repository.ts");
const { discussionLinkCache } = await load("team-discussion-conversation/link-cache.ts");
const { discordDiscussionDelivery } = await load("discord/team-discussion-delivery.ts");
const { discordDiscussionAnswers } = await load("discord/team-discussion-answer.ts");
const { collectTeamMessage, discussionOwner } = await load("discord/team-discussion.ts");
const { discussionNoticeEmbed } = await load("discord/team-discussion-notice.ts");
const { chunkForDiscord } = await load("discord/formatter.ts");
const { describeMessageAttachments } = await load("discord/message-attachments.ts");
const { safeAttachmentFileName } = await load("discord/attachment-inbox.ts");
const { isAllowedDiscordImageUrl } = await load("discord/image-inbox.ts");
const { knowledgeTerms } = await load("rules/knowledge-select.ts");
const { normalizeTag } = await load("knowledge-search/okf.ts");
const { rankDocuments } = await load("knowledge-search/rank.ts");
const { TeamsRepo } = await load("db/teams-repo.ts");
const { teamDiscussionAttachmentsRouter } = await load("api/team-discussion-attachments.ts");

const out = {};
const outcome = (fn) => { try { return { value: fn() ?? null }; } catch (error) { return { error: error.message }; } };

// ---- 決まり ----
const jst4 = Date.parse("2026-11-29T19:00:00Z");
out.days = [jst4 - 1, jst4, jst4 + 86_400_000, 0, 1_800_000_000_123].map((at) => ({ at, day: discussionDay(at) }));
out.recent = [[0, 0], [5, 4], [0, 86_400_000], [0, 86_400_001]].map(([posted, now]) => ({ posted, now, recent: isRecentDiscussionPost(posted, now) }));
const long = "a".repeat(16_000);
const answers = ['{"has_diff":false,"summary":""}', '{"has_diff":false,"summary":"  \\n"}', '{"has_diff":false,"summary":"x"}', '{"has_diff":false}', '{"has_diff":true,"summary":" 差分 ","current_summary":"全体\\n"}',
  '{"has_diff":true,"summary":"差分"}', '{"has_diff":true,"summary":" ","current_summary":"全体"}', '{"has_diff":"true","summary":"a","current_summary":"b"}', "[]", "null", "not json", "",
  JSON.stringify({ has_diff: true, summary: long, current_summary: long }), JSON.stringify({ has_diff: true, summary: `${long}い`, current_summary: "a" }), JSON.stringify({ has_diff: true, summary: "a", current_summary: ` ${long}` }),
  '```json\n{"has_diff":false,"summary":""}\n```'];
out.decisions = answers.flatMap((output) => (output.length > 1000 ? [true] : [true, false]).map((completed) => ({ output, completed, decision: policy.parseDiscussionDecision(output, completed) })));
out.questions = ["ai", " human\n", "none", "AI", "", "ai です"].flatMap((output) => [true, false].map((ok) => ({ output, ok, question: parseDiscussionQuestion(output, ok) })));

// ---- 文面 ----
const material = [
  { pageId: "p1", title: "企画\nの  資料", text: "クリックでコインが増える。\n参考書は『Rules of Play』。", url: "https://www.notion.so/p1" },
  { pageId: "cache:notion:p2", title: "経済 設計", text: "再投資の効果と待ち時間を比較する。 The Art of Game Design", url: null },
  { pageId: "p3", title: "長い", text: "長".repeat(240) + "END", url: "https://example.org/" + "a".repeat(1500) },
  { pageId: "p4", title: "怪しい", text: "怪しいリンク", url: "https://user:pass@example.org/" },
];
out.material = material;
out.prompts = [
  { kind: "question", text: "これ\"どう\"する？\n\u2028改行 😀", mentionsBot: true },
  { kind: "answer", text: "質問", audience: "ai" }, { kind: "answer", text: "質問", audience: "human" },
].map((c) => ({ ...c, prompt: c.kind === "question" ? prompts.discussionQuestionPrompt(c.text, c.mentionsBot) : prompts.discussionAnswerPrompt(c.text, material, c.audience) }));
const evaluationPosts = [{ id: "1", content: "本文", links: [{ url: "https://e.org/", status: "read", text: "資料" }] }, { id: "2", content: "", attachments: [{ name: "a.png", status: "image", image: 1 }] }];
out.evaluation = { currentSummary: "今の要約", posts: evaluationPosts, prompt: discussionEvaluationPrompt("今の要約", evaluationPosts) };

// ---- 返事の組み立て ----
const cite = (pageId, text) => ({ pageId, text });
const ref = (title, relevance, sourcePageId) => ({ title, relevance, sourcePageId });
const body = { answer: "コインが増えます。", excerpts: [cite("p1", "クリックでコインが増える。")], opinion: null, references: [] };
const replies = [
  "not json", "[]", "null", "{}", JSON.stringify({ ...body, excerpts: null }), JSON.stringify(body),
  JSON.stringify({ ...body, answer: null }), JSON.stringify({ ...body, answer: null, opinion: " 良いと思います " }), JSON.stringify({ ...body, opinion: "良いと思います" }), JSON.stringify({ ...body, opinion: "あ".repeat(241) }),
  JSON.stringify({ ...body, answer: "あ".repeat(651) }), JSON.stringify({ ...body, answer: " " + "あ".repeat(650) }), JSON.stringify({ ...body, excerpts: [] }),
  JSON.stringify({ ...body, excerpts: [cite("p1", "無い文")] }), JSON.stringify({ ...body, excerpts: [cite("p2", "再投資の効果")] }), JSON.stringify({ ...body, excerpts: [1] }), JSON.stringify({ ...body, excerpts: [cite(null, "クリック")] }),
  JSON.stringify({ ...body, excerpts: [cite("p1", "クリックで"), cite("p1", " クリックで "), cite("cache:notion:p2", "再投資の効果")] }),
  JSON.stringify({ ...body, excerpts: Array(4).fill(cite("p1", "クリックで")) }),
  JSON.stringify({ ...body, answer: "あ".repeat(650), excerpts: [cite("p3", "長".repeat(240)), cite("p1", "コイン"), cite("p4", "怪しいリンク")], opinion: "い".repeat(240) }),
  JSON.stringify({ ...body, references: [ref("Rules of Play", "一般", null), ref("The Art of Game Design", "観点", "cache:notion:p2"), ref("架空", "無い", "p1"), ref("rules of ｐlay", "重複", null), ref("RULES OF PLAY", "重複", null), ref("Rules of Play", "資料", "p1"),
    ref("改行\nあり", "x", null), ref("B", "y".repeat(101), null), ref("C", "三つめ", null), ref("D", "四つめ", null), "x", { title: "E", relevance: "鍵が無い" }] }),
  JSON.stringify({ ...body, answer: "あ".repeat(650), excerpts: [cite("p3", "長".repeat(240)), cite("p3", "長".repeat(239)), cite("p3", "長".repeat(238))], opinion: "い".repeat(240), references: Array.from({ length: 4 }, (_, i) => ref("題".repeat(99) + i, "役".repeat(100), null)) }),
];
out.replies = replies.flatMap((output) => ["ai", "human"].map((audience) => ({ output, audience, answer: composeDiscussionAnswer(output, material, audience) })));

// ---- 設定 ----
const A = "42839cbfbab981779c27db37e9730f75", B = "32539CBF-BAB9-8255-8C8D-8123B6EAA077";
const clicker = "team_7af03a43ec0a4de9a3e4196bfdb104bf";
out.settings = [
  [null, clicker], [null, "team"], ["{}", clicker], ["[]", "t"], ["null", "t"], ["{", "t"], [JSON.stringify({ t: A }), "t"], [JSON.stringify({ t: `${A} ` }), "t"], [JSON.stringify({ t: null }), "t"], [JSON.stringify({ t: [] }), "t"],
  [JSON.stringify({ t: { summaryPageId: B, rootPageIds: [A, B, B.replaceAll("-", "")], localNotionRootPageIds: [B], includeKnowledgeFlow: true } }), "t"], [JSON.stringify({ t: { summaryPageId: A } }), "t"],
  [JSON.stringify({ t: { rootPageIds: [] } }), "t"], [JSON.stringify({ t: { summaryPageId: A, rootPageIds: null } }), "t"], [JSON.stringify({ t: { summaryPageId: A, localNotionRootPageIds: "x" } }), "t"], [JSON.stringify({ t: { summaryPageId: A, includeKnowledgeFlow: 1 } }), "t"],
  [JSON.stringify({ t: { summaryPageId: A, rootPageIds: [1] } }), "t"],
].map(([setting, team]) => ({ setting, team, ...outcome(() => settings.discussionNotionSources(setting, team)), json: undefined }));
for (const row of out.settings) if (row.error && !row.error.startsWith("Invalid discussion")) row.error = "json";

const id = (n) => n.toString(16).padStart(32, "0");
const articles = [{ id: id(1), title: " 題 ", text: " 本文 ", ancestorIds: [id(99), B] }, { id: id(1), title: "重複", text: "x", ancestorIds: [B] }, { id: B, title: "ルート", text: "x", ancestorIds: [B] }, { id: id(2), title: "外", text: "x", ancestorIds: [id(98)] },
  { id: "bad", title: "a", text: "b", ancestorIds: [B] }, { id: id(3), title: " ", text: "b", ancestorIds: [B] }, { id: id(4), title: "あ".repeat(120), text: "i".repeat(13_000), ancestorIds: [B] }, { id: id(5), title: "三", text: "c", ancestorIds: [B] },
  { id: id(6), title: "四", text: "d", ancestorIds: [B] }];
out.articles = { articles, roots: [B.replaceAll("-", "").toLowerCase()], accepted: parseDiscussionNotionSearch(JSON.stringify({ articles }), [B.replaceAll("-", "").toLowerCase()]) };

const summaryTitle = "AIまとめ（企画案・提案・仕様）";
const sections = [`# チーム\n## ${summaryTitle}\n断片\n### 詳細\n中身\n## 別\n外`, `前\n${summaryTitle}\n下の文\n#### 深い\nまだ\n# 上\n外`, `##  AI まとめ (企画案・提案・仕様) \r\n一\r\n二`, "#", `${"#".repeat(7)} ${summaryTitle}\nx`, "無い"];
out.sections = [];
for (const text of sections) {
  const run = async () => ({ ok: true, stderr: "", stdout: JSON.stringify({ status: "ok", page: { id: A, title: "チーム", text, children: [] } }) });
  const found = await readDiscussionNotionMaterial({ summaryPageId: A, rootPageIds: [] }, "q", run).catch(() => null);
  out.sections.push({ text, section: found?.[0].text ?? null });
}

// ---- リンクと添付 ----
out.links = [
  "https://example.org/plan?key=1#part と http://a.example/ です。", "(https://example.org/a_(b)) [x](https://example.org/c).", "https://example.org/a、https://example.org/b。HTTPS://EXAMPLE.org/C!?", "https://user:pw@example.org/x?y=1 https:// http://",
  "https://example.org/x https://example.org/x#two https://example.org/x?q=1", "<https://example.org/日本語?語=値> `https://example.org/tick`", `https://example.org/${"a".repeat(2100)}`, "https://exa mple.org:8443/a/../b", "https://example.org/{a}} https://[bad", "xhttps://example.org/in",
].map((content) => ({ content, links: evidencePolicy.discussionLinks(content) }));
out.recorded = ["[]", "x", "{}", "[1]", '[{"id":"1","name":"a","size":1,"kind":"image"}]', '[{"id":"1","name":"a","size":"1","kind":"image"}]', '[{"id":"1","name":"a","size":1.5,"kind":"file","extra":1}]', '[{"id":"1","name":"a","size":1,"kind":"video"}]']
  .map((json) => ({ json, attachments: evidencePolicy.discussionAttachments(json) }));
const raw = [["1", "a.PNG", null, 3], ["2", "b.txt", "text/plain", 4], ["3", "c", "IMAGE/webp; x=1", 5], ["4", "d.jpeg.exe", "", 6], ["5", "e.tif", undefined, 7]];
out.described = { input: raw.map(([id, filename, content_type, size]) => ({ id, filename, content_type, size, url: "https://cdn.discordapp.com/x" })),
  output: describeMessageAttachments(raw.map(([id, name, type, size]) => ({ id, name, contentType: type ?? null, size, url: "u" }))) };
out.fileNames = ["a.txt", "../../etc/passwd", "C:\\x\\con.txt", "nul", "...hidden", "a<b>:c?.pdf ", "", null, `${"長".repeat(100)}.${"x".repeat(30)}`, "com1.tar.gz", "comx", "noext.", "a\u0001b.txt", ".env"].map((name) => ({ name, safe: safeAttachmentFileName(name) }));
out.cdnUrls = ["https://cdn.discordapp.com/a", "http://cdn.discordapp.com/a", "https://media.discordapp.net:443/a", "https://cdn.discordapp.com:8443/a", "https://u@cdn.discordapp.com/a", "https://cdn.discordapp.com.evil.example/a", "x"].map((url) => ({ url, allowed: isAllowedDiscordImageUrl(url) }));

// ---- 文書 ----
const page = (inner, host = "https://example.org/a") => ({ html: inner, url: host });
const htmls = [
  page("<nav>N</nav><main><p>議事録</p></main><footer>F</footer>"), page("<!-- c --><aside>A</aside><ARTICLE><p>Notes<br>Next<BR />z</p></ARTICLE><main>Later</main>"), page("<main><input name='login' type = 'PASSWORD'></main>"), page("<input data-type=password><p>x</p>"),
  page("<input type=passwords><p>通る</p>"), page("<input type=password"), page("<head><title>Just a moment...</title></head><body>x</body>"), page("<title>しばらくお待ちください</title>x"), page("<p>doc</p>", "https://docs.google.com/x"), page("<main></main>", "https://docs.google.com/x"),
  page("<main>共有</main>", "https://a.sharepoint.com/x"), page("&amp;&lt;b&gt;&nbsp;&#12354;&#x3042;&#x110000;&#99999999999;&unknown;&AMP;&apos;&#39;&quot;&;&#;"), page("<body class='x'><script>var a='<p>';</script><style>p{}</style>本文<noscript>n</noscript></body>後ろ"),
  page('<div><div id="a" class="x notion-page-content y"><h2>題</h2><ul><li>一</li><li>二</li></ul></div></div>'), page('<div class="notion-page-contents">外</div><p>all</p>'), page("<main>閉じない <nav>残る<p>x</p>"), page("a <> b < c"), page("<p>x</p><script>閉じない"), page("<br\u00a0/>a\t \u00a0b\r\nc\u3000"),
  page("<mainframe>x</mainframe><main>y</main>"), page("<header>h</header><article>一</article><article>二</article>"), page("<BODY>a</body>b</BODY>c"), page("<nav>a<nav>b</nav>c</nav>d<footer>e"), page("<table><tr><td>1</td><td>2</td></tr></table><blockquote>q</blockquote><pre>p</pre><h7>7</h7>"),
];
out.html = htmls.map(({ html, url }) => ({ html, url, ...outcome(() => extractLinkedHtml(html, new URL(url))) }));
out.types = ["text/html; charset=utf-8", "APPLICATION/XHTML+XML", "text/plain", "text/csv", "text/markdown", "application/pdf", "application/vnd.openxmlformats-officedocument.wordprocessingml.document", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
  "application/vnd.openxmlformats-officedocument.presentationml.presentation", "application/json", "", undefined].map((header) => ({ header: header ?? null, type: linkedDocumentType(header) ?? null }));
out.addresses = ["127.0.0.1", "10.1.2.3", "100.64.0.1", "100.128.0.1", "169.254.169.254", "172.16.0.1", "172.32.0.1", "192.0.0.1", "192.0.2.1", "192.88.99.1", "192.168.0.1", "198.18.0.1", "198.20.0.1", "198.51.100.1", "203.0.113.9", "224.0.0.1", "255.255.255.255",
  "168.63.129.16", "168.63.129.17", "8.8.8.8", "0.0.0.0", "::1", "::", "::ffff:8.8.8.8", "::ffff:10.0.0.1", "2606:4700::1111", "2001:4860:4860::8888", "2001::1", "2001:1ff::1", "2001:db8::1", "2002:808:808::1", "3fff::1", "3ffe::1", "fc00::1", "fe80::1", "fe80::1%eth0", "64:ff9b::808:808", "4000::1", "x", ""]
  .map((address) => ({ address, public: publicAddress(address) }));

const { Readable } = await import("node:stream");
const T = "https://example.org/spec";
const links = [
  { target: T, answers: [{ status: 200, headers: { "content-type": "text/html" }, body: "<nav>x</nav><main><p>企画</p></main>" }] },
  { target: "http://127.0.0.1/x" }, { target: "http://localhost/" }, { target: "http://a.localhost/" }, { target: "http://printer/" }, { target: "http://a.local./" }, { target: "https://example.org:8443/" }, { target: "https://[::1]/" }, { target: "ftp://example.org/" },
  { target: T, dns: { "example.org": ["8.8.8.8", "192.168.5.40"] } }, { target: T, dns: { "example.org": [] } }, { target: "https://accounts.google.com/x", dns: { "accounts.google.com": ["8.8.8.8"] } }, { target: "https://example.org/a/Sign-In" }, { target: "https://example.org/signing" , answers: [{ status: 200, headers: { "content-type": "text/plain" }, body: "ok" }] },
  { target: T, dns: { "example.org": ["8.8.8.8"], "private.example.org": ["10.0.0.8"] }, answers: [{ status: 302, headers: { location: "https://private.example.org/r" } }] },
  { target: T, answers: [{ status: 301, headers: { location: "/next?q=1" } }, { status: 200, headers: { "content-type": "text/plain; charset=utf-8" }, body: "\ufeff 次の頁 " }] },
  { target: T, answers: [1, 2, 3, 4].map((n) => ({ status: 307, headers: { location: `/${n}` } })) }, { target: T, answers: [{ status: 302, headers: {} }] }, { target: T, answers: [{ status: 302, headers: { location: "https://login.live.com/x" } }], dns: { "example.org": ["8.8.8.8"], "login.live.com": ["8.8.4.4"] } },
  { target: T, answers: [{ status: 401, headers: {} }] }, { target: T, answers: [{ status: 200, headers: { "www-authenticate": "Basic", "content-type": "text/plain" }, body: "x" }] }, { target: T, answers: [{ status: 404, headers: {} }] },
  { target: T, answers: [{ status: 200, headers: { "content-type": "application/x-executable" }, body: "x" }] }, { target: T, answers: [{ status: 200, headers: { "content-type": "text/plain", "content-encoding": "gzip" }, body: "x" }] }, { target: T, answers: [{ status: 200, headers: { "content-type": "text/plain", "content-encoding": "Identity" }, body: "x" }] },
  { target: T, maxBytes: 7, answers: [{ status: 200, headers: { "content-type": "text/plain", "content-length": "9" }, body: "" }] }, { target: T, maxBytes: 7, answers: [{ status: 200, headers: { "content-type": "text/plain" }, body: "12345678" }] }, { target: T, maxBytes: 7, answers: [{ status: 200, headers: { "content-type": "text/plain" }, body: "1234567" }] },
  { target: T, answers: [{ status: 200, headers: { "content-type": "text/html" }, body: "x", repeat: 512 * 1024 + 1 }] }, { target: T, answers: [{ status: 200, headers: { "content-type": "text/plain" }, body: "長", repeat: 8001 }] }, { target: T, answers: [{ status: 200, headers: { "content-type": "text/plain" }, body: " \n " }] },
  { target: T, answers: ["throw"] }, { target: T, answers: [{ status: 200, headers: { "content-type": "application/pdf" }, body: "not a pdf" }] },
];
out.linkReads = [];
for (const c of links) {
  const requests = [];
  const queue = [...(c.answers ?? [])];
  const read = createDiscussionLinkReader({
    lookup: async (host) => (c.dns ?? { "example.org": ["8.8.8.8"] })[host].map((address) => ({ address })),
    request: async (url, address) => {
      requests.push([url.href, address]);
      const answer = queue.shift();
      if (!answer || answer === "throw") throw new Error("network");
      return Object.assign(Readable.from(answer.body ? [Buffer.from(answer.body.repeat(answer.repeat ?? 1))] : []), { statusCode: answer.status, headers: answer.headers });
    }, ...(c.maxBytes ? { maxBytes: c.maxBytes } : {}) });
  out.linkReads.push({ ...c, requests, result: await read(c.target, new AbortController().signal) });
}

// ---- 手元の検索 ----
const texts = ["拡大再生産について Claude-5 はどう？", "ＡＢＣ_def x yz カタカナ・テスト", "", "a b 1", "日本語。日本語", "ﾊﾟｰﾃｨの『開催』", "😀絵文字😀 test"];
out.terms = texts.map((text) => ({ text, terms: [...knowledgeTerms(text)] }));
out.tags = ["#Game  Design", "ＡＢＣ", " ", "##", "あ".repeat(50), "A\u3000B"].map((text) => ({ text, tag: normalizeTag(text) }));
const okf = (tags) => (tags.length ? { type: "note", title: "", domain: null, tags, roles: [] } : null);
const docs = [["a:2", "経済設計", "再投資の効果と待ち時間", ["経済"]], ["a:1", "経済設計", "再投資の効果と待ち時間", ["経済"]], ["b", "Rules of Play", "ゲームのルール rules", []], ["c", "無関係", "天気", ["天気"]], ["d", "大きい", "再投資 " + "長".repeat(9000), []]]
  .map(([key, title, text, tags]) => ({ key, title, body: text, tags }));
out.ranking = { docs, cases: [["経済設計で再投資をどう考えますか？", 3, 24_000], ["経済", 3, 24_000], ["rules を知りたい", 8, 24_000], ["再投資", 8, 100], ["  ", 3, 100], ["今日の天気は、経済/設計", 2, 1_000_000]].map(([query, limit, maxBytes]) => ({ query, limit, maxBytes,
  ranked: rankDocuments(query, docs.map((d) => ({ docKey: d.key, source: "notion", title: d.title, url: null, body: d.body, okf: okf(d.tags) })), { limit, maxBytes }).map((r) => r.doc.docKey) })) };

out.chunks = [["", 10], ["短い", 10], ["あ".repeat(25), 10], ["一二三四五六\n\n七八九十", 10], ["一二三四五六\n七八九十百", 10], ["一\n二三四五六七八九十百", 10], ["😀".repeat(11), 5], ["a ".repeat(20), 9]].map(([text, max]) => ({ text, max, chunks: chunkForDiscord(text, max) }));
out.embeds = [["企画_相談", "本文", "2026-11-29"], ["a*b*c **d** ***e***", "x", undefined], ["__f__ ___g___ _h_", "x", "2026-12-31"], ["`i` ``j`` ```k``` ~~l~~ ||m|| \\n", "x", undefined], ["https://e.org/a_b_c*d* <https://e.org/x_y_> <:emo_ji_:12> :a_:12>", "x", undefined], ["<a:x_y:1>_z_ __q__:1>", "x", undefined], ["_", "x", undefined], ["a__b____c", "x", undefined], ["*** ** *", "x", undefined]]
  .map(([name, content, day]) => ({ name, content, day: day ?? null, embed: discussionNoticeEmbed({ id: "7", guildId: "8", name }, content, day) }));

// ---- 表・記録・判定・配達 ----
const { db, raw: sql } = await openTsDb(load);
out.tables = Object.fromEntries(["team_discussion_messages", "team_discussion_facilitation", "team_discussion_link_cache", "team_discussion_daily_ranges", "team_discussion_daily_parts", "team_discussion_answer_receipts"].map((name) => [name, tableColumns(sql, name)]));
const flake = (at, n = 0) => String(((BigInt(at) - 1420070400000n) << 22n) + BigInt(n));
const GUILD = "100000000000000001", BOT = "100000000000000060";
const channels = [
  { id: "200000000000000001", type: 4, name: "Clicker", parent_id: null }, { id: "200000000000000002", type: 0, name: "企画相談", parent_id: "200000000000000001" }, { id: "200000000000000003", type: 15, name: "チーム相談フォーラム", parent_id: "200000000000000001" },
  { id: "200000000000000004", type: 0, name: "ai通知", parent_id: "200000000000000001" }, { id: "200000000000000005", type: 11, name: "拡大_再生産", parent_id: "200000000000000003" }, { id: "200000000000000006", type: 12, name: "内緒", parent_id: "200000000000000002" },
  { id: "200000000000000007", type: 0, name: "雑談", parent_id: "200000000000000001" }, { id: "200000000000000008", type: 0, name: "企画相談", parent_id: null }, { id: "200000000000000009", type: 0, name: "sub", parent_id: "200000000000000010" }, { id: "200000000000000010", type: 4, name: "Sub", parent_id: null },
];
const seed = [
  "INSERT INTO teams(id,name,slug,discord_category_id,created_at,updated_at) VALUES ('team_a','Clicker','clicker','200000000000000001',1,1)",
  "INSERT INTO teams(id,name,slug,discord_category_id,created_at,updated_at,subsidiary_id) VALUES ('team_s','Sub','sub','200000000000000010',1,1,'sub')",
  ...[["team_a", "企画相談", 2], ["team_a", "チーム相談", 3], ["team_a", "AI通知", 4], ["team_a", "デザイナー", 8], ["team_s", "企画相談", 9]].map(([team, surface, n]) => `INSERT INTO team_surfaces(team_id,surface,channel_id) VALUES ('${team}','${surface}','${200000000000000000n + BigInt(n)}')`),
];
for (const statement of seed) sql.exec(statement);
Object.assign(out, { guild: GUILD, bot: BOT, channels, seed });

class ApiError extends Error { constructor({ status, code }) { super(`discord ${status}`); this.status = status; this.code = code; } }
const world = { writes: [], history: [], fail: {}, nextId: 0, now: 0 };
const rest = ({ content, embeds, allowedMentions, nonce, enforceNonce, flags, failIfNotExists }, replyTo) => ({
  ...(content === undefined ? {} : { content }), ...(embeds ? { embeds } : {}),
  allowed_mentions: { parse: allowedMentions.parse, ...(allowedMentions.repliedUser === undefined ? {} : { replied_user: allowedMentions.repliedUser }) },
  ...(nonce ? { nonce, enforce_nonce: enforceNonce } : {}), ...(flags === "SuppressEmbeds" ? { flags: 4 } : {}), ...(replyTo ? { message_reference: { message_id: replyTo, fail_if_not_exists: failIfNotExists } } : {}),
});
const failing = (name) => { const fail = world.fail[name]; if (!fail) return; delete world.fail[name]; throw fail === "network" ? new Error("network") : new ApiError(fail); };
const write = (op, channel, messageId, message) => {
  world.writes.push({ op, channel, ...(messageId ? { message: messageId } : {}), ...(message ? { body: message } : {}) });
  if (op === "send") {
    const made = { id: flake(world.now, 500 + ++world.nextId), channel, author: { id: BOT }, embeds: message.embeds ?? [] };
    if (world.fail.lost) { delete world.fail.lost; world.history.unshift(made); throw new Error("response lost"); }
    world.history.unshift(made);
    return { id: made.id };
  }
  return { id: messageId };
};
const channelOf = (channelId) => {
  const row = channels.find((c) => c.id === channelId);
  if (!row) return null;
  const parent = row.parent_id ? channels.find((c) => c.id === row.parent_id) : null;
  const thread = row.type >= 10 && row.type <= 12;
  return { ...row, guildId: GUILD, parentId: row.parent_id, parent: thread && parent ? channelOf(parent.id) : null, isThread: () => thread, isSendable: () => row.type === 0 || thread, client: { user: { id: BOT } },
    permissionsFor: () => ({ has: () => !world.hidden }),
    send: async (options) => { failing("send"); return write("send", row.id, null, rest(options)); },
    messages: {
      edit: async (messageId, options) => { failing("edit"); return write("edit", row.id, messageId, rest(options)); },
      fetch: async (options) => {
        if (options.message) { failing("message"); return messageOf(world.current[options.message]); }
        failing("history");
        const rows = world.history.filter((m) => m.channel === row.id).map((m) => ({ ...m, createdTimestamp: Number((BigInt(m.id) >> 22n) + 1420070400000n) }));
        return { size: rows.length, find: (fn) => rows.find(fn), last: () => rows.at(-1) };
      } } };
};
const guild = { id: GUILD, channels: { fetch: async (channelId) => { failing(`channel:${channelId}`); return channelOf(channelId); } } };
const messageOf = (m) => m && ({ id: m.id, guildId: GUILD, channelId: m.channel_id, channel: channelOf(m.channel_id), inGuild: () => true, createdTimestamp: Number((BigInt(m.id) >> 22n) + 1420070400000n), editedTimestamp: m.edited_timestamp ? Date.parse(m.edited_timestamp) : null,
  author: m.author, webhookId: m.webhook_id ?? null, system: ![0, 19, 20, 23].includes(m.type ?? 0), content: m.content,
  attachments: new Map((m.attachments ?? []).map((a) => [a.id, { id: a.id, name: a.filename, contentType: a.content_type ?? null, size: a.size, url: a.url }])), mentions: { users: m.mentions ?? [] },
  react: async (emoji) => { failing("react"); write("react", m.channel_id, m.id, { emoji }); },
  reply: async (options) => { failing("reply"); world.writes.push({ op: "reply", channel: m.channel_id, body: rest(options, m.id) }); return { id: flake(world.now, 900 + ++world.nextId) }; } });
const post = (at, n, channel, content, more = {}) => ({ id: flake(at, n), channel_id: `20000000000000000${channel}`, content, author: { id: "300000000000000001", username: "u" }, attachments: [], mentions: [], type: 0, ...more });

const owns = (teamId) => teamId === "team_a";
const warnings = [];
let ready = true, linkCalls = [], imageCalls = [], script = [];
const runs = [];
const run = async (prompt, options) => {
  runs.push({ prompt, images: (options.images ?? []).length });
  const next = script.shift() ?? { ok: false, stdout: "" };
  if (next === "throw") throw new Error("provider");
  return { stderr: "", ...next };
};
const repo = new DiscussionFacilitationRepository(db, GUILD, null);
const teamsRepo = new TeamsRepo(db);
const makeWorker = () => discussionFacilitator({ repo, ownsTeam: owns, historyReady: () => ready, run, warn: (m) => warnings.push(m), now: () => world.now,
  evidence: { cache: discussionLinkCache(db), readLink: async (target) => { linkCalls.push(target); return target.includes("bad") ? { status: "unverified", reason: "認証が必要です" } : { status: "read", text: `本文 ${target}` }; },
    readImages: async (_scope, postId, ids) => { imageCalls.push([postId, [...ids]]); return new Map(ids.filter((i) => i !== "missing").map((i) => [i, i === "broken" ? { reason: "読めない" } : { mediaType: "image/png", data: i }])); } },
  deliver: discordDiscussionDelivery({ guild, ownsTeam: owns, daily: new DiscussionDailyRepository(db, GUILD), now: () => world.now, ownerOf: (c, k) => discussionOwner(db, c, k), noticeChannelId: (t) => teamsRepo.surfaceChannelId(t, "AI通知"),
    noticeOwnerOf: async (c, k) => { const team = await teamsRepo.findBySurfaceChannelId(c); return k && team?.discord_category_id === k ? team.id : null; } }) });
let worker = makeWorker();
const rows = (table) => sql.prepare(`SELECT * FROM ${table} ORDER BY 1,2,3,4,5`).all().map((r) => ({ ...r }));
const take = () => { const result = { runs: runs.splice(0), writes: world.writes.splice(0), warnings: warnings.splice(0), links: linkCalls, images: imageCalls }; linkCalls = []; imageCalls = []; return result; };
// 前の手順から変わった表だけを書く
const last = {};
const snapshot = () => Object.fromEntries(["team_discussion_facilitation", "team_discussion_daily_ranges", "team_discussion_daily_parts"].flatMap((table) => {
  const now = rows(table), text = JSON.stringify(now);
  if (last[table] === text) return [];
  last[table] = text;
  return [[table, now]];
}));
const steps = [];
const collect = async (message) => { steps.push({ do: "collect", message, collected: await collectTeamMessage(db, owns, messageOf(message)) }); };
const exec = (statement) => { sql.exec(statement); steps.push({ do: "sql", sql: statement }); };
const tick = async (now, { answers: given = [], fail = {}, hidden = false, historyReady = true } = {}) => {
  world.now = now; script = [...given]; world.fail = structuredClone(fail); world.hidden = hidden; ready = historyReady;
  await worker.tick();
  steps.push({ do: "tick", now, answers: given, fail, hidden, ready: historyReady, ...take(), state: snapshot() });
};
const restart = async () => { await worker.stop(); worker = makeWorker(); steps.push({ do: "restart" }); };
const diff = (summary, current = `全体 ${summary}`) => ({ ok: true, stdout: JSON.stringify({ has_diff: true, summary, current_summary: current }) });
const same = { ok: true, stdout: '{"has_diff":false,"summary":""}' };
const t0 = Date.parse("2026-11-29T18:00:00Z"), min = 60_000;

await collect(post(t0, 1, 2, "最初の案 https://example.org/plan?key=1 と https://bad.example/x"));
await collect(post(t0 + min, 2, 2, "", { attachments: [{ id: "a1", filename: "p.png", content_type: "image/png", size: 5, url: "u" }, { id: "broken", filename: "q.jpg", size: 6, url: "u" }, { id: "f", filename: "x.pdf", content_type: "application/pdf", size: 7, url: "u" }, { id: "big", filename: "b.png", size: 4_000_000, url: "u" }, { id: "missing", filename: "m.gif", size: 1, url: "u" }] }));
for (const [n, channel, more] of [[3, 2, { author: { id: "1", bot: true } }], [4, 2, { webhook_id: "9" }], [5, 2, { type: 7 }], [6, 6, {}], [7, 7, {}], [8, 8, {}], [9, 9, {}], [10, 4, {}]]) await collect(post(t0 + n, n, channel, "除く", more));
await collect(post(t0 + 11, 11, 2, ""));
await tick(t0 + min + 5 * min - 1, { answers: [diff("x")] });
await tick(t0 + min + 5 * min, { answers: [diff("x")], historyReady: false });
await tick(t0 + min + 5 * min, { answers: [diff("追加案")] });
await tick(t0 + 7 * min);
await tick(t0 + 7 * min + 3000);
await collect(post(t0 + 10 * min, 12, 2, "二つめ 😀 \"引用\"", { edited_timestamp: new Date(t0 + 11 * min).toISOString() }));
await collect(post(t0 + 10 * min, 12, 2, "古い版"));
await tick(t0 + 16 * min, { answers: [same] });
await collect(post(t0 + 20 * min, 13, 2, "三つめ"));
await tick(t0 + 26 * min, { answers: [{ ok: true, stdout: "壊れた答え" }] });
await collect(post(t0 + 30 * min, 14, 2, "四つめ"));
await collect(post(Date.parse("2026-11-29T19:00:00Z") + min, 15, 2, "日をまたいだ"));
await tick(t0 + 90 * min, { answers: ["throw"] });
await collect(post(t0 + 91 * min, 16, 2, "きっかけ"));
await tick(t0 + 100 * min, { answers: [diff("x".repeat(2500), "全体")] });
await tick(t0 + 100 * min + 3000);
await tick(t0 + 100 * min + 6000, { fail: { lost: true } });
await tick(t0 + 100 * min + 9000);
await tick(t0 + 101 * min, { hidden: true });
await tick(t0 + 102 * min);
await collect(post(t0 + 110 * min, 17, 5, "掲示板の\n投稿"));
await tick(t0 + 116 * min, { answers: [diff("掲示板の差分")] });
await tick(t0 + 116 * min + 3000, { fail: { send: { status: 403, code: 50001 } } });
await collect(post(t0 + 117 * min, 18, 5, "続き"));
await tick(t0 + 123 * min, { answers: [diff("掲示板の差分 2")] });
await tick(t0 + 123 * min + 3000, { fail: { send: { status: 429, code: 0 } } });
await tick(t0 + 123 * min + 6000);
await tick(t0 + 124 * min);
await collect(post(t0 + 125 * min, 19, 5, "さらに"));
await tick(t0 + 131 * min, { answers: [diff("掲示板の差分 3")] });
await tick(t0 + 131 * min + 3000, { fail: { edit: { status: 404, code: 10008 } } });
await collect(post(t0 + 135 * min, 20, 5, "さらに 2"));
await tick(t0 + 141 * min, { answers: [diff("掲示板の差分 4")] });
await tick(t0 + 141 * min + 3000, { fail: { edit: { status: 500, code: 0 } } });
await tick(t0 + 142 * min);
await collect(post(t0 + 150 * min, 21, 5, "取り消し"));
await tick(t0 + 156 * min, { answers: [diff("届かない")] });
await tick(t0 + 156 * min + 3000, { fail: { "channel:200000000000000004": "network" } });
await collect(post(t0 + 157 * min, 22, 5, "所有"));
await tick(t0 + 163 * min, { answers: [diff("所有が外れる")] });
exec("DELETE FROM team_surfaces WHERE surface='AI通知'");
await tick(t0 + 163 * min + 3000);
exec("INSERT INTO team_surfaces(team_id,surface,channel_id) VALUES ('team_a','AI通知','200000000000000004')");
exec(`UPDATE team_discussion_facilitation SET state='running' WHERE channel_id='200000000000000002'`);
exec(`UPDATE team_discussion_facilitation SET state='sending' WHERE channel_id='200000000000000005'`);
await restart();
await tick(t0 + 170 * min);
exec(`UPDATE team_discussion_facilitation SET state='ready', delta='${"o".repeat(2001)}', proposed_summary='旧の全体', receipt_ids='["1"]' WHERE channel_id='200000000000000002'`);
exec("DELETE FROM team_discussion_daily_ranges");
await tick(t0 + 171 * min, { fail: { send: "network" } });
exec("UPDATE team_discussion_facilitation SET state='ready' WHERE channel_id='200000000000000002'");
await tick(t0 + 172 * min);
exec("UPDATE teams SET discord_category_id='200000000000000010' WHERE id='team_a'");
exec("UPDATE team_discussion_facilitation SET state='ready', receipt_ids='[]' WHERE channel_id='200000000000000005'");
await tick(t0 + 173 * min);
exec("UPDATE teams SET discord_category_id='200000000000000001' WHERE id='team_a'");
out.facilitation = { steps, messages: rows("team_discussion_messages"), links: rows("team_discussion_link_cache") };

// ---- 返事 ----
const seedKnowledge = [
  ...[["p1", "r1", "経済設計の Wiki ", "https://wiki.example/p1", "要約", '["再投資"]'], ["p2", "r2", "範囲外", "https://wiki.example/p2", "再投資の範囲外", '["再投資"]'], ["p3", "r1", "要約だけ", null, "再投資の要約", "[]"], ["p4", "r1", " ", null, "再投資", "[]"]]
    .map(([page, root, title, url, summary, keywords]) => `INSERT INTO notion_map_pages(page_id,root_id,title,url,path,depth,summary,keywords,fetched_at) VALUES ('${page}','${"r1" === root ? id(0xa1) : id(0xa2)}','${title}',${url ? `'${url}'` : "NULL"},'道',1,'${summary}','${keywords}',1)`),
  ...[["notion:p1", 1, "参考書は『Rules of Play』。"], ["notion:p1", 0, "経済設計では再投資の効果と待ち時間を比較する。"], ["notion:p2", 0, "再投資の範囲外の本文"]].map(([key, seq, text]) => `INSERT INTO chat_knowledge_chunks(source_kind,doc_key,doc_type,seq,title,scope,body,fetched_at) VALUES ('notion','${key}','page',${seq},'t','hq','${text}',1)`),
  "INSERT INTO knowledge_flow_articles(id,url) VALUES (1,'https://article.example/1'),(2,'https://article.example/2')",
  "INSERT INTO knowledge_flow_documents(article_id,kind,markdown) VALUES (1,'article','前書き\n#  再投資の設計 \n本文'),(1,'skill','#\n\n次の行が題\n再投資 スキル'),(2,'article','題の無い再投資の話')",
  "INSERT INTO knowledge_flow_jobs(article_id,request_id,report) VALUES (1,'q','{\"evaluation\":{\"category\":\"経済\",\"tags\":[\"設計\",\"#Loop\"]}}'),(2,'q2','broken')",
];
for (const statement of seedKnowledge) sql.exec(statement);
const scope = (roots, includeKnowledgeFlow) => ({ localNotionRootPageIds: roots, includeKnowledgeFlow });
out.local = { seed: seedKnowledge, cases: [] };
for (const [question, roots, flow] of [["経済設計で再投資をどう考える？", [id(0xa1)], false], ["経済設計で再投資をどう考える？", [], true], ["再投資の設計とloop", [id(0xa1), id(0xa2)], true], ["天気", [id(0xa1)], true], ["再投資", [], false]]) {
  out.local.cases.push({ question, roots, flow, material: await readDiscussionLocalMaterial(db, question, scope(roots, flow)) });
}

let config = JSON.stringify({ team_a: { summaryPageId: A, localNotionRootPageIds: [id(0xa1)] } });
let notion = null;
const answerRun = async (prompt, options) => {
  if (options.allowedTools) {
    if (!notion) return { ok: false, stdout: "", stderr: "" };
    return { ok: true, stderr: "", stdout: JSON.stringify({ status: "ok", page: { id: A, title: summaryTitle, text: notion, children: [] } }) };
  }
  runs.push({ prompt, timeoutMs: options.timeoutMs });
  const next = script.shift() ?? { ok: false, stdout: "" };
  if (next.config !== undefined) config = next.config;
  return { stderr: "", ...next };
};
world.current = {};
world.nextId = 0;
const makeAnswers = () => discordDiscussionAnswers({ dbPort: db, guildId: GUILD, ownsTeam: owns, getConfig: () => config, run: answerRun, warn: (m) => warnings.push(m), now: () => world.now });
let answersWorker = makeAnswers();
const answerSteps = [];
const receive = async (now, message, { answers: given = [], page = "クリックでコインが増える。", current = message, fail = {}, recovered = false } = {}) => {
  world.now = now; script = structuredClone(given); world.fail = structuredClone(fail); notion = page; delays.length = 0;
  world.current[message.id] = current;
  const before = config;
  let error = null;
  if (recovered) await answersWorker.recover("team_a", [messageOf(message)]);
  else await answersWorker.receive(messageOf(message)).catch(() => { error = "admission"; });
  answerSteps.push({ now, message, answers: given, notion: page, current, fail, recovered, config: before, error, delays: [...delays], runs: runs.splice(0), writes: world.writes.splice(0), warnings: warnings.splice(0), receipts: rows("team_discussion_answer_receipts") });
};
const reply = (more = {}) => ({ ok: true, stdout: JSON.stringify({ answer: "コインが増えます。", excerpts: [cite(A, "クリックでコインが増える。")], opinion: null, references: [], ...more }) });
const word = (stdout) => ({ ok: true, stdout });
const t1 = Date.parse("2026-12-01T03:00:00Z");
const q = (n, more = {}, channel = 2) => post(t1 + n, n, channel, "経済設計で再投資をどう考えますか？", more);
await receive(t1, q(1), { answers: [word("human"), reply()] });
await receive(t1 + 1, q(1), { answers: [word("human"), reply()] });
await receive(t1 + 2, q(2), { answers: [word("none")] });
await receive(t1 + 3, q(3), { answers: [word("たぶん ai")] });
await receive(t1 + 4, q(4), { answers: [word("ai")], page: null });
await receive(t1 + 5, q(5), { answers: [word("ai"), { ok: false, stdout: "" }] });
await receive(t1 + 6, q(6), { answers: [word("ai"), reply({ excerpts: [cite(A, "無い文")] })] });
await receive(t1 + 7, q(7, { mentions: [{ id: BOT, bot: true }] }), { answers: [word("ai"), reply({ opinion: "良いと思います。", excerpts: [cite("cache:notion:p1", "経済設計では再投資の効果と待ち時間を比較する。")], references: [ref("Rules of Play", "仕組み", "cache:notion:p1")] })] });
await receive(t1 + 60_010, q(8, {}, 5), { answers: [word("human"), reply({ answer: null, excerpts: [], opinion: "代弁" })] });
await receive(t1 + 60_011, q(9, {}, 5), { answers: [word("ai"), reply({ answer: null, excerpts: [], opinion: "続けやすいと思います。" })], fail: { react: { status: 403, code: 1 } } });
await receive(t1 + 200_000, q(10), { answers: [word("human"), reply()], current: { ...q(10), content: "書き換えた" } });
await receive(t1 + 200_001, q(11), { answers: [word("human"), reply()], current: { ...q(11), edited_timestamp: "2026-12-01T03:01:00.000000+00:00" } });
await receive(t1 + 200_002, q(12), { answers: [word("human"), reply()], fail: { message: { status: 404, code: 10008 } } });
await receive(t1 + 200_003, q(13), { answers: [word("human"), reply()], fail: { reply: "network" } });
await receive(t1 + 200_004, q(14), { answers: [word("human"), reply()] });
await receive(t1 + 400_000, q(15), { answers: [word("human"), { ...reply(), config: JSON.stringify({ team_a: A }) }] });
await receive(t1 + 400_001, q(16), { answers: [{ ...word("human"), config: "{}" }] });
await receive(t1 + 400_002, q(17));
config = "broken";
await receive(t1 + 400_003, q(18));
config = null;
await receive(t1 + 400_004, q(19));
config = JSON.stringify({ team_a: A });
for (const [n, message] of [[20, q(20, { author: { id: "1", bot: true } })], [21, q(21, { edited_timestamp: "2026-12-01T03:00:01Z" })], [22, q(22, {}, 6)], [23, q(23, {}, 7)], [24, q(24, {}, 9)], [25, q(25, { content: " \n" })]]) await receive(t1 + 500_000 + n, message);
await receive(t1 + 600_000, q(26, { edited_timestamp: "2026-12-01T03:00:01Z" }), { answers: [word("human"), reply()], recovered: true });
await receive(t1 + 26 + 86_400_000 + 1, q(27), { answers: [word("human"), reply()], recovered: true });
await receive(t1 + 28 + 86_400_001, q(28), { recovered: true });
out.answers = answerSteps;

// ---- 口 ----
sql.exec("DELETE FROM team_discussion_messages");
for (const message of [q(30, { attachments: [{ id: "1", filename: "a.png", content_type: "image/png", size: 3, url: "u" }] }), q(31)]) await collectTeamMessage(db, owns, messageOf(message));
const fetched = { ok: true, attachments: [{ kind: "image", name: "a.png", size: 3, path: "<path>", url: "u" }] };
out.route = { messages: [q(30, { attachments: [{ id: "1", filename: "a.png", content_type: "image/png", size: 3, url: "u" }] }), q(31)], calls: [] };
for (const [target, result] of [[`/team_a/discussion/messages/${q(30).id}/attachments`, fetched], [`/team_a/discussion/messages/${q(31).id}/attachments`, fetched], [`/team_a/discussion/messages/${q(32).id}/attachments`, fetched], ["/team_a/discussion/messages/12/attachments", fetched],
  [`/team%20a/discussion/messages/${q(30).id}/attachments`, fetched], [`/team_a/discussion/messages/${q(30).id}/attachments`, null], [`/team_a/discussion/messages/${q(30).id}/attachments`, { ok: false, error: "discord_api_error" }], [`/team_a/discussion/messages/${q(30).id}/attachments`, { ok: false, error: "store_failed", detail: "画像が空です" }]]) {
  const answer = await callRoute(teamDiscussionAttachmentsRouter({ db, ...(result ? { fetcher: { fetch: async () => result } } : {}) }), "GET", target);
  out.route.calls.push({ target, result, status: answer.status, body: JSON.parse(answer.body) });
}
process.stdout.write(`${JSON.stringify(out)}\n`);
process.exit(0);
