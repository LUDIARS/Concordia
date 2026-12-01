/**
 * 単純コマンドの並びから「実際に起動される git push」を取り出す。
 *
 * 先頭語で判定する。引数に `git` `push` の語があるだけのコマンドは数えない。起動用コマンド
 * (`env` `sudo` など)・シェルの `-c`・alias 経由の起動はたどる。
 *
 * @implements SPEC-HARNESS-MAIN-PUSH
 */

import { parseShellCommands, type ShellCommand } from "./shell-commands.js";

export interface GitPushInvocation {
  /** `git -C` で指定した checkout (複数なら順に連結)。無指定は null。 */
  directory: string | null;
  /** push サブコマンドより後の引数。 */
  args: string[];
}

const MAX_DEPTH = 5;
const RESERVED = new Set(["if", "then", "elif", "else", "while", "until", "do", "!", "{", "}", "coproc"]);
/** 後ろに別のコマンドを起動するコマンド。引数の中の最初の git / シェルを起動対象とみなす。 */
const LAUNCHERS = new Set([
  "builtin", "command", "env", "exec", "ionice", "nice", "nohup", "setsid", "stdbuf", "sudo",
  "time", "timeout", "winpty", "wsl", "xargs",
]);
const POSIX_SHELLS = new Set(["ash", "bash", "dash", "ksh", "sh", "zsh"]);
const POWERSHELLS = new Set(["powershell", "pwsh"]);
const ASSIGNMENT = /^[A-Za-z_][A-Za-z0-9_]*\+?=/;
/** 値を次の語に取る git の共通 option。 */
const GIT_VALUE_OPTIONS = new Set(["--attr-source", "--config-env", "--git-dir", "--namespace", "--super-prefix", "--work-tree"]);

export function findGitPushes(command: string): GitPushInvocation[] {
  return fromScript(command, null, 0);
}

function fromScript(script: string, directory: string | null, depth: number): GitPushInvocation[] {
  if (depth > MAX_DEPTH) return [];
  return parseShellCommands(script).flatMap((command) => fromCommand(command, directory, depth));
}

function programName(word: string): string {
  const slash = Math.max(word.lastIndexOf("/"), word.lastIndexOf("\\"));
  return word.slice(slash + 1).toLowerCase().replace(/\.exe$/, "");
}

function isProgram(word: string): boolean {
  const name = programName(word);
  return name === "git" || name === "eval" || name === "cmd" || POSIX_SHELLS.has(name) || POWERSHELLS.has(name);
}

/** 予約語・代入・起動用コマンドを外し、実際に起動されるプログラムを先頭にする。 */
function stripPrefixes(words: string[]): string[] {
  let rest = words;
  if (rest[0]?.startsWith("$") && rest[1] === "=") rest = rest.slice(2);
  while (rest.length > 0) {
    const head = rest[0]!.replace(/^\{+/, "");
    if (head === "" || RESERVED.has(head) || ASSIGNMENT.test(head)) rest = rest.slice(1);
    else if (LAUNCHERS.has(programName(head))) {
      const target = rest.findIndex((word, at) => at > 0 && isProgram(word));
      return target < 0 ? [] : stripPrefixes(rest.slice(target));
    } else return [head, ...rest.slice(1)];
  }
  return rest;
}

function fromCommand(command: ShellCommand, directory: string | null, depth: number): GitPushInvocation[] {
  const [head, ...args] = stripPrefixes(command.words);
  if (head === undefined) return [];
  const name = programName(head);
  const nested = (script: string) => fromScript(script, directory, depth + 1);
  if (name === "git") return fromGit(args, directory, depth);
  if (name === "eval") return nested(args.join(" "));
  if (name === "cmd") {
    const flag = args.findIndex((arg) => /^\/{1,2}[ck]$/i.test(arg));
    return flag < 0 ? [] : nested(args.slice(flag + 1).join(" "));
  }
  if (POSIX_SHELLS.has(name)) {
    const flag = args.findIndex((arg) => /^-[A-Za-z]*c$/.test(arg));
    if (flag >= 0) {
      const script = args.slice(flag + 1).find((arg) => !arg.startsWith("-"));
      return script === undefined ? [] : nested(script);
    }
    // スクリプトファイルの指定が無ければ、標準入力の本文がそのまま実行される。
    return args.every((arg) => arg.startsWith("-")) ? command.stdin.flatMap(nested) : [];
  }
  if (POWERSHELLS.has(name)) {
    const flag = args.findIndex((arg) => /^-(c|co|com|comm|comma|comman|command)$/i.test(arg));
    if (flag >= 0) return nested(args.slice(flag + 1).join(" "));
    if (args.some((arg) => /^-(f|file)$/i.test(arg))) return [];
    const positional = args.filter((arg) => !arg.startsWith("-"));
    return positional.length > 0 ? positional.flatMap(nested) : command.stdin.flatMap(nested);
  }
  return [];
}

function joinDirectory(base: string | null, next: string): string {
  return base === null || /^(?:[A-Za-z]:|[\\/]|~)/.test(next) ? next : `${base}/${next}`;
}

function fromGit(args: string[], directory: string | null, depth: number): GitPushInvocation[] {
  let target = directory;
  const aliases = new Map<string, string>();
  let index = 0;
  while (index < args.length && args[index]!.startsWith("-")) {
    const option = args[index]!;
    const value = args[index + 1];
    if (option === "-C") {
      if (value !== undefined) target = joinDirectory(target, value);
      index += 2;
    } else if (option === "-c") {
      const alias = /^alias\.([^=]+)=([\s\S]*)$/i.exec(value ?? "");
      if (alias) aliases.set(alias[1]!.toLowerCase(), alias[2]!);
      index += 2;
    } else index += GIT_VALUE_OPTIONS.has(option) ? 2 : 1;
  }
  const subcommand = args[index]?.toLowerCase();
  if (subcommand === undefined) return [];
  const rest = args.slice(index + 1);
  if (subcommand === "push") return [{ directory: target, args: rest }];
  const alias = aliases.get(subcommand);
  if (alias === undefined || depth >= MAX_DEPTH) return [];
  if (alias.startsWith("!")) return fromScript([alias.slice(1), ...rest].join(" "), target, depth + 1);
  const expanded = parseShellCommands(alias)[0]?.words ?? [];
  return fromGit([...expanded, ...rest], target, depth + 1);
}
