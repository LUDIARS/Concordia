/**
 * 相談者の役職を、 相談の作業ディレクトリ (役職ごとのフォルダ) とモデル選びの区分に読む
 * (spec/feature/tech-consultation.md §6、 2026-10-02 neco 指示)。
 *
 * 「相談は役職ごとにディレクトリを分けてスキルやメモリを使い分ける」「作業ディレクトリは
 * E:/Document/Consult/役職ごとのフォルダとし、 データを Discord の個人 ID のフォルダを作って保存する」。
 * 事前ヒアリングの役職 (自由記述) から読み、 読めなければ general。
 *
 * @implements SPEC-CONSULT-PROJECTLESS
 */

export const CONSULT_ROLE_FOLDERS = ["engineer", "planner", "designer", "sound", "general"] as const;
export type ConsultRoleFolder = (typeof CONSULT_ROLE_FOLDERS)[number];

// 上から順に当てる。 「Sound designer」 はサウンド、 「アートディレクター」 はデザイナーに入る。
const ROLE_PATTERNS: ReadonlyArray<readonly [ConsultRoleFolder, RegExp]> = [
  ["sound", /サウンド|音響|音楽|作曲|コンポーザ|sound|composer|audio/i],
  ["designer", /デザイ|アート|イラスト|グラフィック|ui\b|ux\b|design|art\b|artist/i],
  ["planner", /企画|プランナ|ディレクタ|プロデューサ|planner|director|producer/i],
  ["engineer", /エンジニ|プログラマ|開発|engineer|programmer|developer/i],
];

/** 役職 (自由記述) を役職フォルダに読む。 */
export function consultRoleFolder(roleTitle: string | null | undefined): ConsultRoleFolder {
  if (!roleTitle) return "general";
  return ROLE_PATTERNS.find(([, pattern]) => pattern.test(roleTitle))?.[0] ?? "general";
}

/** Discord のロールから決めた役職に使う代表名。 `consultRoleFolder` で同じフォルダに戻る。 */
export const CONSULT_ROLE_TITLES: Readonly<Record<ConsultRoleFolder, string>> = {
  engineer: "エンジニア",
  planner: "プランナー",
  designer: "デザイナー",
  sound: "サウンド",
  general: "その他",
};

/**
 * 自由記述から取り出してよい役職語。 ここに無い言い方は役職として受け取らない (文の全体を役職にしないため)。
 * 英語は単語の区切りを見る (「Smart」の art を拾わない)。
 */
const ROLE_WORDS: Readonly<Record<ConsultRoleFolder, readonly string[]>> = {
  sound: ["サウンドデザイナー", "サウンドクリエイター", "サウンドクリエーター", "サウンドエンジニア", "サウンドプログラマー",
    "コンポーザー", "コンポーザ", "作曲家", "作曲", "音響", "音楽", "サウンド", "sound designer", "sound creator",
    "sound engineer", "composer", "sound"],
  designer: ["UIデザイナー", "UI デザイナー", "ゲームデザイナー", "アートディレクター", "イラストレーター", "グラフィッカー",
    "グラフィック", "アーティスト", "デザイナー", "デザイナ", "イラスト", "デザイン", "アート", "art director",
    "illustrator", "designer", "artist"],
  planner: ["プランナー", "プランナ", "企画", "ディレクター", "ディレクタ", "プロデューサー", "プロデューサ", "planner",
    "director", "producer"],
  engineer: ["エンジニア", "プログラマー", "プログラマ", "開発者", "開発", "engineer", "programmer", "developer"],
  general: ["マネージャー", "マネージャ", "テスター", "デバッガー", "インターン", "営業", "事務", "広報", "人事", "経営者",
    "役員", "社長", "講師", "先生", "学生", "その他", "manager", "tester", "student", "QA"],
};

const WORD_FOLDERS = new Map<string, ConsultRoleFolder>(
  CONSULT_ROLE_FOLDERS.flatMap((folder) => ROLE_WORDS[folder].map((word) => [word.toLowerCase(), folder] as const)),
);

// 長い語を先に試す (「サウンドデザイナー」を「デザイナー」より先に)。 英数字の語は前後が英字でないときだけ。
const ROLE_WORD_PATTERN = new RegExp(
  [...WORD_FOLDERS.keys()].sort((a, b) => b.length - a.length)
    .map((word) => (/^[a-z ]+$/.test(word) ? `(?<![a-z])${word}(?![a-z])` : word))
    .join("|"),
  "giu",
);

/** 直後の打ち消し。 「エンジニアではありません」のエンジニアは数えない。 */
const NEGATION = /^\s*(?:では|じゃ)(?:な|あり)/;

export interface ConsultRoleWord {
  /** 本文に書かれていた役職語 (全角英数字は半角にそろえる)。 */
  title: string;
  folder: ConsultRoleFolder;
}

/**
 * 「学生」「マネージャー」などの general は立場の語なので、 職種の語があればそちらを残す
 * (学生のプランナーはプランナー)。
 */
function preferSpecific<T>(items: readonly T[], folderOf: (item: T) => ConsultRoleFolder): readonly T[] {
  const specific = items.filter((item) => folderOf(item) !== "general");
  return specific.length > 0 ? specific : items;
}

/**
 * 自由記述から役職語を読む (SPEC-CONSULT-ROLE-SOURCE)。 役職フォルダが 1 つに定まるときだけ返し、
 * 無い・複数に割れるときは null (聞き返す)。
 */
export function findConsultRoleWord(text: string | null | undefined): ConsultRoleWord | null {
  if (!text) return null;
  const normalized = text.normalize("NFKC");
  const found = [...normalized.matchAll(ROLE_WORD_PATTERN)]
    .filter((match) => !NEGATION.test(normalized.slice(match.index + match[0].length)))
    .map((match) => ({ title: match[0], folder: WORD_FOLDERS.get(match[0].toLowerCase())! }));
  const words = preferSpecific(found, (word) => word.folder);
  const first = words[0];
  return first && words.every((word) => word.folder === first.folder) ? first : null;
}

/** 部署の設定 `consult_roles` の 1 行: Discord のロール名と役職フォルダの対応。 */
export interface ConsultRoleMapping {
  role: string;
  folder: ConsultRoleFolder;
}

const roleKey = (name: string): string => name.normalize("NFKC").trim().toLowerCase();

/**
 * 投稿者が持つ Discord のロール名から役職の代表名を決める (SPEC-CONSULT-ROLE-SOURCE)。
 * 対応表があれば表のロール名だけ、 空ならロール名の役職語を読む。 役職フォルダが 1 つに定まらなければ null。
 */
export function consultRoleTitleFromRoleNames(
  roleNames: readonly string[],
  mappings: readonly ConsultRoleMapping[],
): string | null {
  const table = new Map(mappings.map((mapping) => [roleKey(mapping.role), mapping.folder]));
  const held = roleNames
    .map((name) => (table.size > 0 ? table.get(roleKey(name)) : findConsultRoleWord(name)?.folder))
    .filter((folder): folder is ConsultRoleFolder => folder !== undefined);
  const folders = new Set(preferSpecific(held, (folder) => folder));
  const [only] = folders;
  return folders.size === 1 && only ? CONSULT_ROLE_TITLES[only] : null;
}
