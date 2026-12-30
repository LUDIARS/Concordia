// Domain: execution-worker
#ifndef _WIN32
#include "worker/door.hpp"

#include <array>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <utility>

namespace concordia::worker {

namespace {

using std::chrono::milliseconds;

class Fd {
public:
	explicit Fd(int fd = -1) : fd_(fd) {}
	Fd(Fd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
	Fd& operator=(Fd&& other) noexcept {
		if (this != &other) {
			reset();
			fd_ = std::exchange(other.fd_, -1);
		}
		return *this;
	}
	Fd(const Fd&) = delete;
	Fd& operator=(const Fd&) = delete;
	~Fd() { reset(); }
	[[nodiscard]] int get() const { return fd_; }

private:
	void reset() {
		if (fd_ >= 0) ::close(fd_);
		fd_ = -1;
	}
	int fd_;
};

[[noreturn]] void fail(const std::string& what) { throw DoorError(what + ": " + std::strerror(errno)); }

sockaddr_un address_of(const std::string& endpoint) {
	sockaddr_un out{};
	out.sun_family = AF_UNIX;
	std::memcpy(out.sun_path, endpoint.c_str(), endpoint.size() + 1);	//長さは endpoint_problem が見た
	return out;
}
Fd new_socket() {
	Fd out(::socket(AF_UNIX, SOCK_STREAM, 0));
	if (out.get() < 0) fail("socket");
	(void)::fcntl(out.get(), F_SETFD, FD_CLOEXEC);
	return out;
}

class SocketStream final : public Stream {
public:
	SocketStream(Fd fd, int stop) : fd_(std::move(fd)), stop_(stop) {
#ifdef SO_NOSIGPIPE
		const int on = 1;
		(void)::setsockopt(fd_.get(), SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
		(void)::fcntl(fd_.get(), F_SETFL, ::fcntl(fd_.get(), F_GETFL) | O_NONBLOCK);
	}
	std::optional<std::string> read_some(milliseconds within) override {
		std::string out(16384, '\0');
		for (;;) {
			if (!wait(POLLIN, within)) return std::nullopt;
			const auto got = ::recv(fd_.get(), out.data(), out.size(), 0);
			if (got < 0 && (errno == EINTR || errno == EAGAIN)) continue;
			if (got <= 0) return std::nullopt;
			out.resize(static_cast<std::size_t>(got));
			return out;
		}
	}
	bool write_all(std::string_view data, milliseconds within) override {
#ifdef MSG_NOSIGNAL
		constexpr int kFlags = MSG_NOSIGNAL;
#else
		constexpr int kFlags = 0;
#endif
		while (!data.empty()) {
			if (!wait(POLLOUT, within)) return false;
			const auto sent = ::send(fd_.get(), data.data(), data.size(), kFlags);
			if (sent < 0 && (errno == EINTR || errno == EAGAIN)) continue;
			if (sent <= 0) return false;
			data.remove_prefix(static_cast<std::size_t>(sent));
		}
		return true;
	}

private:
	bool wait(short events, milliseconds within) const {
		std::array<pollfd, 2> both{{{fd_.get(), events, 0}, {stop_, POLLIN, 0}}};
		int ready = 0;
		do ready = ::poll(both.data(), stop_ < 0 ? 1 : 2, static_cast<int>(within.count()));
		while (ready < 0 && errno == EINTR);
		//答えている途中で止められたら、書く方は続ける
		return ready > 0 && both[0].revents != 0;
	}

	Fd fd_;
	int stop_;
};

class SocketListener final : public Listener {
public:
	explicit SocketListener(std::string endpoint) : endpoint_(std::move(endpoint)) {
		//先に動いているワーカーがあれば、その口を消さずに断る。落ちたワーカーの錠は OS が外す
		lock_ = Fd(::open((endpoint_ + ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600));
		if (lock_.get() < 0) fail("the endpoint's lock cannot be opened");
		if (::flock(lock_.get(), LOCK_EX | LOCK_NB) != 0) throw DoorError("another worker uses the endpoint");
		std::array<int, 2> ends{};
		if (::pipe(ends.data()) != 0) fail("pipe");
		stop_read_ = Fd(ends[0]);
		stop_write_ = Fd(ends[1]);
		for (const int end : ends) (void)::fcntl(end, F_SETFD, FD_CLOEXEC);
		fd_ = new_socket();
		struct stat seen{};
		if (::lstat(endpoint_.c_str(), &seen) == 0) {
			if (!S_ISSOCK(seen.st_mode)) throw DoorError("the endpoint's path holds another file");
			if (::unlink(endpoint_.c_str()) != 0) fail("the old endpoint cannot be removed");
		}
		const auto address = address_of(endpoint_);
		const auto before = ::umask(0177);
		//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): ソケットの API は sockaddr* を取る
		const int bound = ::bind(fd_.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address);
		const int why = errno;
		(void)::umask(before);
		errno = why;
		if (bound != 0) fail("the endpoint cannot be opened");
		if (::listen(fd_.get(), 64) != 0) fail("listen");
		(void)::fcntl(fd_.get(), F_SETFL, ::fcntl(fd_.get(), F_GETFL) | O_NONBLOCK);
	}
	~SocketListener() override { (void)::unlink(endpoint_.c_str()); }
	SocketListener(const SocketListener&) = delete;
	SocketListener& operator=(const SocketListener&) = delete;

	std::unique_ptr<Stream> accept() override {
		while (!stopped_) {
			std::array<pollfd, 2> both{{{fd_.get(), POLLIN, 0}, {stop_read_.get(), POLLIN, 0}}};
			if (::poll(both.data(), 2, -1) < 0 && errno != EINTR) return nullptr;
			if (stopped_ || both[1].revents != 0) return nullptr;
			Fd client(::accept(fd_.get(), nullptr, nullptr));	//ほかの糸が先に取れば EAGAIN
			if (client.get() < 0) continue;
			(void)::fcntl(client.get(), F_SETFD, FD_CLOEXEC);
			if (!same_user(client.get())) continue;
			return std::make_unique<SocketStream>(std::move(client), stop_read_.get());
		}
		return nullptr;
	}
	void stop() override {
		if (stopped_.exchange(true)) return;
		const char byte = 1;
		[[maybe_unused]] const auto wrote = ::write(stop_write_.get(), &byte, 1);
	}

private:
	static bool same_user([[maybe_unused]] int fd) {
#ifdef SO_PEERCRED
		ucred who{};
		socklen_t size = sizeof who;
		return ::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &who, &size) == 0 && who.uid == ::geteuid();
#else
		return true;	//ファイルの権限だけで守る
#endif
	}

	std::string endpoint_;
	Fd lock_;
	Fd fd_;
	Fd stop_read_;
	Fd stop_write_;
	std::atomic<bool> stopped_{false};
};

} // namespace

std::string endpoint_problem(const std::string& endpoint) {
	if (!endpoint.starts_with('/') || endpoint.ends_with('/') || endpoint.find('\0') != std::string::npos) return "絶対パスで書く";
	return endpoint.size() < sizeof(sockaddr_un::sun_path) ? "" : "長すぎる (100 文字まで)";
}

std::unique_ptr<Listener> listen(const std::string& endpoint) { return std::make_unique<SocketListener>(endpoint); }

std::unique_ptr<Stream> connect(const std::string& endpoint) {
	if (!endpoint_problem(endpoint).empty()) return nullptr;
	auto fd = new_socket();
	const auto address = address_of(endpoint);
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): 同上
	if (::connect(fd.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) return nullptr;
	return std::make_unique<SocketStream>(std::move(fd), -1);
}

} // namespace concordia::worker
#endif
