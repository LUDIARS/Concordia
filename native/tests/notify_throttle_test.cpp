// Domain: service-hub
#include "hub/notify_throttle.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::hub;

LAPILLI_TEST("1 サービスあたり 10 秒に 1 回まで") {
	NotifyThrottle throttle({"actio", "revisor"});
	LAPILLI_CHECK(throttle.offer("actio", 1'000) == NotifyDecision::accepted);
	LAPILLI_CHECK(throttle.offer("actio", 10'999) == NotifyDecision::throttled);
	LAPILLI_CHECK(throttle.offer("revisor", 10'999) == NotifyDecision::accepted);
	LAPILLI_CHECK(throttle.offer("actio", 11'000) == NotifyDecision::accepted);
}

LAPILLI_TEST("設定にないサービスの合図は受けない") {
	NotifyThrottle throttle({"actio"});
	LAPILLI_CHECK(throttle.offer("unknown", 0) == NotifyDecision::unknown_service);
}

LAPILLI_TEST("間引かれた合図は時刻を進めない") {
	NotifyThrottle throttle({"actio"});
	throttle.offer("actio", 0);
	throttle.offer("actio", 9'000);
	LAPILLI_CHECK(throttle.offer("actio", 10'000) == NotifyDecision::accepted);
}
