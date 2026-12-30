// Domain: http-interface
// concordia-cli の入口。端末・ファイル・HTTP をつなぐだけで、中身は interfaces/cli。
#include "interfaces/cli.hpp"

#include <lapilli/http/client.hpp>

#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

namespace {

#ifdef _WIN32
bool interactive() { return _isatty(0) != 0 && _isatty(2) != 0; }
class EchoOff {
public:
	EchoOff() : input_(GetStdHandle(STD_INPUT_HANDLE)), changed_(GetConsoleMode(input_, &mode_) != 0) {
		if (changed_) SetConsoleMode(input_, mode_ & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
	}
	~EchoOff() {
		if (changed_) SetConsoleMode(input_, mode_);
	}
	EchoOff(const EchoOff&) = delete;
	EchoOff& operator=(const EchoOff&) = delete;

private:
	HANDLE input_;
	DWORD mode_ = 0;
	bool changed_;
};
#else
bool interactive() { return isatty(0) != 0 && isatty(2) != 0; }
class EchoOff {
public:
	EchoOff() : changed_(tcgetattr(0, &mode_) == 0) {
		if (!changed_) return;
		auto quiet = mode_;
		quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
		tcsetattr(0, TCSAFLUSH, &quiet);
	}
	~EchoOff() {
		if (changed_) tcsetattr(0, TCSAFLUSH, &mode_);
	}
	EchoOff(const EchoOff&) = delete;
	EchoOff& operator=(const EchoOff&) = delete;

private:
	termios mode_{};
	bool changed_;
};
#endif

std::string ask(const std::string& prompt) {
	std::cerr << prompt << std::flush;
	std::string line;
	std::getline(std::cin, line);
	if (!line.empty() && line.back() == '\r') line.pop_back();
	return line;
}

std::string ask_secret(const std::string& prompt) {
	std::string line;
	{
		const EchoOff quiet;
		line = ask(prompt);
	}
	std::cerr << "\n";
	return line;
}

std::optional<std::string> read_file(const std::string& path) {
	std::ifstream file(path, std::ios::binary);
	if (!file) return std::nullopt;
	return std::string(std::istreambuf_iterator<char>(file), {});
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
	SetConsoleOutputCP(CP_UTF8);
#endif
	const concordia::config::ProcessEnv env;
	concordia::interfaces::CliDeps deps;
	deps.config = concordia::interfaces::read_remote_config(env);
	deps.admin_token = concordia::config::take_secret_env("CONCORDIA_ADMIN_TOKEN");
	deps.fetch = [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); };
	deps.terminal = {interactive(), ask, ask_secret};
	deps.read_file = read_file;
	deps.out = &std::cout;
	deps.err = &std::cerr;
	try {
		return concordia::interfaces::run_cli(std::vector<std::string>(argv + 1, argv + argc), deps);
	} catch (const std::exception& error) {
		std::cerr << "concordia-cli: " << error.what() << "\n";
		return 1;
	}
}
