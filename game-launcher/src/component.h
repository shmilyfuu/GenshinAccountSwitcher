#pragma once
#include "UpdateSupport.h"
namespace shade {
struct Result{bool ok;std::wstring detail;};
std::wstring missing(std::filesystem::path const&);
std::wstring version(std::filesystem::path const&);
std::wstring release(std::filesystem::path const&);
Result install(std::filesystem::path const& root,std::filesystem::path const& target,gas::updates::Package const&,gas::updates::Progress const&,gas::updates::DownloadControl*);
}
