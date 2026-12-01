/** SPEC-HARNESS-MAIN-PUSH: 起動される git push だけを、送り先か checkout のブランチで判定する。 */
import { describe, expect, it } from "vitest";
import { resolve } from "node:path";
import { homedir } from "node:os";
import { commandPushesMain } from "./main-push-detection.js";
import { noMainPush } from "./predicates.js";
import { readPushDirectoryBranches, resolvePushDirectory } from "./push-directory-branches.js";

const decide = (command: string, branch = "main", directories?: Record<string, string>) =>
  noMainPush({ tool: "Bash", command, branch, pushDirectoryBranches: directories })?.decision ?? "allow";

const lines = (...parts: string[]) => parts.join("\n");

describe("誤検知にしない (何も送信しないコマンド)", () => {
  it.each([
    ["依頼文を書く node ヒアドキュメント", lines(
      "node - <<'EOF'",
      "const fs = require('node:fs');",
      "fs.writeFileSync('brief.md', 'git push origin main は禁止。git -C . push もしない');",
      "EOF",
    )],
    ["引用なしヒアドキュメントの本文", lines("cat > brief.md <<EOF", "審査後に git push origin main はしない", "EOF")],
    ["不具合報告の登録 (引用文字列)", `node -e 'post({ title: "no-main-push", body: "git push しない; git push origin main" })'`],
    ["二重引用の本文", `echo "git push origin main && git push"`],
    ["push を含むブランチ名の worktree 作成", "git -C E:/Document/Ars/Concordia worktree add -b fix/push-gate ../.wt-push-gate main"],
    ["push を含むブランチ名の切り替え", "git switch -c fix/no-main-push main"],
    ["パス中の .git と push", "ls E:/work/repo/.git/hooks/pre-push"],
    ["検索語", `grep -rn "git push" src && git log --grep push main`],
    ["コメント", lines("git status # git push origin main", "# git push")],
    ["コミット本文のヒアドキュメント", lines(`git commit -m "$(cat <<'EOF'`, "fix: git push origin main の誤検知", "(push) it's fine", "EOF", `)"`)],
    ["シェルでないコマンドの標準入力", `python3 <<< "git push origin main"`],
    ["push でないサブコマンド", "git stash push -u -m keep"],
  ])("%s", (_name, command) => {
    expect(decide(command)).toBe("allow");
  });

  it("作業ブランチを指す push は main の cwd でも通す", () => {
    expect(decide("git push origin feat/x")).toBe("allow");
    expect(decide("git push -u origin HEAD:refs/heads/feat/x")).toBe("allow");
    expect(decide("git push origin main:feat/x")).toBe("allow");
    expect(decide("git push origin --tags")).toBe("allow");
    expect(decide("git push origin tag main")).toBe("allow");
    expect(decide('git push origin "$BRANCH"')).toBe("allow");
  });

  it("git -C の checkout が作業ブランチなら ref 省略でも通す", () => {
    expect(decide("git -C E:/work/.wt-x push", "main", { "E:/work/.wt-x": "feat/x" })).toBe("allow");
    expect(decide('git -C "E:/My Work/.wt-x" push -u origin', "main", { "E:/My Work/.wt-x": "feat/x" })).toBe("allow");
    expect(decide("git -C E:/work/detached push", "main", { "E:/work/detached": "" })).toBe("allow");
  });
});

describe("本物の main 直 push は止める", () => {
  it.each([
    "git push",
    "git push origin",
    "git push -u origin",
    "git push --follow-tags",
    "git push origin main",
    "git push upstream master",
    "git push --force origin +main",
    "git push origin HEAD",
    "git push origin HEAD:main",
    "git push origin feat/x:refs/heads/main",
    "git push origin :main",
    "git push origin :",
    "git push origin 'refs/heads/*:refs/heads/*'",
    "git push --all",
    "git push --mirror",
    "git push -o ci.skip origin main",
    "GIT.EXE PUSH ORIGIN MAIN",
    '"C:/Program Files/Git/cmd/git.exe" push origin main',
    "/usr/bin/git push origin main",
  ])("%s", (command) => {
    expect(decide(command)).toBe("deny");
  });

  it.each([
    "git status; git push origin main",
    "npm run build && git push origin main",
    "false || git push",
    "echo done | git push",
    lines("git add .", "git commit -m x", "git push"),
    lines("git push origin \\", "  main"),
    "sleep 1 & git push",
    "(cd . && git push)",
    "if true; then git push origin main; fi",
    "for r in origin; do git push $r main; done",
    "GIT_SSH_COMMAND=ssh git push origin main",
    "env -u X timeout 30 git push origin main",
    "git push origin main 2>&1 | tail -3",
    "git push origin main > push.log",
    'echo "$(git push origin main)"',
    "echo `git push origin main`",
    "cat <(git push origin main)",
    'bash -lc "git push origin main"',
    `sh -c 'git push'`,
    lines("bash <<'EOF'", "git push origin main", "EOF"),
    `eval "git push origin main"`,
    'powershell -NoProfile -Command "git push origin main"',
    "cmd //c git push origin main",
    lines("cat <<EOF", "$(git push origin main)", "EOF"),
    `git -c "alias.x=push origin main" x`,
    '& "C:\\Program Files\\Git\\cmd\\git.exe" push origin main',
    "if ($?) {git push origin main}",
  ])("複合・間接の起動: %s", (command) => {
    expect(decide(command)).toBe("deny");
  });

  it("git -C の checkout が main なら cwd が作業ブランチでも止める", () => {
    expect(decide("git -C E:/work/Concordia push", "feat/x", { "E:/work/Concordia": "main" })).toBe("deny");
    expect(decide("git -C E:/work -C Concordia push origin HEAD", "feat/x", { "E:/work/Concordia": "main" })).toBe("deny");
  });

  it("git -C のブランチが解決できなければ cwd のブランチで判定する", () => {
    expect(decide('git -C "$REPO" push', "main")).toBe("deny");
    expect(decide('git -C "$REPO" push', "feat/x")).toBe("allow");
  });

  it("cwd のブランチが不明なら ref 省略の push を強制しない", () => {
    expect(commandPushesMain("git push", undefined)).toBe(false);
  });
});

describe("git -C の checkout を読む", () => {
  it("相対パスを cwd 基準で解決し、指定の表記ごとに返す", async () => {
    const read: string[] = [];
    const branches = await readPushDirectoryBranches(
      "git -C ../other push && git -C missing push && git -C ../other status",
      resolve("fixture/repo"),
      async (path) => {
        read.push(path);
        if (path.endsWith("missing")) throw new Error("not a git repository");
        return "main";
      },
    );
    expect(branches).toEqual({ "../other": "main" });
    expect(read).toEqual([resolve("fixture/other"), resolve("fixture/repo/missing")]);
  });

  it("push が無ければ git を読まない", async () => {
    const reader = async () => { throw new Error("must not run"); };
    expect(await readPushDirectoryBranches("git -C x status", "/repo", reader)).toBeUndefined();
    expect(await readPushDirectoryBranches(undefined, "/repo", reader)).toBeUndefined();
  });

  it("Git Bash のドライブ表記と ~ を解決し、展開が要る指定は解決しない", () => {
    expect(resolvePushDirectory("/e/work/repo", undefined, "win32")).toBe(resolve("e:/work/repo"));
    expect(resolvePushDirectory("~/repo", undefined)).toBe(resolve(`${homedir()}/repo`));
    expect(resolvePushDirectory("$REPO", "/work")).toBeNull();
    expect(resolvePushDirectory("relative", undefined)).toBeNull();
  });
});
