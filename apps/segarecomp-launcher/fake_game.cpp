// SEG-057-T002: test double of a generated native program (never shipped). Its exit status models the run of the entry it sits in:
// <entry>/policy.txt names the policy it was built for; FAKE_OPT_EXIT / FAKE_COMPAT_EXIT give the status of an Optimized / Compatibility program.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

int main(int argc, char **argv) {
  if (const char *log = std::getenv("FAKE_GAME_ARGS_LOG")) {   // ADR 0390: what the launcher passed to the program
    std::ofstream line(log, std::ios::app);
    for (int i = 1; i < argc; ++i) line << argv[i] << '\n';
  }
  if (const char *log = std::getenv("FAKE_GAME_LOG")) std::ofstream(log, std::ios::app) << argv[0] << '\n';  // SEG-069-T005: which executable was started
  // SEG-122: which identities the launcher handed to the program (the effective image digest, the profile identity (the original library digest of a Patched variant), the window title).
  if (const char *log = std::getenv("FAKE_GAME_ENV_LOG")) {
    const auto get = [](const char *name) { const char *v = std::getenv(name); return std::string(v != nullptr ? v : "-"); };
    std::ofstream(log, std::ios::app) << "rom=" << get("SEGARECOMP_ROM_SHA256") << " library=" << get("SEGARECOMP_PROFILE_ID") << " title=" << get("SEGARECOMP_GAME_TITLE") << " patch=" << get("SEGARECOMP_PATCH_ID") << " pws=" << get("SEGARECOMP_PATCH_WIDESCREEN") << " pside=" << get("SEGARECOMP_PATCH_SIDE_STYLE") << '\n';
  }
  // SEG-146-T006: the session recorder's environment the launcher handed to the program (--record / --replay / --allow-variant).
  if (const char *log = std::getenv("FAKE_GAME_SESSION_LOG")) {
    const auto get = [](const char *name) { const char *v = std::getenv(name); return std::string(v != nullptr ? v : "-"); };
    std::ofstream(log, std::ios::app) << "record=" << get("SEGARECOMP_RECORD") << " replay=" << get("SEGARECOMP_REPLAY") << " variant=" << get("SEGARECOMP_ALLOW_VARIANT") << " save_dir=" << get("SEGARECOMP_SAVE_DIR")
                                      << " host=" << get("SEGARECOMP_NET_HOST") << " join=" << get("SEGARECOMP_NET_JOIN") << " code=" << get("SEGARECOMP_NET_CODE") << " delay=" << get("SEGARECOMP_NET_DELAY") << '\n';
  }
  // SEG-117: models the in-game Video menu changing the shared viewer settings file during a play (the real viewer rewrites the same file on exit).
  if (const char *mode = std::getenv("FAKE_VIEWER_WIDESCREEN"); mode != nullptr && std::getenv("SEGARECOMP_VIEWER_SETTINGS") != nullptr) {
    const std::filesystem::path file = std::getenv("SEGARECOMP_VIEWER_SETTINGS");
    std::string kept, line;
    std::ifstream in(file);
    while (std::getline(in, line)) if (line.rfind("video.widescreen=", 0) != 0) kept += line + '\n';
    in.close();
    std::ofstream(file, std::ios::trunc) << kept << "video.widescreen=" << mode << '\n';
  }
  if (std::getenv("FAKE_VIEWER_DAMAGE") != nullptr && std::getenv("SEGARECOMP_VIEWER_SETTINGS") != nullptr)  // a truncated / garbage file
    std::ofstream(std::getenv("SEGARECOMP_VIEWER_SETTINGS"), std::ios::trunc) << "garbage \xff\xfe\n\n=\n";
  std::string policy;
  std::ifstream(std::filesystem::path(argv[0]).parent_path() / "policy.txt") >> policy;
  if (const char *log = std::getenv("FAKE_GAME_RESUME_LOG")) {   // whether the launcher asked this run to resume
    const char *v = std::getenv("SEGARECOMP_RESUME");
    std::ofstream(log, std::ios::app) << policy << " resume=" << (v != nullptr ? v : "-") << '\n';
  }
  const char *stop = std::getenv("FAKE_GENESIS_STOP");   // "1": an Optimized program stops; "all": every program does
  if (stop != nullptr && (policy == "optimized" || std::string(stop) == "all")) {   // ADR 0383: how a Genesis program says it reached code its build left out
    if (std::getenv("FAKE_KEEP_MOMENT") != nullptr && std::getenv("SEGARECOMP_AUTO_SAVE") != nullptr)   // the viewer's line for the moment it kept
      std::puts("VIEWER_STATE {\"event\":\"save\",\"slot\":6,\"status\":\"ok\",\"detail\":\"auto.sgstate\"}");
    std::puts("{\"result\":\"stop\",\"stop_class\":\"unresolved_indirect_target\"}");
    return 0;   // as the real viewer does
  }
  const char *code = std::getenv(policy == "optimized" ? "FAKE_OPT_EXIT" : "FAKE_COMPAT_EXIT");
  return code ? std::atoi(code) : 0;
}
