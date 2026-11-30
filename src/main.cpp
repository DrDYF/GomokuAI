#include "ui/App.h"
#include <charconv>
#include <limits>
#include <memory>
#include <string_view>

int main(int argc, char** argv) {
    int seconds=App::DefaultThinkSeconds;
    bool valid=argc==1;
    if(argc==3 && std::string_view(argv[1])=="--think-seconds") {
        const std::string_view value(argv[2]);
        const auto parsed=std::from_chars(value.data(),value.data()+value.size(),seconds);
        valid=parsed.ec==std::errc{} && parsed.ptr==value.data()+value.size() &&
              seconds>0 && seconds<=std::numeric_limits<int>::max()/1000;
    }
    if(!valid) return 2;
    auto app=std::make_unique<App>(seconds*1000);
    app->run();
    return 0;
}
