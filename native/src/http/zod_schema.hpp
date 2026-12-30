// Domain: http-interface
// zod v3 の型の組み立ての写し (TS 版の口の入力の検査を、同じ文言・同じ形で行うため。計画の決定 52)。
// 組み立てた型で値を検査すると、通った値 (知らない鍵を落とし、trim・既定を当てたもの) か、ZodError と同じ issues を返す。
// 断るときの本文は TS 版の口ごとに 2 通りある: `error.message` (issues の JSON、2 字下げ) と `error.flatten()`。
// 写したのは TS 版の口が使う分だけ。使っていない型や検査を黙って通さないよう、無いものは足してから使う。
#pragma once
#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace concordia::http::zod {

using lapilli::json::Json;

struct Outcome {
	std::optional<Json> value;	//通ったときの値
	std::vector<Json> issues;	//ZodIssue (鍵の順も同じ)
	[[nodiscard]] bool ok() const { return issues.empty() && value.has_value(); }
	//ZodError の message
	[[nodiscard]] std::string message() const;
	//{ formErrors, fieldErrors }
	[[nodiscard]] Json flatten() const;
	//400 {"error": <message>}
	[[nodiscard]] lapilli::http::ServerResponse message_response() const;
	//400 {"error": "invalid_body", "detail": <flatten>}
	[[nodiscard]] lapilli::http::ServerResponse invalid_body_response() const;
};

namespace detail {

enum class Status { Valid, Dirty, Aborted };

struct Context {
	std::vector<Json> issues;
};

//data が無い (undefined) は nullptr。value が無いのは undefined を通したとき
struct Parsed {
	Status status = Status::Valid;
	std::optional<Json> value;
};

using ParseFn = std::function<Parsed(const Json* data, const Json& path, Context& ctx)>;

} // namespace detail

class Type {
public:
	explicit Type(detail::ParseFn parse) : parse_(std::make_shared<const detail::ParseFn>(std::move(parse))) {}

	//data が nullptr なら undefined
	[[nodiscard]] Outcome parse(const Json* data) const;
	[[nodiscard]] Outcome parse(const Json& data) const { return parse(&data); }

	[[nodiscard]] Type optional() const;
	[[nodiscard]] Type nullable() const;
	[[nodiscard]] Type default_value(Json value) const;
	//check が false なら { code: "custom", message }。path を渡すと issue の path の後ろに足す
	[[nodiscard]] Type refine(std::function<bool(const Json& value)> check, std::string message, std::vector<std::string> path = {}) const;
	[[nodiscard]] Type transform(std::function<Json(const Json& value)> map) const;

	[[nodiscard]] detail::Parsed run(const Json* data, const Json& path, detail::Context& ctx) const { return (*parse_)(data, path, ctx); }

private:
	std::shared_ptr<const detail::ParseFn> parse_;
};

class StringType : public Type {
public:
	using Check = std::function<std::optional<Json>(std::string& value)>;	//断るなら issue の data (message を含む)
	StringType() : StringType(std::vector<Check>{}) {}
	[[nodiscard]] StringType trim() const;
	[[nodiscard]] StringType min(std::size_t length, std::optional<std::string> message = std::nullopt) const;
	[[nodiscard]] StringType max(std::size_t length, std::optional<std::string> message = std::nullopt) const;
	[[nodiscard]] StringType length(std::size_t length) const;
	//matches は正規表現の test と同じ判定
	[[nodiscard]] StringType regex(std::function<bool(std::string_view)> matches, std::string message = "Invalid") const;
	[[nodiscard]] StringType url(std::string message = "Invalid url") const;
	[[nodiscard]] StringType uuid() const;
	[[nodiscard]] StringType datetime_offset() const;	//datetime({ offset: true })

private:
	explicit StringType(std::vector<Check> checks);
	[[nodiscard]] StringType with(Check check) const;
	std::vector<Check> checks_;
};

class NumberType : public Type {
public:
	using Check = std::function<std::optional<Json>(double value)>;
	NumberType() : NumberType(std::vector<Check>{}) {}
	[[nodiscard]] NumberType integer() const;
	[[nodiscard]] NumberType min(double value) const { return bound(value, true, true); }
	[[nodiscard]] NumberType max(double value) const { return bound(value, true, false); }
	[[nodiscard]] NumberType positive() const { return bound(0, false, true); }
	[[nodiscard]] NumberType nonnegative() const { return bound(0, true, true); }

private:
	explicit NumberType(std::vector<Check> checks);
	[[nodiscard]] NumberType with(Check check) const;
	[[nodiscard]] NumberType bound(double value, bool inclusive, bool lower) const;
	std::vector<Check> checks_;
};

class ObjectType : public Type {
public:
	using Shape = std::vector<std::pair<std::string, Type>>;
	enum class Unknown { Strip, Strict, Passthrough };
	explicit ObjectType(Shape shape, Unknown unknown = Unknown::Strip);
	[[nodiscard]] ObjectType strict() const { return ObjectType(shape_, Unknown::Strict); }
	[[nodiscard]] ObjectType passthrough() const { return ObjectType(shape_, Unknown::Passthrough); }
	[[nodiscard]] ObjectType extend(const Shape& more) const;

private:
	Shape shape_;
	Unknown unknown_;
};

[[nodiscard]] inline StringType string() { return StringType(); }
[[nodiscard]] inline NumberType number() { return NumberType(); }
[[nodiscard]] Type boolean();
[[nodiscard]] Type unknown();
[[nodiscard]] Type literal(Json value);
[[nodiscard]] Type enumeration(std::vector<std::string> values);
[[nodiscard]] ObjectType object(ObjectType::Shape shape);
[[nodiscard]] Type array(Type item, std::optional<std::size_t> min = std::nullopt, std::optional<std::size_t> max = std::nullopt);
[[nodiscard]] Type record(Type value);
[[nodiscard]] Type any_of(std::vector<Type> options);	//z.union
//z.discriminatedUnion。options は判別の値と型の組
[[nodiscard]] Type discriminated_union(std::string discriminator, std::vector<std::pair<std::string, Type>> options);

} // namespace concordia::http::zod
