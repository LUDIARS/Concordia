// Domain: line-webhook-relay
// トークごとの紐付け (TS 版 src/line-webhook/talk-links.ts の写し。spec/feature/line-webhook-relay.md §トークごとの紐付け)。
// どのトーク (group / room / user) にどのサービスがつながっているか、そのうち「ふだんの相手」は誰か。
// 「つなぐ」の応答で linked が返ったときに足し、unlinked / ボットの退出で消す。
// 置き場所は TS 版と同じ表 line_talk_links (migration 144 と同じ形)。無ければ同じ形で作り、あれば要る列を確かめる
// (入れ替えの後も TS 版の紐付けをそのまま読める)。時刻はミリ秒 (TS 版 Date.now())。テスト向けにメモリ版も持つ。
#pragma once
#include "line_webhook/routing.hpp"

#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::line_webhook {

class TalkLinksSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

struct TalkLinkRow {
	std::int64_t id = 0;
	std::string channel;
	std::string talk_id;
	std::string service;
	bool is_default = false;
	std::int64_t linked_at = 0;
	bool operator==(const TalkLinkRow&) const = default;
};

class TalkLinkStore {
public:
	virtual ~TalkLinkStore() = default;
	//チャネル・トーク・つないだ時刻・id の順
	virtual std::vector<TalkLinkRow> list() = 0;
	//つないだ時刻・id の順
	virtual std::vector<TalkLink> for_talk(const std::string& channel, const std::string& talk_id) = 0;
	//紐付けを足す (既にあれば何もしない)。そのトークにふだんの相手が無ければ、これをふだんの相手にする
	virtual void link(const std::string& channel, const std::string& talk_id, const std::string& service, std::int64_t now) = 0;
	virtual void unlink(const std::string& channel, const std::string& talk_id, const std::string& service) = 0;
	virtual void clear_talk(const std::string& channel, const std::string& talk_id) = 0;
	//id の紐付けをそのトークのふだんの相手にする。無ければ false
	virtual bool set_default(std::int64_t id) = 0;
	virtual bool remove(std::int64_t id) = 0;
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class SqliteTalkLinkStore final : public TalkLinkStore {
public:
	//表が無ければ作り、あれば列を確かめる (足りなければ TalkLinksSchemaError)
	explicit SqliteTalkLinkStore(lapilli::sqlite::Database db);
	std::vector<TalkLinkRow> list() override;
	std::vector<TalkLink> for_talk(const std::string& channel, const std::string& talk_id) override;
	void link(const std::string& channel, const std::string& talk_id, const std::string& service, std::int64_t now) override;
	void unlink(const std::string& channel, const std::string& talk_id, const std::string& service) override;
	void clear_talk(const std::string& channel, const std::string& talk_id) override;
	bool set_default(std::int64_t id) override;
	bool remove(std::int64_t id) override;

private:
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class MemoryTalkLinkStore final : public TalkLinkStore {
public:
	std::vector<TalkLinkRow> list() override;
	std::vector<TalkLink> for_talk(const std::string& channel, const std::string& talk_id) override;
	void link(const std::string& channel, const std::string& talk_id, const std::string& service, std::int64_t now) override;
	void unlink(const std::string& channel, const std::string& talk_id, const std::string& service) override;
	void clear_talk(const std::string& channel, const std::string& talk_id) override;
	bool set_default(std::int64_t id) override;
	bool remove(std::int64_t id) override;

private:
	std::mutex mutex_;
	std::vector<TalkLinkRow> rows_;
	std::int64_t next_id_ = 1;
};

} // namespace concordia::line_webhook
