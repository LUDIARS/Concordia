// Domain: control-cards
// 調和の宣言 (monad/harmony/*.harmony.json) を検査し、直につないだ C++ を書き出す。組み立ての時に動く。
//   concordia_harmony_gen <宣言> <出す .hpp>
// 断る物: 知らない項目、無い名前、渡す前の値、2 人が持つ値、持ち主でない MONAD の値を書く端、先に計算する物に混ざった端。型の食い違いは、出した C++ の static_assert が落とす。
// 実行時に宣言を読まないので、つなぐ手間は関数の呼び出しだけになる。
#include <lapilli/json.hpp>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using lapilli::Json;

struct Wrong : std::runtime_error {
	using std::runtime_error::runtime_error;
};
[[noreturn]] void stop(const std::string& where, const std::string& what) { throw Wrong(where + ": " + what); }

void only(const Json& one, const std::set<std::string>& names, const std::string& where) {
	if (!one.is_object()) stop(where, "組にする");
	for (const auto& [name, value] : one.items()) {
		if (!names.contains(name)) stop(where, "知らない項目 " + name);
	}
}
std::string text(const Json& one, const char* name, const std::string& where) {
	if (!one.contains(name) || !one.at(name).is_string()) stop(where, std::string(name) + " が無い");
	return one.at(name).get<std::string>();
}
std::vector<std::string> texts(const Json& one, const char* name) { return one.contains(name) ? one.at(name).get<std::vector<std::string>>() : std::vector<std::string>(); }

struct Call {
	std::string name;	//C++ での呼び方 (find_due、edges.read)
	std::vector<std::string> in;
	std::string out;	//型。無ければ空
	bool maybe = false;	//無い時がある
	bool edge = false;
	std::string owner;	//行動の持ち主
	std::string writes;	//端が書く表
};

//渡せる値。型と、作った MONAD (端が作った物は空)
struct Value {
	std::string type;
	std::string maker;
	bool held = false;	//std::optional のまま持っているか (読む時に * が要る)
};
using Values = std::map<std::string, Value>;

class Harmony {
public:
	explicit Harmony(const Json& root) : root_(root) {
		only(root, {"format", "name", "about", "include", "namespace", "monads", "edges", "flow", "ahead", "guess", "board"}, "全体");
		if (text(root, "format", "全体") != "ludiars-harmony/1") stop("全体", "format は ludiars-harmony/1");
		name_ = text(root, "name", "全体");
		for (const auto& [monad, one] : root.at("monads").items()) read_monad(monad, one);
		if (root.contains("edges")) for (const auto& [edge, one] : root.at("edges").items()) read_edge(edge, one);
	}

	std::string generate() {
		std::ostringstream out;
		out << "// " << name_ << ".harmony.json から concordia_harmony_gen が作る。手で直さない\n#pragma once\n";
		for (const auto& file : texts(root_, "include")) out << "#include \"" << file << "\"\n";
		out << "\n#include <optional>\n#include <string>\n#include <type_traits>\n#include <utility>\n#include <vector>\n\nnamespace " << text(root_, "namespace", "全体") << " {\n\n";
		for (const auto& [id, call] : calls_) {
			if (call.edge) continue;
			out << "static_assert(std::is_same_v<decltype(&" << call.name << "), " << type_of(call) << " (*)(";
			for (std::size_t i = 0; i < call.in.size(); ++i) out << (i ? ", " : "") << "const " << call.in[i] << "&";
			out << ")>, \"" << id << " の形が、宣言と違う\");\n";
		}
		if (root_.contains("flow")) write_flow(out);
		if (root_.contains("ahead")) write_ahead(out);
		if (root_.contains("guess")) write_guess(out);
		if (root_.contains("board")) write_board(out);
		out << "\n}\n";
		return out.str();
	}

private:
	static Call read_call(const Json& one, const std::string& where) {
		Call call;
		call.in = texts(one, "in");
		call.out = one.value("out", std::string());
		if (call.out.ends_with("?")) {
			call.maybe = true;
			call.out.pop_back();
		}
		if (call.maybe && call.out.empty()) stop(where, "out の型が無い");
		return call;
	}
	static std::string type_of(const Call& call) { return call.out.empty() ? "void" : call.maybe ? "std::optional<" + call.out + ">" : call.out; }

	void read_monad(const std::string& monad, const Json& one) {
		const auto where = "monads." + monad;
		only(one, {"about", "owns", "sees", "acts"}, where);
		for (const auto& own : texts(one, "owns")) {
			if (const auto [at, fresh] = owner_.emplace(own, monad); !fresh) stop(where, own + " は、もう " + at->second + " が持っている。値の書き手は 1 人だけにする");
		}
		for (const auto& seen : texts(one, "sees")) {
			if (owner_.contains(seen) && owner_.at(seen) == monad) stop(where, seen + " は自分の値なので、sees に書かない");
		}
		if (!one.contains("acts")) stop(where, "acts が無い");
		for (const auto& [act, body] : one.at("acts").items()) {
			only(body, {"in", "out"}, where + "." + act);
			auto call = read_call(body, where + "." + act);
			if (call.out.empty()) stop(where + "." + act, "行動は、次の値を返す (out が無い)");
			call.name = act;
			call.owner = monad;
			calls_.emplace(monad + "." + act, std::move(call));
		}
	}
	void read_edge(const std::string& edge, const Json& one) {
		const auto where = "edges." + edge;
		only(one, {"reads", "writes", "outward", "in", "out"}, where);
		auto call = read_call(one, where);
		call.name = "edges." + edge;
		call.edge = true;
		call.writes = one.value("writes", std::string());
		if (!call.writes.empty() && !owner_.contains(call.writes)) stop(where, call.writes + " を持つ MONAD が無い");
		if (!calls_.emplace(edge, std::move(call)).second) stop(where, "名前が重なっている");
	}

	const Call& call_of(const std::string& id, const std::string& where) const {
		const auto at = calls_.find(id);
		if (at == calls_.end()) stop(where, id + " が無い");
		return at->second;
	}
	const Call& pure(const std::string& id, const std::string& where) const {
		const auto& call = call_of(id, where);
		if (call.edge) stop(where, id + " は端 (外に触る物) なので、先に計算できない");
		return call;
	}

	//値の書き方。組の中の項目 (seen.cards) は、型を C++ に任せる
	static std::string argument(const std::string& wanted, const Values& values, const std::string& where) {
		const auto dot = wanted.find('.');
		const auto head = wanted.substr(0, dot);
		const auto at = values.find(head);
		if (at == values.end()) stop(where, wanted + " は、まだ無い");
		const auto base = at->second.held ? "(*" + head + ")" : head;
		return dot == std::string::npos ? (at->second.held ? "*" + head : head) : base + wanted.substr(dot);
	}
	std::string invoke(const Call& call, const std::vector<std::string>& given, const Values& values, const std::string& where) const {
		if (given.size() != call.in.size()) stop(where, "渡す数が違う。" + std::to_string(call.in.size()) + " 個");
		std::string out = call.name + "(";
		for (std::size_t i = 0; i < given.size(); ++i) {
			out += (i ? ", " : "") + argument(given[i], values, where);
			const auto head = given[i].substr(0, given[i].find('.'));
			const auto& value = values.at(head);
			if (given[i] == head && value.type != call.in[i]) stop(where, given[i] + " は " + value.type + "。" + call.in[i] + " を渡す");
			if (!call.writes.empty() && value.maker != owner_.at(call.writes)) {
				stop(where, call.writes + " を書けるのは、持ち主の " + owner_.at(call.writes) + " が出した値だけ。" + given[i] + " は " + (value.maker.empty() ? "端" : value.maker) + " の物");
			}
		}
		return out + ")";
	}

	void write_steps(std::ostream& out, const Json& steps, Values& values, const std::string& pad, const std::string& where) {
		int number = 0;
		for (const auto& step : steps) write_step(out, step, values, pad, where + "[" + std::to_string(number++) + "]");
	}
	//同じ名前にもう 1 度入れる時は、値を入れ替える
	static void put(std::ostream& out, const std::string& name, const Value& value, const std::string& body, Values& values, const std::string& pad, const std::string& where) {
		const auto at = values.find(name);
		if (at == values.end()) out << pad << (value.held ? "auto " : value.type.empty() ? "auto " : value.type + " ") << name << " = " << body << ";\n";
		else if (at->second.type != value.type || at->second.held != value.held) stop(where, name + " に、違う型を入れ直す");
		else out << pad << name << " = " << body << ";\n";
		values.insert_or_assign(name, value);
	}

	void write_step(std::ostream& out, const Json& step, Values& values, const std::string& pad, const std::string& where) {
		if (step.contains("start")) {
			only(step, {"start", "out"}, where);
			put(out, text(step, "out", where), {text(step, "start", where), "", false}, "{}", values, pad, where);
		} else if (step.contains("take")) {
			only(step, {"take", "out"}, where);
			const auto name = text(step, "out", where);
			if (!values.contains(name)) stop(where, name + " は、まだ無い");
			out << pad << name << " = " << argument(text(step, "take", where), values, where) << ";\n";
		} else if (step.contains("give")) {
			only(step, {"give"}, where);
			out << pad << "given.push_back(" << argument(text(step, "give", where), values, where) << ");\n";
		} else if (step.contains("together")) {
			only(step, {"together"}, where);
			out << pad << "{\n" << pad << "\tauto group = edges.together();\n";
			auto inner = values;
			write_steps(out, step.at("together"), inner, pad + "\t", where + ".together");
			out << pad << "\tgroup.commit();\n" << pad << "}\n";
		} else if (step.contains("while")) {
			only(step, {"while", "in", "out", "steps"}, where);
			const auto& call = call_of(text(step, "while", where), where);
			if (!call.maybe) stop(where, "while に書けるのは、無い時がある物だけ");
			const auto name = text(step, "out", where);
			out << pad << "while (const auto " << name << " = " << invoke(call, texts(step, "in"), values, where) << ") {\n";
			auto inner = values;
			inner.insert_or_assign(name, Value{call.out, call.owner, true});
			write_steps(out, step.at("steps"), inner, pad + "\t", where + ".steps");
			out << pad << "}\n";
		} else {
			only(step, {"do", "in", "out", "then"}, where);
			const auto& call = call_of(text(step, "do", where), where);
			const auto body = invoke(call, texts(step, "in"), values, where);
			if (call.maybe != step.contains("then")) stop(where, call.maybe ? "無い時がある物なので、あった時にする事を then に書く" : "必ずある物なので、then は書かない");
			if (call.out.empty() == step.contains("out")) stop(where, call.out.empty() ? "返す物は無い" : "out に、受ける名前を書く");
			if (!call.maybe) {
				if (call.out.empty()) out << pad << body << ";\n";
				else put(out, text(step, "out", where), {call.out, call.owner, false}, body, values, pad, where);
				return;
			}
			const auto name = text(step, "out", where);
			out << pad << "if (const auto " << name << " = " << body << ") {\n";
			auto inner = values;
			inner.insert_or_assign(name, Value{call.out, call.owner, true});
			write_steps(out, step.at("then"), inner, pad + "\t", where + ".then");
			out << pad << "}\n";
		}
	}

	void write_flow(std::ostream& out) {
		const auto& flow = root_.at("flow");
		only(flow, {"gives", "steps"}, "flow");
		const auto gives = text(flow, "gives", "flow");
		out << "\n//" << text(root_, "about", "全体") << "\ntemplate <class Edges>\nstd::vector<" << gives << "> run(Edges& edges) {\n\tstd::vector<" << gives << "> given;\n";
		Values values;
		write_steps(out, flow.at("steps"), values, "\t", "flow.steps");
		out << "\treturn given;\n}\n";
	}

	//次に動く時刻を先に出しておく形。表が変わらず、その時刻にもなっていなければ、印と時計だけを見て終わる
	void write_ahead(std::ostream& out) {
		const auto& ahead = root_.at("ahead");
		only(ahead, {"version", "peek", "clock", "starts", "due", "wake"}, "ahead");
		const auto edge = [&](const char* name) -> const Call& {
			const auto& call = call_of(text(ahead, name, "ahead"), "ahead");
			if (!call.edge) stop("ahead", std::string(name) + " は端にする");
			return call;
		};
		const auto &version = edge("version"), &peek = edge("peek"), &clock = edge("clock");
		const auto &due = pure(text(ahead, "due", "ahead"), "ahead.due"), &wake = pure(text(ahead, "wake", "ahead"), "ahead.wake");
		std::set<std::string> watched;
		for (const auto& table : texts(root_.at("edges").at(text(ahead, "version", "ahead")), "reads")) watched.insert(table);
		for (const auto& table : texts(root_.at("edges").at(text(ahead, "peek", "ahead")), "reads")) {
			if (!watched.contains(table)) stop("ahead", table + " が変わっても、印 (version) が変わらない");
		}
		out << "\n//次に動く時刻まで見直さない形。だれかが表を変えた時、時計が戻った時、その時刻になった時だけ起きる\ntemplate <class Edges>\nclass Ahead {\npublic:\n"
			<< "\tdecltype(run(std::declval<Edges&>())) tick(Edges& edges) {\n\t\tconst " << version.out << " version = " << version.name << "();\n\t\tconst " << clock.out << " time = " << clock.name << "();\n"
			<< "\t\tif (plan_ && plan_->version == version && plan_->made_at <= time.now_ms && time.now_ms < plan_->wake.at) return {};\n\t\tplan_.reset();\n"
			<< "\t\tconst " << peek.out << " seen = " << peek.name << "();\n"
			<< "\t\tif (" << due.name << "(seen.cards, seen.reminders, " << text(ahead, "starts", "ahead") << "{}, time)) return run(edges);\n"
			<< "\t\tplan_ = Plan{version, time.now_ms, " << wake.name << "(seen.cards, seen.reminders, time)};\n\t\treturn {};\n\t}\n"
			<< "\t[[nodiscard]] bool asleep() const { return plan_.has_value(); }\n\nprivate:\n\tstruct Plan {\n\t\t" << version.out << " version;\n\t\tstd::int64_t made_at;\n\t\t" << wake.out << " wake;\n\t};\n\tstd::optional<Plan> plan_;\n};\n";
	}

	void write_guess(std::ostream& out);
	void write_board(std::ostream& out) const;
	struct Round;
	void board_step(const Json& step, Values& values, const std::string& pad, const std::string& where, Round& round) const;

	const Json& root_;
	std::string name_;
	std::map<std::string, std::string> owner_;	//値 → 持ち主
	std::map<std::string, Call> calls_;
};

//待つ間に、ありそうな答えの先を計算しておく形。使えるのは行動だけ。端を書くと、ここで落ちる
void Harmony::write_guess(std::ostream& out) {
	const auto& guess = root_.at("guess");
	only(guess, {"given", "answer", "version", "steps", "result"}, "guess");
	const auto seen = text(guess, "given", "guess"), answer = text(guess, "answer", "guess"), version = text(guess, "version", "guess"), result = text(guess, "result", "guess");
	Values values{{"seen", {seen, "", false}}, {"answer", {answer, "", false}}};
	std::ostringstream body;
	int number = 0;
	std::string last, type;
	for (const auto& step : guess.at("steps")) {
		const auto where = "guess.steps[" + std::to_string(number++) + "]";
		only(step, {"do", "in", "out"}, where);
		const auto& call = pure(text(step, "do", where), where);
		if (call.maybe) stop(where, "無い時がある物は、まだ書けない");
		last = text(step, "out", where);
		type = call.out;
		put(body, last, {call.out, call.owner, false}, invoke(call, texts(step, "in"), values, where), values, "\t", where);
	}
	if (type != result) stop("guess", "最後の答えは " + type + "。result と違う");
	out << "\n//答えが " << answer << " だった時の先。外に触らないので、待つ間に計算して、外れたら捨ててよい\ninline " << result << " follow(const " << seen << "& seen, const " << answer << "& answer) {\n"
		<< body.str() << "\treturn " << last << ";\n}\nusing Followed = harmony::Guesses<&follow, " << seen << ", " << answer << ", " << version << ", " << result << ">;\n";
}

//盤の 1 回り。into の付いた段は、持ち主の値に入れる変化を作る
struct Harmony::Round {
	const Values& holds;
	const std::map<std::string, std::set<std::string>>& seen;	//外の写し → 読む表
	bool before = false;	//見るのは 1 つ前の値。変化は全部作ってから、最後にそれぞれが入れる
	std::ostringstream body, heads, tails;
	int number = 0;
};

void Harmony::board_step(const Json& step, Values& values, const std::string& pad, const std::string& where, Round& round) const {
	only(step, {"do", "in", "out", "into", "then"}, where);
	const auto& call = call_of(text(step, "do", where), where);
	const auto body = invoke(call, texts(step, "in"), values, where);
	if (step.contains("into")) {
		const auto into = text(step, "into", where);
		if (!round.holds.contains(into)) stop(where, into + " は、盤に無い");
		if (call.maybe || call.out.empty() || step.contains("out") || step.contains("then")) stop(where, "into に入れるのは、必ずある変化 1 つだけ");
		const auto& hold = round.holds.at(into);
		if (const auto at = round.seen.find(into); at != round.seen.end()) {
			const auto reads = call.edge ? texts(root_.at("edges").at(text(step, "do", where)), "reads") : std::vector<std::string>{};
			if (reads.empty() || !std::ranges::all_of(reads, [&](const auto& table) { return at->second.contains(table); })) stop(where, into + " は外の値の写しなので、その表を読む端だけが入れる");
		} else if (call.edge || call.owner != hold.maker) {
			stop(where, into + " に入れられるのは、持ち主の " + hold.maker + " だけ");
		}
		if (!round.before) {
			round.body << pad << into << ".take(" << body << ");\n";
			return;
		}
		const auto name = "change_" + std::to_string(++round.number);
		round.heads << "\t\tstd::optional<" << call.out << "> " << name << ";\n";
		round.body << pad << name << " = " << body << ";\n";
		round.tails << "\t\tif (" << name << ") " << into << ".take(std::move(*" << name << "));\n";
		return;
	}
	if (call.maybe != step.contains("then")) stop(where, call.maybe ? "無い時がある物なので、あった時にする事を then に書く" : "必ずある物なので、then は書かない");
	if (call.out.empty() == step.contains("out")) stop(where, call.out.empty() ? "返す物は無い" : "out に、受ける名前を書く");
	if (call.out.empty()) {
		round.body << pad << body << ";\n";
		return;
	}
	const auto name = text(step, "out", where);
	if (values.contains(name)) stop(where, name + " は、もうある");
	if (!call.maybe) {
		round.body << pad << "const " << call.out << " " << name << " = " << body << ";\n";
		values.emplace(name, Value{call.out, call.owner, false});
		return;
	}
	round.body << pad << "if (const auto " << name << " = " << body << ") {\n";
	auto inner = values;
	inner.emplace(name, Value{call.out, call.owner, true});
	int number = 0;
	for (const auto& next : step.at("then")) board_step(next, inner, pad + "\t", where + ".then[" + std::to_string(number++) + "]", round);
	round.body << pad << "}\n";
}

//値を持ち続ける盤。同じ宣言から、この回の値を見る回り (名前) と、1 つ前の値を見る回り (名前_before) の両方を作る
void Harmony::write_board(std::ostream& out) const {
	const auto& board = root_.at("board");
	only(board, {"holds", "rounds"}, "board");
	Values holds;
	std::map<std::string, std::set<std::string>> seen;
	for (const auto& [name, one] : board.at("holds").items()) {
		const auto where = "board.holds." + name;
		only(one, {"type", "copies"}, where);
		const auto at = owner_.find(name);
		if (one.contains("copies") == (at != owner_.end())) stop(where, "MONAD が owns に書いた自分の値か、copies に書いた外の値の写しの、どちらかにする");
		for (const auto& table : texts(one, "copies")) seen[name].insert(table);
		holds.emplace(name, Value{text(one, "type", where), at == owner_.end() ? std::string() : at->second, false});
	}
	out << "\n//" << text(root_, "about", "全体") << "\ntemplate <class Edges>\nstruct Board {\n";
	for (const auto& [name, one] : board.at("holds").items()) out << "\t" << holds.at(name).type << " " << name << ";\n";
	for (const auto& [name, one] : board.at("rounds").items()) {
		const auto where = "board.rounds." + name;
		only(one, {"about", "given", "steps", "gives"}, where);
		for (const bool before : {false, true}) {
			Round round{holds, seen, before, {}, {}, {}};
			auto values = holds;
			std::string given = "Edges& edges";
			if (one.contains("given")) for (const auto& [value, type] : one.at("given").items()) {
				values.emplace(value, Value{type.get<std::string>(), "", false});
				given += ", const " + type.get<std::string>() + "& " + value;
			}
			int number = 0;
			for (const auto& step : one.at("steps")) board_step(step, values, "\t\t", where + "[" + std::to_string(number++) + "]", round);
			const auto gives = one.value("gives", std::string());
			if (!gives.empty() && !values.contains(gives)) stop(where, gives + " は、まだ無い");
			out << "\n\t//" << text(one, "about", where) << (before ? "。1 つ前の値を見る" : "。この回の値を見る") << "\n\t" << (gives.empty() ? "void" : values.at(gives).type) << " " << name << (before ? "_before" : "") << "("
				<< given << ") {\n" << round.heads.str() << round.body.str() << round.tails.str();
			if (!gives.empty()) out << "\t\treturn " << gives << ";\n";
			out << "\t}\n";
		}
	}
	out << "};\n";
}

} // namespace

int main(int count, char** words) {
	if (count != 3) {
		std::cerr << "使い方: concordia_harmony_gen <宣言> <出す .hpp>\n";
		return 2;
	}
	try {
		std::ifstream in(words[1], std::ios::binary);
		const auto root = lapilli::json::try_parse(std::string(std::istreambuf_iterator<char>(in), {}));
		if (!root) stop(words[1], "JSON として読めない");
		const auto made = Harmony(*root).generate();
		std::ofstream(words[2], std::ios::binary) << made;
	} catch (const std::exception& error) {
		std::cerr << words[1] << ": " << error.what() << "\n";
		return 1;
	}
}
