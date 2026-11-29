/** Offsets for the lightweight extraction rules used on fetched HTML. */
interface HtmlSection {
  start: number;
  contentStart: number;
  contentEnd: number;
  end: number;
}

/** Find the first complete section. Each fixed tag name costs at most one pass. */
export function findHtmlSection(
  html: string,
  tags: readonly string[],
  { lastClose = false, legacyPrefix = false } = {},
): HtmlSection | undefined {
  let first: HtmlSection | undefined;
  for (const tag of tags) {
    const opening = new RegExp("<" + tag + (legacyPrefix ? "" : "\\b"), "i").exec(html);
    if (!opening || (first && first.start < opening.index)) continue;
    const openEnd = html.indexOf(">", opening.index + opening[0].length);
    if (openEnd < 0) continue;
    const closing = new RegExp("</" + tag + ">", "gi");
    closing.lastIndex = openEnd + 1;
    let close = closing.exec(html);
    if (!close) continue;
    if (lastClose) {
      for (let next = closing.exec(html); next; next = closing.exec(html)) close = next;
    }
    first = { start: opening.index, contentStart: openEnd + 1, contentEnd: close.index, end: close.index + close[0].length };
  }
  return first;
}

/** Drop complete sections in source order. Closing searches advance independently per tag. */
export function removeHtmlSections(html: string, openings: RegExp): string {
  const closings = new Map<string, { pattern: RegExp; index: number }>();
  const parts: string[] = [];
  let offset = 0;
  for (let open = openings.exec(html); open; open = openings.exec(html)) {
    const tag = open[1]?.toLowerCase() ?? "";
    let close = closings.get(tag);
    if (!close) {
      close = { pattern: new RegExp(tag ? "</" + tag + ">" : "-->", "gi"), index: -1 };
      closings.set(tag, close);
    }
    if (close.index < openings.lastIndex) {
      close.pattern.lastIndex = openings.lastIndex;
      close.index = close.pattern.exec(html)?.index ?? Infinity;
    }
    if (!Number.isFinite(close.index)) continue;
    parts.push(html.slice(offset, open.index));
    offset = close.index + (tag ? tag.length + 3 : 3);
    openings.lastIndex = offset;
  }
  parts.push(html.slice(offset));
  return parts.join("");
}

/** Scan nonoverlapping opening-tag spans, including a final truncated tag. */
export function* htmlOpeningTags(html: string, tag: "a" | "input"): Iterable<{ start: number; end: number }> {
  const opening = new RegExp("<" + tag + "\\b", "gi");
  for (let match = opening.exec(html); match; match = opening.exec(html)) {
    const end = html.indexOf(">", opening.lastIndex);
    if (end < 0) {
      yield { start: match.index, end: html.length };
      return;
    }
    yield { start: match.index, end };
    opening.lastIndex = end + 1;
  }
}

/** Keep the original first-angle-bracket stripping and leave a truncated tail intact. */
export function stripHtmlTags(html: string): string {
  const parts: string[] = [];
  let offset = 0;
  while (offset < html.length) {
    const start = html.indexOf("<", offset);
    if (start < 0) break;
    const end = html.indexOf(">", start + 1);
    if (end < 0) break;
    parts.push(html.slice(offset, end === start + 1 ? end + 1 : start));
    offset = end + 1;
  }
  parts.push(html.slice(offset));
  return parts.join("");
}
