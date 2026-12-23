// ts-loader の Hono の代わりに登録した口を、Hono と同じ選び方 (登録の順・:名前の区間) で呼ぶ小さな口。
// 返すのは { status, body }。body は応答の JSON の文字列。
const decode = (text) => {
  try { return decodeURIComponent(text); } catch { return text; }
};

export function matchRoute(routes, method, path) {
  const parts = path.split("/").filter((part, index) => index > 0);
  for (const route of routes) {
    if (route.method !== method) continue;
    const pattern = route.path === "/" ? [""] : route.path.split("/").slice(1);
    const wanted = path === "" || path === "/" ? [""] : parts;
    if (pattern.length !== wanted.length) continue;
    const params = {};
    if (pattern.every((piece, i) => (piece.startsWith(":") ? ((params[piece.slice(1)] = decode(wanted[i])), wanted[i] !== "") : piece === wanted[i]))) return { route, params };
  }
  return null;
}

// body が undefined なら本文なし (c.req.json() は投げる)。文字列ならそのまま本文、それ以外は JSON にする
// guards が真なら、use の middleware と口の前の handler (守り) も順に通す。mount は c.req.path の頭に付ける道
export async function callRoute(router, method, target, body, { headers = {}, vars = {}, guards = false, mount = "" } = {}) {
  const [path, search = ""] = target.split("?");
  const found = matchRoute(router.routes, method, path);
  if (!found) return { status: 404, body: JSON.stringify({ error: "not_found" }) };
  const text = body === undefined ? "" : typeof body === "string" ? body : JSON.stringify(body);
  const query = new URLSearchParams(search);
  const lower = Object.fromEntries(Object.entries(headers).map(([k, v]) => [k.toLowerCase(), v]));
  const c = {
    req: {
      method,
      path: mount + path,
      url: `http://127.0.0.1${target}`,
      param: (name) => (name === undefined ? found.params : found.params[name]),
      query: (name) => (name === undefined ? Object.fromEntries(query) : query.get(name) ?? undefined),
      queries: (name) => (query.has(name) ? query.getAll(name) : undefined),
      header: (name) => (name === undefined ? lower : lower[name.toLowerCase()]),
      json: async () => JSON.parse(text),
      text: async () => text,
    },
    get: (name) => vars[name],
    set: (name, value) => void (vars[name] = value),
    header: () => {},
    json: (value, status = 200) => ({ status, body: JSON.stringify(value) }),
    text: (value, status = 200) => ({ status, body: value }),
    body: (value, status = 200) => ({ status, body: value ?? "" }),
  };
  if (!guards) return found.route.handler(c);
  const chain = [...router.middleware.flatMap((entry) => entry.handlers), ...found.route.handlers];
  let answer;
  const dispatch = async (index) => {
    const result = await chain[index](c, () => dispatch(index + 1));
    if (result !== undefined) answer = result;
  };
  await dispatch(0);
  return answer;
}
