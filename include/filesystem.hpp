#pragma once
#include <nonstd/expected.hpp>
#include <se_export.hpp>
#include <string>
#include <vector>

namespace FileSystem {
/**
 * Create a directory.
 * @param path The path of the directory to create.
 */
SE_EXPORT nonstd::expected<void, std::string> createDirectory(const std::string &path);

/**
 * Renames/moves a file.
 * @param originalPath The original/current path of the file.
 * @param newPath The path to move/rename the file to.
 */
SE_EXPORT void renameFile(const std::string &originalPath, const std::string &newPath);

/**
 * Deletes a single file. Does nothing if it doesn't exist.
 * @param path The path of the file to delete.
 */
SE_EXPORT void removeFile(const std::string &path);

/**
 * Remove a directory recursively.
 * @param path The path of the directory to remove.
 */
SE_EXPORT nonstd::expected<void, std::string> removeDirectory(const std::string &path);

/**
 * Check if a file exists.
 * @param path The path of the file to check.
 * @return `true` if the file exists, `false` otherwise.
 */
SE_EXPORT bool fileExists(const std::string &path);

/**
 * Get the parent path of a given path.
 * @param path The path of the file or directory.
 * @return The parent path of the given path.
 */
SE_EXPORT std::string parentPath(const std::string &path);

/**
 * List all files in a directory.
 * @param path The path of the directory.
 * @return A vector containing all files and folders within the directory.
 */
SE_EXPORT nonstd::expected<std::vector<std::string>, std::string> listDirectory(const std::string &path);

/**
 * Check if a path is a directory.
 * @param path The path to check.
 */
SE_EXPORT bool isDirectory(const std::string &path);

SE_EXPORT long getFileSize(const std::string &path);
SE_EXPORT long getDirectorySize(const std::string &path, bool *cancel = nullptr);
SE_EXPORT long fileModifiedTime(const std::string &path);
SE_EXPORT std::string formatFilesize(long bytes);
}; // namespace FileSystem
