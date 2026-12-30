// Domain: chat-platforms
// @spec Reaction Workflow — リアクション駆動の処理ディスパッチ / 1. 絵文字 → スキル 写像
// リアクション操作の語彙。説明は vocabulary.hpp。
#include "reactions/vocabulary.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::reactions {

namespace {

constexpr std::string_view kPowershell = "powershell-run";

bool any_same(std::string_view emoji, std::initializer_list<std::string_view> candidates) {
	const auto key = normalize_emoji(emoji);
	return std::any_of(candidates.begin(), candidates.end(), [&key](std::string_view candidate) { return candidate == key; });
}

} // namespace

const std::vector<Action>& actions() {
	static const std::vector<Action> kActions = {
		{"context", {"🧠"}, "コンテキスト残量",
			"対象セッションのコンテキスト占有と残量をその場で再推定してスレッドへ返す。",
			"Concordia read model (LLM を起動しない)"},
		{"ok", {"👍", "🆗"}, "OK (良い)",
			"リアクションを付けた人が『良い』と返信したのと同じように、対象セッションへ返答を渡す (どの発言への返答かを添える)。予約語のため付け替え不可。",
			"active セッションへ inject のみ (非 active は送らず理由を返す)"},
		{"ng", {"👎", "🆖"}, "NG",
			"リアクションを付けた人が『NG』と返信したのと同じように、対象セッションへ返答を渡す (どの発言への返答かを添える)。予約語のため付け替え不可。",
			"active セッションへ inject のみ (非 active は送らず理由を返す)"},
		{"powershell-run", {"👈", "🙏"}, "PowerShell 実行",
			"付けた先の本文のコードブロックを Cc のホストの Windows PowerShell で実行し、結果を返信する。コードブロックが無ければ実行しない。予約のため付け替え不可。",
			"本社 Discord の指定された実行者のみ (機密を扱うコマンドはブロック・監査ログに記録)"},
		{"start-impl", {"🏗️", "🏗"}, "実装着手",
			"投稿内容 (直前の提案 / 計画) を『そのまま実装に着手せよ』という指示に変換して渡す。",
			"active セッションへ inject / 非active は headless (当該リポ)"},
		{"enumerate-remaining", {}, "残作業の洗い出し",
			"投稿内容を起点に『今やり残している残作業を洗い出して報告せよ』に変換して渡す。",
			"active へ inject / 非active は headless sonnet (当該リポ)"},
		{"memoria-remaining", {"🫶", "😴", "✨"}, "残作業を Memoria に記録 (memoria-record)",
			"投稿内容 (残作業の洗い出し結果) を『既存タスクと重複チェックした上で Memoria に登録せよ (memoria-record)』に変換して渡す。",
			"headless sonnet (Memoria)"},
		{"status-check", {"📲", "🆙", "👆"}, "状況確認",
			"投稿内容を起点に『今の作業状況 (進捗 / ブロック / 次の一手) を報告せよ』に変換して渡す。",
			"active へ inject / 非active は headless sonnet (当該リポ)"},
		{"repo-memory-good", {"😄", "😀", "😃", "😊", "🙂", "😁"}, "良い動きをリポ作業メモリに記録",
			"投稿内容を『このリポの作業メモリに“うまくいったパターン”として記録せよ』に変換して渡す。",
			"headless haiku (当該リポ)"},
		{"memoria-note", {"👀", "👁️", "👁", "📓", "✏️", "✏"}, "Memoria にメモ",
			"投稿内容を『要点を Memoria にメモとして記録せよ』に変換して渡す。",
			"headless haiku (Memoria)"},
		{"memoria-task", {"📝", "🗒️", "🗒", "✅", "☑️", "✔️", "✔"}, "Memoria にタスク登録",
			"投稿内容を『タスク (名前 / 完了条件 / 対象リポ) を確定して Memoria に登録せよ』に変換して渡す。",
			"headless sonnet (Memoria)"},
		{"repo-memory-bad", {"😡", "💢", "👿", "😠"}, "作業中断 + 反省",
			"投稿内容を『今の作業を直ちに中断して反省せよ。 記録は後続の 👍 が来た時だけ』に変換して渡す。",
			"active へ inject / 非active は headless haiku (反省のみ)"},
		{"defer-impl", {"⏭️", "⏭", "📤", "🗂️", "🗂"}, "実装タスクを別セッションへ委ねる",
			"投稿内容を『実装タスクを抽出して Memoria に登録し、別セッション対応としてマークせよ』に変換して渡す。",
			"headless sonnet (Memoria)"},
		{"force-enter", {"🙄"}, "Enter 強制送信 (Lictor 救済)",
			"投稿内容を変換せず、 対象 session に CR を inject して送信を強制する (Lictor が Enter を取りこぼした時の救済)。",
			"active セッションへ inject のみ (非 active はスキップ)"},
		{"delegate-task", {"🤝", "🫱", "🫱🏻", "🫱🏼", "🫱🏽", "🫱🏾", "🫱🏿"}, "タスク委託実行",
			"投稿内容を『Haiku でタスク判定 → タスクあり = 最適な delegation template を選んで invoke、なし = スキップ』に変換して渡す。",
			"active へ inject (委託+監視) / 非active は headless haiku (委託のみ)"},
		{"channel-rename", {"🔹", "📎"}, "チャンネルリネーム",
			"このメッセージ本文をセッションチャンネルの名前 (slug 化) に反映する。初回リポ選択後の手動リネーム手段。",
			"API (Concordia /sessions/:id/title 直接呼び出し)"},
		{"reschedule-non-goal", {"📅", "🗓️", "🗓"}, "当月目標外タスクの期日延期",
			"Memoria の未完了タスクのうち当月目標に関連しないものの期日を来週 (+7日) に延期する。",
			"headless sonnet (Memoria)"},
		{"run-goal-tasks", {"🎯"}, "当月目標タスクを実行",
			"投稿内容を起点に、当月目標に関連する Memoria タスクのうち AI が実行可能なものを実行する。",
			"active へ inject / 非active は headless sonnet (当該リポ)"},
		{"handoff-document", {"👋"}, "次セッションへの引継ぎ資料作成",
			"投稿内容と現在の作業文脈から『次セッションへの引継ぎ資料 (現状 / 残作業 / 次の一手 / 注意点 / 関連ブランチ・PR・ファイル) を作成し session-logs に保存せよ』に変換して渡す。",
			"active へ inject / 非active は headless sonnet (当該リポ)"},
		{"resume-work", {"▶️", "▶", "⏩", "⏯️", "⏯"}, "作業を続ける",
			"投稿内容 (直近の作業 / 中断点) を起点に『中断していた作業の続きを再開せよ』に変換して渡す。",
			"active へ inject / 非active は headless sonnet (当該リポ、 git 痕跡 + session-logs から文脈復元)"},
		{"submit-pr", {"📮", "📬"}, "PR を提出する",
			"対象セッションの作業ブランチを Revisor の local PR として提出する (POST /v1/prs/local と同じ実体)。 提出しなかった場合も理由を返す。",
			"API (Concordia の local PR 提出をそのまま呼ぶ)"},
		{"list-local-prs", {"📋"}, "Revisor local PR 一覧",
			"Revisor local PR (LUDIARS で「PR」と言えば原則こちら) の一覧を表示する。 セッションチャンネルならそのリポジトリに絞る。 GitHub PR のキューは /prs で別系統。",
			"API (Concordia の Revisor 読み取り口をそのまま呼ぶ、読み取り専用)"},
		{"merge-pr", {"🔀", "🚀"}, "PR をマージする",
			"対象セッションが提出した open な Revisor local PR を、 押した人の権限 (merge_pr) で確認した上でマージする。 local PR が無いときだけ『当該リポの open PR を squash merge せよ』という GitHub 経路の指示に変換して渡す。",
			"API (Revisor local PR マージ) / local PR が無ければ active へ inject・非active は headless sonnet"},
		{"sync-project-main-after-merge", {"🔄", "🔃"}, "対応マージ後に main 最新化",
			"投稿内容の『対応マージ後、<project>をmain最新にする』から project code を抽出し、対応 PR がマージ済みであることを確認して対象プロジェクトを main 最新へ ff 同期する。",
			"headless sonnet (workspace root)"},
		{"add-as-workflow", {"🛠️", "🛠"}, "カスタムワークフロー登録",
			"投稿内容 (1行目=絵文字、2行目=ラベル、3行目以降=プロンプト) をカスタムワークフローとして JSON に登録する。",
			"headless haiku (Ars workspace)"},
		{"domain-report", {"📑"}, "ドメイン情報を投稿",
			"対象プロジェクトのコアドメイン / 層ごとのプログラムドメイン / 層違反を Anatomia から取り、リストとして 1 投稿にまとめて返す。",
			"headless sonnet (スキル domain-review --report-only、cwd = 当該リポ)"},
		{"domain-review", {"🪬"}, "ドメインレビュー開始",
			"UX とコアドメインの対話レビューを開始する (説明文 / 境界 / UX 直結のレビュー観点を 1 件ずつ問う)。",
			"active へ inject / 非active は headless opus (スキル domain-review)。project_codes.domain_review が OFF なら実行しない"},
	};
	return kActions;
}

Json Action::help() const { return Json{{"label", label}, {"summary", summary}, {"mode", mode}}; }

const Action* find_action(std::string_view name) {
	const auto it = std::find_if(actions().begin(), actions().end(), [name](const Action& action) { return action.name == name; });
	return it == actions().end() ? nullptr : &*it;
}

std::string action_names() {
	std::string out;
	for (const auto& action : actions()) out += (out.empty() ? "" : ", ") + std::string(action.name);
	return out;
}

std::string normalize_emoji(std::string_view emoji) {
	auto units = lapilli::text::to_utf16(lapilli::text::js_trim(emoji));
	std::u16string out;
	for (std::size_t at = 0; at < units.size(); ++at) {
		const auto unit = units[at];
		if (unit == 0xFE0E || unit == 0xFE0F) continue;
		//肌色 (U+1F3FB〜U+1F3FF)
		if (unit == 0xD83C && at + 1 < units.size() && units[at + 1] >= 0xDFFB && units[at + 1] <= 0xDFFF) {
			++at;
			continue;
		}
		out += unit;
	}
	return lapilli::text::to_utf8(out);
}

bool is_reserved_non_action(std::string_view emoji) { return any_same(emoji, {"👌"}); }
bool is_knowledge_emoji(std::string_view emoji) { return any_same(emoji, {"📚"}); }
bool is_powershell_emoji(std::string_view emoji) { return any_same(emoji, {"👈", "🙏"}); }

std::optional<std::string> reserved_answer(std::string_view emoji) {
	if (any_same(emoji, {"👍", "🆗"})) return "ok";
	if (any_same(emoji, {"👎", "🆖"})) return "ng";
	return std::nullopt;
}

Json default_emoji_map() {
	Json out = Json::object();
	for (const auto& action : actions()) {
		for (const auto emoji : action.emoji) out[std::string(emoji)] = action.name;
	}
	return out;
}

std::optional<std::string> classify(std::string_view raw, const Json& overrides) {
	const auto emoji = lapilli::text::js_trim(raw);
	if (is_reserved_non_action(emoji) || is_knowledge_emoji(emoji)) return std::nullopt;
	if (auto answer = reserved_answer(emoji)) return answer;
	if (is_powershell_emoji(emoji)) return std::string(kPowershell);
	if (overrides.is_object()) {
		//PowerShell の実行は予約の絵文字からしか起こせない。上書きで増やした指定は見ない
		if (const auto it = overrides.find(emoji); it != overrides.end() && it->is_string() && *it != Json(kPowershell)) return it->get<std::string>();
	}
	for (const auto& action : actions()) {
		if (std::find(action.emoji.begin(), action.emoji.end(), emoji) != action.emoji.end()) return std::string(action.name);
	}
	return std::nullopt;
}

} // namespace concordia::reactions
