import type { EvaluationImage } from "../team-discussion-conversation/evaluation-evidence.js";

export const claudeImageInputArgs = [
  "--input-format", "stream-json", "--output-format", "stream-json", "--verbose", "--no-session-persistence",
] as const;

export function claudeImageInput(prompt: string, images: readonly EvaluationImage[]): string {
  return JSON.stringify({
    type: "user",
    message: {
      role: "user",
      content: [
        { type: "text", text: prompt },
        ...images.map(({ mediaType, data }) => ({ type: "image", source: { type: "base64", media_type: mediaType, data } })),
      ],
    },
    parent_tool_use_id: null,
    session_id: "",
  }) + "\n";
}

export function claudeImageResult(stdout: string, stderr: string): { ok: boolean; stdout: string; imageInputUnavailable?: boolean } {
  for (const line of stdout.trim().split("\n").reverse()) {
    try {
      const event = JSON.parse(line) as { type?: string; subtype?: string; is_error?: boolean; result?: string; errors?: string[] } | null;
      if (event?.type !== "result") continue;
      if (event.subtype === "success" && !event.is_error && typeof event.result === "string") {
        return { ok: true, stdout: event.result };
      }
      const errorText = typeof event.result === "string" ? event.result : "";
      stderr += "\n" + errorText + "\n" + (Array.isArray(event.errors) ? event.errors.join("\n") : "");
      break;
    } catch {
      // Non-JSON notices from wrappers are not result events.
    }
  }
  const unsupported = /unknown option[^\n]*(?:--input-format|--output-format|--no-session-persistence)|(?:image input|vision)[^\n]*(?:unsupported|not supported)|(?:does not|doesn't) support (?:image|vision)/i;
  return { ok: false, stdout: "", ...(unsupported.test(stderr) ? { imageInputUnavailable: true } : {}) };
}
