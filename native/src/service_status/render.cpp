// Domain: service-status
#include "service_status/render.hpp"

#include <lapilli/text.hpp>

namespace concordia::service_status {

std::string safe_status_name(const std::string& name) {
	std::u16string units = lapilli::text::to_utf16(name);
	for (auto& unit : units) {
		const char16_t c = unit;
		const bool control = c <= 0x1f || (c >= 0x7f && c <= 0x9f);
		const bool bidi = (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
		const bool markup = c == u'`' || c == u'*' || c == u'_' || c == u'~' || c == u'|' || c == u'<' || c == u'>' || c == u'@' ||
			c == u'[' || c == u']' || c == u'(' || c == u')' || c == u'\\';
		if (control || bidi || markup) unit = u' ';
	}
	return lapilli::text::js_slice(lapilli::text::to_utf8(units), 0, 180);
}

std::vector<std::string> status_pages(const std::optional<StatusProjection>& projection) {
	std::vector<std::string> lines{"## サービス稼働"};
	if (!projection) {
		lines.emplace_back("監視情報を取得できません。以前の稼働状態は未確認です。");
	} else {
		lines.push_back("稼働中: " + std::to_string(projection->running.size()) + " サービス");
		for (const auto& site : projection->sites) {
			std::string head = "\n**" + safe_status_name(site.name) + "**";
			if (!site.connected) head += "（接続断）";
			else if (site.stale) head += "（観測が古い/未取得）";
			lines.push_back(std::move(head));
			bool any = false;
			for (const auto& service : projection->running) {
				if (service.site_id != site.id) continue;
				any = true;
				lines.push_back("- " + safe_status_name(service.name) + " (" + safe_status_name(service.code) + ")");
			}
			if (!any) lines.emplace_back("- 確認できる稼働サービスなし");
		}
		if (projection->sites.empty()) lines.emplace_back("公開対象の拠点・サービスが設定されていません。");
	}
	std::vector<std::string> pages;
	std::string page;
	for (const auto& line : lines) {
		if (lapilli::text::js_length(page) + lapilli::text::js_length(line) + 1 > kStatusPageMaxLength) {
			pages.push_back(page);
			page = "## サービス稼働（続き）";
		}
		if (!page.empty()) page += "\n";
		page += line;
	}
	if (!page.empty()) pages.push_back(page);
	return pages;
}

} // namespace concordia::service_status
