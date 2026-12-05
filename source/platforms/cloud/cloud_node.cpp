#include <platforms/cloud/cloud_node.hpp>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <unistd.h>

#include <audio.hpp>
#include <log.hpp>
#include <platforms/cloud/cloud_options.hpp>
#include <platforms/cloud/cloud_sandbox.hpp>
#include <platforms/cloud/cloud_session.hpp>
#include <platforms/os.hpp>
#include <runtime.hpp>
#include <speech_manager.hpp>
#include <unzip.hpp>

namespace {

volatile std::sig_atomic_t g_signal = 0;

void handleSignal(int) {
    g_signal = 1;
}

} // namespace

namespace Cloud {

int runNode(int argc, char **argv) {
    Options options;
    std::string error;
    if (!parseOptions(argc, argv, options, error)) {
        if (error != "help") std::fprintf(stderr, "[cloud] %s\n\n", error.c_str());
        printUsage(argv[0]);
        return error == "help" ? 0 : 2;
    }

    std::signal(SIGPIPE, SIG_IGN);

    // The runtime logs through std::cout. Reserve the real stdout for protocol
    // frames and point the process stdout at stderr so log lines stay visible
    // in the gateway's node log instead of corrupting the stream.
    const int protocolOut = dup(STDOUT_FILENO);
    const int protocolIn = dup(STDIN_FILENO);
    if (protocolOut < 0 || protocolIn < 0) {
        std::fprintf(stderr, "[cloud] failed to duplicate stdio handles\n");
        return 1;
    }
    dup2(STDERR_FILENO, STDOUT_FILENO);
    options.outFd = protocolOut;
    options.inFd = protocolIn;

    if (!options.runtimeDir.empty()) {
        std::error_code ec;
        std::filesystem::current_path(options.runtimeDir, ec);
        if (ec) {
            std::fprintf(stderr, "[cloud] cannot enter runtime directory '%s': %s\n", options.runtimeDir.c_str(), ec.message().c_str());
            return 1;
        }
    }

    const std::string dataDir = options.sessionDir + "/data";
    std::error_code ec;
    std::filesystem::create_directories(dataDir, ec);
    if (ec) {
        std::fprintf(stderr, "[cloud] cannot create data directory '%s': %s\n", dataDir.c_str(), ec.message().c_str());
        return 1;
    }
    setenv("XDG_CONFIG_HOME", dataDir.c_str(), 1);
    OS::customProjectsPath = new std::string(dataDir + "/");
    OS::loadedSettings = true;

    Session &session = Session::get();
    if (!session.start(options)) {
        std::fprintf(stderr, "[cloud] failed to start session protocol\n");
        return 1;
    }

    std::string sandboxError;
    if (!applySandbox(options, true, sandboxError)) {
        session.send({{"type", "error"}, {"fatal", true}, {"message", "sandbox: " + sandboxError}});
        session.shutdown(1, "sandbox: " + sandboxError);
        return 1;
    }

    Unzip::filePath = options.projectPath;

    if (!Scratch::initializeRuntime()) {
        session.send({{"type", "error"}, {"fatal", true}, {"message", "failed to initialize the runtime"}});
        session.shutdown(1, "runtime initialization failed");
        return 1;
    }

    session.setGreenFlagHandler([]() { Scratch::greenFlagClicked(); });
    session.setStopAllHandler([]() { Scratch::stopClicked(); });

    if (!Unzip::load()) {
        session.send({{"type", "error"}, {"fatal", true}, {"message", "failed to load the project"}});
        session.shutdown(1, "project load failed");
        return 1;
    }

    session.send({
        {"type", "ready"},
        {"width", Scratch::projectWidth},
        {"height", Scratch::projectHeight},
        {"fps", Scratch::FPS},
        {"sprites", Scratch::sprites.size()},
    });

    std::signal(SIGTERM, handleSignal);
    std::signal(SIGINT, handleSignal);

    std::atomic<bool> watchdogRunning{true};
    std::thread watchdog([&]() {
        const auto started = std::chrono::steady_clock::now();
        while (watchdogRunning.load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));

            if (g_signal != 0) {
                session.requestStop("signal");
                OS::toExit = true;
                break;
            }
            if (!parentAlive(options.parentPid)) {
                session.requestStop("gateway process exited");
                OS::toExit = true;
                break;
            }
            if (options.maxSeconds > 0) {
                const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count();
                if (elapsed >= options.maxSeconds) {
                    session.requestStop("session time limit reached");
                    OS::toExit = true;
                    break;
                }
            }
        }
    });

    Scratch::startScratchProject();

    watchdogRunning.store(false, std::memory_order_relaxed);
    if (watchdog.joinable()) watchdog.join();

    session.shutdown(0, session.stopReason());
    return 0;
}

} // namespace Cloud
