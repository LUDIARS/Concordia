// 突き合わせの期待値を書き出すときだけ使う、zod v3 の一部の代わり (パッケージは入れない)。
// ts-loader.mjs が「zod を動かす」と頼まれたとき (actio.mjs) に、import "zod" の中身としてこれを出す。
// 写すのは TS 版の Actio の口が使う分だけで、見るのは「通るか・通ったときの値」だけ (失敗の文言は写さない)。
//   - z.object: 既定は知らない鍵を落とす (strip)、.strict() は知らない鍵で失敗、.passthrough() は残す。
//     鍵が無く値が undefined なら結果に鍵を作らない (zod の alwaysSet と同じ)
//   - z.string() (.min・.max・.regex・.trim・.url・.datetime)、z.number() (NaN は失敗。.int・.positive・.nonnegative・
//     .min・.max)、z.coerce.number()、z.boolean()、z.unknown()、z.literal()、z.array() (.min・.max)、z.enum()、
//     z.record() (配列と null は失敗)、z.discriminatedUnion()、z.object().extend() (P7c の taskflow.mjs で足した)
//   - .optional()・.nullable()・.array()・.default()・.catch()・.transform()・.refine()・.superRefine()
//   - 型の中身が失敗したら refine / superRefine は走らせない (zod の aborted と同じ)。strict の知らない鍵は
//     dirty なので refine は走る
const OK = (value) => ({ ok: true, value, dirty: false });
const FAIL = { ok: false, aborted: true };

class ZodError extends Error {
  constructor() { super("Invalid input"); this.name = "ZodError"; this.issues = []; }
}

// 写していない呼び方 (int・union など) は、読み込みで止まらないように何もしない形で通し、標準エラーに名前を出す。
// 突き合わせで実際に動かす型がそれを使っていれば、書き出しの前にここへ足す
const warned = new Set();
const unsupported = (name) => {
  if (!warned.has(name)) { warned.add(name); process.stderr.write(`zod-lite: unsupported ${name} (accepted as is)\n`); }
};
const lenient = (target) => new Proxy(target, {
  get(t, key) {
    if (key in t || typeof key !== "string" || key === "then" || key.startsWith("_")) return t[key];
    unsupported(key);
    return () => lenient(t);
  },
});

class Schema {
  constructor(run) { this._run = run; return lenient(this); }
  safeParse(value) {
    const r = this._run(value);
    return r.ok && !r.dirty ? { success: true, data: r.value } : { success: false, error: new ZodError() };
  }
  parse(value) {
    const r = this.safeParse(value);
    if (!r.success) throw r.error;
    return r.data;
  }
  optional() { return new Schema((v) => (v === undefined ? OK(undefined) : this._run(v))); }
  nullable() { return new Schema((v) => (v === null ? OK(null) : this._run(v))); }
  array() { return new ArraySchema(this); }
  default(d) { return new Schema((v) => this._run(v === undefined ? (typeof d === "function" ? d() : d) : v)); }
  catch(c) {
    return new Schema((v) => {
      const r = this._run(v);
      return r.ok && !r.dirty ? r : OK(typeof c === "function" ? c() : c);
    });
  }
  transform(fn) {
    return new Schema((v) => {
      const r = this._run(v);
      return r.ok && !r.dirty ? OK(fn(r.value)) : r;
    });
  }
  refine(fn) {
    return new Schema((v) => {
      const r = this._run(v);
      if (!r.ok) return r;
      return fn(r.value) ? r : { ...r, dirty: true };
    });
  }
  superRefine(fn) {
    return new Schema((v) => {
      const r = this._run(v);
      if (!r.ok) return r;
      let issues = 0;
      fn(r.value, { addIssue: () => { issues += 1; }, path: [] });
      return issues > 0 ? { ...r, dirty: true } : r;
    });
  }
}

// zod v3.23 以降の .datetime() (時差なし・小数秒は任意)
const DATETIME = new RegExp("^(?:((\\d\\d[2468][048]|\\d\\d[13579][26]|\\d\\d0[48]|[02468][048]00|[13579][26]00)-02-29|\\d{4}-((0[13578]|1[02])-(0[1-9]|[12]\\d|3[01])|(0[469]|11)-(0[1-9]|[12]\\d|30)|(02)-(0[1-9]|1\\d|2[0-8]))))T(?:([01]\\d|2[0-3]):[0-5]\\d:[0-5]\\d(\\.\\d+)?)Z$");

const DATETIME_OFFSET = new RegExp("^(?:((\\d\\d[2468][048]|\\d\\d[13579][26]|\\d\\d0[48]|[02468][048]00|[13579][26]00)-02-29|\\d{4}-((0[13578]|1[02])-(0[1-9]|[12]\\d|3[01])|(0[469]|11)-(0[1-9]|[12]\\d|30)|(02)-(0[1-9]|1\\d|2[0-8]))))T([01]\\d|2[0-3]):[0-5]\\d(:[0-5]\\d(\\.\\d+)?)?(Z|([+-]\\d{2}:?\\d{2}))$");

// 検査は順に当てる。trim は値を変える (zod の checks と同じ順)
class StringSchema extends Schema {
  constructor(checks = []) {
    super((v) => {
      if (typeof v !== "string") return FAIL;
      let value = v;
      let dirty = false;
      for (const check of checks) {
        if (check.map) value = check.map(value);
        else if (!check(value)) dirty = true;
      }
      return { ok: true, value, dirty };
    });
    this._checks = checks;
  }
  min(n) { return new StringSchema([...this._checks, (v) => v.length >= n]); }
  max(n) { return new StringSchema([...this._checks, (v) => v.length <= n]); }
  regex(re) { return new StringSchema([...this._checks, (v) => { re.lastIndex = 0; return re.test(v); }]); }
  trim() { return new StringSchema([...this._checks, { map: (v) => v.trim() }]); }
  url() { return new StringSchema([...this._checks, (v) => { try { new URL(v); return true; } catch { return false; } }]); }
  // (P7h) {offset: true} は zod v3 (3.25) と同じく秒を任意にし、±HH:MM・±HHMM も通す。引数なしは今まで通り
  datetime(options) { return new StringSchema([...this._checks, (v) => (options?.offset ? DATETIME_OFFSET : DATETIME).test(v)]); }
}

class NumberSchema extends Schema {
  constructor(checks = [], coerce = false) {
    super((input) => {
      const v = coerce ? Number(input) : input;
      if (typeof v !== "number" || Number.isNaN(v)) return FAIL;
      return checks.every((check) => check(v)) ? OK(v) : { ok: true, value: v, dirty: true };
    });
    this._checks = checks;
    this._coerce = coerce;
  }
  with(check) { return new NumberSchema([...this._checks, check], this._coerce); }
  int() { return this.with((v) => Number.isInteger(v)); }
  positive() { return this.with((v) => v > 0); }
  nonnegative() { return this.with((v) => v >= 0); }
  min(n) { return this.with((v) => v >= n); }
  max(n) { return this.with((v) => v <= n); }
}

class ArraySchema extends Schema {
  constructor(item, checks = []) {
    super((v) => {
      if (!Array.isArray(v)) return FAIL;
      const r = elements(item, v);
      if (!r.ok) return r;
      return checks.every((check) => check(v)) ? r : { ...r, dirty: true };
    });
    this._item = item;
    this._checks = checks;
  }
  min(n) { return new ArraySchema(this._item, [...this._checks, (v) => v.length >= n]); }
  max(n) { return new ArraySchema(this._item, [...this._checks, (v) => v.length <= n]); }
}

const isPlainObject = (v) => typeof v === "object" && v !== null && !Array.isArray(v);

class ObjectSchema extends Schema {
  constructor(shape, mode = "strip") {
    super((v) => {
      if (!isPlainObject(v)) return FAIL;
      const out = {};
      let dirty = false;
      for (const [key, schema] of Object.entries(shape)) {
        const r = schema._run(v[key]);
        if (!r.ok) return FAIL;
        if (r.dirty) dirty = true;
        if (r.value !== undefined || key in v) out[key] = r.value;
      }
      for (const key of Object.keys(v)) {
        if (key in shape) continue;
        if (mode === "strict") dirty = true;
        else if (mode === "passthrough") out[key] = v[key];
      }
      return { ok: true, value: out, dirty };
    });
    this._shape = shape;
    this._mode = mode;
  }
  strict() { return new ObjectSchema(this._shape, "strict"); }
  passthrough() { return new ObjectSchema(this._shape, "passthrough"); }
  strip() { return new ObjectSchema(this._shape, "strip"); }
  extend(shape) { return new ObjectSchema({ ...this._shape, ...shape }, this._mode); }
}

const elements = (item, values) => {
  const out = [];
  let dirty = false;
  for (const value of values) {
    const r = item._run(value);
    if (!r.ok) return FAIL;
    if (r.dirty) dirty = true;
    out.push(r.value);
  }
  return { ok: true, value: out, dirty };
};

const factories = {
  string: () => new StringSchema(),
  number: () => new NumberSchema(),
  coerce: { number: () => new NumberSchema([], true) },
  boolean: () => new Schema((v) => (typeof v === "boolean" ? OK(v) : FAIL)),
  unknown: () => new Schema((v) => OK(v)),
  literal: (lit) => {
    const schema = new Schema((v) => (v === lit ? OK(v) : FAIL));
    schema._literal = lit;
    return schema;
  },
  array: (item) => new ArraySchema(item),
  discriminatedUnion: (key, options) => new Schema((v) => {
    if (!isPlainObject(v)) return FAIL;
    const option = options.find((o) => o._shape[key]?._literal === v[key]);
    return option ? option._run(v) : FAIL;
  }),
  enum: (values) => new Schema((v) => (typeof v === "string" && values.includes(v) ? OK(v) : FAIL)),
  record: (a, b) => {
    const value = b ?? a;
    return new Schema((v) => {
      if (!isPlainObject(v)) return FAIL;
      const out = {};
      let dirty = false;
      for (const [key, item] of Object.entries(v)) {
        // (P7e) z.record(key, value) は key も確かめる (z.record(value) は今まで通り key を見ない)
        if (b) { const k = a._run(key); if (!k.ok) return FAIL; if (k.dirty) dirty = true; }
        const r = value._run(item);
        if (!r.ok) return FAIL;
        if (r.dirty) dirty = true;
        out[key] = r.value;
      }
      return { ok: true, value: out, dirty };
    });
  },
  object: (shape) => new ObjectSchema(shape),
  ZodIssueCode: { custom: "custom" },
  ZodError,
};
export const z = new Proxy(factories, {
  get(t, key) {
    if (key in t || typeof key !== "string") return t[key];
    unsupported(`z.${key}`);
    return () => new Schema((v) => OK(v));
  },
});
export default z;
