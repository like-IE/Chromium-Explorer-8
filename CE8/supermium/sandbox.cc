#include "content/public/app/sandbox_helper_win.h"
#include "sandbox/win/src/sandbox_types.h"

// Windows requires InitializeSandboxInfo and the sandbox library to be
// statically linked into the EXE, including in each renderer subprocess.
// The DLL invokes this entry point on its ContentMain thread.
extern "C" __declspec(dllexport) void CE8_InitSandboxV1(
    sandbox::SandboxInterfaceInfo* info) {
  content::InitializeSandboxInfo(info);
}
