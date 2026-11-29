interface Role {
  id: string;
  name: string;
  managed: boolean;
  permissions: bigint;
  mentionable: boolean;
  hoist: boolean;
}

export default {
  post(result: { roleId?: string; error?: string }, roleName: string, allowed: readonly string[], roles: readonly Role[]): boolean {
    const matches = roles.filter(role => role.name === roleName);
    if (!allowed.includes(roleName)) return result.error === "role_not_configured";
    if (!matches.length) return result.error === "role_not_found";
    if (matches.length !== 1) return result.error === "role_name_ambiguous";
    const role = matches[0];
    return !role.managed && role.permissions === 0n && !role.mentionable && !role.hoist
      ? result.roleId === role.id
      : result.error === "unsafe_role";
  },
};
