#include "Toolchain.h"
#include <SDL3/SDL_main.h>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
namespace {
std::string json(const std::string& value){
    std::string out="\"";const char* hex="0123456789abcdef";
    for(unsigned char c:value){
        if(c=='"' || c=='\\'){out+='\\';out+=char(c);}
        else if(c<32){out+="\\u00";out+=hex[c>>4];out+=hex[c&15];}
        else out+=char(c);
    }
    return out+'"';
}
std::filesystem::path path(const std::string& s){return std::filesystem::path(std::u8string(s.begin(),s.end()));}
void event(const launcher::ToolStatus& status){
    static const char* names[]{"missing","waiting","downloading","verifying","extracting","ready","cancelled","failed"};
    std::cout<<"{\"version\":1,\"event\":\"toolchain\",\"state\":"<<json(names[int(status.state)])
        <<",\"completed\":"<<status.done<<",\"total\":"<<status.total<<",\"message\":"<<json(status.message)<<"}"<<std::endl;
}
}
int main(int argc,char** argv){
    try{
        bool install=false;std::filesystem::path specFile,home;
        for(int i=1;i<argc;++i){
            std::string arg=argv[i];
            if(arg=="--install") install=true;
            else if(arg=="--status") install=false;
            else if(arg=="--toolchain" && i+1<argc) specFile=path(argv[++i]);
            else if(arg=="--home" && i+1<argc) home=path(argv[++i]);
            else throw std::runtime_error("Usage: flatlift-tools --status|--install [--toolchain FILE] [--home DIR]");
        }
        launcher::Toolchain tools(specFile.empty()?launcher::ToolchainSpec::currentHost():launcher::ToolchainSpec::load(specFile),home.empty()?launcher::flatliftHome():home);
        if(install && tools.status().state!=launcher::ToolState::Ready) tools.install();
        launcher::ToolStatus previous;previous.message="";
        do {
            auto state=tools.status();
            if(state.state!=previous.state || state.done!=previous.done || state.message!=previous.message){event(state);previous=state;}
            if(!state.busy()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }while(true);
        return tools.status().state==launcher::ToolState::Ready?0:1;
    }catch(const std::exception& e){event({launcher::ToolState::Failed,0,0,e.what()});return 2;}
}
