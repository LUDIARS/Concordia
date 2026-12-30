// Domain: execution-worker
#ifdef _WIN32
#include "worker/secret_file.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>

#include <memory>
#include <stdexcept>

#include <windows.h>

#include <sddl.h>

namespace concordia::worker {

void write_secret_file(const std::string& path, std::string_view text) {
	const auto place = lapilli::fs::from_utf8(path);
	const auto draft = lapilli::fs::from_utf8(path + "." + lapilli::crypto::random_hex(8));
	//持ち主と SYSTEM だけ。上のフォルダの許しは継がない
	PSECURITY_DESCRIPTOR raw = nullptr;
	if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;OW)(A;;FA;;;SY)", SDDL_REVISION_1, &raw, nullptr) == FALSE) throw std::runtime_error("the file's owner cannot be set: " + path);
	const std::unique_ptr<void, decltype(&LocalFree)> descriptor(raw, &LocalFree);
	SECURITY_ATTRIBUTES owner{sizeof(SECURITY_ATTRIBUTES), descriptor.get(), FALSE};
	HANDLE file = CreateFileW(draft.c_str(), GENERIC_WRITE, 0, &owner, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("the file cannot be made: " + path);
	DWORD wrote = 0;
	bool good = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &wrote, nullptr) != FALSE && wrote == text.size() && FlushFileBuffers(file) != FALSE;
	good = CloseHandle(file) != FALSE && good;
	if (good && MoveFileExW(draft.c_str(), place.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE) return;
	(void)DeleteFileW(draft.c_str());
	throw std::runtime_error("the file cannot be written: " + path);
}

} // namespace concordia::worker
#endif
