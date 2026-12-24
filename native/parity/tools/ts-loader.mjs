// TS 版のモジュールを、パッケージを入れずに Node で読むための resolve / load の差し替え。
// 突き合わせの期待値を書き出すとき (project_codes.mjs) だけ使う。
//   - 相対の "./x.js" は、同じ場所に x.ts があればそれを読む (TS 版は .js で import している)
//   - node: 以外の素の名前 (hono・zod・pino など node_modules に要るもの) は、何を読んでも呼んでも自分を返す
//     代わりのモジュールにする。名前付きの import は、読み込む側のファイルの import 文から名前を拾って同じ代わりを出す
// 型は node の --experimental-transform-types が落とす。
import { existsSync, readFileSync } from "node:fs";
import { fileURLToPath, pathToFileURL } from "node:url";

const STUB = "concordia-parity-stub:";
// register の data に { zod: true } を渡したときだけ、"zod" を zod-lite.mjs (動く代わり) にする (actio.mjs)。
// 渡さなければ今まで通り何でも通す代わり (project_codes.mjs の期待値は変わらない)
let workingZod = false;
// { zodDir: "<node_modules/zod>" } を渡すと本物の zod 3 を読む (口の 400 の本文をそのまま突き合わせるとき)
let zodDir = null;
// { mcpDir: "<MCP の SDK を入れた場所>" } を渡すと本物の @modelcontextprotocol/sdk と、その隣の zod を読む (management_mcp.mjs)
let mcpDir = null;
// { yamlDir: "<node_modules/js-yaml>" } を渡すと本物の js-yaml を読む (dictionary.mjs)
let yamlDir = null;

export async function initialize(data) {
  workingZod = data?.zod === true;
  zodDir = data?.zodDir ?? null;
  mcpDir = data?.mcpDir ?? null;
  yamlDir = data?.yamlDir ?? null;
}

export async function resolve(specifier, context, next) {
  if (specifier.startsWith("node:") || specifier.startsWith("data:")) return next(specifier, context);
  if (mcpDir) {
    const root = pathToFileURL(`${mcpDir}/`).href;
    if (context.parentURL?.startsWith(root)) return next(specifier, context);
    if (specifier === "zod" || specifier.startsWith("@modelcontextprotocol/sdk/")) return next(specifier, { ...context, parentURL: `${root}index.js` });
  }
  if (specifier === "zod" && zodDir) return { url: pathToFileURL(`${zodDir}/index.js`).href, shortCircuit: true, format: "module" };
  if (specifier === "js-yaml" && yamlDir) return { url: pathToFileURL(`${yamlDir}/dist/js-yaml.mjs`).href, shortCircuit: true, format: "module" };
  if (zodDir && context.parentURL?.startsWith(pathToFileURL(zodDir).href)) return next(specifier, context);
  if (specifier.startsWith(".") || specifier.startsWith("/") || specifier.startsWith("file:")) {
    if (specifier.endsWith(".js") && context.parentURL) {
      const ts = new URL(specifier.replace(/\.js$/, ".ts"), context.parentURL);
      if (existsSync(fileURLToPath(ts))) return { url: ts.href, shortCircuit: true, format: "module-typescript" };
    }
    return next(specifier, context);
  }
  const parent = context.parentURL ?? "";
  return { url: `${STUB}${encodeURIComponent(specifier)}#${encodeURIComponent(parent)}`, shortCircuit: true };
}

function importedNames(parentUrl, specifier) {
  if (!parentUrl.startsWith("file:")) return [];
  const source = readFileSync(fileURLToPath(parentUrl), "utf8");
  const names = new Set();
  const escaped = specifier.replace(/[.*+?^${}()|[\]\\/]/g, "\\$&");
  const pattern = new RegExp(`import\\s+(?:type\\s+)?([^;]*?)\\s+from\\s+["']${escaped}["']`, "g");
  for (const match of source.matchAll(pattern)) {
    const braces = /\{([^}]*)\}/.exec(match[1]);
    if (!braces) continue;
    for (const part of braces[1].split(",")) {
      const name = part.trim().replace(/^type\s+/, "").split(/\s+as\s+/)[0]?.trim();
      if (name && /^[A-Za-z_$][\w$]*$/.test(name) && name !== "default") names.add(name);
    }
  }
  return [...names];
}

// 突き合わせで実際に動かす分だけ、中身のある代わりを置く (TS 版のふるまいに要る最小限)。
const WORKING = {
  // Hono: 口の登録 (get・post など) と route を覚えるだけ。呼び出しは project_codes.mjs が行う
  // (P7c) 口の前の middleware (use)・失敗の答え (onError)・1 つの口に複数の handler (最後が本体、前は handlers に残す) も覚える
  hono: `export class Hono {
  constructor() { this.routes = []; this.middleware = []; this.errorHandler = null; }
  add(method, path, ...handlers) { this.routes.push({ method, path, handler: handlers[handlers.length - 1], handlers }); return this; }
  get(path, ...handlers) { return this.add("GET", path, ...handlers); }
  post(path, ...handlers) { return this.add("POST", path, ...handlers); }
  patch(path, ...handlers) { return this.add("PATCH", path, ...handlers); }
  put(path, ...handlers) { return this.add("PUT", path, ...handlers); }
  delete(path, ...handlers) { return this.add("DELETE", path, ...handlers); }
  all(path, ...handlers) { return this.add("ALL", path, ...handlers); }
  use(path, ...handlers) { this.middleware.push({ path, handlers }); return this; }
  onError(handler) { this.errorHandler = handler; return this; }
  route(prefix, sub) {
    for (const r of sub.routes) this.routes.push({ ...r, path: prefix === "/" ? r.path : prefix + r.path });
    return this;
  }
}`,
  // discord.js: EmbedBuilder は設定した値を data に覚える (discord.js の toJSON と同じ形)。ほかは何でも通す代わり
  "discord.js": `export class EmbedBuilder {
  constructor() { this.data = {}; }
  setTitle(title) { this.data.title = title; return this; }
  setColor(color) { this.data.color = color; return this; }
  setDescription(description) { this.data.description = description; return this; }
  setFooter(footer) { this.data.footer = { text: footer.text, icon_url: footer.iconURL }; return this; }
  setAuthor(author) { this.data.author = { name: author.name }; return this; }
  toJSON() { return { ...this.data }; }
}
export class ButtonBuilder {
  constructor() { this.data = { type: 2 }; }
  setCustomId(id) { this.data.custom_id = id; return this; }
  setLabel(label) { this.data.label = label; return this; }
  setStyle(style) { this.data.style = style; return this; }
  setDisabled(disabled) { this.data.disabled = disabled; return this; }
  setURL(url) { this.data.url = url; return this; }
  toJSON() { return { ...this.data }; }
}
export class ActionRowBuilder {
  constructor() { this.components = []; }
  addComponents(...items) { this.components.push(...items.flat()); return this; }
  toJSON() { return { type: 1, components: this.components.map((item) => item.toJSON()) }; }
}
export class ButtonStyle { static Primary = 1; static Secondary = 2; static Success = 3; static Danger = 4; static Link = 5; }
export class ModalBuilder {
  constructor() { this.data = {}; this.components = []; }
  setCustomId(id) { this.data.custom_id = id; return this; }
  setTitle(title) { this.data.title = title; return this; }
  addComponents(...items) { this.components.push(...items.flat()); return this; }
  toJSON() { return { ...this.data, components: this.components.map((item) => item.toJSON()) }; }
}
export class TextInputBuilder {
  constructor() { this.data = { type: 4 }; }
  setCustomId(id) { this.data.custom_id = id; return this; }
  setLabel(label) { this.data.label = label; return this; }
  setStyle(style) { this.data.style = style; return this; }
  setRequired(required) { this.data.required = required; return this; }
  setMaxLength(length) { this.data.max_length = length; return this; }
  setPlaceholder(text) { this.data.placeholder = text; return this; }
  setValue(text) { this.data.value = text; return this; }
  toJSON() { return { ...this.data }; }
}
export class TextInputStyle { static Short = 1; static Paragraph = 2; }
export class ChannelType { static GuildText = 0; static GuildCategory = 4; static GuildForum = 15; static PrivateThread = 12; }
export class OverwriteType { static Role = 0; static Member = 1; }
export class PermissionFlagsBits {
  static ViewChannel = 1n << 10n; static SendMessages = 1n << 11n; static EmbedLinks = 1n << 14n; static ReadMessageHistory = 1n << 16n;
  static MentionEveryone = 1n << 17n; static ManageRoles = 1n << 28n;
  static AttachFiles = 1n << 15n; static CreatePublicThreads = 1n << 35n; static CreatePrivateThreads = 1n << 36n; static SendMessagesInThreads = 1n << 38n;
}
export class RESTJSONErrorCodes { static UnknownMember = 10007; }
export class Routes { static guildMembers(id) { return "/guilds/" + id + "/members"; } }
export class DiscordAPIError extends Error {
  constructor(status, code) { super("discord " + status); this.name = "DiscordAPIError"; this.status = status; this.code = code; }
  static [Symbol.hasInstance](value) { return value?.name === "DiscordAPIError"; }
}
${readFileSync(new URL("./discord-escape.mjs", import.meta.url), "utf8")}`,
};

// 差し込みの文に、道具を動かした機械のフォルダの名前を入れない (どこで作っても同じ文にする)
const CHECKOUT_TEXT = "/src/delegation/status-preflight-guidance.ts";
function neutralCheckout(loaded) {
  const text = loaded.source.toString();
  const source = text.replace(/const checkout = [^\n]+/, 'const checkout = "<Concordia のリポジトリ>";');
  if (source === text) throw new Error("status-preflight-guidance.ts changed: the checkout path was not found");
  return { ...loaded, source };
}

export async function load(url, context, next) {
  if (url.endsWith(CHECKOUT_TEXT)) return neutralCheckout(await next(url, context));
  if (!url.startsWith(STUB)) return next(url, context);
  const [name, parent] = url.slice(STUB.length).split("#").map(decodeURIComponent);
  if (name === "zod" && workingZod) {
    return { format: "module", source: readFileSync(new URL("./zod-lite.mjs", import.meta.url), "utf8"), shortCircuit: true };
  }
  const working = WORKING[name] ?? "";
  const exports = importedNames(parent, name)
    .filter((n) => !new RegExp(`export (?:class|function) ${n}\\b`).test(working))
    .map((n) => `export const ${n} = stub;`).join("\n");
  const source = `const stub = new Proxy(function stub() {}, {
  get: (_t, key) => (key === "then" ? undefined : key === Symbol.toPrimitive ? () => "" : stub),
  apply: () => stub,
  construct: () => stub,
});
export default stub;
${working}
${exports}`;
  return { format: "module", source, shortCircuit: true };
}
