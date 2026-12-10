import type { goalMessage } from "./policy.js";

export default {
  post(value: ReturnType<typeof goalMessage>, roleId: string, body: string, nonce: string): boolean {
    if (!body.trim() || body.trim().length > 1900 || /<@|@everyone|@here/i.test(body)) return value === null;
    return value !== null && value.content === `<@&${roleId}>\n${body.trim()}`
      && value.allowedMentions.roles.length === 1 && value.allowedMentions.roles[0] === roleId
      && value.allowedMentions.parse.length === 0 && value.allowedMentions.users.length === 0
      && value.allowedMentions.repliedUser === false && value.enforceNonce && value.nonce === nonce;
  },
};
