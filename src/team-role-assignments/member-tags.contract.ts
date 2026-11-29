function normalized(value: string): string {
  return Array.from(value.normalize("NFKC").toLowerCase())
    .filter(character => !/^[\p{White_Space}\p{Dash_Punctuation}_・·\uFEFF]$/u.test(character))
    .join("");
}

export default {
  post(
    result: string,
    member: { nickname?: string | null; globalName?: string | null; username: string },
    tags: Readonly<Record<string, readonly string[]>>,
    roleName: string,
  ): boolean {
    const displayName = normalized(member.nickname ?? member.globalName ?? member.username);
    const roles = Object.keys(tags).filter(role => tags[role].some(tag => {
      const marker = normalized(tag);
      return marker.length > 0 && displayName.includes(marker);
    }));
    if (!roles.includes(roleName)) return result === "unmatched";
    return result === (roles.length === 1 ? "matched" : "ambiguous");
  },
};
