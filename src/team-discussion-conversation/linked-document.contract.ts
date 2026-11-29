export default {
  post(result: string, html: string): boolean {
    if (html === "<nav>Navigation</nav><main><p>Minutes</p></main><footer>Footer</footer>") {
      return result === "Minutes";
    }
    return typeof result === "string";
  },
  postThrow(error: unknown): boolean {
    return error instanceof Error && [
      "認証または共有権限が必要です",
      "共有ページから文書を確認できません。認証や共有権限が必要な場合があります",
      "サイトのアクセス確認画面が表示されました",
    ].includes(error.message);
  },
};
