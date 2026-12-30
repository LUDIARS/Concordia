// Domain: runtime-orchestration
#include "app/sharing_runtime.hpp"

#include "dictionary/inject_editor.hpp"
#include "dictionary/sharing.hpp"
#include "dictionary/use_cases.hpp"

#include <iostream>

namespace concordia::app {

std::unique_ptr<org::Store> open_sharing_store(lapilli::sqlite::Database db) {
	dictionary::ensure_inject_schema(db);
	dictionary::ensure_use_case_schema(db);
	dictionary::ensure_sharing_schema(db);
	return std::make_unique<org::Store>(std::move(db), dictionary::sharing_integer_columns());
}

void connect_sharing(http::RouteDeps& deps, org::Store* store, const std::string& base_url) {
	auto& out = deps.sharing;
	out.org_mode = deps.org.org_mode;
	out.write_enabled = deps.org.write_enabled;
	out.store = store;
	out.clock = deps.org.clock;
	out.sites = deps.nexus.sites;
	out.base_url = base_url;
	if (const auto* codes = deps.project_codes.repo) {
		out.projects = [codes] {
			std::vector<std::pair<std::string, std::string>> list;
			for (const auto& row : codes->list()) list.emplace_back(row.code, row.project);
			return list;
		};
	}
	//初めに 1 度、今の中身を版にしておく (書く旗が切なら版は足さない)
	if (!store || !out.write_enabled) return;
	try {
		dictionary::sync_shared(*store, {out.clock.now_ms(), "sync", {}});
	} catch (const std::exception& error) {
		//配る版を作れなくても、他の口は動かす (次に一覧を読むときにもう一度試す)
		std::cerr << "concordia: organization dictionary: " << error.what() << "\n";
	}
}

} // namespace concordia::app
