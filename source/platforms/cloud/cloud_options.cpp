#include <platforms/cloud/cloud_options.hpp>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace Cloud {
namespace {

bool takeValue(int argc, char **argv, int &index, const std::string &argument, std::string &out, std::string &error) {
    const std::string prefix = argument + "=";
    if (argument.rfind(prefix, 0) == 0) {
        out = argument.substr(prefix.size());
        return true;
    }
    if (index + 1 >= argc) {
        error = argument + " requires a value";
        return false;
    }
    out = argv[++index];
    return true;
}

} // namespace

void printUsage(const char *argv0) {
    std::fprintf(stderr,
                 "SE! Cloud instance node\n"
                 "Usage: %s --cloud-node --session-dir DIR --project PATH [options]\n"
                 "\n"
                 "Options:\n"
                 "  --session-dir DIR     Per-client scratch directory (created by the gateway)\n"
                 "  --project PATH        .sb3/.sb2/.sb or extracted project directory\n"
                 "  --runtime-dir DIR     Directory containing gfx/ and the binary (default: .)\n"
                 "  --parent-pid PID      Exit when this process disappears\n"
                 "  --max-seconds N       Hard runtime limit (0 = unlimited)\n"
                 "  --sandbox MODE        off | best-effort | strict (default: best-effort)\n"
                 "  --no-sandbox          Alias for --sandbox off\n"
                 "  --dump-protocol       Write every outgoing message to DIR/protocol.ndjson\n"
                 "  --help                Show this help\n",
                 argv0);
}

bool parseOptions(int argc, char **argv, Options &options, std::string &error) {
    bool sawNodeFlag = false;
    std::string sandboxMode = "best-effort";

    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];

        if (argument == "--cloud-node" || argument == "--cloud-worker") {
            sawNodeFlag = true;
        } else if (argument == "--help" || argument == "-h") {
            error = "help";
            return false;
        } else if (argument == "--session-dir" || argument.rfind("--session-dir=", 0) == 0) {
            if (!takeValue(argc, argv, i, argument, options.sessionDir, error)) return false;
        } else if (argument == "--project" || argument.rfind("--project=", 0) == 0) {
            if (!takeValue(argc, argv, i, argument, options.projectPath, error)) return false;
        } else if (argument == "--runtime-dir" || argument.rfind("--runtime-dir=", 0) == 0) {
            if (!takeValue(argc, argv, i, argument, options.runtimeDir, error)) return false;
        } else if (argument == "--parent-pid" || argument.rfind("--parent-pid=", 0) == 0) {
            std::string value;
            if (!takeValue(argc, argv, i, argument, value, error)) return false;
            options.parentPid = std::atoi(value.c_str());
        } else if (argument == "--max-seconds" || argument.rfind("--max-seconds=", 0) == 0) {
            std::string value;
            if (!takeValue(argc, argv, i, argument, value, error)) return false;
            options.maxSeconds = std::atoi(value.c_str());
        } else if (argument == "--sandbox" || argument.rfind("--sandbox=", 0) == 0) {
            if (!takeValue(argc, argv, i, argument, sandboxMode, error)) return false;
        } else if (argument == "--no-sandbox") {
            sandboxMode = "off";
        } else if (argument == "--dump-protocol") {
            options.dumpProtocol = true;
        } else {
            error = "unknown argument: " + argument;
            return false;
        }
    }

    if (!sawNodeFlag) {
        error = "missing --cloud-node";
        return false;
    }
    if (options.sessionDir.empty()) {
        error = "--session-dir is required";
        return false;
    }
    if (options.projectPath.empty()) {
        error = "--project is required";
        return false;
    }

    std::error_code ec;
    if (!std::filesystem::is_directory(options.sessionDir, ec)) {
        error = "session directory does not exist: " + options.sessionDir;
        return false;
    }
    if (!std::filesystem::exists(options.projectPath, ec)) {
        error = "project does not exist: " + options.projectPath;
        return false;
    }

    if (options.runtimeDir.empty()) options.runtimeDir = ".";
    options.sessionDir = std::filesystem::absolute(options.sessionDir, ec).string();
    options.projectPath = std::filesystem::absolute(options.projectPath, ec).string();
    options.runtimeDir = std::filesystem::absolute(options.runtimeDir, ec).string();

    if (sandboxMode == "off" || sandboxMode == "none") {
        options.sandbox = false;
    } else if (sandboxMode == "best-effort" || sandboxMode == "strict") {
        options.sandbox = true;
    } else {
        error = "invalid --sandbox mode: " + sandboxMode;
        return false;
    }

    if (sandboxMode == "strict") setenv("SE_CLOUD_STRICT_SANDBOX", "1", 1);

    return true;
}

} // namespace Cloud
