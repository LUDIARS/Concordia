// Domain: configuration
#include "config/private_directory.hpp"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <stdexcept>
#include <vector>

namespace concordia::config {
namespace {

void check(bool ok) {
	if (!ok) throw std::runtime_error("unsafe or unavailable private storage");
}

struct Handle {
	HANDLE value = INVALID_HANDLE_VALUE;
	Handle() = default;
	~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
	Handle(const Handle&) = delete;
	Handle& operator=(const Handle&) = delete;
};

struct Local {
	void* ptr = nullptr;
	~Local() { if (ptr) LocalFree(ptr); }
};

struct Owner {
	std::vector<unsigned char> user;
	Local security;
	SECURITY_ATTRIBUTES attributes{};
	PSID sid() const { return reinterpret_cast<const TOKEN_USER*>(user.data())->User.Sid; }

	Owner() {
		Handle token;
		check(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.value) != FALSE);
		DWORD bytes = 0;
		GetTokenInformation(token.value, TokenUser, nullptr, 0, &bytes);
		check(bytes != 0);
		user.resize(bytes);
		check(GetTokenInformation(token.value, TokenUser, user.data(), bytes, &bytes) != FALSE);
		LPWSTR raw = nullptr;
		check(ConvertSidToStringSidW(sid(), &raw) != FALSE);
		Local text{raw};
		const std::wstring id(raw);
		const auto sddl = L"O:" + id + L"D:P(A;;FA;;;" + id + L")";
		check(ConvertStringSecurityDescriptorToSecurityDescriptorW(
			sddl.c_str(), SDDL_REVISION_1, &security.ptr, nullptr) != FALSE);
		attributes = {sizeof(SECURITY_ATTRIBUTES), security.ptr, FALSE};
	}

	void verify(HANDLE file, bool directory) const {
		BY_HANDLE_FILE_INFORMATION info{};
		check(GetFileInformationByHandle(file, &info) != FALSE);
		check(!(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT));
		check(((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == directory);
		check(directory || (GetFileType(file) == FILE_TYPE_DISK && info.nNumberOfLinks == 1));
		PSID owner = nullptr;
		PACL acl = nullptr;
		Local descriptor;
		check(GetSecurityInfo(file, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
			&owner, nullptr, &acl, nullptr, &descriptor.ptr) == ERROR_SUCCESS);
		SECURITY_DESCRIPTOR_CONTROL control{};
		DWORD version = 0;
		check(GetSecurityDescriptorControl(descriptor.ptr, &control, &version) && (control & SE_DACL_PROTECTED));
		check(owner && EqualSid(owner, sid()) && acl && acl->AceCount == 1);
		void* raw = nullptr;
		check(GetAce(acl, 0, &raw) != FALSE);
		auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(raw);
		check(ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && ace->Header.AceFlags == 0 &&
			ace->Mask == FILE_ALL_ACCESS && EqualSid(&ace->SidStart, sid()));
	}
};

} // namespace

struct PrivateDirectory::State {
	Owner owner;
	std::filesystem::path base;
	std::vector<std::unique_ptr<Handle>> parents;
	Handle lock;
	bool fresh = false;

	void open(Handle& file, const wchar_t* name, DWORD access, DWORD disposition) {
		file.value = CreateFileW((base / name).c_str(), access | READ_CONTROL, 0, &owner.attributes,
			disposition, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		check(file.value != INVALID_HANDLE_VALUE);
		owner.verify(file.value, false);
	}

	void write_new(const wchar_t* name, const std::string& bytes) {
		Handle file;
		open(file, name, GENERIC_WRITE, CREATE_NEW);
		DWORD n = 0;
		check(WriteFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr) && n == bytes.size());
		check(FlushFileBuffers(file.value) != FALSE);
	}
};

PrivateDirectory::PrivateDirectory(const std::filesystem::path& path, bool allow_create)
	: state_(std::make_unique<State>()) {
	auto& s = *state_;
	check(path.is_absolute() && path.has_filename() && path.root_name().native().size() == 2);
	check(GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED);
	s.base = path.root_path();
	const auto parts = path.relative_path();
	for (const auto& part : parts) {
		check(!part.empty() && part.native().find(L':') == std::wstring::npos &&
			part.native().back() != L'.' && part.native().back() != L' ');
		s.base /= part;
		if (s.base == path && allow_create) {
			s.fresh = CreateDirectoryW(path.c_str(), &s.owner.attributes) != FALSE;
			if (!s.fresh) check(GetLastError() == ERROR_ALREADY_EXISTS);
		}
		auto handle = std::make_unique<Handle>();
		handle->value = CreateFileW(s.base.c_str(), FILE_READ_ATTRIBUTES | READ_CONTROL,
			FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
			FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		check(handle->value != INVALID_HANDLE_VALUE);
		BY_HANDLE_FILE_INFORMATION info{};
		check(GetFileInformationByHandle(handle->value, &info) &&
			(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY);
		s.parents.push_back(std::move(handle));
	}
	check(!s.parents.empty() && s.base == path);
	s.owner.verify(s.parents.back()->value, true);
	s.open(s.lock, L"owner.lock", GENERIC_READ | GENERIC_WRITE, s.fresh ? CREATE_NEW : OPEN_EXISTING);
	check(GetFileAttributesW((path / L"pending").c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND);
}

PrivateDirectory::~PrivateDirectory() = default;
bool PrivateDirectory::created() const { return state_->fresh; }

std::string PrivateDirectory::load() const {
	Handle file;
	state_->open(file, L"parent.keys", GENERIC_READ, OPEN_EXISTING);
	std::string bytes(2048, '\0');
	DWORD n = 0;
	check(ReadFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr) && n > 0 && n < bytes.size());
	bytes.resize(n);
	return bytes;
}

void PrivateDirectory::commit(const std::string& bytes) const {
	state_->write_new(L"pending", bytes);
	check(MoveFileExW((state_->base / L"pending").c_str(), (state_->base / L"parent.keys").c_str(),
		MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE);
}

void PrivateDirectory::export_admin(const std::string& token) const {
	state_->write_new(L"admin.token", token);
}

} // namespace concordia::config
