#pragma once

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

namespace setup {
namespace fs = std::filesystem;
#ifdef CE8_CEF_TEST
inline constexpr char kPackageMagic[] = "CE8TST01";
inline constexpr bool kRegression = true;
#else
inline constexpr char kPackageMagic[] = "CE8PKG01";
inline constexpr bool kRegression = false;
#endif
using Digest = std::array<unsigned char, 32>;
using Progress = std::function<void(int, int)>;
enum class Result { Ok, Cancelled, Invalid, Exists, Disk, Hash, Cleanup };

inline void Check(bool ok, Result result = Result::Invalid) {
  if (!ok)
    throw result;
}

class Hash {
 public:
  Hash() {
    Check(BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0);
    if (BCryptCreateHash(alg_, &handle_, nullptr, 0, nullptr, 0, 0) < 0) {
      BCryptCloseAlgorithmProvider(alg_, 0);
      throw Result::Hash;
    }
  }
  Hash(const Hash&) = delete;
  ~Hash() {
    BCryptDestroyHash(handle_);
    BCryptCloseAlgorithmProvider(alg_, 0);
  }
  void Add(unsigned char* data, DWORD size) {
    Check(BCryptHashData(handle_, data, size, 0) >= 0, Result::Hash);
  }
  Digest Finish() {
    Digest out{};
    Check(BCryptFinishHash(handle_, out.data(), static_cast<ULONG>(out.size()), 0) >= 0,
          Result::Hash);
    return out;
  }

 private:
  BCRYPT_ALG_HANDLE alg_ = nullptr;
  BCRYPT_HASH_HANDLE handle_ = nullptr;
};

inline bool ValidPath(const std::string& name) {
  if (name.empty() || name.back() == '/' || name.size() > 220 ||
      name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                             "0123456789-+_./ $()@") != std::string::npos)
    return false;
  for (size_t start = 0; start < name.size();) {
    size_t end = name.find('/', start);
    std::string part = name.substr(start, end - start);
    if (part.empty() || part.front() == ' ' || part.front() == '.' ||
        part.back() == ' ' || part.back() == '.')
      return false;
    part = part.substr(0, part.find('.'));
    for (char& c : part)
      if (c >= 'a' && c <= 'z')
        c -= 'a' - 'A';
    if (part == "CON" || part == "NUL" || part == "PRN" || part == "AUX" ||
        (part.size() == 4 && (part.find("COM") == 0 || part.find("LPT") == 0) &&
         part.back() >= '0' && part.back() <= '9'))
      return false;
    if (end == std::string::npos)
      break;
    start = end + 1;
  }
  return true;
}

struct Payload {
  uint64_t start = 0;
  uint64_t end = 0;
  uint32_t count = 0;
  explicit Payload(std::ifstream& input) {
    input.seekg(0, std::ios::end);
    if (input.tellg() < 20)
      return;
    end = static_cast<uint64_t>(input.tellg()) - 20;
    input.seekg(end);
    char magic[8]{};
    input.read(reinterpret_cast<char*>(&start), 8);
    input.read(reinterpret_cast<char*>(&count), 4);
    input.read(magic, 8);
    if (!input || std::string(magic, 8) != kPackageMagic || start >= end || count > 20000)
      count = 0;
  }
};

struct Entry {
  fs::path path;
  uint64_t size;
  Digest digest;
};

// Publish a new directory in one move. Never merge with or remove a previous
// installation. Rollback touches only entries successfully created by this run.
inline Result Install(const fs::path& source, const fs::path& target, bool verify,
                      const std::atomic<bool>& cancelled, Progress progress) {
  std::vector<Entry> files;
  std::vector<fs::path> folders;
  Result result = Result::Disk;
  try {
    std::ifstream in(source, std::ios::binary);
    Payload payload(in);
    Check(payload.count && target.is_absolute() && target.has_filename());
    Check(!fs::exists(target), Result::Exists);
    Check(fs::space(target.parent_path()).available >= payload.end - payload.start, Result::Disk);
    auto stage = target;
    stage += L".install-" + std::to_wstring(GetCurrentProcessId());
    auto stop = [&] { Check(!cancelled.load(), Result::Cancelled); };
    stop();
    progress(0, 0);
    files.reserve(payload.count);
    Check(CreateDirectoryW(stage.c_str(), nullptr) != FALSE, Result::Disk);
    folders.push_back(stage);
    progress(1, 1);
    in.seekg(payload.start);
    std::vector<unsigned char> buf(256 * 1024);
    int previous = 1;
    auto read = [&](std::istream& stream, void* data, size_t bytes) {
      Check(bool(stream.read(static_cast<char*>(data), bytes)));
    };
    uint64_t done = 0;
    auto copy = [&](std::istream& input, const Entry& file, HANDLE handle) {
      Hash hash;
      for (uint64_t left = file.size; left;) {
        stop();
        const DWORD n = static_cast<DWORD>((std::min)(left, uint64_t(buf.size())));
        read(input, buf.data(), n);
        hash.Add(buf.data(), n);
        if (handle) {
          DWORD written = 0;
          Check(WriteFile(handle, buf.data(), n, &written, nullptr) && written == n, Result::Disk);
        }
        left -= n;
        done += n;
        int pct = 2 + int(96.0 * done / (payload.end - payload.start) / (verify ? 2 : 1));
        if (pct != previous) {
          progress(handle ? 2 : 3, pct);
          previous = pct;
        }
      }
      Check(hash.Finish() == file.digest, Result::Hash);
    };
    for (uint32_t i = 0; i < payload.count; ++i) {
      stop();
      uint32_t length;
      Entry file{};
      read(in, &length, 4);
      read(in, &file.size, 8);
      read(in, file.digest.data(), 32);
      Check(length && length <= 220);
      std::string name(length, '\0');
      read(in, name.data(), length);
      const auto pos = static_cast<uint64_t>(in.tellg());
      Check(ValidPath(name) && pos <= payload.end && file.size <= payload.end - pos);
      const fs::path relative(name);
      fs::path parent = stage;
      for (const auto& part : relative.parent_path()) {
        parent /= part;
        if (CreateDirectoryW(parent.c_str(), nullptr)) {
          folders.push_back(parent);
        } else {
          Check(GetLastError() == ERROR_ALREADY_EXISTS &&
                std::find(folders.begin(), folders.end(), parent) != folders.end() &&
                !(GetFileAttributesW(parent.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT), Result::Disk);
        }
      }
      file.path = stage / relative;
      HANDLE out = CreateFileW(file.path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
      Check(out != INVALID_HANDLE_VALUE, Result::Disk);
      try {
        files.push_back(std::move(file));
        copy(in, files.back(), out);
      } catch (...) {
        CloseHandle(out);
        throw;
      }
      Check(CloseHandle(out) != FALSE, Result::Disk);
    }
    Check(static_cast<uint64_t>(in.tellg()) == payload.end);
    if (verify) {
      for (const auto& file : files) {
        stop();
        std::ifstream check(file.path, std::ios::binary);
        Check(check && fs::file_size(file.path) == file.size, Result::Hash);
        copy(check, file, nullptr);
      }
    }
    Check(fs::is_regular_file(stage / L"cexplore.exe") &&
          fs::is_regular_file(stage / L"ce8_engine.dll"));
    progress(4, 99);
    stop();
    Check(MoveFileW(stage.c_str(), target.c_str()) != FALSE, Result::Disk);
    progress(4, 100);
    return Result::Ok;
  } catch (Result reason) {
    result = reason;
  } catch (...) {
    result = Result::Disk;
  }
  for (const auto& file : files)
    if (!DeleteFileW(file.path.c_str()))
      result = Result::Cleanup;
  for (auto it = folders.rbegin(); it != folders.rend(); ++it)
    if (!RemoveDirectoryW(it->c_str()))
      result = Result::Cleanup;
  return result;
}
}  // namespace setup
