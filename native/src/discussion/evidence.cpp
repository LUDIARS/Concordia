// Domain: team-discussion-conversation
#include "discussion/evidence.hpp"

#include "shared/unicode.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>
#include <utility>

namespace concordia::discussion {

namespace {

constexpr std::size_t kMaxUrl = 2048;

bool ends_url(char32_t c) { return is_js_space(c) || c == U'<' || c == U'>' || c == U'"' || c == U'`' || c == 0x3001 || c == 0x3002; }

//"http://" か "https://" (大文字小文字は問わない) の後ろの位置
std::optional<std::size_t> after_scheme(const std::u32string& text, std::size_t at) {
	for (const std::u32string_view scheme : {U"https://", U"http://"}) {
		if (at + scheme.size() > text.size()) continue;
		bool same = true;
		for (std::size_t i = 0; i < scheme.size() && same; ++i) {
			const auto c = text[at + i];
			same = (c >= U'A' && c <= U'Z' ? c + 32 : c) == scheme[i];
		}
		if (same) return at + scheme.size();
	}
	return std::nullopt;
}

std::string trimmed_url(std::string text) {
	while (!text.empty() && std::string_view(".,!?;:").find(text.back()) != std::string_view::npos) text.pop_back();
	for (const auto& [open, close] : {std::pair{'(', ')'}, std::pair{'[', ']'}, std::pair{'{', '}'}}) {
		while (!text.empty() && text.back() == close && std::count(text.begin(), text.end(), close) > std::count(text.begin(), text.end(), open)) text.pop_back();
	}
	return text;
}

Json unverified(const char* name, const std::string& label, const std::string& reason) { return Json{{name, label}, {"status", "unverified"}, {"reason", reason}}; }

} // namespace

std::vector<LinkTarget> links_in(const std::string& content) {
	std::vector<std::pair<std::string, LinkTarget>> seen;
	const auto text = shared::to_code_points(content);
	for (std::size_t at = 0; at < text.size();) {
		const auto body = after_scheme(text, at);
		if (!body || *body >= text.size() || ends_url(text[*body])) {
			++at;
			continue;
		}
		auto end = *body;
		while (end < text.size() && !ends_url(text[end])) ++end;
		const auto candidate = trimmed_url(shared::from_code_points(std::u32string_view(text).substr(at, end - at)));
		at = end;
		LinkTarget link;
		if (auto url = lapilli::url::parse(candidate)) {
			url->hash.clear();
			link.url = url->origin() + url->pathname;
			const auto href = url->href();
			if (url->username.empty() && url->password.empty() && lapilli::text::js_length(href) <= kMaxUrl) link.target = href;
		} else {
			//日本語のホスト名は扱えないので、取りに行けない URL として見せる (TS 版は変換して取りに行く)
			const auto host_at = candidate.find("://") + 3;
			const auto host = candidate.substr(host_at, candidate.find_first_of("/?#", host_at) - host_at);
			const bool foreign = std::any_of(host.begin(), host.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; });
			if (!foreign || host.find('@') != std::string::npos) continue;	//壊れた URL は投稿の文にだけ残る
			link.url = candidate.substr(0, candidate.find_first_of("?#"));
		}
		const auto key = link.target.value_or(link.url);
		const auto known = std::find_if(seen.begin(), seen.end(), [&](const auto& s) { return s.first == key; });
		if (known != seen.end()) known->second = std::move(link);
		else seen.emplace_back(key, std::move(link));
	}
	std::vector<LinkTarget> out;
	for (auto& [key, link] : seen) out.push_back(std::move(link));
	return out;
}

std::optional<std::vector<AttachmentMeta>> recorded_attachments(const std::string& json) {
	const auto data = lapilli::json::try_parse(json);
	if (!data || !data->is_array()) return std::nullopt;
	std::vector<AttachmentMeta> out;
	for (const auto& item : *data) {
		const auto* id = member(item, "id");
		const auto* name = member(item, "name");
		const auto* size = member(item, "size");
		const auto* kind = member(item, "kind");
		if (!id || !id->is_string() || !name || !name->is_string() || !size || !size->is_number() || !kind || (*kind != "image" && *kind != "file")) return std::nullopt;
		out.push_back({id->get<std::string>(), name->get<std::string>(), size->get<double>(), *kind == "image"});
	}
	return out;
}

Evidence prepare_evidence(const Scope& scope, const std::vector<StoredPost>& posts, const EvidencePorts& ports, const std::function<bool()>& active) {
	Evidence out;
	int links_left = kMaxLinks;
	int images_left = kMaxImages;
	const auto assert_active = [&] {
		if (!active()) throw std::runtime_error("Discussion ownership lost");
	};
	for (const auto& post : posts) {
		Json links = Json::array();
		for (const auto& [url, target] : links_in(post.content)) {
			LinkRead result;
			if (!target) result.text = "取得に対応していない URL です";
			else if (links_left == 0) result.text = "評価範囲のリンク件数上限を超えました";
			else {
				--links_left;
				assert_active();
				if (auto cached = ports.cached_link(scope.team_id, post.id, *target)) result = std::move(*cached);
				else {
					const auto receipt = ports.read_link(*target);
					assert_active();
					result = ports.save_link(scope.team_id, post.id, *target, receipt);
				}
			}
			links.push_back(result.read ? Json{{"url", url}, {"status", "read"}, {"text", result.text}} : unverified("url", url, result.text));
		}

		Json attachments = Json::array();
		const auto recorded = recorded_attachments(post.attachments_json);
		if (!recorded) attachments.push_back(unverified("name", "添付", "添付の記録を読み取れませんでした"));
		else {
			std::vector<std::string> selected;
			std::map<std::string, std::string> reasons;
			for (const auto& attachment : *recorded) {
				if (!attachment.image) reasons[attachment.id] = "画像以外の添付形式には対応していません";
				else if (!ports.read_images) reasons[attachment.id] = "評価ランナーが画像入力に対応していません";
				else if (attachment.size > static_cast<double>(kMaxImageBytes)) reasons[attachment.id] = "画像入力のサイズ上限を超えました";
				else if (images_left == 0) reasons[attachment.id] = "評価範囲の画像件数上限を超えました";
				else {
					if (std::find(selected.begin(), selected.end(), attachment.id) == selected.end()) selected.push_back(attachment.id);
					--images_left;
				}
			}
			std::map<std::string, ImageRead> found;
			if (!selected.empty()) {
				assert_active();
				found = ports.read_images(scope, post.id, selected);
				assert_active();
			}
			for (const auto& attachment : *recorded) {
				const auto image = found.find(attachment.id);
				if (image != found.end() && std::holds_alternative<thinking::Image>(image->second)) {
					out.images.push_back(std::get<thinking::Image>(image->second));
					attachments.push_back(Json{{"name", attachment.name}, {"status", "image"}, {"image", out.images.size()}});
					continue;
				}
				const auto reason = reasons.find(attachment.id);
				attachments.push_back(unverified("name", attachment.name, reason != reasons.end() ? reason->second
					: image != found.end()											? std::get<std::string>(image->second)
																					: std::string("元の Discord 投稿で画像を確認できませんでした")));
			}
		}
		Json row{{"id", post.id}, {"content", post.content}};
		if (!links.empty()) row["links"] = std::move(links);
		if (!attachments.empty()) row["attachments"] = std::move(attachments);
		out.posts.push_back(std::move(row));
	}
	assert_active();
	return out;
}

} // namespace concordia::discussion
