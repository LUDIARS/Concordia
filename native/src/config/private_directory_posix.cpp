// Domain: configuration
#include "config/private_directory.hpp"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace concordia::config {
namespace {

void check(bool ok) {
	if (!ok) throw std::runtime_error("unsafe or unavailable private storage");
}

struct File {
	int fd = -1;
	explicit File(int value) : fd(value) { check(fd >= 0); }
	~File() { if (fd >= 0) ::close(fd); }
	File(const File&) = delete;
	File& operator=(const File&) = delete;
	void close_checked() {
		int value = fd;
		fd = -1;
		check(::close(value) == 0);
	}
};

constexpr int dir_flags = O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY;

void verify(int fd, bool directory) {
	struct stat info{};
	check(fstat(fd, &info) == 0 && info.st_uid == geteuid());
	if (directory) check(S_ISDIR(info.st_mode) && (info.st_mode & 07777) == 0700);
	else check(S_ISREG(info.st_mode) && info.st_nlink == 1 && (info.st_mode & 07777) == 0600);
}

void write_new(int dir, const char* name, const std::string& bytes) {
	File out(openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
	verify(out.fd, false);
	check(write(out.fd, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size()));
	check(fsync(out.fd) == 0);
	out.close_checked();
}

} // namespace

struct PrivateDirectory::State {
	File dir{open("/", dir_flags)};
	bool fresh = false;
};

PrivateDirectory::PrivateDirectory(const std::filesystem::path& path, bool allow_create)
	: state_(std::make_unique<State>()) {
	check(path.is_absolute() && path.has_filename());
	int& fd = state_->dir.fd;
	const auto parents = path.parent_path().relative_path();
	for (const auto& part : parents) {
		check(part != "." && part != ".." && !part.empty());
		File next(openat(fd, part.c_str(), dir_flags));
		struct stat info{};
		check(fstat(next.fd, &info) == 0 && (info.st_uid == 0 || info.st_uid == geteuid()));
		check(!(info.st_mode & 0022) || (info.st_mode & S_ISVTX));
		std::swap(fd, next.fd);
	}
	const auto leaf = path.filename();
	check(leaf != "." && leaf != "..");
	if (allow_create) {
		state_->fresh = mkdirat(fd, leaf.c_str(), 0700) == 0;
		if (state_->fresh) check(fsync(fd) == 0);
		else check(errno == EEXIST);
	}
	File child(openat(fd, leaf.c_str(), dir_flags));
	verify(child.fd, true);
	// A racing reader must not grab the lock before the creator has published its file.
	if (!state_->fresh) {
		struct stat current{};
		check(fstatat(child.fd, "parent.keys", &current, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(current.st_mode));
	}
	check(flock(child.fd, LOCK_EX | LOCK_NB) == 0);
	std::swap(fd, child.fd);
	struct stat info{};
	check(fstatat(fd, "pending", &info, AT_SYMLINK_NOFOLLOW) == -1 && errno == ENOENT);
}

PrivateDirectory::~PrivateDirectory() = default;
bool PrivateDirectory::created() const { return state_->fresh; }

std::string PrivateDirectory::load() const {
	File in(openat(state_->dir.fd, "parent.keys", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
	verify(in.fd, false);
	std::string bytes(2048, '\0');
	const auto count = read(in.fd, bytes.data(), bytes.size());
	check(count > 0 && count < static_cast<ssize_t>(bytes.size()));
	bytes.resize(static_cast<std::size_t>(count));
	return bytes;
}

void PrivateDirectory::commit(const std::string& bytes) const {
	int dir = state_->dir.fd;
	write_new(dir, "pending", bytes);
	check(renameat(dir, "pending", dir, "parent.keys") == 0);
	check(fsync(dir) == 0);
}

void PrivateDirectory::export_admin(const std::string& token) const {
	write_new(state_->dir.fd, "admin.token", token);
}

} // namespace concordia::config
