export default {
  post(result: boolean, runtimeGuildId: string, interactionGuildId: string | null, manageRoles: boolean): boolean {
    return result === (runtimeGuildId === interactionGuildId && manageRoles);
  },
};
