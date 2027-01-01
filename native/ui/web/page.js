// Domain: declarative-ui
// Cc 自身の画面 (/ui)。宣言と操作の一覧を読み、レンダラと通信だけの部品をつなぐ。画面の中身は native/ui の宣言が決める。
"use strict";

// 画面の口へ頼む。資格はブラウザの cookie だけで、ページには持たない
async function carryToCc(verb, body) {
  const answer = await fetch("/ui/v1/" + verb, { method: "POST", credentials: "same-origin", redirect: "error", headers: { "content-type": "application/json" }, body: JSON.stringify(body) });
  const json = (answer.headers.get("content-type") ?? "").startsWith("application/json");
  // 入口で断られた時は文で返る。ログインが切れている
  if (!json && (answer.status === 401 || answer.status === 403)) return { error: "unauthorized" };
  return answer.json();
}
const read = async (name) => (await fetch("/ui/" + name, { credentials: "same-origin" })).json();

Promise.all([read("declarations.json"), read("operations.json")]).then(([declarations, operations]) => {
  document.title = declarations.find((one) => one.kind === "app").title + " - Concordia";
  openUi({ root: document.getElementById("root"), declarations, operations, own: true, link: linkByFront(ccFront, { carry: carryToCc }) });
}, () => { document.getElementById("root").textContent = "画面を読めませんでした。ログインし直してから、もう一度開いてください。"; });
