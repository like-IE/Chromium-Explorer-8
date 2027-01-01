// Native decision tests only. The real per-process sandbox still needs to be
// verified with the full Supermium build on each supported OS.
#include "../supermium/sandbox_startup.h"

#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace {
using Text = std::string_view;
struct Command {
  Text type;
  Text flag;
  Text GetSwitchValueASCII(Text name) const { return name == "type" ? type : Text{}; }
  bool HasSwitch(Text name) const { return name == flag || (name == "type" && !type.empty()); }
};
struct Services {
  bool broker_services = false;
  bool target_services = false;
};
int cases = 0;
void Check(Command command, bool host, bool needs_target, Services supplied,
           bool accepted, int expected_policy_calls, int expected_init_calls) {
  int queries = 0;
  int calls = 0;
  Services info;
  bool result = ce8::PrepareSandbox(
      command, host, info,
      [&](const Command&) { ++queries; return needs_target; },
      [&](Services* dest) { ++calls; *dest = supplied; });
  ++cases;
  if (result != accepted || queries != expected_policy_calls || calls != expected_init_calls ||
      (!calls && (info.broker_services || info.target_services))) {
    std::fprintf(stderr, "Failed sandbox startup case %d\n", cases);
    std::exit(1);
  }
}
}  // namespace

int main() {
  const Services broker{true, false}, target{false, true};
  Check({}, true, false, broker, true, 0, 1);
  Check({}, true, false, target, false, 0, 1);
  Check({}, true, false, {}, false, 0, 1);
  Check({}, false, false, broker, false, 0, 0);
  Check({"", "type"}, true, false, broker, false, 0, 0);
  Check({"renderer", ""}, true, true, target, false, 0, 0);
  Check({"unknown", ""}, false, true, target, false, 0, 0);
  for (Text type : {"renderer", "gpu-process", "utility"}) {
    Check({type, ""}, false, true, target, true, 1, 1);
    Check({type, ""}, false, true, broker, false, 1, 1);
    Check({type, ""}, false, true, {}, false, 1, 1);
    Check({type, ""}, false, true, {true, true}, false, 1, 1);
  }
  Check({"renderer", ""}, false, false, broker, false, 1, 0);
  Check({"utility", ""}, false, false, broker, true, 1, 0);
  Check({"gpu-process", "disable-gpu-sandbox"}, false, false, broker, true, 1, 0);
  for (Text flag : {"no-sandbox", "single-process", "legacy-sandbox"}) {
    Check({"", flag}, true, false, broker, false, 0, 0);
    Check({"renderer", flag}, false, true, target, false, 0, 0);
  }
  for (Text flag : {"in-process-gpu", "disable-gpu-sandbox"})
    Check({"", flag}, true, false, broker, false, 0, 0);
  std::printf("PASS sandbox startup decisions %d\n", cases);
}
