#!/usr/bin/env node
// 本物の Revisor (枝 native/state-feed) の状態を、送る側と受ける側を通して、管制の写しまで届ける通しの試験。
// 本物: Revisor のサーバーと審査のワーカー・その DB・サービス間の接続・送る側・受ける側とその DB。
// 偽物: Cernere (Revisor の試験の物)、審査の中の解析 (同じく)、子と管制の接続 (同じプロセスの中で渡す)。
//
//   node native/tests/e2e/state_mirror_revisor.mjs --trial <build>/concordia_state_mirror_trial \
//     --revisor <Revisor の checkout> --bin <Revisor の build>/revisor-native
import { spawn, execFileSync } from "node:child_process";
import { dirname, join, resolve } from "node:path";
import { createInterface } from "node:readline";
import { pathToFileURL } from "node:url";

const option = (name) => { const at = process.argv.indexOf(`--${name}`); if (at === -1) throw new Error(`--${name} が要る`); return resolve(process.argv[at + 1]); };
const [trialPath, revisorRoot, bin] = [option("trial"), option("revisor"), option("bin")];
const revisor = (path) => import(pathToFileURL(join(revisorRoot, "native/tests/serve", path)).href);
delete process.env.XDG_RUNTIME_DIR;
const { cleanUp, expect, finish, load, root, serve, waitFor } = await revisor("harness.mjs");
const { free, move } = await revisor("review-fixture.mjs");
const { readSettings, writeSettings } = await load("src/config.mjs");

const program = (name) => join(dirname(bin), process.platform === "win32" ? `${name}.exe` : name);
const lines = (child) => { const all = createInterface({ input: child.stdout })[Symbol.asyncIterator](); return async () => JSON.parse((await all.next()).value); };
const peer = spawn(program("revisor_native_link_peer"), ["concordia_worker_trial"], { stdio: ["pipe", "pipe", "inherit"] });
const heard = lines(peer);
const trial = spawn(trialPath, [join(root, "control.db")], { stdio: ["pipe", "pipe", "inherit"] });
const said = lines(trial);
const ask = async (what) => {
  trial.stdin.write(`${JSON.stringify({ do: what })}\n`);
  for (;;) {
    const line = await said();
    if (!line.call) return line;
    peer.stdin.write(`${JSON.stringify({ service: "concordia_worker_trial", ...line.call })}\n`);
    trial.stdin.write(`${JSON.stringify(await heard())}\n`);
  }
};

const setup = await heard();
process.env.REVISOR_SERVICE_LINK_NAME = setup.name;
process.env.REVISOR_SERVICE_LINK_CERNERE_NAME = setup.cernereName;
let environmentOf;
const open = () => serve("mirror", { "Example/Free": free }, null, (environment) => {
  environmentOf = environment;
  writeSettings({ ...readSettings(environment), anatomiaFolder: join(root, "Anatomia"), securityScanEnabled: false, costValidationSkipReview: true,
    costValidationSkipGenius: true, costValidationSkipAnatomiaDomain: true, concordiaContextEnabled: false },
  Object.assign(environment, { REVISOR_NODE_ROOT: join(root, "node-root") }));
  execFileSync(program("revisor"), ["config", "service-link", "set", "--stdin"], { input: JSON.stringify(setup.config), env: { ...process.env, ...environment }, stdio: ["pipe", "ignore", "inherit"] });
});

let server = await open();
try {
  const truth = async () => (await server.send("GET", "/v1/local-prs")).value.pullRequests;
  // 管制の写しが、Revisor の HTTP の口の答えと同じか
  const same = (view, records) => view.length === 1 && view[0].collection === "current" && !view[0].stale && view[0].unreadable === 0
    && JSON.stringify(view[0].items.map(({ subject, revision, body }) => [subject, revision, body.checkStatus, body.status, body.headSha, body.title]).sort())
    === JSON.stringify(records.map((pr) => [`local-pr/${pr.id}`, pr.updatedAt, pr.checkStatus, pr.status, pr.headSha, pr.title]).sort());
  const catchUp = async (label) => {
    let view; let records;
    const found = await waitFor(async () => { await ask("step"); [view, records] = [await ask("view"), await truth()]; return same(view, records); }, 20_000);
    expect(label, found, { view, records: records?.map(({ id, checkStatus, updatedAt }) => ({ id, checkStatus, updatedAt })) });
    return view?.[0];
  };
  const settled = (id) => waitFor(async () => {
    const pr = (await truth()).find((each) => each.id === id);
    return ["queued", "running"].includes(pr?.checkStatus) ? null : pr;
  }, 30_000);

  await catchUp("何も無い時も、そろったと分かる");
  const id = (await server.submit("feat/ready")).value.pullRequest?.id;
  // 審査の途中を写しながら進む
  const seen = new Set();
  await waitFor(async () => { await ask("step"); const [at] = await ask("view"); for (const { body } of at.items) seen.add(body.checkStatus);
    return seen.has("test_ok") || seen.has("action_required") || seen.has("failed"); }, 30_000);
  expect("審査の途中も終わりも写る", seen.size >= 2, [...seen]);
  const done = await settled(id);
  const first = await catchUp("審査が終わった後の写しは、正本と同じ");
  const item = first.items[0]?.body;
  expect("検査ごとの結果と、審査の版が写る", ["unit", "結合テスト"].every((name) => item?.tests.some((test) => test.name === name && test.status === "passed")) && item.reviewBasis?.attemptId === done.jobId
    && item.reviewBasis.testDefinitionVersion === item.basisInForce.testDefinitionVersion && item.reviewBasis.reviewPolicyVersion === item.basisInForce.reviewPolicyVersion, item);

  // しきい値は、どの PR も書き換えずに判定だけを変える
  writeSettings({ ...readSettings(environmentOf), autoMergeRiskThreshold: 1 }, environmentOf);
  const ruled = await catchUp("しきい値を変えた後も、正本と同じ");
  expect("新しいしきい値が写る。審査の版は変わらない", ruled.items[0].body.decision.riskThreshold === "1"
    && ruled.items[0].body.basisInForce.reviewPolicyVersion === item.basisInForce.reviewPolicyVersion
    && ruled.items[0].body.basisInForce.decisionPolicyVersion !== item.basisInForce.decisionPolicyVersion, ruled.items[0].body);

  // 待っている間の変化は、10 秒を待たずに届く
  const waiting = ask("step");
  const began = performance.now();
  await server.send("POST", `/v1/local-prs/${id}/close`, { reason: "試験" });
  await waiting;
  const [quick] = await ask("view");
  const took = Math.round(performance.now() - began);
  expect(`変化が写しに届くまで ${took} ms`, took < 3000 && quick.items[0].body.status === "closed", quick);

  // 管制の答えが落ちる
  await ask("lose");
  writeSettings({ ...readSettings(environmentOf), autoMergeRiskThreshold: 2 }, environmentOf);
  await catchUp("管制の答えが落ちた後も、正本と同じ");
  await ask("restart-worker");
  await catchUp("子が起動し直した後も、正本と同じ");
  await ask("restart-control");
  await catchUp("管制が起動し直した後も、正本と同じ");

  // Revisor が止まり、止まっている間は確かめたことにならない
  const [before] = await ask("view");
  await server.stop();
  const away = await ask("step");
  const [during] = await ask("view");
  expect("Revisor が止まると読めないと分かり、時刻は進まない", away.step === "source-away" && during.observedAt === before.observedAt, [away, during.observedAt]);
  server = await open();
  move("ready again\n");
  const next = (await server.submit("feat/ready")).value.pullRequest?.id;
  await settled(next);
  const last = await catchUp("Revisor が起動し直した後も、正本と同じ");
  expect("閉じた PR も残っている", last.items.some(({ subject, body }) => subject === `local-pr/${id}` && body.status === "closed"), last.items);
  const text = JSON.stringify(last);
  expect("作業フォルダ・本文は写しに無い", !text.includes(root) && !text.includes("受け入れ条件"));
} finally {
  peer.stdin.end();
  trial.stdin.end();
  await server.stop();
  cleanUp();
}
finish("state mirror");
