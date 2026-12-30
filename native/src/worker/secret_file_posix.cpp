// Domain: execution-worker
#ifndef _WIN32
#include "worker/secret_file.hpp"

#include <lapilli/crypto.hpp>

#include <cerrno>
#include <cstdio>
#include <stdexcept>

#include <fcntl.h>
#include <unistd.h>

namespace concordia::worker {

void write_secret_file(const std::string& path, std::string_view text) {
	const auto draft = path + "." + lapilli::crypto::random_hex(8);
	const int fd = ::open(draft.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);	// NOLINT(cppcoreguidelines-pro-type-vararg): POSIX の口
	if (fd < 0) throw std::runtime_error("the file cannot be made: " + path);
	bool good = true;
	for (std::size_t at = 0; good && at < text.size();) {
		const auto wrote = ::write(fd, text.data() + at, text.size() - at);
		if (wrote > 0) at += static_cast<std::size_t>(wrote);
		else good = wrote < 0 && errno == EINTR;
	}
	good = ::fsync(fd) == 0 && good;
	good = ::close(fd) == 0 && good;
	if (good && std::rename(draft.c_str(), path.c_str()) == 0) return;
	(void)::unlink(draft.c_str());
	throw std::runtime_error("the file cannot be written: " + path);
}

} // namespace concordia::worker
#endif
