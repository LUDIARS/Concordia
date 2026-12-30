// discord.js の escapeMarkdown (@discordjs/formatters 0.6.2、Apache-2.0) のうち、既定の設定で通る所だけ。突き合わせの期待値を作るときに ts-loader が discord.js の代わりに入れる。
export function escapeMarkdown(text) {
  return escapeSpoiler(escapeStrikethrough(escapeUnderline(escapeBold(escapeItalic(escapeCodeBlock(escapeInlineCode(escapeEscape(text))))))));
}
function escapeCodeBlock(text) {
  return text.replaceAll("```", "\\`\\`\\`");
}
function escapeInlineCode(text) {
  return text.replaceAll(/(?<=^|[^`])``?(?=[^`]|$)/g, (match) => match.length === 2 ? "\\`\\`" : "\\`");
}
function escapeItalic(text) {
  let idx = 0;
  const newText = text.replaceAll(
    /(?<=^|[^*])(?<!(?<!<)https?:\/\/\S*|<[^\s:]+:\/[^\s>]*)\*([^*]|\*\*|$)/g,
    (_, match) => {
      if (match === "**") return ++idx % 2 ? `\\*${match}` : `${match}\\*`;
      return `\\*${match}`;
    }
  );
  idx = 0;
  return newText.replaceAll(
    /(?<=^|[^_])(?<!<a?:.+|(?<!<)https?:\/\/\S*|<[^\s:]:\/[^\s>]*)_(?!:\d+>)([^_]|__|$)/g,
    (_, match) => {
      if (match === "__") return ++idx % 2 ? `\\_${match}` : `${match}\\_`;
      return `\\_${match}`;
    }
  );
}
function escapeBold(text) {
  let idx = 0;
  return text.replaceAll(/\*\*(\*)?/g, (_, match) => {
    if (match) return ++idx % 2 ? `${match}\\*\\*` : `\\*\\*${match}`;
    return "\\*\\*";
  });
}
function escapeUnderline(text) {
  let idx = 0;
  return text.replaceAll(/(?<!<a?:.+|https?:\/\/\S+)__(_)?(?!:\d+>)/g, (_, match) => {
    if (match) return ++idx % 2 ? `${match}\\_\\_` : `\\_\\_${match}`;
    return "\\_\\_";
  });
}
function escapeStrikethrough(text) {
  return text.replaceAll("~~", "\\~\\~");
}
function escapeSpoiler(text) {
  return text.replaceAll("||", "\\|\\|");
}
function escapeEscape(text) {
  return text.replaceAll("\\", "\\\\");
}
