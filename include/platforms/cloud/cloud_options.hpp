#pragma once
#include <string>

namespace Cloud {

/**
 * Everything the instance node needs to know at startup. The gateway is
 * responsible for downloading/validating the project and for creating the
 * session directory; the node never touches the network.
 */
struct Options {
    std::string sessionDir;
    std::string projectPath;
    std::string runtimeDir;
    int parentPid = 0;
    int maxSeconds = 0;
    int inFd = 0;
    int outFd = 1;
    bool sandbox = true;
    bool dumpProtocol = false;
};

/**
 * Parses `--cloud-node` style arguments. Returns false and fills `error` for
 * invalid usage (the caller prints usage and exits).
 */
bool parseOptions(int argc, char **argv, Options &options, std::string &error);

void printUsage(const char *argv0);

} // namespace Cloud
