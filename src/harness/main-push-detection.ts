/**
 * 起動される git push が main / master を更新するかを決める。純関数で git は読まない。
 *
 * 送り先 ref があればそれで決め、無ければ push する checkout の現在ブランチで決める。
 *
 * @implements SPEC-HARNESS-MAIN-PUSH
 */

import { findGitPushes, type GitPushInvocation } from "./git-push-invocations.js";

const MAIN_NAMES = ["main", "master"];
/** 値を次の語に取る push の option。 */
const PUSH_VALUE_OPTIONS = new Set(["-o", "--exec", "--push-option", "--receive-pack", "--repo"]);

interface PushArguments {
  refspecs: string[];
  everyBranch: boolean;
  tagsOnly: boolean;
}

function isMainName(branch: string | undefined): boolean {
  return !!branch && MAIN_NAMES.includes(branch.trim().toLowerCase());
}

function readArguments(args: string[]): PushArguments {
  const positional: string[] = [];
  const flags = new Set<string>();
  for (let index = 0; index < args.length; index += 1) {
    const arg = args[index]!;
    if (arg === "--") { positional.push(...args.slice(index + 1)); break; }
    if (arg.startsWith("-")) {
      flags.add(arg.toLowerCase());
      if (PUSH_VALUE_OPTIONS.has(arg)) index += 1;
    } else positional.push(arg);
  }
  // 1 つ目は送り先リポジトリ。`tag <name>` はタグ指定なので ref として数えない。
  const named = positional.slice(1);
  const refspecs = named.filter((word, at) => word !== "tag" && named[at - 1] !== "tag");
  return {
    refspecs,
    everyBranch: ["--all", "--mirror", "--branches"].some((flag) => flags.has(flag)),
    tagsOnly: named.length > refspecs.length || (flags.has("--tags") && !flags.has("--follow-tags")),
  };
}

function refspecTargetsMain(refspec: string, current: string | undefined): boolean {
  // PowerShell のブロック `{git push origin main}` は閉じ括弧が ref の末尾に付く。
  const spec = refspec.replace(/^\+/, "").replace(/^([^{]*?)\}+$/, "$1");
  // `:` は同名ブランチをすべて送る (main を含みうる)。
  if (spec === ":") return true;
  const destination = spec.slice(spec.lastIndexOf(":") + 1);
  if (destination === "HEAD" || destination === "@") return isMainName(current);
  const branch = destination.replace(/^(?:refs\/)?heads\//i, "");
  if (!branch.includes("*")) return isMainName(branch);
  const pattern = new RegExp(`^${branch.split("*").map((part) => part.replace(/[.+?^${}()|[\]\\]/g, "\\$&")).join(".*")}$`, "i");
  return MAIN_NAMES.some((name) => pattern.test(name));
}

function pushTargetsMain(push: GitPushInvocation, current: string | undefined): boolean {
  const { refspecs, everyBranch, tagsOnly } = readArguments(push.args);
  if (everyBranch) return true;
  if (refspecs.length > 0) return refspecs.some((refspec) => refspecTargetsMain(refspec, current));
  return !tagsOnly && isMainName(current);
}

/**
 * main/master を直接更新する Git push か。blackbox 特徴量もこの判定を共有する。
 *
 * `directoryBranches` は `git -C` の指定ごとの現在ブランチ。解決できていない指定は
 * `branch` (cwd のブランチ) で判定する。
 */
export function commandPushesMain(
  command: string | undefined,
  branch: string | undefined,
  directoryBranches?: Readonly<Record<string, string>>,
): boolean {
  if (!command) return false;
  return findGitPushes(command).some((push) => {
    const resolved = push.directory !== null && directoryBranches && Object.hasOwn(directoryBranches, push.directory)
      ? directoryBranches[push.directory]
      : undefined;
    return pushTargetsMain(push, resolved ?? branch);
  });
}
