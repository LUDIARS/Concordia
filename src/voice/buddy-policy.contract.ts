export default {
  post(result: { action: string; say: string; request?: { body: string } } | null, output: string): boolean {
    if (result === null) return true;
    const parsed = JSON.parse(output);
    return parsed.action === result.action && Array.from(result.say).length <= 120
      && (result.action !== "propose_request" || Boolean(result.request?.body.trim()));
  },
};
