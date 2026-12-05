#include <platforms/cloud/cloud_sandbox.hpp>

#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(__linux__)
#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#if __has_include(<linux/filter.h>) && __has_include(<linux/seccomp.h>) && __has_include(<sys/syscall.h>)
#define SE_CLOUD_HAVE_SECCOMP 1
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/syscall.h>
#endif

#if __has_include(<linux/landlock.h>) && __has_include(<sys/syscall.h>)
#define SE_CLOUD_HAVE_LANDLOCK 1
#include <linux/landlock.h>
#include <sys/syscall.h>
#endif

namespace {

int strictMode() {
    const char *value = std::getenv("SE_CLOUD_STRICT_SANDBOX");
    return value != nullptr && value[0] == '1';
}

bool setLimit(int resource, rlim_t value, std::string &error) {
    struct rlimit limit;
    if (getrlimit(resource, &limit) != 0) return false;
    if (limit.rlim_max != RLIM_INFINITY && limit.rlim_max < value) value = limit.rlim_max;
    limit.rlim_cur = value;
    if (setrlimit(resource, &limit) != 0) {
        error = std::string("setrlimit failed: ") + std::strerror(errno);
        return false;
    }
    return true;
}

#if defined(SE_CLOUD_HAVE_LANDLOCK)
int landlockCreateRuleset(const struct landlock_ruleset_attr *attr, size_t size, uint32_t flags) {
    return static_cast<int>(syscall(SYS_landlock_create_ruleset, attr, size, flags));
}

int landlockAddRule(int rulesetFd, enum landlock_rule_type type, const void *attr, uint32_t flags) {
    return static_cast<int>(syscall(SYS_landlock_add_rule, rulesetFd, type, attr, flags));
}

int landlockRestrictSelf(int rulesetFd, uint32_t flags) {
    return static_cast<int>(syscall(SYS_landlock_restrict_self, rulesetFd, flags));
}

bool allowPath(int rulesetFd, const std::string &path, uint64_t access, std::string &error) {
    int fd = open(path.c_str(), O_PATH | O_CLOEXEC);
    if (fd < 0) {
        if (errno == ENOENT) return true; // optional path, ignore
        error = "landlock: cannot open " + path + ": " + std::strerror(errno);
        return false;
    }

    // READ_DIR is only valid for directories. Landlock rejects file rules that
    // include it (for example /dev/null), so mask it off for non-directories.
    struct stat info = {};
    if (fstat(fd, &info) == 0 && !S_ISDIR(info.st_mode)) {
        access &= ~static_cast<uint64_t>(LANDLOCK_ACCESS_FS_READ_DIR);
    }

    struct landlock_path_beneath_attr rule = {};
    rule.allowed_access = access;
    rule.parent_fd = fd;

    const int result = landlockAddRule(rulesetFd, LANDLOCK_RULE_PATH_BENEATH, &rule, 0);
    close(fd);
    if (result != 0) {
        error = "landlock: cannot add rule for " + path + ": " + std::strerror(errno);
        return false;
    }
    return true;
}

bool applyLandlock(const Cloud::Options &options, std::string &error) {
    const int abi = landlockCreateRuleset(nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION);
    if (abi < 1) {
        error = "landlock is not supported by this kernel";
        return false;
    }

    uint64_t handled = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR |
                       LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_REMOVE_DIR |
                       LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_MAKE_CHAR |
                       LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG |
                       LANDLOCK_ACCESS_FS_MAKE_SOCK | LANDLOCK_ACCESS_FS_MAKE_FIFO |
                       LANDLOCK_ACCESS_FS_MAKE_BLOCK | LANDLOCK_ACCESS_FS_MAKE_SYM;
#if defined(LANDLOCK_ACCESS_FS_REFER)
    if (abi >= 2) handled |= LANDLOCK_ACCESS_FS_REFER;
#endif
#if defined(LANDLOCK_ACCESS_FS_TRUNCATE)
    if (abi >= 3) handled |= LANDLOCK_ACCESS_FS_TRUNCATE;
#endif
#if defined(LANDLOCK_ACCESS_FS_IOCTL_DEV)
    if (abi >= 5) handled |= LANDLOCK_ACCESS_FS_IOCTL_DEV;
#endif

    struct landlock_ruleset_attr attr = {};
    attr.handled_access_fs = handled;

    const int rulesetFd = landlockCreateRuleset(&attr, sizeof(attr), 0);
    if (rulesetFd < 0) {
        error = std::string("landlock: create_ruleset failed: ") + std::strerror(errno);
        return false;
    }

    const uint64_t readOnly = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR;
    const uint64_t readWrite = handled & ~(LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_BLOCK);

    bool ok = true;
    // System libraries, locale data, fonts shipped with the node and anything
    // else the loader might need after the sandbox is installed.
    const std::vector<std::string> readOnlyPaths = {
        "/usr", "/lib", "/lib64", "/lib32", "/bin", "/sbin", "/etc", "/proc", "/sys",
        options.runtimeDir, options.projectPath, "/dev/urandom", "/dev/random", "/dev/null",
    };
    for (const auto &path : readOnlyPaths) {
        if (!allowPath(rulesetFd, path, readOnly, error)) ok = false;
    }

    // The session directory is the only writable location.
    if (!allowPath(rulesetFd, options.sessionDir, readWrite, error)) ok = false;
    if (!allowPath(rulesetFd, options.sessionDir, readOnly, error)) ok = false;

    if (ok && prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        error = std::string("prctl(PR_SET_NO_NEW_PRIVS) failed: ") + std::strerror(errno);
        ok = false;
    }

    if (ok && landlockRestrictSelf(rulesetFd, 0) != 0) {
        error = std::string("landlock: restrict_self failed: ") + std::strerror(errno);
        ok = false;
    }

    close(rulesetFd);
    return ok;
}
#else
bool applyLandlock(const Cloud::Options &, std::string &error) {
    error = "landlock headers are not available in this build";
    return false;
}
#endif

#if defined(SE_CLOUD_HAVE_SECCOMP)
struct SockFilterBuilder {
    std::vector<struct sock_filter> instructions;

    void loadSyscall() {
        instructions.push_back(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)));
    }

    void deny(unsigned int syscallNumber) {
        instructions.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, syscallNumber, 0, 1));
        instructions.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM));
    }

    void allowAll() {
        instructions.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    }
};

bool applySeccomp(std::string &error) {
    struct sock_filter archCheck = BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch));
#if defined(__x86_64__)
    const unsigned int auditArch = AUDIT_ARCH_X86_64;
#elif defined(__aarch64__)
    const unsigned int auditArch = AUDIT_ARCH_AARCH64;
#elif defined(__i386__)
    const unsigned int auditArch = AUDIT_ARCH_I386;
#else
    const unsigned int auditArch = 0;
#endif

    if (auditArch == 0) {
        error = "seccomp: unsupported architecture";
        return false;
    }

    SockFilterBuilder builder;
    builder.instructions.push_back(archCheck);
    builder.instructions.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, auditArch, 1, 0));
    builder.instructions.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
    builder.loadSyscall();

    const unsigned int denied[] = {
#ifdef SYS_socket
        SYS_socket,
#endif
#ifdef SYS_socketcall
        SYS_socketcall,
#endif
#ifdef SYS_connect
        SYS_connect,
#endif
#ifdef SYS_bind
        SYS_bind,
#endif
#ifdef SYS_listen
        SYS_listen,
#endif
#ifdef SYS_accept
        SYS_accept,
#endif
#ifdef SYS_accept4
        SYS_accept4,
#endif
#ifdef SYS_sendto
        SYS_sendto,
#endif
#ifdef SYS_recvfrom
        SYS_recvfrom,
#endif
#ifdef SYS_sendmsg
        SYS_sendmsg,
#endif
#ifdef SYS_recvmsg
        SYS_recvmsg,
#endif
#ifdef SYS_sendmmsg
        SYS_sendmmsg,
#endif
#ifdef SYS_recvmmsg
        SYS_recvmmsg,
#endif
#ifdef SYS_getsockname
        SYS_getsockname,
#endif
#ifdef SYS_getpeername
        SYS_getpeername,
#endif
#ifdef SYS_setsockopt
        SYS_setsockopt,
#endif
#ifdef SYS_getsockopt
        SYS_getsockopt,
#endif
#ifdef SYS_execve
        SYS_execve,
#endif
#ifdef SYS_execveat
        SYS_execveat,
#endif
#ifdef SYS_ptrace
        SYS_ptrace,
#endif
#ifdef SYS_process_vm_readv
        SYS_process_vm_readv,
#endif
#ifdef SYS_process_vm_writev
        SYS_process_vm_writev,
#endif
#ifdef SYS_mount
        SYS_mount,
#endif
#ifdef SYS_umount2
        SYS_umount2,
#endif
#ifdef SYS_pivot_root
        SYS_pivot_root,
#endif
#ifdef SYS_chroot
        SYS_chroot,
#endif
#ifdef SYS_setns
        SYS_setns,
#endif
#ifdef SYS_unshare
        SYS_unshare,
#endif
#ifdef SYS_bpf
        SYS_bpf,
#endif
#ifdef SYS_keyctl
        SYS_keyctl,
#endif
#ifdef SYS_add_key
        SYS_add_key,
#endif
#ifdef SYS_request_key
        SYS_request_key,
#endif
#ifdef SYS_userfaultfd
        SYS_userfaultfd,
#endif
#ifdef SYS_perf_event_open
        SYS_perf_event_open,
#endif
#ifdef SYS_io_uring_setup
        SYS_io_uring_setup,
#endif
#ifdef SYS_io_uring_enter
        SYS_io_uring_enter,
#endif
#ifdef SYS_io_uring_register
        SYS_io_uring_register,
#endif
#ifdef SYS_kexec_load
        SYS_kexec_load,
#endif
#ifdef SYS_open_by_handle_at
        SYS_open_by_handle_at,
#endif
#ifdef SYS_name_to_handle_at
        SYS_name_to_handle_at,
#endif
#ifdef SYS_swapon
        SYS_swapon,
#endif
#ifdef SYS_swapoff
        SYS_swapoff,
#endif
#ifdef SYS_reboot
        SYS_reboot,
#endif
#ifdef SYS_init_module
        SYS_init_module,
#endif
#ifdef SYS_finit_module
        SYS_finit_module,
#endif
#ifdef SYS_delete_module
        SYS_delete_module,
#endif
#ifdef SYS_mknod
        SYS_mknod,
#endif
#ifdef SYS_mknodat
        SYS_mknodat,
#endif
        0,
    };

    for (unsigned int number : denied) {
        if (number == 0) continue;
        builder.deny(number);
    }
    builder.allowAll();

    struct sock_fprog program = {};
    program.len = static_cast<unsigned short>(builder.instructions.size());
    program.filter = builder.instructions.data();

    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        error = std::string("prctl(PR_SET_NO_NEW_PRIVS) failed: ") + std::strerror(errno);
        return false;
    }
    if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) != 0) {
        error = std::string("prctl(PR_SET_SECCOMP) failed: ") + std::strerror(errno);
        return false;
    }
    return true;
}
#else
bool applySeccomp(std::string &error) {
    error = "seccomp headers are not available in this build";
    return false;
}
#endif

} // namespace

namespace Cloud {

bool parentAlive(int parentPid) {
    if (parentPid <= 0) return true;
    if (kill(parentPid, 0) == 0) return true;
    return errno == EPERM;
}

bool applySandbox(const Options &options, bool strict, std::string &error) {
    (void)strict;
    if (!options.sandbox) return true;

    const bool mustSucceed = strictMode() != 0;

    if (options.parentPid > 0) {
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0) {
            error = std::string("prctl(PR_SET_PDEATHSIG) failed: ") + std::strerror(errno);
            if (mustSucceed) return false;
            std::fprintf(stderr, "[cloud] sandbox warning: %s\n", error.c_str());
        }
    }

    std::string limitError;
    bool limitsOk = true;
    limitsOk &= setLimit(RLIMIT_CORE, 0, limitError);
    limitsOk &= setLimit(RLIMIT_NOFILE, 256, limitError);
    // 1 GiB address space cap. Generous for large projects, but stops a single
    // malformed project from exhausting the host.
    limitsOk &= setLimit(RLIMIT_AS, static_cast<rlim_t>(1) << 30, limitError);
    if (!limitsOk) {
        error = limitError;
        if (mustSucceed) return false;
        std::fprintf(stderr, "[cloud] sandbox warning: %s\n", error.c_str());
    }

    std::string landlockError;
    const bool landlockOk = applyLandlock(options, landlockError);
    if (!landlockOk) {
        if (mustSucceed) {
            error = landlockError;
            return false;
        }
        std::fprintf(stderr, "[cloud] sandbox warning: %s\n", landlockError.c_str());
    }

    std::string seccompError;
    const bool seccompOk = applySeccomp(seccompError);
    if (!seccompOk) {
        if (mustSucceed) {
            error = seccompError;
            return false;
        }
        std::fprintf(stderr, "[cloud] sandbox warning: %s\n", seccompError.c_str());
    }

    return true;
}

} // namespace Cloud

#else // !__linux__

namespace Cloud {

bool parentAlive(int parentPid) {
    (void)parentPid;
    return true;
}

bool applySandbox(const Options &options, bool strict, std::string &error) {
    (void)strict;
    if (options.sandbox) {
        error = "sandboxing is only implemented on Linux";
        return false;
    }
    return true;
}

} // namespace Cloud

#endif // __linux__
