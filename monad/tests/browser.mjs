// Domain: declarative-ui
// 全部のシーンを、本物の Cc と本物のブラウザ (Chrome) で開く。CI の native.yml が回す。
//   node monad/tests/browser.mjs --concordia <concordia> --chrome <chrome> --out <フォルダ> [--group <名前>]
// まとまりごとに Cc を 1 つ動かし、answers/<名前>.mjs の見本を入れ、メニューからリンクをたどって開く。中身の見本の無いシーンは、番地だけを渡して開く。
// 広い画面 (1280) と、電話の幅 (390) で見る事:
//   例外と console の誤りが出ない / 見出しが宣言どおり / 読み終わる / 読めない物は、口の無い操作の分だけ / 値の入らなかった跡 (undefined など) が無い / 横にはみ出さない / 押す所が隠れず、小さすぎない / 文字が薄すぎない (明るい配色と暗い配色)
// 画面の写しと、見た事の一覧 (seen.json) を --out に残す。
import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { createHash, X509Certificate } from "node:crypto";
import { mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import http from "node:http";
import https from "node:https";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { load, ROOT } from "../tools/load.mjs";
import { Cc, HOST, program } from "./cc.mjs";

const arg = (name) => { const at = process.argv.indexOf(name); return at < 0 ? null : process.argv[at + 1]; };
const chrome = arg("--chrome"), out = arg("--out"), only = arg("--group"), sleep = (ms) => new Promise((done) => setTimeout(done, ms));
assert.ok(chrome && out, "--chrome と --out を渡す");
mkdirSync(out, { recursive: true });
const { declarations } = load(), scenes = new Map(declarations.filter((one) => one.kind === "scene").map((one) => [one.name, one])), menu = declarations.find((one) => one.kind === "app").scenes;
const groups = readdirSync(join(ROOT, "interface/answers")).map((file) => file.replace(".json", "")), home = new Map();
for (const name of groups) for (const op of Object.keys(JSON.parse(readFileSync(join(ROOT, "interface/answers", `${name}.json`), "utf8")))) home.set(op, name);
const io = new Map([...scenes.keys()].map((name) => [name, JSON.parse(readFileSync(join(ROOT, "io", `${name}.json`), "utf8"))]));
const placesOf = (name) => { const ops = [...io.get(name).reads, ...io.get(name).acts].filter((one) => !one.planned); return new Set(ops.length ? ops.map((one) => home.get(one.op)) : ["base"]); };

// 番地を渡さないリンクで開ける物
const plain = new Set(), links = (one) => { if (one.type === "link" && one.go && !one.with) plain.add(one.go); for (const each of Object.values(one)) if (each && typeof each === "object") links(each); };
declarations.forEach(links);

// 公開ホストの代わりの入口。TLS を解いて、Cc へそのまま渡す
const dir = mkdtempSync(join(tmpdir(), "cc-ui-browser-"));
execFileSync("openssl", ["req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", `/CN=${HOST}`, "-addext", `subjectAltName=DNS:${HOST}`, "-keyout", join(dir, "key.pem"), "-out", join(dir, "cert.pem")], { stdio: "ignore" });
const cert = readFileSync(join(dir, "cert.pem")), pin = createHash("sha256").update(new X509Certificate(cert).publicKey.export({ type: "spki", format: "der" })).digest("base64");
let behind = 0;
const gate = https.createServer({ key: readFileSync(join(dir, "key.pem")), cert }, (ask, answer) => {
  const on = http.request({ host: "127.0.0.1", port: behind, method: ask.method, path: ask.url, headers: { ...ask.headers, host: HOST } }, (told) => { answer.writeHead(told.statusCode, told.headers); told.pipe(answer); });
  on.on("error", () => answer.writeHead(502).end());
  ask.pipe(on);
});
await new Promise((done) => gate.listen(0, "127.0.0.1", done));

// Chrome を、外へつながらない形で動かす
const child = spawn(chrome, ["--headless=new", "--remote-debugging-port=0", `--user-data-dir=${join(dir, "profile")}`, "--no-first-run", "--no-default-browser-check", "--disable-gpu", "--disable-background-networking", "--disable-component-update", "--disable-sync", "--hide-scrollbars", "--lang=ja", `--host-resolver-rules=MAP ${HOST}:443 127.0.0.1:${gate.address().port}, MAP * ~NOTFOUND`, `--ignore-certificate-errors-spki-list=${pin}`, "about:blank"], { stdio: ["ignore", "ignore", "pipe"] });
const address = await new Promise((done, fail) => { let said = ""; child.stderr.on("data", (text) => { said += text; const found = said.match(/DevTools listening on (ws:\S+)/); if (found) done(found[1]); }); child.once("exit", () => fail(new Error(`Chrome が起動しない: ${said}`))); setTimeout(() => fail(new Error(`Chrome が起動しない: ${said}`)), 30_000).unref(); });
const socket = new WebSocket(address), calls = new Map(), noises = [];
let next = 0, session;
await new Promise((done, fail) => { socket.onopen = done; socket.onerror = fail; });
socket.onmessage = ({ data }) => {
  const told = JSON.parse(data);
  if (told.id) { const wait = calls.get(told.id); calls.delete(told.id); if (told.error) wait.fail(new Error(JSON.stringify(told.error))); else wait.done(told.result); return; }
  if (told.method === "Runtime.exceptionThrown") noises.push(told.params.exceptionDetails.exception?.description ?? told.params.exceptionDetails.text);
  if (told.method === "Runtime.consoleAPICalled" && ["error", "warning", "assert"].includes(told.params.type)) noises.push(told.params.args.map((one) => one.value ?? one.description).join(" "));
  // ブラウザの側の誤り (CSP、読めない部品)。口が断った時の番号 (4xx) は、画面が文にするので数えない
  if (told.method === "Log.entryAdded" && told.params.entry.level === "error" && !/\/ui\/v1\/|\/favicon\.ico/.test(told.params.entry.url ?? "")) noises.push(`${told.params.entry.text} ${told.params.entry.url ?? ""}`);
};
const send = (method, params = {}, flat = true) => new Promise((done, fail) => { calls.set(++next, { done, fail }); socket.send(JSON.stringify({ id: next, method, params, ...(flat && session ? { sessionId: session } : {}) })); });
const { targetId } = await send("Target.createTarget", { url: "about:blank" }, false);
({ sessionId: session } = await send("Target.attachToTarget", { targetId, flatten: true }, false));
for (const domain of ["Page", "Runtime", "Log", "Network"]) await send(`${domain}.enable`);
const run = async (expression) => { const told = await send("Runtime.evaluate", { expression, returnByValue: true, awaitPromise: true }); if (told.exceptionDetails) throw new Error(told.exceptionDetails.exception?.description ?? told.exceptionDetails.text); return told.result.value; };
const size = (width, height) => send("Emulation.setDeviceMetricsOverride", { width, height, deviceScaleFactor: 1, mobile: width < 600 });
const STATE = `(() => { const main = document.querySelector("main"), text = document.body?.innerText ?? ""; return { ready: !!main && /に確かめました/.test(text) && !/読んでいます。/.test(text), text, scene: main?.dataset.k }; })()`;
async function settle() {
  let before = "", told;
  for (const end = Date.now() + 15_000; Date.now() < end; await sleep(120)) {
    told = await run(STATE).catch(() => null);
    if (told?.ready && told.text === before) return told;
    before = told?.ready ? told.text : "";
  }
  return { ...told, late: true };
}
async function picture(name) {
  const { cssContentSize } = await send("Page.getLayoutMetrics");
  const { data } = await send("Page.captureScreenshot", { format: "jpeg", quality: 60, captureBeyondViewport: true, clip: { x: 0, y: 0, width: cssContentSize.width, height: Math.min(cssContentSize.height, 2400), scale: 1 } });
  writeFileSync(join(out, `${name}.jpg`), Buffer.from(data, "base64"));
}
const WIDE = `(() => { const limit = document.documentElement.clientWidth; if (document.documentElement.scrollWidth <= limit + 1) return ""; return [...document.querySelectorAll("main *")].filter((one) => one.getBoundingClientRect().right > limit + 1 && !one.closest(".ui-scroll")).slice(0, 3).map((one) => one.tagName + " " + one.textContent.trim().slice(0, 40)).join(" / ") || "main の外"; })()`;

// 目で見る代わり。押す所がほかの物に隠れていないか・小さすぎないか、文字が地の色に埋もれていないか
const LOOK = `(() => {
  const told = new Set(), name = (one) => one.tagName.toLowerCase() + " 「" + (one.textContent || one.name || one.type || "").trim().slice(0, 20) + "」";
  const shown = (one) => { const box = one.getBoundingClientRect(); return box.width > 0 && box.height > 0 && one.checkVisibility({ visibilityProperty: true }); };
  for (const one of document.querySelectorAll("button, a[href], input, select, textarea, summary")) {
    if (!shown(one) || one.disabled) continue;
    one.scrollIntoView({ block: "center" });
    const box = one.getBoundingClientRect(), top = document.elementFromPoint(box.left + Math.min(box.width / 2, 40), box.top + Math.min(box.height / 2, 12));
    if (top && top !== one && !one.contains(top) && !top.contains(one)) told.add("隠れている: " + name(one));
    if (one.matches("button, select, textarea, summary, input:not([type=checkbox]):not([type=radio])") && box.height < 24) told.add("低すぎる: " + name(one) + " " + Math.round(box.height));
  }
  scrollTo(0, 0);
  const paint = document.createElement("canvas").getContext("2d", { willReadFrequently: true }), rgba = (color) => { paint.clearRect(0, 0, 1, 1); paint.fillStyle = color; paint.fillRect(0, 0, 1, 1); return [...paint.getImageData(0, 0, 1, 1).data]; };
  const ground = (one) => { for (let at = one; at; at = at.parentElement) { const color = rgba(getComputedStyle(at).backgroundColor); if (color[3] === 255) return color; } return matchMedia("(prefers-color-scheme: dark)").matches && getComputedStyle(document.documentElement).colorScheme.includes("dark") ? [18, 18, 18, 255] : [255, 255, 255, 255]; };
  const light = ([r, g, b]) => { const [x, y, z] = [r, g, b].map((each) => { const part = each / 255; return part <= 0.04045 ? part / 12.92 : ((part + 0.055) / 1.055) ** 2.4; }); return 0.2126 * x + 0.7152 * y + 0.0722 * z; };
  for (const one of document.querySelectorAll("body *")) {
    if (![...one.childNodes].some((each) => each.nodeType === 3 && each.data.trim()) || !shown(one) || one.closest(":disabled, svg, script, style")) continue;
    const [a, b] = [light(rgba(getComputedStyle(one).color)), light(ground(one))].sort((x, y) => y - x), ratio = (a + 0.05) / (b + 0.05);
    if (ratio < 4.5) told.add("文字が薄い: " + name(one) + " " + ratio.toFixed(1));
  }
  return [...told].slice(0, 6);
})()`;
const dark = (on) => send("Emulation.setEmulatedMedia", { features: [{ name: "prefers-color-scheme", value: on ? "dark" : "light" }] });

const wrong = [], seen = {};
let turns = 0, admin = "";
async function open(hash, group) {
  const name = hash.split("?")[0], scene = scenes.get(name), tell = (line) => wrong.push(`${group} #${hash}: ${line}`);
  noises.length = 0;
  await size(1280, 900); await dark(false);
  await send("Page.navigate", { url: `https://${HOST}/ui?${++turns}#${hash}` });
  let told = await settle();
  if (told.late) { tell(`開ききらない: ${(told.text ?? "").slice(0, 200)}`); await picture(`失敗-${turns}-${name}`); return []; }
  // 折りたたみを開き、その中の読み取りも待つ
  for (let i = 0; i < 2; i += 1) if (await run(`(() => { const shut = [...document.querySelectorAll("main details:not([open])")]; shut.forEach((one) => one.querySelector("summary").click()); return shut.length; })()`)) { await sleep(250); told = await settle(); if (told.late) tell("折りたたみの中を読み終わらない"); }
  // 管理トークンの要る画面は、人がするように、画面の上の欄に入れてから見る
  if (/管理トークンが要ります/.test((told.text.match(/読めません: .*/g) ?? []).join())) {
    await run(`(() => { const form = document.getElementById("admin"); form.closest("details").open = true; form.querySelector("input").value = ${JSON.stringify(admin)}; form.requestSubmit(); })()`);
    await sleep(400); told = await settle();
  }
  if (told.scene !== name) tell(`開いたのは ${told.scene}`);
  if (!told.text.includes(scene.title)) tell("見出しが無い");
  const odd = told.text.match(/undefined|\[object |NaN|Invalid Date|\{\$?[a-z_.]+\}/);
  if (odd) tell(`値の入らなかった跡: ${told.text.slice(Math.max(0, odd.index - 40), odd.index + 40).replace(/\n/g, " ")}`);
  const unread = [...new Set(told.text.match(/読めません: .*/g) ?? [])], open = io.get(name).reads.every((one) => !one.planned);
  const shot = `${name}${seen[name] ? `-${Object.keys(seen[name]).length + 1}` : ""}`;
  await picture(`${shot}-広い`);
  const wide = await run(WIDE);
  if (wide) tell(`広い画面で横にはみ出す: ${wide}`);
  for (const one of await run(LOOK)) tell(`広い画面: ${one}`);
  await size(390, 844); await sleep(150);
  const narrow = await run(WIDE);
  if (narrow) tell(`電話の幅で横にはみ出す: ${narrow}`);
  await picture(`${shot}-電話`);
  for (const one of await run(LOOK)) tell(`電話の幅: ${one}`);
  await dark(true);
  for (const one of await run(LOOK)) tell(`暗い配色: ${one}`);
  noises.forEach((one) => tell(`誤り: ${one.slice(0, 300)}`));
  (seen[name] ??= {})[`${group} ${hash}`] = { unread, planned: !open };
  const links = await run(`[...document.querySelectorAll("main a.ui-link[href^='#']")].map((one) => one.getAttribute("href").slice(1))`);
  // 行から開く所 (ボタン) は、押してみて、移った先を覚える
  const buttons = await run(`document.querySelectorAll("main button.ui-link").length`);
  for (let at = 0; at < Math.min(buttons, 4); at += 1) {
    const went = await run(`(async () => { const before = location.hash; document.querySelectorAll("main button.ui-link")[${at}]?.click(); await new Promise((done) => setTimeout(done, 30)); const now = location.hash; if (now !== before) { history.back(); await new Promise((done) => setTimeout(done, 80)); } return now === before ? "" : now.slice(1); })()`);
    if (went) links.push(went);
  }
  return links;
}

try {
  for (const group of groups.filter((one) => !only || one === only)) {
    const { env = {}, seed = () => {}, opens = () => [] } = await import(`./answers/${group}.mjs`), cc = new Cc(program());
    try {
      await cc.open(env);
      await seed(cc);
      behind = cc.port; admin = cc.admin;
      const [name, value] = cc.cookie.split(/=(.*)/s);
      await send("Network.clearBrowserCookies");
      await send("Network.setCookie", { name, value, url: `https://${HOST}/`, path: "/", secure: true, httpOnly: true });
      const mine = (one) => placesOf(one).has(group), bare = [...scenes.keys()].filter((one) => mine(one) && (plain.has(one) || !Object.values(scenes.get(one).state ?? {}).some((each) => each === "")));
      const line = [...new Set([...menu, ...bare, ...await opens(cc)])], done = new Set(), times = new Map();
      while (line.length) {
        const hash = line.shift(), name = hash.split("?")[0];
        // 同じシーンは、番地を変えて 2 つまで
        if (done.has(hash) || !scenes.has(name) || !mine(name) || (times.get(name) ?? 0) >= 2) continue;
        done.add(hash); times.set(name, (times.get(name) ?? 0) + 1);
        line.push(...await open(hash, group));
      }
      // 見本の中からはたどれなかったシーン
      for (const name of scenes.keys()) if (mine(name) && !seen[name] && [...placesOf(name)].at(-1) === group) await open(`${name}?${Object.keys(scenes.get(name).state ?? {}).map((key) => `${key}=sample`).join("&")}`, group);
      console.log(`${group}: ${done.size} 回開いた`);
    } catch (error) { wrong.push(`${group}: ${error.stack}\n${cc.said?.slice(-1500)}`); } finally { await cc.close(); }
  }
  const bare = Object.entries(seen).filter(([, times]) => Object.keys(times).every((each) => each.includes("=sample"))).map(([name]) => name);
  if (bare.length) console.log(`見本の番地だけで開いた (一覧からはたどれなかった): ${bare.join(" ")}`);
  if (!only) for (const name of scenes.keys()) if (!seen[name]) wrong.push(`${name}: 1 度も開いていない`);
  // 口のあるシーンは、どれかのまとまりで、読めない物が 1 つも無く開けたか
  for (const [name, times] of Object.entries(seen)) { const all = Object.values(times); if (!all[0].planned && all.every((one) => one.unread.length)) wrong.push(`${name}: 読めない物が残る: ${all[0].unread.join(" / ").slice(0, 300)}`); }
} finally {
  writeFileSync(join(out, "seen.json"), JSON.stringify({ seen, wrong }, null, 2));
  child.removeAllListeners("exit");
  child.kill("SIGKILL");
  await new Promise((done) => child.once("close", done));
  gate.closeAllConnections(); gate.close();
  rmSync(dir, { recursive: true, force: true, maxRetries: 5 });
}
wrong.forEach((line) => console.log(`違う: ${line}`));
console.log(`${Object.keys(seen).length} / ${scenes.size} のシーンを、広い画面と電話の幅で開いた。違う所 ${wrong.length}`);
process.exitCode = wrong.length ? 1 : 0;
