#pragma once
#include <functional>
#include <se_export.hpp>
#include <se_json.hpp>

#include <iosfwd>
#include <memory>
#include <optional>
#include <os.hpp>
#include <parser.hpp>
#include <project_loader.hpp>
#include <string>
#include <thread.hpp>
#include <vector>
#include <zip_archive.hpp>

#ifdef ENABLE_CLOUDVARS
extern std::string projectJSON;
#endif

#ifdef __XBOX__
#include <type_traits>
#include <utility>

// Allocator whose default construction leaves trivial types uninitialized, so vector::resize()
// doesn't zero-fill memory that is about to be overwritten by a file read.
template <typename T, typename A = std::allocator<T>>
class DefaultInitAllocator : public A {
    using traits = std::allocator_traits<A>;

  public:
    template <typename U>
    struct rebind {
        using other = DefaultInitAllocator<U, typename traits::template rebind_alloc<U>>;
    };
    using A::A;
    template <typename U>
    void construct(U *ptr) noexcept(std::is_nothrow_default_constructible<U>::value) {
        ::new (static_cast<void *>(ptr)) U;
    }
    template <typename U, typename... Args>
    void construct(U *ptr, Args &&...args) {
        traits::construct(static_cast<A &>(*this), ptr, std::forward<Args>(args)...);
    }
};
#endif

SE_EXPORT SE_Mutex &unzipStateMutex();

template <typename T>
class UnzipShared {
  public:
    UnzipShared(T initial) : value(initial) {}

    operator T() const {
        unzipStateMutex().lock();
        const T copy = value;
        unzipStateMutex().unlock();
        return copy;
    }

    UnzipShared &operator=(T next) {
        unzipStateMutex().lock();
        value = next;
        unzipStateMutex().unlock();
        return *this;
    }

  private:
    T value;
};

class SE_EXPORT Unzip {
  public:
    static UnzipShared<int> projectOpened;
    static void setLoadingState(const std::string &state);
    static std::string getLoadingState();
    static UnzipShared<bool> threadFinished;
    static std::string filePath;
    static UnzipShared<bool> UnpackedInSD;
    static std::unique_ptr<ZipArchive> zipArchive;
#ifdef __XBOX__
    using ZipBuffer = std::vector<char, DefaultInitAllocator<char>>;
#else
    using ZipBuffer = std::vector<char>;
#endif
    static ZipBuffer zipBuffer;
    static std::unique_ptr<ProjectLoader> loader;

    static std::optional<ProjectFormat> unpackedFormatHint;
    static ProjectFormat currentFormat;

    static void openScratchProject(void *arg);
    static std::vector<std::string> getProjectFiles(const std::string &directory);
    static std::vector<std::string> getProjectFolders(const std::string &directory);
    static bool isReservedFolderName(const std::string &name);
    static bool looksLikeUnpackedProject(const std::string &directory);
    static void migrateLegacyUnpacked();
    static std::string sanitizeGroupName(const std::string &name);
    static std::string findExternalIcon(const std::string &projectPath);
    static std::string findCachedIcon(const std::string &projectPath);
    static std::string findProjectIcon(const std::string &projectPath);
    static void clearCachedIcon(const std::string &projectPath);
    static void cacheProjectIcon();
    static bool moveProject(const std::string &oldPath, const std::string &newPath, std::string &error);
    static bool deleteProject(const std::string &projectPath);
    static void *getFileInSB3(const std::string &fileName, size_t *outSize = nullptr);
    static int openFile(std::istream *&file, ProjectFormat format);
    static bool load();
#ifdef __PLAYDATE__
    enum class LoadStep { Working,
                          Done,
                          Failed };
    static void beginStagedLoad();
    static LoadStep stepStagedLoad();
#endif
    static std::string getProjectName();
    static int askAllowDeny(const std::string &text);
    static int askAcceptOrCancel(const std::string &text);
    static bool extractProject(const std::string &zipPath, const std::string &destFolder,
                               const std::function<bool(size_t done, size_t total)> &progress = nullptr);
#ifdef __PLAYDATE__
    enum class ExtractStatus { Working,
                               Done,
                               Cancelled,
                               Failed };
    static ExtractStatus extractProjectStep(const std::string &zipPath, const std::string &destFolder, size_t &nextFile, size_t &totalFiles,
                                            int budgetMs, const std::function<bool()> &cancelled);
#endif
    static bool deleteProjectFolder(const std::string &directory);
    static std::string unpackedFolderFor(const std::string &projectPath);
    static bool unpacksByDefault();
    static sejson::Mut getSetting(const std::string &settingName);
    static sejson::Mut getProjectFileSetting(const std::string &settingName);

    static ProjectFormat detectFormat(const std::string &path);

    static std::string resolveZipProjectPath(const std::string &baseNoExt, ProjectFormat &format);
};
