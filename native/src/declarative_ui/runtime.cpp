// Domain: declarative-ui
#include "declarative_ui/runtime.hpp"

#include <utility>

namespace concordia::declarative_ui {

Runtime::Runtime(Service::Options options) : site_(std::move(options)), lane_(4, 64) {}
Runtime::~Runtime() { stop(); }

void Runtime::stop() { lane_.stop(); }

lapilli::http::Handler Runtime::wrap(const http::Access& access, lapilli::http::Handler next) {
	//入口で Cernere に、元の口で外のサービスに問い合わせて待つので、受ける糸では答えない
	return http::divert(
		[this, &access](const lapilli::http::ServerRequest& request) {
			return http::answer(access, [this](const lapilli::http::ServerRequest& r, const http::RequestContext& context) { return site_.handle(r, context); }, request);
		},
		[](const lapilli::http::ServerRequest& request) { return Site::owns(request.path); }, lane_, std::move(next));
}

} // namespace concordia::declarative_ui
