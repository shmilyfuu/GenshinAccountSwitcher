#pragma once
#include <filesystem>
#include <functional>
#include <string>

namespace shade {
struct Result { bool ok; std::wstring detail; };
std::wstring missing(std::filesystem::path const& folder);
std::wstring version(std::filesystem::path const& folder);
Result install(std::filesystem::path const& root,
               std::function<void(std::wstring const&)> const& progress);
}
