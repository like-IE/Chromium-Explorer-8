#include "shell.h"
#include <shellapi.h>

const ce8::Engine* LoadEngine() {
  const std::wstring file = ModuleDir()+L"\\ce8_engine.dll";
  HMODULE dll = LoadLibraryExW(file.c_str(),nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!dll) return nullptr;
  auto get = reinterpret_cast<ce8::GetEngine>(GetProcAddress(dll,"CE8_GetEngineV1"));
  // The module stays mapped until process exit, including CEF's thread cleanup.
  if (!get) return nullptr;
  const ce8::Engine* api = get();
  if (!ce8::IsValidEngine(api)) {
    SetLastError(ERROR_INVALID_FUNCTION);
    return nullptr;
  }
  return api;
}

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(),&argc);
  bool child = false;
  for (int i=1; argv && i<argc; ++i)
    if (wcsncmp(argv[i],L"--type=",7)==0 && argv[i][7]) child = true;
  if (argv) LocalFree(argv);
  if (child) {
    const ce8::Engine* engine = LoadEngine();
    return engine ? engine->run(instance,nullptr) : 1;
  }
  Shell shell(instance);
  return shell.Run(show);
}
