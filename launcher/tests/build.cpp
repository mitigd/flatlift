#include "Build.h"
#include <SDL3/SDL_main.h>
#include <cassert>
#include <chrono>
#include <fstream>
#include <iostream>
#include <thread>
namespace fs=std::filesystem;
using namespace launcher;
BuildStatus wait(Build& build) {
    auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(build.status().running && std::chrono::steady_clock::now()<limit) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    assert(!build.status().running);return build.status();
}
int main(int,char**) {
    auto root=fs::temp_directory_path()/("launcher-build-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto game=root/"original",data=root/"build",port=root/"port";
    fs::create_directories(game);fs::create_directories(port);
    std::ofstream(game/"GAME.EXE")<<"original game bytes";
    std::ofstream(port/"port-build.ini")<<"guest=GAME.EXE\noutput=game-native\n";
    Toolchain tools(ToolchainSpec::currentHost(),root/"tools");Build build;
    build.start({}, {}, {}, data,tools);
    auto status=wait(build);assert(status.failed && status.issue==BuildIssue::GameFolder && !status.action.empty() && !status.log.empty());
    build.start({}, {}, game,data,tools);
    status=wait(build);assert(status.failed && status.issue==BuildIssue::Package && !status.log.empty());
    {std::ifstream log(data/"logs/build.log");std::string text((std::istreambuf_iterator<char>(log)),{});assert(text.find("missing its game source")!=std::string::npos);}
    build.start(port,{},game,game,tools);
    status=wait(build);assert(status.failed && status.issue==BuildIssue::DataFolder && !fs::exists(game/"logs"));
    build.start(port,{},game,data,tools);
    status=wait(build);assert(status.failed && !status.success && !status.action.empty());
    assert(status.issue==BuildIssue::Runtime);
    {std::ifstream in(game/"GAME.EXE");std::string text((std::istreambuf_iterator<char>(in)),{});assert(text=="original game bytes");}
    // game_dll: must be in the game folder; live_code: hex lo-hi ranges.
    std::ofstream(port/"port-build.ini")<<"guest=GAME.EXE\noutput=game-native\ngame_dll=HELPER.DLL\nlive_code=4e6a96-4e6a9e\nlive_code=4f03af-4f03b0\n";
    build.start(port,{},game,data,tools);
    status=wait(build);assert(status.failed && status.issue==BuildIssue::GameFolder && status.message.find("HELPER.DLL")!=std::string::npos);
    std::ofstream(game/"HELPER.DLL")<<"helper";
    build.start(port,{},game,data,tools);
    status=wait(build);assert(status.failed && status.issue==BuildIssue::Runtime);
    for(const char* bad:{"4e6a96","9-1","xyz-4","1-2,3-4"}) {
        std::ofstream(port/"port-build.ini")<<"guest=GAME.EXE\noutput=game-native\nlive_code="<<bad<<"\n";
        build.start(port,{},game,data,tools);
        status=wait(build);assert(status.failed && status.action.find("live_code")!=std::string::npos);
    }
    // current-build.txt: game executable, then original executable; LF or CRLF.
    std::ofstream(data/"game.exe")<<"built";
    for(const char* eol:{"\n","\r\n"}) {
        std::ofstream(data/"current-build.txt",std::ios::binary)<<(data/"game.exe").string()<<eol<<(game/"GAME.EXE").string()<<eol;
        auto published=publishedBuild(data);assert(published && published.executable==data/"game.exe" && published.guest==game/"GAME.EXE");
    }
    fs::remove(data/"game.exe");assert(!publishedBuild(data)); // gone files: no Play
    fs::remove_all(root);
    std::cout<<"Passed: missing folders/package/runtime, actionable errors, early failure logs, original files preserved, game DLLs, live code ranges, published build detection\n";
    return 0;
}
