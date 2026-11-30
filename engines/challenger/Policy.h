#pragma once
#include "ai/Search.h"
#include <string>
#include <string_view>

namespace challenger {
bool configure(std::string_view name,SearchOptions& options);
bool parse(int argc,char** argv,SearchOptions& options,std::string& name,int* seconds=nullptr);
}
