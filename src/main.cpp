#include "ui/App.h"
#ifdef CHALLENGER_BUILD
#include "Policy.h"
#endif
#include <charconv>
#include <limits>
#include <memory>
#include <string_view>

int main(int argc, char** argv) {
    int seconds=App::DefaultThinkSeconds;
    SearchOptions options;
    std::string engine="local";
#ifdef CHALLENGER_BUILD
    if(!challenger::parse(argc,argv,options,engine,&seconds)) return 2;
#else
    bool sawTime=false;
    for(int i=1;i<argc;i+=2) {
        if(i+1>=argc) return 2;
        const std::string_view key(argv[i]),value(argv[i+1]);
        if(key=="--think-seconds" && !sawTime) {
            sawTime=true;
            const auto parsed=std::from_chars(value.data(),value.data()+value.size(),seconds);
            if(parsed.ec!=std::errc{} || parsed.ptr!=value.data()+value.size() ||
               seconds<=0 || seconds>std::numeric_limits<int>::max()/1000) return 2;
        }
        else return 2;
    }
#endif
    auto app=std::make_unique<App>(seconds*1000,options,engine);
    app->run();
    return 0;
}
