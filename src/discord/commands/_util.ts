import { internalActorHeaders } from "../../shared/internal-actor-token.js";
import type { ChatInputCommandInteraction } from "discord.js";
import type { DiscordSessionChannelsRepo } from "../../db/discord-repo.js";

export async function requireSessionChannel(
  interaction: ChatInputCommandInteraction,
  sessionChannelsRepo: DiscordSessionChannelsRepo,
): Promise<{ sessionId: string; channelId: string } | null> {
  const row = await sessionChannelsRepo.findByChannelId(interaction.channelId);
  if (!row) {
    const content = "This command is only available in a session channel.";
    if (interaction.deferred || interaction.replied) {
      await interaction.editReply({ content });
    } else {
      await interaction.reply({ content, ephemeral: true });
    }
    return null;
  }
  return { sessionId: row.session_id, channelId: row.channel_id };
}

export async function callConcordia<T>(
  baseUrl: string,
  method: "GET" | "POST" | "DELETE",
  path: string,
  body?: unknown,
  signal?: AbortSignal,
  /** 追加のヘッダ (バグ報告の操作者の鍵など)。 */
  extraHeaders?: Record<string, string>,
): Promise<T | { error: string }> {
  try {
    // 内部トークン: Bot の要求だけが行為者 (押した人の ID) を名乗れる (spec/feature/personal-contract-auto-stop.md)。
    const headers: Record<string, string> = { ...extraHeaders, ...internalActorHeaders(), "content-type": "application/json" };
    const res = await fetch(`${baseUrl}${path}`, {
      method,
      headers,
      body: body === undefined ? undefined : JSON.stringify(body),
      ...(signal ? { signal } : {}),
    });
    const text = await res.text();
    const json = text ? (JSON.parse(text) as T | { error: string }) : ({} as T);
    if (!res.ok) {
      const errorBody = json as { error?: unknown; message?: unknown };
      const msg = typeof errorBody.error === "string"
        ? errorBody.error
        : typeof errorBody.message === "string"
          ? errorBody.message
          : `HTTP ${res.status}`;
      return { error: msg };
    }
    return json;
  } catch (err) {
    return { error: (err as Error).message };
  }
}
