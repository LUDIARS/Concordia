import { existsSync } from "node:fs";
import { resolve } from "node:path";
import Database from "better-sqlite3";
import { Client } from "discord.js";
import { makeDiscordConfigRepo } from "../db/discord-repo.js";
import { loadConfig } from "../shared/config.js";
import { loadSecretBox } from "../shared/secret-box.js";
import { discussionRepostDay } from "../team-discussion-conversation/repost-day.js";
import { repostDiscussionNotices } from "../team-discussion-conversation/repost.js";
import { readDiscordBotToken } from "./conn-config.js";
import { discordDiscussionRepostDelivery } from "./team-discussion-repost.js";

async function main(args: string[]): Promise<void> {
  const [teamId, rawDay] = args;
  if (args.length !== 2 || !teamId?.trim() || !rawDay) {
    throw new Error("引数に team_id と対象日 (YYYY-MM-DD) を指定してください");
  }
  const day = discussionRepostDay(rawDay);
  const client = new Client({ intents: [] });
  const abort = new AbortController();
  const stop = () => abort.abort();
  process.on("SIGINT", stop);
  process.on("SIGTERM", stop);
  let db: Database.Database | undefined;
  try {
    const store = db = new Database(loadConfig().dbPath, { fileMustExist: true });
    if (!store.prepare("SELECT 1 FROM teams WHERE id=?").get(teamId)) throw new Error("チームが登録されていません");
    const connect = discordDiscussionRepostDelivery({ db: store, client, teamId });
    let configured = false;
    const results = await repostDiscussionNotices({
      db: store, teamId, day, signal: abort.signal,
      deliver: async guildId => {
        if (!configured) {
          // Set the configured token lazily, so an empty selection performs no Discord I/O.
          client.rest.setToken(configuredToken(store));
          configured = true;
        }
        return connect(guildId);
      },
    });
    process.stdout.write(`${JSON.stringify({ teamId, day, results })}\n`);
    if (abort.signal.aborted || results.some(row => row.status === "retryable" || row.status === "rejected")) {
      process.exitCode = 1;
    }
  } finally {
    process.off("SIGINT", stop);
    process.off("SIGTERM", stop);
    try {
      await client.destroy();
    } finally {
      db?.close();
    }
  }
}

function configuredToken(db: Database.Database): string {
  const token = readDiscordBotToken(makeDiscordConfigRepo(db), () => {
    const keyFile = resolve("concordia.secret.key");
    const envValue = process.env.CONCORDIA_SECRET_KEY;
    if (!envValue?.trim() && !existsSync(keyFile)) throw new Error("Concordia の暗号鍵が見つかりません");
    return loadSecretBox({ envValue, keyFile });
  });
  if (!token) throw new Error("Concordia の Discord Bot token を読み出せません");
  return token;
}

main(process.argv.slice(2)).catch(() => {
  // SDK errors can contain request details. Keep secrets and summary bodies out of stderr.
  process.stderr.write("相談まとめを再投稿できませんでした。引数、DB、Discord 設定を確認してください。\n");
  process.exitCode = 1;
});
