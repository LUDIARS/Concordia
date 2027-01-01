// Domain: custom-frontend
// 個人の画面が Cc とつながる所 (契約 cc-front/1、spec/feature/custom-frontend.md 第 5 章)。見た目は持たない。そのまま写して使ってよい。
//   const cc = ccFront({ app: "front_…", reads: [{ key: "cards", op: "cards.list" }], carry, onData, onState });
//   cc.start();  await cc.act("work.propose", {…});  cc.stop();
// 守っている事: まとめて 1 回で読む・変わった物だけを受ける・見えていない間は読まない・断られたら待つ・操作には requestId を付けて 1 回だけにする。
// carry は運び方 (下の 3 つのどれか)。carry(verb, body) は、中身の JSON を返す。断りは { error, … } のまま返す。
"use strict";

// Artifact: claude.ai のコネクタを通す。server は、ページに書いたコネクタの宣言と同じ名前
function carryByClaude(mcp, server) {
	return async (verb, body) => {
		const told = await mcp.callTool(server, "front_" + verb, body);
		return JSON.parse(told.content[0].text);
	};
}
// 静的な画面・サーバ側のある画面: 専用の口へ直に頼む。token は、今の資格を返す関数。fresh は、資格を新しくして成否を返す関数
function carryByFetch(url, token, fresh, fetcher = fetch) {
	const send = (verb, body) => fetcher(url + "/front/v1/" + verb, { method: "POST", headers: { "content-type": "application/json", authorization: "Bearer " + token() }, body: JSON.stringify(body) });
	return async (verb, body) => {
		let answer = await send(verb, body);
		if (answer.status === 401 && fresh && await fresh()) answer = await send(verb, body);
		return answer.json();
	};
}

function ccFront({ app, page = "", reads, carry, onData, onState = () => {}, hidden = () => typeof document !== "undefined" && document.hidden, minMs = 30000 }) {
	const known = {};
	const count = { syncs: 0, changed: 0, same: 0 };
	let session = null, timer = null, running = false, wrong = 0, busy = null, hello = null;
	const state = (name, more = {}) => onState({ state: name, ...more, count: { ...count } });
	// やり直しても変わらない断り。人が直すまで、呼び続けない
	const FINAL = new Set(["front_not_registered", "front_waiting", "front_stopped", "wrong_route", "contract_not_supported", "unauthorized", "grant_missing", "operation_not_listed", "invalid_body"]);

	async function connect() {
		const told = await carry("connect", { contract: "cc-front/1", app, page });
		if (told.error) return told;
		session = told.session;
		hello = told;
		return told;
	}
	async function once(again = true) {
		if (!session) {
			state("connecting");
			const told = await connect();
			if (told.error) return told;
		}
		// 許されていない読み取りが 1 つでもあると、まとめた頼みが全部断られる。それは頼まずに、その物だけを読めないと知らせる
		const mine = reads.filter((one) => hello.reads.includes(one.op));
		for (const one of reads) {
			if (mine.includes(one) || known[one.key] === "") continue;
			known[one.key] = "";
			onData(one.key, null, { key: one.key, state: "failed", error: "grant_missing" });
		}
		if (!mine.length) return { nextInMs: hello.nextInMs };
		count.syncs += 1;
		const told = await carry("sync", { session, reads: mine, known });
		if (told.error === "not_connected") {
			// Cc の側で切られたか、長く使わなかった。1 度だけ、すぐつなぎ直す。known はそのままなので、抜けた分だけが届く
			session = null;
			return again ? once(false) : told;
		}
		if (told.error) return told;
		for (const one of told.results) {
			if (one.state === "same") { count.same += 1; continue; }
			count.changed += 1;
			known[one.key] = one.mark;
			onData(one.key, one.state === "changed" ? one.data : null, one);
		}
		return told;
	}
	function plan(ms) {
		clearTimeout(timer);
		if (running) timer = setTimeout(sync, ms);
	}
	// 重ねて呼ばれても 1 本にまとめる
	function sync() {
		if (!running) return Promise.resolve();
		if (hidden()) { plan(minMs); return Promise.resolve(); }
		busy ??= (async () => {
			let told;
			try { told = await once(); } catch { told = { error: "unreachable" }; }
			busy = null;
			if (!told.error) { wrong = 0; state("live", { at: Date.now(), hello }); plan(Math.max(minMs, told.nextInMs || 0)); return; }
			if (FINAL.has(told.error)) { running = false; clearTimeout(timer); state("refused", { error: told.error, message: told.message }); return; }
			wrong += 1;
			state("waiting", { error: told.error });
			// 切れた時は 1、2、4 秒と延ばして、いつもの間隔まで
			plan(told.retryAfterMs || Math.min(minMs, 1000 * 2 ** (wrong - 1)));
		})();
		return busy;
	}
	async function act(op, input = {}, requestId = crypto.randomUUID()) {
		if (!session) return { error: "not_connected", requestId };
		let told;
		try { told = await carry("act", { session, requestId, op, input }); } catch { told = { error: "unreachable" }; }
		// 届いたか分からない時は、同じ requestId で頼み直せば 2 回は行われない
		if (!told.error) void sync();
		return { ...told, requestId };
	}
	return {
		start() { if (!running) { running = true; wrong = 0; } return sync(); },
		stop() { running = false; clearTimeout(timer); if (session) void carry("close", { session }).catch(() => {}); session = null; },
		sync, act, count,
	};
}
