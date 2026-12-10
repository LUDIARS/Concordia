export default {
  post(result: boolean, title: string): boolean {
    return result === (title.slice(0, 4) === "[確認]");
  },
};
