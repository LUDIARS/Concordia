// Domain: ana-engine
// @spec ANA-Cc (運営エンジン) の実装の決めごと / 4. 契約の版
#include "ana/wire/envelope.hpp"

#include "ana/contract/cbor.hpp"

namespace concordia::ana::wire {

namespace {

//起点を含めた呼び出し数の上限 (共通 IF 案 §9)
constexpr std::size_t kMaxTraceCalls = 64;

Json to_json(const TraceCall& v) {
	Json out{{"call", v.call}};
	if (v.parent_call) out["parentCall"] = *v.parent_call;
	//契約では error の行に番号が要る。番号が無ければ作らず、非開示の形にする
	if (v.redacted || (v.observed && v.error && !v.code)) {
		out["redacted"] = true;
		out["req"] = {{"operation", "redacted"}};
		out["res"] = {{"observed", v.observed}};
		return out;
	}
	out["from"] = v.from;
	out["to"] = v.to;
	Json req{{"operation", v.operation}};
	if (v.subject) req["subject"] = *v.subject;
	if (v.resource) req["resource"] = *v.resource;
	out["req"] = std::move(req);
	Json res{{"observed", v.observed}};
	if (v.observed) {
		res["kind"] = v.error ? "error" : "response";
		if (v.error) res["code"] = *v.code;
		res["summary"] = v.summary;
		if (v.ref) res["ref"] = *v.ref;
	}
	out["res"] = std::move(res);
	return out;
}

Json to_json(const std::vector<TraceCall>& trace) {
	Json out = Json::array();
	for (const auto& call : trace) out.push_back(to_json(call));
	return out;
}

void read_request_view(const Json& value, const std::string& path, TraceCall& out, ObjectReader& parent) {
	ObjectReader r(value, path, {"operation", "subject", "resource", "purpose"});
	out.operation = r.id("operation");
	if (r.has("subject")) out.subject = r.subject("subject");
	out.resource = r.optional_id("resource");
	(void)r.optional_name("purpose");
	if (r.ok() && out.redacted && (out.operation != "redacted" || out.subject || out.resource || r.has("purpose"))) r.fail_here("非開示の形でない");
	if (!r.ok()) parent.adopt(*r.error());
}

void read_response_view(const Json& value, const std::string& path, TraceCall& out, ObjectReader& parent) {
	ObjectReader r(value, path, {"observed", "kind", "summary", "code", "ref"});
	out.observed = r.boolean("observed");
	if (r.ok() && (out.redacted || !out.observed)) {
		for (const char* key : {"kind", "summary", "code", "ref"}) {
			if (r.has(key)) r.fail(key, "未観測か非開示の行には付けない");
		}
	} else if (r.ok()) {
		out.error = r.one_of("kind", {"response", "error"}) == "error";
		out.summary = r.name("summary");
		out.ref = r.optional_id("ref");
		if (r.has("code") != out.error) r.fail("code", "error のときだけ必須");
		if (const auto code = r.optional_integer("code", 1, 65535)) out.code = static_cast<std::uint16_t>(*code);	//上の範囲で収まる
	}
	if (!r.ok()) parent.adopt(*r.error());
}

Checked<TraceCall> parse_call(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"call", "parentCall", "from", "to", "redacted", "req", "res"});
	TraceCall out;
	out.call = r.id("call");
	out.parent_call = r.optional_id("parentCall");
	if (r.has("redacted")) {
		out.redacted = r.boolean("redacted");
		if (!out.redacted || r.has("from") || r.has("to")) r.fail("redacted", "非開示の形でない");
	} else {
		out.from = r.id("from");
		out.to = r.id("to");
	}
	if (const Json* req = r.member("req")) read_request_view(*req, r.at("req"), out, r);
	if (const Json* res = r.member("res")) read_response_view(*res, r.at("res"), out, r);
	if (!r.ok()) return std::unexpected(*r.error());
	return out;
}

std::string read_chain_state(ObjectReader& reader) {
	return reader.one_of("chainState", {"complete", "in-progress", "unknown", "rejected", "failed", "cancelled", "timed-out"});
}

std::vector<TraceCall> read_trace(ObjectReader& reader) {
	std::vector<TraceCall> out;
	const Json* calls = reader.array("trace", 0, kMaxTraceCalls);
	if (calls == nullptr) return out;
	for (const auto& item : *calls) {
		auto call = parse_call(item, index_path(reader.at("trace"), out.size()));
		if (!call) {
			reader.adopt(call.error());
			return {};
		}
		out.push_back(std::move(*call));
	}
	return out;
}

} // namespace

Checked<Json> decode_map(std::string_view bytes, std::size_t max_bytes) {
	auto value = cbor::decode(bytes, cbor::Limits{.max_bytes = max_bytes});
	if (value && !value->is_object()) return std::unexpected(ContractError{"", "map でない"});
	return value;
}

Checked<std::string> encode_reply(const Replied<Json>& reply) {
	return cbor::encode(Json{{"data", reply.data}, {"chainState", reply.chain_state}, {"trace", to_json(reply.trace)}});
}

Checked<Replied<Json>> decode_reply(std::string_view bytes, std::size_t max_bytes) {
	const auto value = decode_map(bytes, max_bytes);
	if (!value) return std::unexpected(value.error());
	ObjectReader r(*value, "reply", {"data", "chainState", "trace"});
	Replied<Json> out;
	if (const Json* data = r.member("data")) {
		if (data->is_object()) out.data = *data;
		else r.fail("data", "map が要る");
	}
	out.chain_state = read_chain_state(r);
	out.trace = read_trace(r);
	if (!r.ok()) return std::unexpected(*r.error());
	return out;
}

Checked<std::string> encode_diagnostics(const std::vector<TraceCall>& trace) {
	Json out = Json::array();
	if (!trace.empty()) out.push_back(Json{{"chainState", "rejected"}, {"trace", to_json(trace)}});
	return cbor::encode(out);
}

Checked<std::vector<TraceCall>> decode_diagnostics(std::string_view bytes, std::size_t max_bytes) {
	const auto value = cbor::decode(bytes, cbor::Limits{.max_bytes = max_bytes});
	if (!value) return std::unexpected(value.error());
	if (!value->is_array() || value->size() > 1) return std::unexpected(ContractError{"diagnostics", "0 か 1 件の配列が要る"});
	if (value->empty()) return std::vector<TraceCall>{};
	ObjectReader r(value->front(), "diagnostics[0]", {"chainState", "trace"});
	(void)read_chain_state(r);
	auto trace = read_trace(r);
	if (!r.ok()) return std::unexpected(*r.error());
	return trace;
}

} // namespace concordia::ana::wire
