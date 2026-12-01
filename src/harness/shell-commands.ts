/**
 * コマンド列を「シェルが起動する単純コマンド」に分ける最小の字句解析。シェルは実行しない。
 *
 * 引用文字列とヒアドキュメント本文はデータとして語や標準入力に収め、コマンド置換・プロセス置換の
 * 中身だけを別の単純コマンドとして取り出す。bash を基準にしつつ、Windows のパス (`E:\x`) を
 * 壊さないよう、引用の外の `\` はシェルの特殊文字の前でだけエスケープとして扱う。
 *
 * @implements SPEC-HARNESS-MAIN-PUSH
 */

export interface ShellCommand {
  /** 引用を外した語。リダイレクト先は含まない。 */
  words: string[];
  /** このコマンドの標準入力へ渡すヒアドキュメント / here-string の本文。 */
  stdin: string[];
}

interface Heredoc {
  delimiter: string;
  stripTabs: boolean;
  /** 区切り語が引用されていれば本文は展開されない。 */
  quoted: boolean;
  command: ShellCommand;
}

const MAX_DEPTH = 20;
/** 引用の外でこの直後にある `\` はエスケープ。それ以外はパス区切りとして残す。 */
const ESCAPABLE = new Set([" ", "\t", "'", '"', ";", "&", "|", "(", ")", "<", ">", "$", "`", "\\", "#"]);

export function parseShellCommands(script: string): ShellCommand[] {
  const commands: ShellCommand[] = [];
  scan(script, 0, false, 0, commands);
  return commands;
}

/**
 * `start` から読み、`closing` なら対応する `)` の次の位置を返す。取り出したコマンドは `out` に足す。
 */
function scan(script: string, start: number, closing: boolean, depth: number, out: ShellCommand[]): number {
  let command: ShellCommand = { words: [], stdin: [] };
  let word: string | null = null;
  let nextWord: "argument" | "redirect" | "stdin" = "argument";
  let parens = 0;
  const heredocs: Heredoc[] = [];

  const append = (text: string): void => { word = (word ?? "") + text; };
  const endWord = (): void => {
    if (word === null) return;
    if (nextWord === "argument") command.words.push(word);
    else if (nextWord === "stdin") command.stdin.push(word);
    nextWord = "argument";
    word = null;
  };
  const endCommand = (): void => {
    endWord();
    nextWord = "argument";
    if (command.words.length > 0 || command.stdin.length > 0 || heredocs.some((h) => h.command === command)) {
      out.push(command);
    }
    command = { words: [], stdin: [] };
  };

  let index = start;
  while (index < script.length) {
    const char = script[index]!;
    const next = script[index + 1];
    if (char === "\n") {
      endCommand();
      index = readHeredocs(script, index + 1, heredocs, depth, out);
    } else if (char === " " || char === "\t" || char === "\r") {
      endWord();
      index += 1;
    } else if (char === "#" && word === null) {
      const newline = script.indexOf("\n", index);
      index = newline < 0 ? script.length : newline;
    } else if (char === "'") {
      const close = script.indexOf("'", index + 1);
      append(script.slice(index + 1, close < 0 ? script.length : close));
      index = close < 0 ? script.length : close + 1;
    } else if (char === '"') {
      const quoted = readDoubleQuoted(script, index + 1, depth, out);
      append(quoted.text);
      index = quoted.end;
    } else if (char === "\\") {
      if (next === "\n") index += 2;
      else if (next === "\r" && script[index + 2] === "\n") index += 3;
      else if (next !== undefined && ESCAPABLE.has(next)) { append(next); index += 2; }
      else { append(char); index += 1; }
    } else if (char === "$" || char === "`") {
      const expansion = readExpansion(script, index, depth, out);
      append(expansion.text);
      index = expansion.end;
    } else if (char === "<" || char === ">") {
      if (word !== null && /^\d+$/.test(word)) word = null;
      else endWord();
      if (next === "(") {
        index = descend(script, index + 2, depth, out);
      } else if (script.startsWith("<<<", index)) {
        nextWord = "stdin";
        index += 3;
      } else if (script.startsWith("<<", index)) {
        index = declareHeredoc(script, index + 2, command, heredocs);
      } else {
        index += 1;
        while (index < script.length && "<>&|".includes(script[index]!)) index += 1;
        nextWord = "redirect";
      }
    } else if (char === "&" && next === ">") {
      endWord();
      index += script[index + 2] === ">" ? 3 : 2;
      nextWord = "redirect";
    } else if (char === ";" || char === "&" || char === "|") {
      endCommand();
      index += 1;
    } else if (char === "(") {
      endCommand();
      parens += 1;
      index += 1;
    } else if (char === ")") {
      endCommand();
      index += 1;
      if (closing && parens === 0) return index;
      parens -= 1;
    } else {
      append(char);
      index += 1;
    }
  }
  endCommand();
  return index;
}

/** `(` の次から対応する `)` までを入れ子のコマンドとして読む。深すぎれば残りを読み飛ばす。 */
function descend(script: string, start: number, depth: number, out: ShellCommand[]): number {
  return depth >= MAX_DEPTH ? script.length : scan(script, start, true, depth + 1, out);
}

/** `$...` と バッククォート。置換の中身はコマンドとして取り出し、語には元の表記を残す。 */
function readExpansion(script: string, index: number, depth: number, out: ShellCommand[]): { text: string; end: number } {
  if (script[index] === "`") {
    let close = index + 1;
    while (close < script.length && script[close] !== "`") close += script[close] === "\\" ? 2 : 1;
    if (close >= script.length) return { text: "`", end: index + 1 };
    if (depth < MAX_DEPTH) scan(script.slice(index + 1, close), 0, false, depth + 1, out);
    return { text: script.slice(index, close + 1), end: close + 1 };
  }
  if (script.startsWith("$((", index)) {
    const close = script.indexOf("))", index + 3);
    const end = close < 0 ? script.length : close + 2;
    return { text: script.slice(index, end), end };
  }
  if (script[index + 1] === "(") {
    const end = descend(script, index + 2, depth, out);
    return { text: script.slice(index, end), end };
  }
  return { text: "$", end: index + 1 };
}

function readDoubleQuoted(script: string, start: number, depth: number, out: ShellCommand[]): { text: string; end: number } {
  let text = "";
  let index = start;
  while (index < script.length) {
    const char = script[index]!;
    if (char === '"') return { text, end: index + 1 };
    const next = script[index + 1];
    if (char === "\\" && next !== undefined && '"\\$`\n'.includes(next)) {
      if (next !== "\n") text += next;
      index += 2;
    } else if (char === "$" || char === "`") {
      const expansion = readExpansion(script, index, depth, out);
      text += expansion.text;
      index = expansion.end;
    } else {
      text += char;
      index += 1;
    }
  }
  return { text, end: index };
}

/** `<<` の次を読み、区切り語を登録する。本文は次の改行の後で読む。 */
function declareHeredoc(script: string, start: number, command: ShellCommand, heredocs: Heredoc[]): number {
  let index = start;
  const stripTabs = script[index] === "-";
  if (stripTabs) index += 1;
  while (script[index] === " " || script[index] === "\t") index += 1;
  const match = /^(?:'([^'\n]*)'|"([^"\n]*)"|(\\?)([^\s;&|<>()'"]+))/.exec(script.slice(index, index + 256));
  if (!match) return index;
  const delimiter = match[1] ?? match[2] ?? match[4] ?? "";
  const quoted = match[1] !== undefined || match[2] !== undefined || match[3] === "\\";
  heredocs.push({ delimiter, stripTabs, quoted, command });
  return index + match[0].length;
}

/** 宣言順にヒアドキュメント本文を読み、各コマンドの標準入力へ渡す。 */
function readHeredocs(script: string, start: number, heredocs: Heredoc[], depth: number, out: ShellCommand[]): number {
  let index = start;
  for (const heredoc of heredocs.splice(0)) {
    const body: string[] = [];
    while (index < script.length) {
      const newline = script.indexOf("\n", index);
      const raw = script.slice(index, newline < 0 ? script.length : newline).replace(/\r$/, "");
      const line = heredoc.stripTabs ? raw.replace(/^\t+/, "") : raw;
      index = newline < 0 ? script.length : newline + 1;
      if (line === heredoc.delimiter) break;
      body.push(line);
    }
    const text = body.join("\n");
    heredoc.command.stdin.push(text);
    // 引用していない区切り語の本文は展開されるので、中の置換は実行される。
    if (!heredoc.quoted) {
      for (let at = 0; at < text.length; at += 1) {
        if (text[at] === "\\") at += 1;
        else if (text[at] === "`" || text.startsWith("$(", at)) at = readExpansion(text, at, depth, out).end - 1;
      }
    }
  }
  return index;
}
