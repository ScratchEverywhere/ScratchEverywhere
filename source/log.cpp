#include <cerrno>
#include <cstring>
#include <fstream>
#include <iostream>
#include <log.hpp>
#include <os.hpp>
#include <renderer.hpp>
#if (defined(_WIN32) || defined(_WIN64) || defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__) && !defined(WEBOS) && !defined(LIBRETRO)) || (defined(__FreeBSD__) && !defined(__PS4__)) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__) || (defined(__sun) && defined(__SVR4))) && !defined(__XBOX__)
#ifndef SE_NO_LIBDLGMOD
#include <libdlgmod/libdlgmod.h>
#ifndef USE_LIBDLGMOD
#define USE_LIBDLGMOD
#endif
#endif
#endif

#ifdef __PS4__
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
#endif

#ifdef __XBOX__
#include <direct.h>
#include <platforms/xbox/compat.hpp>
#ifdef SE_XBOX_TRACE_LOG_HOST
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <runtime/udp_trace.hpp>
#endif
#endif

#if defined(__ANDROID__)
#include <android/log.h>
#define LOGCAT_TAG "ScratchEverywhere"
#endif

/**
 * See these lines, in libdlgmod's source code, for reference, where the 'BUTTON_TYPES' enum, below, is copied from:
 * https://github.com/samuelvenable/libdlgmod/blob/25d4dce0d65984a1c7dfea1ce633a4121b393f15/libdlgmod/win32/libdlgmod.cpp#L112-L120
 * https://github.com/samuelvenable/libdlgmod/blob/25d4dce0d65984a1c7dfea1ce633a4121b393f15/libdlgmod/macos/libdlgmod.mm#L49-L57
 * https://github.com/samuelvenable/libdlgmod/blob/25d4dce0d65984a1c7dfea1ce633a4121b393f15/libdlgmod/xlib/libdlgmod.cpp#L79-L87
 */
enum BUTTON_TYPES {
    BUTTON_ABORT,
    BUTTON_IGNORE,
    BUTTON_OK,
    BUTTON_CANCEL,
    BUTTON_YES,
    BUTTON_NO,
    BUTTON_RETRY
};

// PS4 implementation of logging
#ifdef __PS4__
void Log::log(std::string message) {
    char log[1024];
    snprintf(log, sizeof(log), "<SE!> %s\n", message.c_str());
    sceKernelDebugOutText(0, log);
}

void Log::logWarning(std::string message) {
    char log[1024];
    snprintf(log, sizeof(log), "<SE!> Warning: %s\n", message.c_str());
    sceKernelDebugOutText(0, log);
}

void Log::logError(std::string message) {
    char log[1024];
    snprintf(log, sizeof(log), "<SE!> Error: %s\n", message.c_str());
    sceKernelDebugOutText(0, log);
}

void Log::logCritical(std::string message, bool fatal) {
    char log[1024];
    if (fatal) {
        snprintf(log, sizeof(log), "<SE!> Fatal: %s\n", message.c_str());
    } else {
        snprintf(log, sizeof(log), "<SE!> Critical: %s\n", message.c_str());
    }
    sceKernelDebugOutText(0, log);
    // If fatal, exit the current SE! process instance:
    if (fatal) {
        sceSystemServiceLoadExec("exit", nullptr);
    }
}

void Log::writeToFile(std::string message) {
    std::string filePath = OS::getScratchFolderLocation() + "log.txt";
    std::ofstream logFile;
    logFile.open(filePath, std::ios::app);
    if (logFile.is_open()) {
        logFile << message << std::endl;
        logFile.close();
    } else {
        std::cerr << "Could not open log file: " << filePath << std::endl;
    }
}

void Log::deleteLogFile() {
    std::string filePath = OS::getScratchFolderLocation() + "/log.txt";
    if (std::remove(filePath.c_str()) != 0) {
        Log::logWarning("Failed to delete log file: " + std::string(std::strerror(errno)));
    }
}
#elif defined(__XBOX__)
static CRITICAL_SECTION log_cs;
static std::string lastLogWarning;
static std::string lastLogError;
static bool log_cs_inited = false;

#ifdef SE_XBOX_TRACE_LOG_HOST
static int trace_socket = -1;
static sockaddr_in trace_destination = {};
static unsigned trace_sequence = 0;
#endif

void Log::initNetworkTrace() {
#ifdef SE_XBOX_TRACE_LOG_HOST
    // The first log predates network initialization. Only the networking owner enables UDP.
    if (!log_cs_inited) return;
    EnterCriticalSection(&log_cs);
    if (trace_socket < 0) {
        const int candidate = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (candidate >= 0) {
            if (fcntl(candidate, F_SETFL, O_NONBLOCK) == 0) {
                trace_destination.sin_family = AF_INET;
                trace_destination.sin_port = htons(SE_XBOX_TRACE_LOG_PORT);
                trace_destination.sin_addr.s_addr = inet_addr(SE_XBOX_TRACE_LOG_HOST);
                trace_socket = candidate;
            } else {
                close(candidate);
            }
        }
    }
    LeaveCriticalSection(&log_cs);
#endif
}

void Log::closeNetworkTrace() {
#ifdef SE_XBOX_TRACE_LOG_HOST
    if (!log_cs_inited) return;
    EnterCriticalSection(&log_cs);
    if (trace_socket >= 0) close(trace_socket);
    trace_socket = -1;
    LeaveCriticalSection(&log_cs);
#endif
}

void Log::pollNetworkTrace() {
}
#ifndef SE_XBOX_LOG_TO_DISK
#define SE_XBOX_LOG_TO_DISK 1
#endif

static void xbox_append_log(const char *prefix, const std::string &msg) {
    if (!log_cs_inited) {
        InitializeCriticalSection(&log_cs);
        log_cs_inited = true;
    }
    EnterCriticalSection(&log_cs);
    // Screen logging is for bring-up only: the GPU owns presentation afterward.
    const bool startupScreen = xodk::graphics::gpu::GetFrontBuffer() == nullptr;
    if (prefix && strlen(prefix) > 0) {
        xodk::debug::output::Print("%s %s\n", prefix, msg.c_str());
        if (startupScreen) xodk::debug::screen::Print("%s %s\n", prefix, msg.c_str());
    } else {
        xodk::debug::output::Print("%s\n", msg.c_str());
        if (startupScreen) xodk::debug::screen::Print("%s\n", msg.c_str());
    }
#if SE_XBOX_LOG_TO_DISK
    _mkdir("E:\\ScratchEverywhere");
    FILE *f = fopen("E:\\ScratchEverywhere\\debug.txt", "a");
    if (f) {
        if (prefix && strlen(prefix) > 0) {
            fprintf(f, "%s %s\n", prefix, msg.c_str());
        } else {
            fprintf(f, "%s\n", msg.c_str());
        }
        fflush(f);
        fclose(f);
    }
#endif
#ifdef SE_XBOX_TRACE_LOG_HOST
    if (trace_socket >= 0) {
        // Keep datagrams small and never make logging wait for a receiver.
        char packet[se::telemetry::kUdpTraceMaxPacketBuffer];
        size_t length = 0;
        if (se::telemetry::formatUdpTracePacket(
                packet, sizeof(packet), trace_sequence++, GetTickCount(), prefix ? prefix : "", msg.c_str(), &length)) {
            (void)sendto(trace_socket, packet, length, MSG_DONTWAIT,
                              reinterpret_cast<const sockaddr *>(&trace_destination), sizeof(trace_destination));
        }
    }
#endif
    LeaveCriticalSection(&log_cs);
}

extern "C" void _xbox_assert(char const *const expression, char const *const file_name, char const *const function_name, unsigned long line) {
    char buf[512];
    snprintf(buf, sizeof(buf), "ASSERTION FAILED: '%s' in %s (%s:%lu)",
             expression ? expression : "",
             function_name ? function_name : "",
             file_name ? file_name : "",
             line);
    xbox_append_log("<ASSERT>", buf);
    Sleep(200);
    __asm__("cli\n1:\nhlt\njmp 1b\n");
}

void Log::log(std::string message) {
    xbox_append_log("<LOG>", message);
}

void Log::logWarning(std::string message) {
    if (lastLogWarning == message) return;
    lastLogWarning = message;
    xbox_append_log("<WARN>", message);
}

void Log::logError(std::string message) {
    if (lastLogError == message) return;
    lastLogError = message;
    xbox_append_log("<ERR>", message);
}

void Log::logCritical(std::string message, bool fatal) {
    if (!fatal && lastLogWarning == message) return;
    if (lastLogError == message) return;
    if (!fatal) lastLogWarning = message;
    else lastLogError = message;
    xbox_append_log(fatal ? "<FATAL>" : "<CRIT>", message);
}

void Log::writeToFile(std::string message) {
    xbox_append_log("", message);
}

void Log::deleteLogFile() {
#if SE_XBOX_LOG_TO_DISK
    remove("E:\\ScratchEverywhere\\debug.txt");
#endif
}

#elif defined(__ANDROID__)
static std::string lastLog;
void Log::log(std::string message) {
    if (lastLog == message) return;
    lastLog = message;

    __android_log_print(ANDROID_LOG_INFO, LOGCAT_TAG, "%s", message.c_str());
    writeToFile(message);
}

void Log::logWarning(std::string message) {
    if (lastLog == message) return;
    lastLog = message;

    __android_log_print(ANDROID_LOG_WARN, LOGCAT_TAG, "Warning: %s", message.c_str());
    writeToFile("<Warning> " + message);
}

void Log::logError(std::string message) {
    if (lastLog == message) return;
    lastLog = message;

    __android_log_print(ANDROID_LOG_ERROR, LOGCAT_TAG, "Error: %s", message.c_str());
    writeToFile("<Error> " + message);
}

void Log::logCritical(std::string message, bool fatal) {
    if (lastLog == message) return;
    lastLog = message;

    if (fatal) {
        __android_log_print(ANDROID_LOG_FATAL, LOGCAT_TAG, "Fatal: %s", message.c_str());
        writeToFile("<Fatal> " + message);

        // If fatal, exit the current SE! process instance:
        exit(0);
    } else {
        __android_log_print(ANDROID_LOG_ERROR, LOGCAT_TAG, "Critical: %s", message.c_str());
        writeToFile("<Critical> " + message);
    }
}

void Log::writeToFile(std::string message) {
    std::string filePath = OS::getScratchFolderLocation() + "log.txt";
    std::ofstream logFile;
    logFile.open(filePath, std::ios::app);
    if (logFile.is_open()) {
        logFile << message << std::endl;
        logFile.close();
    } else {
        std::cerr << "Could not open log file: " << filePath << std::endl;
    }
}

void Log::deleteLogFile() {
    std::string filePath = OS::getScratchFolderLocation() + "/log.txt";
    if (std::remove(filePath.c_str()) != 0) {
        Log::logWarning("Failed to delete log file: " + std::string(std::strerror(errno)));
    }
}

#else
static std::string lastLog;
void Log::log(std::string message) {
    if (lastLog == message) return;
    lastLog = message;
    std::cout << message << std::endl;
    writeToFile(message);
}

void Log::logWarning(std::string message) {
    if (lastLog == message) return;
    lastLog = message;
    std::cout << "\x1b[1;33m" << "Warning: " << message << "\x1b[0m" << std::endl;
    writeToFile("<Warning> " + message);
}

void Log::logError(std::string message) {
    if (lastLog == message) return;
    lastLog = message;
    std::cerr << "\x1b[1;31m" << "Error: " << message << "\x1b[0m" << std::endl;
    writeToFile("<Error> " + message);
}

/**
 * logCritical is a graphical error message
 * Has Abort-button-only when a Fatal Error
 * Adds Ignore button when not Fatal Error:
 */
void Log::logCritical(std::string message, bool fatal) {
    if (lastLog == message) return;
    lastLog = message;
    if (fatal) {
        std::cerr << "\x1b[1;31m" << "Fatal: " << message << "\x1b[0m" << std::endl;
        writeToFile("<Fatal> " + message);
    } else {
        std::cerr << "\x1b[1;31m" << "Critical: " << message << "\x1b[0m" << std::endl;
        writeToFile("<Critical> " + message);
    }
#ifdef USE_LIBDLGMOD
    // Retrieve caption text and button label strings for later use:
    const char *title = widget_get_caption();
    const char *abort = widget_get_button_name(BUTTON_ABORT);
    const char *ignore = widget_get_button_name(BUTTON_IGNORE);
    /**
     * FIXME: Replace "Fatal Error", "Critical Error", "Abort", and "Ignore"
     * hard-coded strings with localization support for various languages...
     */
    if (fatal) {
        // Titlebar caption text for fatal graphical errors:
        widget_set_caption("Fatal Error");
    } else {
        // Titlebar caption text for non-fatal graphical errors:
        widget_set_caption("Critical Error");
    }
    // 'Abort' button label for all graphical errors:
    widget_set_button_name(BUTTON_ABORT, "Abort");
    // 'Ignore' button label for non-fatal graphical errors:
    widget_set_button_name(BUTTON_IGNORE, "Ignore");
    // Show the error:
    show_error(message.c_str(), fatal);
    // Reset caption text and button labels to original strings:
    widget_set_caption(title);
    widget_set_button_name(BUTTON_ABORT, abort);
    widget_set_button_name(BUTTON_IGNORE, ignore);
#else
    // If fatal, exit the current SE! process instance:
    if (fatal) {
        exit(0);
    }
#endif
}

void Log::writeToFile(std::string message) {
    std::string filePath = OS::getScratchFolderLocation() + "log.txt";
    std::ofstream logFile;
    logFile.open(filePath, std::ios::app);
    if (logFile.is_open()) {
        logFile << message << std::endl;
        logFile.close();
    } else {
        std::cerr << "Could not open log file: " << filePath << std::endl;
    }
}

void Log::deleteLogFile() {
    std::string filePath = OS::getScratchFolderLocation() + "/log.txt";
    if (std::remove(filePath.c_str()) != 0) {
        Log::logWarning("Failed to delete log file: " + std::string(std::strerror(errno)));
    }
}
#endif