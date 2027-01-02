// Domain: declarative-ui
// LUDIARS/AIFormat の examples/screen/ (3373a9e5) の写し。直す時は、先に向こうを直してから写す。
// 宣言的UI (FORMAT_SCREEN.md、ludiars-ui/1) のレンダラの見本。declaration.js の後に読み込む。依存は無い。そのまま写して使ってよい。
//   const view = openUi({ root, declarations, link, own, home, draws, operations });
// 守っている事: 値は文字としてだけ置く (HTML にしない)・式を実行しない・読み直しても入力中の文と開いた折りたたみを保つ・
// 操作は requestId を付けて 1 回だけにする・人だけの操作は、サービス自身の画面でなければリンクに替える・同じ物は 1 回だけ読む。
"use strict";

// ---- 描く ----
function el(tag, more, ...inside) {
  const out = document.createElement(tag);
  for (const [name, one] of Object.entries(more ?? {})) {
    if (one === undefined || one === false || one === null) continue;
    if (name.startsWith("on")) out[name] = one;
    else if (name === "style") out.style.cssText = one; // 属性で置くと、style-src 'self' の CSP が止める
    else if (name === "value" || name === "checked") out[name] = one;
    else out.setAttribute(name, one === true ? "" : one);
  }
  out.append(...inside.flat(9).filter((one) => one !== undefined && one !== null && one !== false && one !== ""));
  return out;
}
const EVENTS = ["onclick", "oninput", "onchange", "onsubmit", "ontoggle"];
// 今ある木を、新しい木に合わせて直す。同じ物は動かさないので、焦点と変換中の文字が残る
function morph(was, now) {
  if (was.nodeType !== now.nodeType || was.nodeName !== now.nodeName || was.dataset?.k !== now.dataset?.k) return was.replaceWith(now);
  if (was.nodeType !== Node.ELEMENT_NODE) { if (was.data !== now.data) was.data = now.data; return; }
  if (was.dataset.draw && was.dataset.sig === now.dataset.sig) return;
  for (const { name } of [...was.attributes]) if (!now.hasAttribute(name)) was.removeAttribute(name);
  for (const { name, value: one } of now.attributes) if (was.getAttribute(name) !== one) { if (name === "style") was.style.cssText = one; else was.setAttribute(name, one); }
  for (const name of EVENTS) was[name] = now[name];
  const keyed = new Map([...was.children].filter((one) => one.dataset.k).map((one) => [one.dataset.k, one]));
  const typed = now.value; // 中の選択肢を移すと、選んだ値が空になるので先に取る
  let here = was.firstChild;
  for (const one of [...now.childNodes]) {
    const key = one.dataset?.k, old = key ? keyed.get(key) : here && !here.dataset?.k ? here : null;
    if (!old) { was.insertBefore(one, here); continue; }
    if (old === here) here = here.nextSibling; else was.insertBefore(old, here);
    morph(old, one);
  }
  while (here) { const next = here.nextSibling; here.remove(); here = next; }
  if ("value" in now && /^(INPUT|TEXTAREA|SELECT)$/.test(was.nodeName) && was.value !== typed) was.value = typed;
  if ("checked" in now && was.checked !== now.checked) was.checked = now.checked;
}

// crypto.randomUUID は https と localhost でしか使えないので、手元の別の機械から http で開いた画面のために自分で作る
const newId = () => { const bytes = crypto.getRandomValues(new Uint8Array(16)); bytes[6] = bytes[6] & 15 | 64; bytes[8] = bytes[8] & 63 | 128; return [...bytes].map((one) => one.toString(16).padStart(2, "0")).join("").replace(/^(.{8})(.{4})(.{4})(.{4})/, "$1-$2-$3-$4-"); };
const SAID = {
  unreachable: "届いたか分かりません。同じ内容でもう一度押しても、2 度は行われません。", unknown: "行われたか分かりません。元の様子を確かめてください。", in_progress: "まだ行っている途中です。", not_connected: "つながっていません。つながってから、もう一度押してください。",
  grant_missing: "この画面には許されていません。", operation_not_listed: "この画面からは行えません。", too_fast: "続けて押し過ぎました。少し待ってください。",
  front_waiting: "管理者の承認を待っています。", front_stopped: "管理者がこの画面を止めています。", front_not_registered: "登録されていない画面です。", contract_not_supported: "サービスと画面の版が合いません。", unauthorized: "ログインが切れています。",
  too_many_reads: "この画面で読む物が多すぎます。", answer_too_large: "答えが大きすぎて読めません。",
};

// link は「つなぎ」: link({ onData, onState }) → { want(reads), act(op, input, requestId), sync(), start(), stop() }
// link は「つなぎ」: link({ onData, onState }) → { want(reads), act(op, input, requestId), sync(), start(), stop() }
// own はサービス自身の画面か。home は、そのサービスの画面の https の頭 (own でない時のリンクに使う)。draws は custom で描く物
function openUi({ root, declarations, link, own = false, home = "", draws = {}, operations }) {
  const { wrong, missing } = checkDeclarations(declarations, operations);
  if (wrong.length) { root.replaceChildren(el("div", { class: "ui" }, el("h1", {}, "宣言に直す所があります"), el("ul", {}, wrong.map((one) => el("li", {}, one))))); return { wrong, missing, stop() {} }; }
  const { app, scene: scenes, part: parts } = sortDeclarations(declarations);
  const said = { ...SAID, ...app.words?.errors };
  const data = {}, failed = {}, memory = new Map(), follows = new Map(), ids = new Map();
  const states = Object.fromEntries([...scenes.values()].map((one) => [one.name, { ...one.state }]));
  const wordsOf = new Map([...parts.values()].map((one) => [one.name, Object.fromEntries(Object.entries(one.words ?? {}).map(([name, table]) => [name, { ...table, ...app.words?.[name] }]))]));
  let scene = null, hello = null, status = { state: "connecting" }, trees = null, port = null, hunting = false, started = false, timer = null;
  // いま出ているパーツが読む物。描くたびに集め直す
  let wanted = new Map(), asked = "", last = null, lastShown = false;
  const keep = (key, make) => { if (!memory.has(key)) memory.set(key, make()); return memory.get(key); };
  const allowed = (op) => Boolean(hello) && [...(hello.writes ?? []), ...(own ? hello.humans ?? [] : [])].includes(op);
  const sceneScope = () => ({ item: undefined, $state: states[scene.name], words: {}, name: scene.name });
  const safe = (to) => { if (/^\/(?!\/)/.test(to)) return own ? to : home ? home + to : ""; try { const url = new URL(to); return url.protocol === "https:" ? url.href : ""; } catch { return ""; } };
  const away = (label, to) => { const href = safe(to); return href && el("a", { class: "ui-link", href, ...(href.startsWith("/") ? {} : { target: "_blank", rel: "noreferrer" }) }, label, !href.startsWith("/") && !(home && href.startsWith(home + "/")) && el("span", { class: "ui-soft" }, ` (${new URL(href).host})`)); };

  // 読み取りの様子。元が $reads の物だけが使う
  const readsIn = (one) => [...JSON.stringify(one ?? "").matchAll(/\$reads\.([A-Za-z0-9_]+)/g)].map(([, key]) => key);
  function lack(one, here) {
    const found = readsIn(one).map((key) => here.readIds[key]), bad = found.find((id) => failed[id]);
    if (bad) return el("p", { class: "ui-note", "data-tone": "warn" }, `読めません: ${said[failed[bad]] ?? failed[bad]}`);
    return found.some((id) => data[id] === undefined) ? el("p", { class: "ui-soft" }, "読んでいます。") : null;
  }
  const rows = (one, here) => {
    let out = [one.from].flat().flatMap((path) => at(path, here) ?? []).filter((item) => holds(one.where, { ...here, $up: here.item, item }, true));
    for (const { by, order, down } of [...(one.sort ?? [])].reverse()) {
      const rank = (item) => { const found = walk(item, by); return order ? (order.indexOf(found) + 1 || order.length + 1) : found ?? ""; };
      out = out.map((item) => [rank(item), item]).sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0) * (down ? -1 : 1)).map(([, item]) => item);
    }
    return out.slice(0, one.limit ?? 200);
  };
  const choices = (one, here) => {
    const seen = new Map((one.options ?? []).map((each) => [each.value, each.label]));
    for (const item of one.optionsFrom ? [one.optionsFrom.from].flat().flatMap((path) => at(path, here) ?? []) : []) {
      const mine = typeof item === "object" ? { ...here, item } : { ...here, item: { value: item } }, key = text(one.optionsFrom.value, mine);
      if (key) seen.set(key, one.optionsFrom.label ? text(one.optionsFrom.label, mine) : key);
    }
    return [...seen];
  };
  const tone = (one, here) => { const found = one ? text(one, here) : ""; return TONES.includes(found) ? found : undefined; };
  const badge = (one, here) => holds(one.when, here) && el("span", { class: "ui-badge", "data-tone": tone(one.tone, here) }, text(one.value, here));
  const lineOf = (one, here) => { const spec = typeof one === "string" ? { value: one } : one; const said = holds(spec.when, here) && text(spec.value, here); return said && el("p", { class: "ui-line", "data-tone": tone(spec.tone ?? "soft", here) }, said); };

  // 操作。values は form の中身
  async function run(one, here, mine, values) {
    const input = { ...values, ...value(one.input ?? {}, here) }, same = one.op + JSON.stringify(input);
    for (const name of Object.keys(input)) if (input[name] === undefined) delete input[name];
    if (mine.same !== same) Object.assign(mine, { same, id: newId() });
    Object.assign(mine, { busy: true, asking: false, error: "", done: "" });
    last = null;
    draw();
    const told = await port.act(one.op, input, mine.id);
    mine.busy = false;
    if (told.error) { mine.error = said[told.error] ?? (told.message || `できませんでした (${told.error})`); if (!["unreachable", "in_progress"].includes(told.error)) mine.same = null; draw(); return false; }
    last = mine;
    Object.assign(mine, { same: null, done: text(one.done ?? "済みました。", { ...here, $result: told }), result: told });
    tell({ ...here, $input: values, $result: told }, one.emit);
    draw();
    return true;
  }
  function action(one, here, key, values, ready = true, after = () => {}) {
    const label = text(one.label, here);
    if (!allowed(one.op)) {
      if (!hello) return el("button", { type: "button", class: "ui-button", disabled: true }, label);
      const to = one.screen && !own && away(`${label} (サービスの画面を開く)`, text(one.screen, here));
      return to || el("span", { class: "ui-soft" }, `${label}: ${said.operation_not_listed}`);
    }
    const mine = keep(key + "!", () => ({}));
    if (mine === last) lastShown = true;
    const go = () => void run(one, here, mine, values?.()).then((ok) => ok && after());
    // 確かめる文が空になる時は、確かめずに行う
    const asks = () => text(one.confirm ?? "", { ...here, $input: values?.() ?? {} });
    return el("div", { class: "ui-act" },
      mine.asking
        ? el("div", { class: "ui-ask", role: "group", "aria-label": "確かめ" }, el("p", {}, asks()), el("button", { type: "button", class: "ui-button", "data-look": one.look === "danger" ? "danger" : "main", onclick: go }, label), el("button", { type: "button", class: "ui-button", onclick: () => { mine.asking = false; draw(); } }, "やめる"))
        : el("button", { type: values ? "submit" : "button", class: "ui-button", "data-look": one.look, disabled: mine.busy || !ready, onclick: values ? undefined : () => { if (asks()) { mine.asking = true; draw(); } else go(); } }, mine.busy ? "行っています" : label),
      el("p", { class: "ui-note", role: "status", "data-tone": mine.error ? "bad" : "good", hidden: !mine.error && !mine.done }, mine.error || mine.done),
      mine.done && one.show && body(one.show, { ...here, $result: mine.result }, key + "/show"));
  }
  const toInput = (input, found) => {
    if (input === "checks") return Array.isArray(found) ? found : [];
    if (input === "checkbox") return found === true;
    if (blank(found)) return "";
    if (input !== "datetime" && input !== "date") return String(found);
    const date = new Date(found), local = new Date(date.getTime() - date.getTimezoneOffset() * 60000);
    return Number.isNaN(date.getTime()) ? "" : local.toISOString().slice(0, input === "date" ? 10 : 16);
  };
  const fromInput = (field, kept) => {
    if (field.input === "checkbox" || field.input === "checks") return kept;
    if (kept.trim() === "") return "blank" in field ? field.blank : undefined;
    return field.input === "number" ? Number(kept) : field.input === "datetime" ? new Date(kept).toISOString() : kept.trim();
  };
  function form(one, here, key) {
    const mine = keep(key, () => ({ typed: {} }));
    const kept = (field) => mine.typed[field.name] ?? toInput(field.input, value(field.value ?? "", here));
    const inside = () => ({ ...here, $input: Object.fromEntries(one.fields.map((field) => [field.name, kept(field)])) });
    const shown = () => { const now = inside(); return one.fields.filter((field) => holds(field.when, now)); };
    const values = () => Object.fromEntries(shown().map((field) => [field.name, fromInput(field, kept(field))]).filter(([, each]) => each !== undefined));
    const ready = shown().every((field) => !field.required || !(blank(kept(field)) || kept(field) === false || (typeof kept(field) === "string" && !kept(field).trim())));
    const set = (field, each) => { mine.typed[field.name] = each; mine.sent = false; draw(); };
    const box = (field) => {
      const id = `f-${key}-${field.name}`.replace(/[^\w-]/g, "_"), now = kept(field);
      const common = { id, name: field.name, required: field.required, maxlength: field.max };
      const hint = field.hint && el("span", { class: "ui-soft" }, text(field.hint, here)), label = text(field.label, here);
      if (field.input === "checkbox") return el("label", { class: "ui-check" }, el("input", { type: "checkbox", id, checked: now, onchange: (event) => set(field, event.target.checked) }), label, hint);
      if (field.input === "checks") return el("fieldset", { class: "ui-checks" }, el("legend", {}, label), hint, choices(field, here).map(([each, name]) => el("label", { class: "ui-check", "data-k": each }, el("input", { type: "checkbox", value: each, checked: now.includes(each), onchange: (event) => set(field, event.target.checked ? [...now, each] : now.filter((old) => old !== each)) }), name)));
      const input = field.input === "textarea" ? el("textarea", { ...common, rows: 3, value: now, oninput: (event) => set(field, event.target.value) })
        : field.input === "select" ? el("select", { ...common, onchange: (event) => set(field, event.target.value) }, (!field.required || now === "") && el("option", { value: "" }, "選んでください"), choices(field, here).map(([each, name]) => el("option", { value: each }, name)))
          : el("input", { ...common, type: field.input === "datetime" ? "datetime-local" : field.input, value: now, oninput: (event) => set(field, event.target.value) });
      if (field.input === "select") input.value = now;
      return el("label", { class: "ui-field", for: id }, label, input, hint);
    };
    const submit = one.submit;
    // 送った物は、読み直して新しい値が届くまで見せておく (onState で消す)
    const sent = () => { mine.sent = true; };
    // ここから送れない form は、欄を出さずにリンクだけにする
    if (hello && !allowed(submit.op)) return el("div", {}, action(submit, here, key + "/submit"));
    return el("form", { class: "ui-form", onsubmit: (event) => { event.preventDefault(); const at = keep(key + "/submit!", () => ({})); if (!allowed(submit.op) || at.busy || !ready) return; const go = () => void run(submit, inside(), at, values()).then((ok) => ok && sent()); if (submit.confirm && !at.asking) { at.asking = true; draw(); } else go(); } },
      one.title && el("h3", {}, text(one.title, here)), shown().map((field) => el("div", { "data-k": field.name }, box(field))), action(submit, inside(), key + "/submit", values, ready, sent));
  }

  // ---- パーツと知らせ ----
  // 同じ操作を同じ入力で読む物には、同じ名前を付けて 1 回にまとめる。空の入力は送らない
  function want(read, here) {
    const input = Object.fromEntries(Object.entries(value(read.input ?? {}, here)).filter(([, one]) => !blank(one)));
    const same = JSON.stringify([read.op, input, read.follow ?? null]);
    if (!ids.has(same)) ids.set(same, "r" + ids.size);
    const id = ids.get(same);
    if (read.follow) follows.set(id, read.follow);
    if (!wanted.has(id) && wanted.size >= MAX_READS) { failed[id] = "too_many_reads"; return id; }
    if (failed[id] === "too_many_reads") delete failed[id];
    wanted.set(id, { op: read.op, input });
    return id;
  }
  function go(name, given) {
    const text = new URLSearchParams(Object.entries(given ?? {}).map(([key, one]) => [key, String(one ?? "")])).toString();
    return `#${name}${text ? "?" + text : ""}`;
  }
  function tell(here, one) { if (one) here.emit?.(one.event, value(one.with ?? {}, here)); }
  function place(one, here, key) {
    const part = parts.get(app.swap?.[one.part] ?? one.part);
    if (part.own && !own) return el("p", { class: "ui-note", "data-tone": "warn" }, "このパーツは、サービスの画面でだけ開けます。");
    const waits = lack(one.with, here);
    if (waits) return waits;
    const given = value(one.with ?? {}, here), $props = Object.fromEntries(Object.entries(part.props ?? {}).map(([name, each]) => [name, given[name] === undefined ? each.default : given[name]]));
    // 初めの値が $props から来る時は、渡された値が変わったら合わせ直す
    const held = keep(key + "@", () => ({ first: {}, state: {} }));
    for (const [name, each] of Object.entries(part.state ?? {})) { const first = text(each, { $props, words: {} }); if (held.first[name] !== first) held.first[name] = held.state[name] = first; }
    const mine = { item: undefined, $props, $state: held.state, words: wordsOf.get(part.name), name: part.name };
    mine.readIds = Object.fromEntries(Object.entries(part.reads ?? {}).map(([name, read]) => [name, want(read, mine)]));
    mine.$reads = Object.fromEntries(Object.entries(mine.readIds).map(([name, id]) => [name, data[id]]));
    mine.emit = (event, fields) => {
      const how = one.on?.[event], from = { ...here, $event: fields };
      if (!how) return;
      for (const [name, each] of Object.entries(how.set ?? {})) here.$state[name] = text(each, from);
      tell(from, how.emit);
      if (how.go) { const to = go(how.go, value(how.with ?? {}, from)); if (location.hash === to) turn(); else location.hash = to; } else draw();
    };
    return body(part.body, mine, key);
  }

  const DRAW = {
    text: (one, here) => el("p", { class: "ui-text", "data-tone": tone(one.tone, here) }, text(one.value, here)),
    stat: (one, here) => el("p", { class: "ui-stat", "data-tone": tone(one.tone, here) }, el("b", {}, text(one.value, here)), el("span", {}, text(one.label, here))),
    section: (one, here, key) => el("section", { class: "ui-section" }, one.title && el("h2", {}, text(one.title, here)), body(one.body, here, key)),
    grid: (one, here, key) => el("div", { class: "ui-grid", style: `--columns:${one.columns}` }, body(one.body, here, key)),
    row: (one, here, key) => el("div", { class: "ui-row" }, body(one.body, here, key)),
    fold: (one, here, key) => { const mine = keep(key, () => ({ open: false })); return el("details", { class: "ui-fold", open: mine.open, ontoggle: (event) => { if (mine.open !== event.target.open) { mine.open = event.target.open; draw(); } } }, el("summary", {}, text(one.title, here)), mine.open && body(one.body, here, key)); },
    detail: (one, here) => el("dl", { class: "ui-detail" }, one.rows.filter((row) => holds(row.when, here)).map((row) => [el("dt", {}, text(row.label, here)), el("dd", {}, text(row.value, here) || "なし")])),
    steps: (one, here) => { const now = Number(text(one.at, here) || -1); return el("ol", { class: "ui-steps" }, (at(one.from, here) ?? []).map((item, i) => el("li", { class: i < now ? "past" : i === now ? "here" : undefined, "aria-current": i === now ? "step" : undefined }, text(one.label, { ...here, $up: here.item, item })))); },
    list: (one, here, key) => {
      const waits = lack(one.from, here);
      if (waits) return waits;
      const found = rows(one, here);
      if (!found.length) return el("p", { class: "ui-soft" }, text(one.empty ?? "ありません。", here));
      const card = (item) => {
        const mine = { ...here, $up: here.item, item }, id = String(walk(item, one.key));
        return el("li", { class: "ui-item", "data-k": id }, el("div", { class: "ui-head" }, el("h3", {}, text(one.title, mine)), (one.badges ?? []).map((each) => badge(each, mine))), (one.lines ?? []).map((each) => lineOf(each, mine)), one.body && body(one.body, mine, `${key}/${id}`));
      };
      if (!one.group) return el("ul", { class: "ui-list" }, found.map(card));
      const groups = new Map((one.group.order ?? []).map((each) => [each, []]));
      for (const item of found) { const name = text(one.group.by, { ...here, $up: here.item, item }); if (!groups.has(name)) groups.set(name, []); groups.get(name).push(item); }
      return el("div", { class: "ui-groups" }, [...groups].filter(([, items]) => items.length).map(([name, items]) => el("section", { "data-k": name }, el("h3", { class: "ui-group" }, text(one.group.title, { ...here, $up: here.item, item: { ...items[0], group: name, size: items.length } })), el("ul", { class: "ui-list" }, items.map(card)))));
    },
    table: (one, here) => {
      const waits = lack(one.from, here);
      if (waits) return waits;
      const found = rows(one, here);
      if (!found.length) return el("p", { class: "ui-soft" }, text(one.empty ?? "ありません。", here));
      return el("div", { class: "ui-scroll", tabindex: "0", role: "region", "aria-label": "表" }, el("table", {}, el("thead", {}, el("tr", {}, one.columns.map((column) => el("th", { scope: "col" }, text(column.label, here))))), el("tbody", {}, found.map((item) => el("tr", { "data-k": String(walk(item, one.key)) }, one.columns.map((column) => el("td", {}, text(column.value, { ...here, $up: here.item, item }))))))));
    },
    filter: (one, here, key) => {
      const now = here.$state[one.state], set = (each) => { here.$state[one.state] = each; if (one.emit) tell(here, one.emit); else draw(); };
      if (one.as === "text") return el("label", { class: "ui-field" }, text(one.label, here), el("input", { type: "search", value: now, oninput: (event) => set(event.target.value) }));
      const all = [...(one.all ? [["", text(one.all, here)]] : []), ...choices(one, here)];
      if (one.as === "select") { const box = el("select", { onchange: (event) => set(event.target.value) }, all.map(([each, label]) => el("option", { value: each }, label))); box.value = now; return el("label", { class: "ui-field" }, text(one.label, here), box); }
      return el("div", { class: "ui-filter", role: "group", "aria-label": text(one.label, here) }, all.map(([each, label]) => el("button", { type: "button", class: "ui-button", "data-k": "=" + each, "aria-pressed": String(each === now), onclick: () => set(each) }, label)));
    },
    action, form,
    part: place,
    link: (one, here) => {
      const label = text(one.label, here);
      if (one.go) return el("a", { class: "ui-link", href: go(one.go, value(one.with ?? {}, here)) }, label);
      if (one.emit) return el("button", { type: "button", class: "ui-link", onclick: () => tell(here, one.emit) }, label);
      return away(label, text(one.screen ?? one.to, here));
    },
    custom: (one, here) => { const given = value(one.with ?? {}, here), sig = JSON.stringify(given); return draws[one.draw] ? el("div", { "data-draw": one.draw, "data-sig": sig }, draws[one.draw](given, { el })) : el("p", { class: "ui-note", "data-tone": "warn" }, `${one.draw} を描く物がありません。`); },
  };
  function body(list, here, key) {
    return list.map((one, i) => { const made = holds(one.when, here) && DRAW[one.type](one, here, `${key}/${i}`); return made && el("div", { class: "ui-part", "data-type": one.type, "data-k": "#" + i }, made); });
  }
  const MISSING = (one) => el("p", { class: "ui-soft", "data-k": "need-" + one.part }, `推奨のパーツ「${one.title}」(${one.part}) がありません。${one.why}`);
  const STATUS = { connecting: () => "つないでいます", live: () => `${FILTERS.time(status.at ?? Date.now())} に確かめました`, waiting: () => "切れています。自動でつなぎ直します", refused: () => said[status.error] ?? `サービスがこの画面を断りました (${status.error})` };
  function draw() {
    wanted = new Map();
    lastShown = false;
    const closed = scene.own && !own;
    const main = el("main", { "data-k": scene.name }, !app.scenes.includes(scene.name) && el("h2", {}, scene.title), scene.about && el("p", { class: "ui-soft" }, scene.about),
      closed ? el("p", { class: "ui-note", "data-tone": "warn" }, "この画面は、サービスの画面でだけ開けます。") : body(scene.body, sceneScope(), scene.name), missing.filter((one) => one.scene === scene.name).map(MISSING));
    const now = el("div", { class: "ui", style: Object.entries(app.theme ?? {}).map(([name, one]) => `--${name}:${one}`).join(";") || undefined },
      el("header", { class: "ui-top" }, el("h1", {}, app.title), el("p", { class: "ui-soft", role: "status", "data-tone": ["waiting", "refused"].includes(status.state) ? "bad" : undefined }, STATUS[status.state]())),
      app.scenes.length > 1 && el("nav", { class: "ui-menu", "aria-label": "画面" }, app.scenes.map((name) => el("a", { href: "#" + name, "data-k": name, "aria-current": name === scene.name ? "page" : undefined }, scenes.get(name).title))),
      // 行った後に、ボタンごと消えた操作の「済みました」は、ここに残す
      el("p", { class: "ui-note", role: "status", "data-k": "told", "data-tone": "good", hidden: !last || lastShown }, last && !lastShown ? last.done : ""), main);
    if (trees) morph(trees, now); else root.replaceChildren(trees = now);
    trees = root.firstChild;
    const next = JSON.stringify([...wanted]);
    if (next !== asked) { asked = next; port.want(reads()); if (started) { clearTimeout(timer); timer = setTimeout(() => void fill(), 200); } }
  }

  // ---- 読む ----
  const reads = () => [...wanted].map(([key, { op, input }]) => { const after = memory.get("after:" + key), all = { ...input, ...(after ? { [follows.get(key).send]: after } : {}) }; return { key, op, ...(Object.keys(all).length ? { input: all } : {}) }; });
  // 新しく出たパーツの分を読む。前の読み取りの途中だった時は、終わってからもう 1 回だけ頼む
  async function fill() {
    const ready = () => [...wanted.keys()].every((key) => data[key] !== undefined || failed[key]);
    for (let i = 0; i < 2 && !ready(); i += 1) await port.sync();
  }
  function take(id, told) {
    const follow = follows.get(id);
    if (!follow) { data[id] = told; return; }
    // 続きだけを受ける読み取り。続かない時 (前の分が消えた) は、持っている分を捨てる
    const before = told[follow.continued] === false ? [] : data[id]?.[follow.items] ?? [], fresh = new Set(told[follow.items].map((item) => item[follow.id]));
    data[id] = { ...told, [follow.items]: [...told[follow.items], ...before.filter((item) => !fresh.has(item[follow.id]))].slice(0, follow.keep ?? 500) };
    memory.set("after:" + id, told[follow.next]);
    if (follow.more && told[follow.more]) hunting = true;
  }
  function turn() {
    last = null;
    const [name, given] = location.hash.slice(1).split("?");
    scene = scenes.get(name) ?? scenes.get(app.scenes[0]);
    if (given !== undefined && scene.name === name) {
      const told = new URLSearchParams(given);
      for (const key of Object.keys(scene.state ?? {})) states[name][key] = told.get(key) ?? scene.state[key];
    }
    draw();
  }
  port = link({
    onData: (id, told, one) => { if (told) { delete failed[id]; take(id, told); } else failed[id] = one?.error ?? "unknown"; },
    onState: (told) => { status = told; if (told.hello) hello = told.hello; if (told.state === "live") for (const one of memory.values()) if (one.sent) Object.assign(one, { typed: {}, sent: false }); draw(); port.want(reads()); if (told.state === "live" && hunting) { hunting = false; setTimeout(() => void port.sync()); } },
  });
  addEventListener("hashchange", turn);
  turn();
  started = true;
  void port.start();
  return { wrong, missing, draw, sync: () => port.sync(), stop() { removeEventListener("hashchange", turn); clearTimeout(timer); port.stop(); } };
}

// 契約が cc-front/1 と同じ形のサービスへつなぐ。front は、そのサービスが配る ccFront (通信だけの部品)
const linkByFront = (front, options) => ({ onData, onState }) => {
  const reads = [], made = front({ ...options, reads, onData, onState });
  return { want(next) { reads.splice(0, reads.length, ...next); }, act: made.act, sync: made.sync, start: made.start, stop: made.stop };
};
