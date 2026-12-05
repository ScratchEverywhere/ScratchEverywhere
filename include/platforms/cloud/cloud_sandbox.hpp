#pragma once
#include <platforms/cloud/cloud_options.hpp>
#include <string>

namespace Cloud {

bool applySandbox(const Options &options, bool strict, std::string &error);

/**
 * @return true while the parent process id is alive (or when no pid was given).
 */
bool parentAlive(int parentPid);

} // namespace Cloud
