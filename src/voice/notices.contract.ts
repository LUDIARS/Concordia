export default {
  post(result: { cursor: number; notices: Array<{ at: number; request_id: string; kind: string; id: string }> },
    _requests: unknown, _cards: unknown, after: number): boolean {
    const keys = result.notices.map(notice => notice.id);
    return new Set(keys).size === keys.length && result.cursor >= after
      && result.notices.every(notice => notice.at > after && notice.at <= result.cursor);
  },
};
