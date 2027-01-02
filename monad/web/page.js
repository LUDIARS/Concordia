// Domain: declarative-ui
// Cc 自身の画面 (/ui)。宣言と操作の一覧を読み、レンダラと通信だけの部品をつなぐ。画面の中身は monad/screens の宣言が決める。
// まだ C++ に口の無い操作 (planned.json) も、名前と入力の形は検査に渡す。つないだ時の一覧には出ないので、レンダラがその物だけを「使えない」と見せる。
"use strict";

// 画面の口へ頼む。ふだんの資格はブラウザの cookie だけ。
// 管理トークンは、本人が入れた時だけ付ける。このページのメモリにだけ持ち、どこにも保存しない。読み直すと消える。通るかどうかは、元の口が決める
let adminToken = "";
async function carryToCc(verb, body) {
  const answer = await fetch("/ui/v1/" + verb, { method: "POST", credentials: "same-origin", redirect: "error", headers: { "content-type": "application/json", ...(adminToken ? { "x-concordia-admin-token": adminToken } : {}) }, body: JSON.stringify(body) });
  const json = (answer.headers.get("content-type") ?? "").startsWith("application/json");
  // 入口で断られた時は文で返る。ログインが切れている
  if (!json && (answer.status === 401 || answer.status === 403)) return { error: "unauthorized" };
  return answer.json();
}
const read = async (name) => (await fetch("/ui/" + name, { credentials: "same-origin" })).json();

Promise.all([read("declarations.json"), read("operations.json"), read("planned.json")]).then(([declarations, listed, planned]) => {
  const operations = { ...listed, operations: { ...planned.operations, ...listed.operations } };
  document.title = declarations.find((one) => one.kind === "app").title + " - Concordia";
  const view = openUi({ root: document.getElementById("root"), declarations, operations, own: true, draws: CC_DRAWS, link: linkByFront(ccFront, { carry: carryToCc }) });
  const form = document.getElementById("admin"), input = form.querySelector("input"), said = form.querySelector("[role=status]"), drop = form.querySelector("button[type=button]");
  const told = () => { said.textContent = adminToken ? "このページで使っています" : ""; drop.hidden = !adminToken; void view.sync(); };
  form.onsubmit = (event) => { event.preventDefault(); adminToken = input.value.trim(); input.value = ""; told(); };
  drop.onclick = () => { adminToken = ""; told(); };
}, () => { document.getElementById("root").textContent = "画面を読めませんでした。ログインし直してから、もう一度開いてください。"; });
