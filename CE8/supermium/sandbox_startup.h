#pragma once

namespace ce8 {
// The statically linked EXE supplies the services. Without a shared section,
// InitializeSandboxInfo would return a broker even for a utility subprocess.
// Leave those children to ContentMain's own policy. A renderer always needs
// target services, regardless of command-line overrides or OS version.
template <class Command, class Info, class NeedsTarget, class Initialize>
bool PrepareSandbox(const Command& command, bool has_host, Info& info,
                    NeedsTarget needs_target, Initialize initialize) {
  const auto type = command.GetSwitchValueASCII("type");
  const bool browser = type.empty();
  if (browser != has_host || (browser && command.HasSwitch("type")) ||
      command.HasSwitch("no-sandbox") || command.HasSwitch("legacy-sandbox") ||
      command.HasSwitch("single-process") ||
      (browser && (command.HasSwitch("disable-gpu-sandbox") ||
                   command.HasSwitch("in-process-gpu")))) {
    return false;
  }
  if (!browser) {
    // Reject unknown roles before passing them to SandboxTypeFromCommandLine.
    if (type != "renderer" && type != "utility" && type != "gpu-process")
      return false;
    if (!needs_target(command))
      return type != "renderer" && !info.broker_services && !info.target_services;
  }
  initialize(&info);
  return browser ? info.broker_services && !info.target_services
                 : info.target_services && !info.broker_services;
}
}  // namespace ce8
