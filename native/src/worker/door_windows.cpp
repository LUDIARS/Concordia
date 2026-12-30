// Domain: execution-worker
#ifdef _WIN32
#include "worker/door.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <utility>

namespace concordia::worker {

namespace {

using std::chrono::milliseconds;

constexpr std::string_view kPrefix = R"(\\.\pipe\)";
constexpr DWORD kBuffer = 64 * 1024;
constexpr milliseconds kLinger{5000};

class Handle {
public:
	explicit Handle(HANDLE handle = nullptr) : handle_(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}
	Handle(Handle&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
	Handle& operator=(Handle&& other) noexcept {
		if (this != &other) {
			reset();
			handle_ = std::exchange(other.handle_, nullptr);
		}
		return *this;
	}
	Handle(const Handle&) = delete;
	Handle& operator=(const Handle&) = delete;
	~Handle() { reset(); }
	[[nodiscard]] HANDLE get() const { return handle_; }
	explicit operator bool() const { return handle_ != nullptr; }

private:
	void reset() {
		if (handle_ != nullptr) CloseHandle(handle_);
		handle_ = nullptr;
	}
	HANDLE handle_;
};

Handle new_event() {
	Handle out(CreateEventW(nullptr, TRUE, FALSE, nullptr));
	if (!out) throw DoorError("CreateEvent failed");
	return out;
}
//場所の名前は ASCII だけ (endpoint_problem)
std::wstring wide(const std::string& text) { return {text.begin(), text.end()}; }

//始めた入出力の終わりを待つ。時間切れと停止では取り消す
bool settle(HANDLE pipe, OVERLAPPED& io, HANDLE stop, DWORD within, DWORD& moved) {
	const std::array<HANDLE, 2> both{io.hEvent, stop};
	const DWORD which = WaitForMultipleObjects(stop == nullptr ? 1 : 2, both.data(), FALSE, within);
	if (which != WAIT_OBJECT_0) CancelIoEx(pipe, &io);
	//取り消す直前に終わっていれば、その分は受け取る。取り消しが済むまで io を捨てない
	return GetOverlappedResult(pipe, &io, &moved, TRUE) != FALSE;
}

class PipeStream final : public Stream {
public:
	PipeStream(Handle pipe, HANDLE stop, bool server) : pipe_(std::move(pipe)), stop_(stop), server_(server), event_(new_event()) {}
	~PipeStream() override {
		//切ると、相手がまだ読んでいない分は消える。相手が読んで閉じるまで待つ (読まない相手は時間で切る)
		if (server_ && wrote_) {
			std::array<char, 16> rest{};
			DWORD moved = 0;
			(void)transfer(true, rest.data(), static_cast<DWORD>(rest.size()), kLinger, moved);
		}
		if (server_) DisconnectNamedPipe(pipe_.get());
	}
	PipeStream(const PipeStream&) = delete;
	PipeStream& operator=(const PipeStream&) = delete;

	std::optional<std::string> read_some(milliseconds within) override {
		std::string out(16384, '\0');
		DWORD moved = 0;
		if (!transfer(true, out.data(), static_cast<DWORD>(out.size()), within, moved) || moved == 0) return std::nullopt;
		out.resize(moved);
		return out;
	}
	bool write_all(std::string_view data, milliseconds within) override {
		std::string copy(data);
		for (std::size_t at = 0; at < copy.size();) {
			DWORD moved = 0;
			const auto part = static_cast<DWORD>(std::min<std::size_t>(copy.size() - at, kBuffer));
			if (!transfer(false, copy.data() + at, part, within, moved) || moved == 0) {
				wrote_ = false;
				return false;
			}
			at += moved;
			wrote_ = true;
		}
		return true;
	}

private:
	bool transfer(bool reading, char* data, DWORD size, milliseconds within, DWORD& moved) {
		OVERLAPPED io{};
		io.hEvent = event_.get();
		ResetEvent(event_.get());
		const BOOL begun = reading ? ReadFile(pipe_.get(), data, size, nullptr, &io) : WriteFile(pipe_.get(), data, size, nullptr, &io);
		if (!begun && GetLastError() != ERROR_IO_PENDING) return false;
		return settle(pipe_.get(), io, reading ? stop_ : nullptr, static_cast<DWORD>(std::clamp<long long>(within.count(), 0, 0x7fffffff)), moved);
	}

	Handle pipe_;
	HANDLE stop_;
	bool server_;
	bool wrote_ = false;
	Handle event_;
};

class PipeListener final : public Listener {
public:
	explicit PipeListener(const std::string& endpoint) : name_(wide(endpoint)), stop_(new_event()), first_(instance(true)) {}

	//糸ごとに、待つ口を 1 つ持つ
	std::unique_ptr<Stream> accept() override {
		const auto event = new_event();
		while (WaitForSingleObject(stop_.get(), 0) == WAIT_TIMEOUT) {
			Handle pipe = take_first();
			if (!pipe) pipe = instance(false);
			OVERLAPPED io{};
			io.hEvent = event.get();
			ResetEvent(event.get());
			DWORD ignored = 0;
			bool here = ConnectNamedPipe(pipe.get(), &io) != FALSE;
			if (!here) {
				const DWORD error = GetLastError();
				here = error == ERROR_PIPE_CONNECTED || (error == ERROR_IO_PENDING && settle(pipe.get(), io, stop_.get(), INFINITE, ignored));
			}
			if (here) return std::make_unique<PipeStream>(std::move(pipe), stop_.get(), true);
		}
		return nullptr;
	}
	void stop() override { SetEvent(stop_.get()); }

private:
	Handle take_first() {
		const std::lock_guard lock(mutex_);
		return std::move(first_);
	}
	//守りは OS の既定 (作った利用者・管理者・SYSTEM だけが書ける)。ほかの PC からは断る
	[[nodiscard]] Handle instance(bool first) const {
		Handle out(CreateNamedPipeW(name_.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
			PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES, kBuffer, kBuffer, 0, nullptr));
		if (!out) throw DoorError(first ? "the endpoint cannot be opened (another worker may use it)" : "CreateNamedPipe failed");
		return out;
	}

	std::wstring name_;
	Handle stop_;
	std::mutex mutex_;
	Handle first_;
};

} // namespace

std::string endpoint_problem(const std::string& endpoint) {
	const bool plain = std::ranges::all_of(endpoint, [](char c) { return c > 0x20 && c < 0x7f; });
	if (!plain || !endpoint.starts_with(kPrefix) || endpoint.size() == kPrefix.size() || endpoint.find('\\', kPrefix.size()) != std::string::npos) return R"(\\.\pipe\名前 の形で書く)";
	return endpoint.size() <= 200 ? "" : "長すぎる (200 文字まで)";
}

std::unique_ptr<Listener> listen(const std::string& endpoint) { return std::make_unique<PipeListener>(endpoint); }

std::unique_ptr<Stream> connect(const std::string& endpoint) {
	if (!endpoint_problem(endpoint).empty()) return nullptr;
	const auto name = wide(endpoint);
	//口が全部ふさがっている間は、空くのを待つ
	for (int tries = 0; tries < 3; ++tries) {
		//SECURITY_IDENTIFICATION: 名前を先取りした別のプログラムに、こちらの権限を使わせない
		Handle pipe(CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
		if (pipe) return std::make_unique<PipeStream>(std::move(pipe), nullptr, false);
		if (GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeW(name.c_str(), 5000)) return nullptr;
	}
	return nullptr;
}

} // namespace concordia::worker
#endif
