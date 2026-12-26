// Domain: service-status
#include "service_status/visibility.hpp"

#include <lapilli/crypto.hpp>

namespace concordia::service_status {

namespace {

std::string digest(std::string_view value) {
	return lapilli::crypto::sha256_hex(value);
}

std::string token_digest(std::string_view value) {
	return digest(visibility_token(value));
}

std::set<std::string> digest_set(const std::vector<std::string>& values) {
	std::set<std::string> out;
	for (const auto& value : values) out.insert(token_digest(value));
	return out;
}

bool matches_prefix(std::string_view value, const std::set<std::string>& prefixes) {
	const std::string normalized = visibility_token(value);
	for (std::size_t length = 1; length <= normalized.size(); ++length) {
		if (prefixes.count(digest(std::string_view(normalized).substr(0, length))) != 0) return true;
	}
	return false;
}

bool restricted(std::string_view identifier, const std::set<std::string>& names, const std::set<std::string>& prefixes) {
	return names.count(token_digest(identifier)) != 0 || matches_prefix(identifier, prefixes);
}

//repository の最後の区切り (/ か \) より後ろから、末尾の .git (大小を問わない) を落とす
std::string repository_name(const std::string& repository) {
	const auto slash = repository.find_last_of("/\\");
	std::string last = slash == std::string::npos ? repository : repository.substr(slash + 1);
	if (last.size() >= 4) {
		const std::string tail = last.substr(last.size() - 4);
		if ((tail[0] == '.') && (tail[1] == 'g' || tail[1] == 'G') && (tail[2] == 'i' || tail[2] == 'I') &&
			(tail[3] == 't' || tail[3] == 'T')) {
			last.resize(last.size() - 4);
		}
	}
	return last;
}

} // namespace

std::string visibility_token(std::string_view value) {
	//JS の toLowerCase の後に [a-z0-9] だけ残す。小文字にすると ASCII になる非 ASCII 文字
	//(U+0130 İ → i + U+0307、U+212A K → k) も、JS と同じく残す
	std::string out;
	for (std::size_t i = 0; i < value.size(); ++i) {
		const auto c = static_cast<unsigned char>(value[i]);
		if (c >= 'A' && c <= 'Z') {
			out.push_back(static_cast<char>(c - 'A' + 'a'));
		} else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
			out.push_back(static_cast<char>(c));
		} else if (c == 0xC4 && i + 1 < value.size() && static_cast<unsigned char>(value[i + 1]) == 0xB0) {
			out.push_back('i');
			++i;
		} else if (c == 0xE2 && i + 2 < value.size() && static_cast<unsigned char>(value[i + 1]) == 0x84 &&
			static_cast<unsigned char>(value[i + 2]) == 0xAA) {
			out.push_back('k');
			i += 2;
		}
	}
	return out;
}

VisibilityPolicy create_visibility_policy(const VisibilityInput& input) {
	VisibilityPolicy policy;
	policy.restricted_sites = digest_set(input.restricted_sites);
	policy.restricted_services = digest_set(input.restricted_services);
	policy.restricted_service_prefixes = digest_set(input.restricted_service_prefixes);
	policy.head_office_only_services = digest_set(input.head_office_only_services);
	policy.head_office_only_service_prefixes = digest_set(input.head_office_only_service_prefixes);
	return policy;
}

const VisibilityPolicy& default_visibility_policy() {
	static const VisibilityPolicy policy{
		{"46692c1a9785f8412679121f6c064c050a9d6265578b6743ae143ee0e2493c04"},
		{
			"68dbf73d03d3a5107edad3b05676eee240e68c280296e52b6986873c54cef3cb",
			"59548661e252a6f235e5d2da3e691a4d02d3729716a025f19de0af07638a70d3",
			"ef003433a4626a7652eef9d6540e1eb0dc5dae41fe04b5e15d81f3b1e3519762",
			"e5a08ffd3d7509c66e79642edbdcd8ed889269a7164c718afca541304188423d",
			"b944fc0984e689314e11bef2ad5c6f58ec2fc24edc9468d2a37eb2fafc3e1af2",
		},
		{
			"714b7d387445cb24e7c18d7d456db001bd6eada4984aeb07585a0a177d41f37b",
			"5b43d069733262999e9fb8403e00179f40f00b4f622177d2b2cfde4e812b7596",
			"51f50b2ef98fe4b1d550c64dced87abd9806b6b9a6db7492e9a8a47f95f0e7b0",
			"80f88a7b7573da0c26f8ef1a89beb058e181bfc171e0ccf45eb6451bc5667d1d",
		},
		{"8fa1dddd53606ceb933c5c6a12e714ed41e11d37a2b7bc48e91d15b54171d033"},
		{"0c9a4577a1c63a51c8d3f37e14dce6c0737026e1445701c80a563c8014385cc0"},
	};
	return policy;
}

bool public_site(std::string_view site_name, const VisibilityPolicy& policy) {
	return policy.restricted_sites.count(token_digest(site_name)) == 0;
}

bool public_service(const ServiceIdentity& service, std::string_view site_name, bool site_self, const VisibilityPolicy& policy) {
	if (!public_site(site_name, policy)) return false;
	std::vector<std::string> identifiers;
	const auto add = [&](std::string value) {
		if (!value.empty()) identifiers.push_back(std::move(value));
	};
	add(std::string(service.code));
	add(std::string(service.name));
	add(service.project ? *service.project : std::string());
	add(service.repository ? repository_name(*service.repository) : std::string());
	for (const auto& identifier : identifiers) {
		if (restricted(identifier, policy.restricted_services, policy.restricted_service_prefixes)) return false;
	}
	if (!site_self) return true;
	for (const auto& identifier : identifiers) {
		if (restricted(identifier, policy.head_office_only_services, policy.head_office_only_service_prefixes)) return false;
	}
	return true;
}

} // namespace concordia::service_status
