#include "abdm_process.h"

#include <algorithm>
#include <sstream>
#include <utility>
#include <vector>

namespace ce8 {
namespace {
void Release(HANDLE& handle) {
  if (handle && handle != INVALID_HANDLE_VALUE)
    CloseHandle(handle);
  handle = nullptr;
}

std::string Encode(const std::wstring& text) {
  int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.c_str(), -1,
                              nullptr, 0, nullptr, nullptr);
  if (n < 2)
    return {};
  std::string result(n, '\0');
  WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.c_str(), -1,
                      result.data(), n, nullptr, nullptr);
  result.pop_back();
  return result;
}

bool ValidField(const std::string& value) {
  return value.find_first_of("\r\n\0", 0, 3) == std::string::npos;
}

bool Launch(const std::wstring& home, HANDLE input, HANDLE output, HANDLE& process) {
  const auto java = home + L"\\jre\\bin\\java.exe";
  if (GetFileAttributesW(java.c_str()) == INVALID_FILE_ATTRIBUTES ||
      GetFileAttributesW((home + L"\\lib\\ce8-worker.jar").c_str()) == INVALID_FILE_ATTRIBUTES ||
      GetFileAttributesW((home + L"\\lib\\abdm-core.jar").c_str()) == INVALID_FILE_ATTRIBUTES)
    return false;
  std::wstring line = L"\"" + java + L"\" -XX:-UsePerfData -Xmx128m -XX:ActiveProcessorCount=2"
      L" -Djava.awt.headless=true -Djava.net.useSystemProxies=true -Dfile.encoding=UTF-8"
      L" -Djava.io.tmpdir=\"" + home + L"\" -Duser.home=\"" + home +
      L"\" -cp \"" + home + L"\\lib\\*\" ce8.WorkerKt";
  STARTUPINFOEXW si = {};
  si.StartupInfo.cb = sizeof(si);
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = input;
  si.StartupInfo.hStdOutput = output;
  si.StartupInfo.hStdError = output;
  SIZE_T bytes = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
  std::vector<unsigned char> attrs(bytes);
  si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrs.data());
  if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &bytes))
    return false;
  HANDLE allowed[] = {input, output};
  PROCESS_INFORMATION pi = {};
  const bool ok = UpdateProcThreadAttribute(si.lpAttributeList, 0,
      PROC_THREAD_ATTRIBUTE_HANDLE_LIST, allowed, sizeof(allowed), nullptr, nullptr) &&
      CreateProcessW(java.c_str(), line.data(), nullptr, nullptr, TRUE,
                     CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                     nullptr, home.c_str(), &si.StartupInfo, &pi);
  DeleteProcThreadAttributeList(si.lpAttributeList);
  Release(pi.hThread);
  process = pi.hProcess;
  return ok;
}
}  // namespace

AbdmProcess::~AbdmProcess() {
  Shutdown();
}

AbdmProcess::Exit AbdmProcess::Shutdown() {
  // Let the worker clean up its partial file on EOF. Keep draining its
  // output until exit, including when the owning browser loop has stopped.
  if (process_ && !finished())
    Control(DownloadDialog::Cancel);
  Release(input_);
  if (process_) {
    const ULONGLONG deadline = GetTickCount64() + 5000;
    Transfer ignored;
    do {
      exit_.wait = WaitForSingleObject(process_, 25);
      // Read the last record even if the process exited before our first wait.
      Poll(ignored);
    } while (exit_.wait == WAIT_TIMEOUT && GetTickCount64() < deadline);
    if (exit_.wait == WAIT_OBJECT_0)
      GetExitCodeProcess(process_, &exit_.code);
  }
  Release(output_);
  Release(process_);
  return exit_;
}

bool AbdmProcess::Start(const std::wstring& home, const std::string& url,
                        const std::wstring& path, int64_t expected, const std::string& etag) {
  const auto dest = Encode(path);
  if (process_ || finished() || dest.empty() ||
      (url.rfind("https://", 0) && url.rfind("http://", 0)) ||
      !ValidField(url) || !ValidField(dest) || !ValidField(etag))
    return false;
  auto message = url + "\n" + dest + "\n" + std::to_string(expected) + "\n" + etag + "\n";
  if (message.size() > 49152)
    return false;
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  HANDLE in = nullptr, out = nullptr;
  const bool started = CreatePipe(&in, &input_, &sa, 65536) &&
      SetHandleInformation(input_, HANDLE_FLAG_INHERIT, 0) &&
      CreatePipe(&output_, &out, &sa, 65536) &&
      SetHandleInformation(output_, HANDLE_FLAG_INHERIT, 0) &&
      Launch(home, in, out, process_);
  Release(in);
  Release(out);
  return started && Write(message);
}

bool AbdmProcess::Write(const std::string& message) {
  DWORD written = 0;
  return input_ && WriteFile(input_, message.data(), static_cast<DWORD>(message.size()),
                             &written, nullptr) && written == message.size();
}

bool AbdmProcess::Control(DownloadDialog::Command command) {
  if (finished())
    return false;
  switch (command) {
    case DownloadDialog::Pause: return Write("PAUSE\n");
    case DownloadDialog::Resume: return Write("RESUME\n");
    case DownloadDialog::Cancel: return Write("CANCEL\n");
    default: return false;
  }
}

bool AbdmProcess::Parse(const std::string& line, Transfer& t) {
  std::istringstream fields(line);
  std::string status;
  fields >> status;
  if (status == "ERROR" || status == "CANCELLED") {
    exit_.reply = status == "CANCELLED" ? Reply::Cancelled : Reply::Error;
    t.state = status == "CANCELLED" ? Transfer::Cancelled : Transfer::Interrupted;
    t.resumable = false;
    return true;
  }
  Transfer next;
  if (status == "DONE") {
    if (!(fields >> next.received) || next.received < 0)
      return false;
    next.state = Transfer::Complete;
    next.total = next.received;
    next.speed = t.speed;
    exit_.reply = Reply::Done;
  } else if (status == "ACTIVE" || status == "PAUSED" || status == "BUSY") {
    int count;
    if (!(fields >> next.received >> next.total >> next.speed >> count) ||
        next.received < 0 || next.speed < 0 || count < 0)
      return false;
    next.parallel = count > 1;
    next.resumable = status != "BUSY";
    if (status == "PAUSED")
      next.state = Transfer::Paused;
    if (next.speed && next.total >= next.received)
      next.seconds = (next.total - next.received) / next.speed;
    for (int i = 0; i < (std::min)(count, 64); ++i) {
      Transfer::Range r;
      if (!(fields >> r.offset >> r.bytes) || r.offset < 0 || r.bytes < 0)
        return false;
      next.ranges.push_back(r);
    }
  } else {
    return false;
  }
  t = std::move(next);
  return true;
}

bool AbdmProcess::Poll(Transfer& t) {
  if (!process_ || finished())
    return false;
  bool changed = false;
  DWORD available = 0;
  while (PeekNamedPipe(output_, nullptr, 0, nullptr, &available, nullptr) && available) {
    char chunk[4096];
    DWORD received = 0;
    if (!ReadFile(output_, chunk, (std::min)(available, DWORD{sizeof(chunk)}), &received, nullptr) ||
        !received)
      break;
    buffer_.append(chunk, received);
    for (;;) {
      auto end = buffer_.find('\n');
      if (end == std::string::npos)
        break;
      changed |= Parse(buffer_.substr(0, end), t);
      buffer_.erase(0, end + 1);
      if (finished())
        return true;
    }
    if (buffer_.size() > 8192)
      buffer_.clear();
  }
  // Recheck after observing process exit. A last buffered DONE can race the peek.
  if (WaitForSingleObject(process_, 0) == WAIT_OBJECT_0 &&
      (!PeekNamedPipe(output_, nullptr, 0, nullptr, &available, nullptr) || !available)) {
    exit_.reply = Reply::Disconnected;
    t.state = Transfer::Interrupted;
    t.resumable = false;
    return true;
  }
  return changed;
}
}  // namespace ce8
