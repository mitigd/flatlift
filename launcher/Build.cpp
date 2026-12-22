#include "Build.h"
#include <algorithm>
#include <array>
#include <exception>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
namespace launcher {
namespace fs=std::filesystem;
namespace {
std::string u8(const fs::path& p){auto s=p.u8string();return {s.begin(),s.end()};}
fs::path path(const std::string& s){return fs::path(std::u8string(s.begin(),s.end()));}
struct Cancelled{};
struct BuildError : std::runtime_error {
    BuildIssue issue;
    std::string action;
    BuildError(BuildIssue type,std::string message,std::string next)
        :std::runtime_error(std::move(message)),issue(type),action(std::move(next)){}
};
// dlls: DLLs to lift, in order; fromGame ones come from the player's game folder.
struct RecipeDll {std::string name;bool fromGame;};
struct Recipe {std::string guest,output,liveCode;std::vector<RecipeDll> dlls;};
// "lo-hi" in hex, lo < hi: the form flatlift's FL_LIVE_CODE takes.
bool codeRange(const std::string& s){
    auto dash=s.find('-');if(dash==std::string::npos) return false;
    auto lo=s.substr(0,dash),hi=s.substr(dash+1);
    for(auto& n:{lo,hi}) if(n.empty() || n.size()>8 || n.find_first_not_of("0123456789abcdefABCDEF")!=std::string::npos) return false;
    return std::stoul(lo,nullptr,16)<std::stoul(hi,nullptr,16);
}
Recipe recipe(const fs::path& port){
    std::ifstream in(port/"port-build.ini");
    if(!in) throw BuildError(BuildIssue::Package,"The launcher package is missing its game build configuration.",
        "Use a complete game port package containing its source and build configuration.");
    Recipe r;std::string line;std::set<std::string> seen;
    while(std::getline(in,line)){
        if(!line.empty() && line.back()=='\r') line.pop_back();
        if(line.empty() || line[0]=='#') continue;
        auto sep=line.find('=');if(sep==std::string::npos) throw std::runtime_error("Invalid port build configuration");
        auto key=line.substr(0,sep),value=line.substr(sep+1);
        if(key!="dll" && key!="game_dll" && key!="live_code" && !seen.insert(key).second) throw std::runtime_error("Duplicate port build setting");
        if(key=="guest") r.guest=value;else if(key=="output") r.output=value;
        else if(key=="dll" || key=="game_dll") r.dlls.push_back({value,key=="game_dll"});
        else if(key=="live_code"){
            if(!codeRange(value)) throw std::runtime_error("Invalid live_code range: "+value);
            r.liveCode+=(r.liveCode.empty()?"":",")+value;
        }
        else throw std::runtime_error("Unknown port build setting: "+key);
    }
    for(auto& s:{r.guest,r.output}) if(s.empty() || path(s).filename()!=path(s) || s=="." || s=="..") throw std::runtime_error("Port executable names must be filenames");
    for(auto& [s,fromGame]:r.dlls) if(s.empty() || path(s).filename()!=path(s) || s=="." || s=="..") throw std::runtime_error("Port DLL names must be filenames");
    return r;
}
}
PublishedBuild publishedBuild(const fs::path& data){
    // current-build.txt: the game executable, then the original executable it runs.
    std::ifstream in(data/"current-build.txt");std::string exe,guest;
    if(!std::getline(in,exe) || !std::getline(in,guest)) return {};
    for(auto* line:{&exe,&guest}) if(!line->empty() && line->back()=='\r') line->pop_back(); // text-mode writes on Windows
    PublishedBuild b{path(exe),path(guest)};
    std::error_code e;
    if(!fs::is_regular_file(b.executable,e) || !fs::is_regular_file(b.guest,e)) return {};
    return b;
}
SDL_Environment* childEnvironment(){
    auto* env=SDL_CreateEnvironment(true);if(!env) throw std::runtime_error(SDL_GetError());
#ifndef _WIN32
    // FLATLIFT_APPIMAGE is set by the AppImage's AppRun (tools/port/linux-appimage.sh).
    // Its launcher is self-contained, so only the AppImage's own variables are dropped.
    if(SDL_GetEnvironmentVariable(env,"FLATLIFT_APPIMAGE"))
        for(auto* v:{"FLATLIFT_APPIMAGE","APPDIR","APPIMAGE","ARGV0","OWD"}) SDL_UnsetEnvironmentVariable(env,v);
#endif
    return env;
}
std::vector<std::string> inDirectory(SDL_PropertiesID props,const std::string& cwd,std::vector<std::string> args){
#ifdef _WIN32
    SDL_SetStringProperty(props,SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING,cwd.c_str());
    return args;
#else
    (void)props;
    // exec replaces the shell, so killing the process still stops the program.
    std::vector<std::string> wrapped{"/bin/sh","-c","cd -- \"$0\" && exec \"$@\"",cwd};
    wrapped.insert(wrapped.end(),args.begin(),args.end());
    return wrapped;
#endif
}
// Memory the system can give new processes now, in MiB; 0 if unknown.
static uint64_t availableMemoryMiB(){
#ifdef _WIN32
    MEMORYSTATUSEX m{};m.dwLength=sizeof m;
    return GlobalMemoryStatusEx(&m)?m.ullAvailPhys>>20:0;
#else
    std::ifstream in("/proc/meminfo");std::string key;uint64_t kib;std::string unit;
    while(in>>key>>kib>>unit) if(key=="MemAvailable:") return kib>>10;
    return 0;
#endif
}
unsigned buildJobs(){
    // One -O2 compile of a large generated file peaks near 530 MiB; 1 GiB leaves room
    // for ports with bigger files and for the rest of the system.
    int cores=SDL_GetNumLogicalCPUCores();
    uint64_t jobs=cores>1?uint64_t(cores)/2:1;
    if(uint64_t mem=availableMemoryMiB()) jobs=std::min<uint64_t>(jobs,mem*3/4/1024);
    return unsigned(std::max<uint64_t>(jobs,1));
}
Build::~Build(){cancel();if(worker_.joinable()) worker_.join();}
BuildStatus Build::status() const{std::lock_guard lock(mutex_);return status_;}
void Build::update(int stage,std::string message,uint64_t done,uint64_t total){std::lock_guard lock(mutex_);status_.stage=stage;status_.message=std::move(message);status_.done=done;status_.total=total;}
void Build::log(std::string line){logBlock({std::move(line)});}
void Build::logBlock(std::vector<std::string> lines){
    std::lock_guard lock(mutex_);
    for(auto& line:lines){
        if(log_) *log_<<line<<'\n';
        status_.log.push_back(std::move(line));
    }
    if(log_) log_->flush();
    if(status_.log.size()>200) status_.log.erase(status_.log.begin(),status_.log.end()-200);
}
void Build::cancel(){cancelled_=true;std::lock_guard lock(processMutex_);for(auto* p:processes_) SDL_KillProcess(p,true);}
void Build::command(const std::vector<std::string>& args,const fs::path& cwd,const fs::path& tools,const fs::path& cc,const fs::path& cxx,bool stream){
    if(cancelled_) throw Cancelled{};
    SDL_PropertiesID props=SDL_CreateProperties();
    const auto started=inDirectory(props,u8(cwd),args);
    std::vector<const char*> argv;for(auto& a:started) argv.push_back(a.c_str());argv.push_back(nullptr);
    auto* env=childEnvironment();
    SDL_SetEnvironmentVariable(env,"CC",u8(cc).c_str(),true);SDL_SetEnvironmentVariable(env,"CXX",u8(cxx).c_str(),true);
    // flatlift reads the runtime sources to list host-implemented APIs.
    if(!flatliftRoot_.empty()) SDL_SetEnvironmentVariable(env,"FLATLIFT_ROOT",u8(flatliftRoot_).c_str(),true);
    // Only the port's own ranges apply, never the user's environment.
    if(liveCode_.empty()) SDL_UnsetEnvironmentVariable(env,"FL_LIVE_CODE");
    else SDL_SetEnvironmentVariable(env,"FL_LIVE_CODE",liveCode_.c_str(),true);
    const char* oldPath=SDL_GetEnvironmentVariable(env,"PATH");
#ifdef _WIN32
    const char* separator=";";
#else
    const char* separator=":";
#endif
    auto search=u8(tools/"bin")+separator+(oldPath?oldPath:"");SDL_SetEnvironmentVariable(env,"PATH",search.c_str(),true);
    SDL_SetPointerProperty(props,SDL_PROP_PROCESS_CREATE_ARGS_POINTER,argv.data());
    SDL_SetPointerProperty(props,SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER,env);
    SDL_SetNumberProperty(props,SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER,SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props,SDL_PROP_PROCESS_CREATE_STDIN_NUMBER,SDL_PROCESS_STDIO_NULL);
    SDL_SetBooleanProperty(props,SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN,true);
    SDL_Process* process;
    {std::lock_guard lock(processMutex_);process=SDL_CreateProcessWithProperties(props);if(process) processes_.insert(process);}
    SDL_DestroyProperties(props);SDL_DestroyEnvironment(env);
    if(!process) throw std::runtime_error(SDL_GetError());
    std::vector<std::string> held{"Running "+u8(path(args[0]).filename())+(stream?"":" "+u8(path(args[args.size()-3]).filename()))};
    auto emit=[&](std::string line){if(stream) log(std::move(line));else held.push_back(std::move(line));};
    if(stream){log(held[0]);held.clear();}
    auto* output=SDL_GetProcessOutput(process);std::string pending;
    std::array<char,4096> buffer{};int exitCode=0;
    while(true){
        if(cancelled_){std::lock_guard lock(processMutex_);SDL_KillProcess(process,true);}
        size_t n=SDL_ReadIO(output,buffer.data(),buffer.size());
        for(size_t i=0;i<n;++i){if(buffer[i]=='\n'){emit(pending);pending.clear();}else if(buffer[i]!='\r'){pending+=buffer[i];if(pending.size()>8192){emit(pending);pending.clear();}}}
        if(SDL_WaitProcess(process,false,&exitCode)) break;
        if(!n) SDL_Delay(15);
    }
    while(size_t n=SDL_ReadIO(output,buffer.data(),buffer.size())) pending.append(buffer.data(),n);
    if(!pending.empty()) emit(pending);
    if(!stream) logBlock(std::move(held));
    {std::lock_guard lock(processMutex_);processes_.erase(process);SDL_DestroyProcess(process);}
    if(cancelled_) throw Cancelled{};
    if(exitCode!=0) throw std::runtime_error("Build tool exited with code "+std::to_string(exitCode)+". See the build log.");
}
// A C string literal's contents (Windows paths carry backslashes).
static std::string cString(const std::string& s){std::string out;for(char ch:s){if(ch=='\\' || ch=='"') out+='\\';out+=ch;}return out;}
// The chosen CD images as the port's fl_cd_images list (see runtime/ntdll/cdrom/drive.cpp).
static fs::path writeDiscConfig(const fs::path& dir,const std::vector<fs::path>& discs){
    fs::create_directories(dir);
    auto file=dir/"cd.c";
    std::ofstream out(file,std::ios::binary);
    out<<"/* Generated by the launcher from the discs chosen in Setup; replaces config/cd.c. */\n"
         "const char *const fl_cd_images[] = {\n";
    for(auto& d:discs) out<<"    \""<<cString(u8(fs::absolute(d)))<<"\",\n";
    out<<"    0\n};\n";
    out.close();if(!out) throw std::runtime_error("Cannot write the disc configuration");
    return file;
}
void Build::start(fs::path port,fs::path flatlift,fs::path game,fs::path data,const Toolchain& tools,std::vector<fs::path> discs){
    if(status().running) return;
    if(worker_.joinable()) worker_.join();
    cancelled_=false;
    {std::lock_guard lock(mutex_);status_={};status_.running=true;}
    auto cc=tools.compiler(),cxx=tools.cxx(),toolDir=tools.directory();
    worker_=std::thread([this,port,flatlift,game,data,cc,cxx,toolDir,discs]{
        std::ofstream logFile;
        try{
            update(0,"Checking game files…");
            if(game.empty() || !fs::is_directory(game)) throw BuildError(BuildIssue::GameFolder,
                "Choose your original game folder before building.","Return to Setup and select the installed game files.");
            if(data.empty() || fs::weakly_canonical(data)==fs::weakly_canonical(game)) throw BuildError(BuildIssue::DataFolder,
                "Choose a separate folder for the game build.","Return to Setup and select a writable build folder.");
            fs::create_directories(data/"logs");
            logFile.open(data/"logs/build.log",std::ios::app);
            if(!logFile) throw BuildError(BuildIssue::DataFolder,"The build folder could not be written.","Choose a writable build folder in Setup.");
            log_=&logFile;
            log("Starting game build");
            if(port.empty()) throw BuildError(BuildIssue::Package,"The launcher package is missing its game source.",
                "Use a complete game port package containing its source and build configuration.");
            auto config=recipe(port);
            if(!fs::is_regular_file(game/path(config.guest))) throw BuildError(BuildIssue::GameFolder,
                "The selected folder does not contain "+config.guest+".","Locate the installed game folder in Setup.");
            for(auto& [dll,fromGame]:config.dlls) if(fromGame && !fs::is_regular_file(game/path(dll))) throw BuildError(BuildIssue::GameFolder,
                "The selected folder does not contain "+dll+".","This port needs it from your game. Choose a complete installation in Setup.");
            if(flatlift.empty()) throw BuildError(BuildIssue::Runtime,"This package is missing the Flatlift build tools.",
                "Install the complete port source package with its pinned Flatlift dependency.");
            flatliftRoot_=flatlift;liveCode_=config.liveCode;
            update(1,"Checking build dependencies…");
#ifdef _WIN32
            // Staged by tools/port/windows-runtime.sh.
            const fs::path prepared=flatlift/"build/windows",sdk=prepared/"sdk";
            fs::path fl=prepared/"flatlift.exe";
#else
            // Staged by tools/port/linux-runtime.sh.
            const fs::path prepared=flatlift/"build/linux",sdk=prepared/"sdk";
            fs::path fl=prepared/"flatlift";
#endif
            fs::path rt=prepared/"libflatlift_win32_rt.a",menu=prepared/"libflatlift_menu.a";
            for(auto& f:{fl,rt,menu}) if(!fs::is_regular_file(f)) throw BuildError(BuildIssue::Runtime,
                "The required Flatlift runtime has not been prepared.","The package must provide the prepared runtime and recompiler before building a game. Missing: "+u8(f.filename()));
            auto build=data/"build",gen=build/"gen",obj=build/"obj";
            fs::create_directories(gen);fs::create_directories(obj);
            update(2,"Recompiling game…");
            std::vector<std::string> lift{u8(fl),"--recomp",u8(game/path(config.guest))};
            if(fs::is_directory(port/"overrides")) lift.insert(lift.end(),{"--overrides",u8(port/"overrides")});
            for(auto& [dll,fromGame]:config.dlls){auto file=(fromGame?game:flatlift/"winedll/build/bin")/path(dll);if(!fs::is_regular_file(file)) throw std::runtime_error("Missing prepared DLL: "+dll);lift.insert(lift.end(),{"--dll",u8(file)});}
            lift.insert(lift.end(),{"-o",u8(gen)});command(lift,port,toolDir,cc,cxx);
            std::vector<fs::path> sources;
            for(auto& e:fs::directory_iterator(gen)) if(e.is_regular_file() && e.path().extension()==".c") sources.push_back(e.path());
            for(auto& folder:{port/"config",port/"overrides"}) if(fs::is_directory(folder))
                for(auto& e:fs::recursive_directory_iterator(folder)) if(e.is_regular_file() && (e.path().extension()==".c" || e.path().extension()==".cpp")) {
                    if(!discs.empty() && e.path()==port/"config/cd.c") continue; // replaced by the chosen discs
                    sources.push_back(e.path());
                }
            if(!discs.empty()) {
                for(auto& d:discs) if(!fs::is_regular_file(d)) throw BuildError(BuildIssue::GameFolder,
                    "A selected game disc is missing: "+u8(d.filename())+".","Return to Setup and update the game discs.");
                sources.push_back(writeDiscConfig(build/"config",discs));
                log("Game discs: "+std::to_string(discs.size()));
            }
            std::sort(sources.begin(),sources.end());if(sources.empty()) throw std::runtime_error("No generated game sources were produced");
            std::vector<std::string> objects;
            for(size_t i=0;i<sources.size();++i) objects.push_back(u8(obj/(std::to_string(i)+".o")));
            const unsigned jobs=std::min<size_t>(buildJobs(),sources.size());
            log("Compiling "+std::to_string(sources.size())+" files, "+std::to_string(jobs)+" at a time");
            update(3,"Compiling game…",0,sources.size());
            {
                std::atomic<size_t> next{0},finished{0};
                std::mutex failMutex;std::exception_ptr failure;
                auto worker=[&]{
                    for(size_t i;(i=next++)<sources.size();){
                        {std::lock_guard lock(failMutex);if(failure) return;}
                        try{
                            std::vector<std::string> compile{u8(sources[i].extension()==".cpp"?cxx:cc),"-O2","-fwrapv","-fno-strict-aliasing","-Wno-incompatible-pointer-types","-I"+u8(flatlift/"runtime"),"-I"+u8(flatlift/"runtime/ntdll"),"-I"+u8(gen),"-c",u8(sources[i]),"-o",objects[i]};
                            if(sources[i].extension()==".cpp") compile.insert(compile.begin()+1,"-std=c++20");
                            compile.insert(compile.end()-4,"-I"+u8(sdk/"include"));
                            command(compile,port,toolDir,cc,cxx,false);
                            size_t done=++finished;
                            update(3,"Compiled "+u8(sources[i].filename()),done,sources.size());
                        }catch(...){
                            std::lock_guard lock(failMutex);
                            if(!failure){failure=std::current_exception();
                                // Stop the other compiles; the first error is the one reported.
                                std::lock_guard plock(processMutex_);for(auto* p:processes_) SDL_KillProcess(p,true);}
                            return;
                        }
                    }
                };
                std::vector<std::thread> pool;
                for(unsigned j=1;j<jobs;++j) pool.emplace_back(worker);
                worker();
                for(auto& t:pool) t.join();
                if(failure) std::rethrow_exception(failure);
            }
            auto release=data/"builds"/("build-"+std::to_string(SDL_GetTicksNS()));fs::create_directories(release);
            auto executable=release/path(config.output);
#ifdef _WIN32
            if(executable.extension()!=".exe") executable+=".exe";
#endif
            update(4,"Linking game…");std::vector<std::string> link{u8(cxx),"-O2"};link.insert(link.end(),objects.begin(),objects.end());
#ifdef _WIN32
            // C++ runtime and winpthreads linked in; SDL3 and SDL3_ttf ship beside the game.
            link.insert(link.end(),{u8(rt),u8(menu),"-L"+u8(sdk/"lib"),"-lSDL3_ttf","-lSDL3","-lfreetype","-lvulkan-1",
                "-lbcrypt","-lpsapi","-static-libstdc++","-Wl,-Bstatic","-lunwind","-lwinpthread","-Wl,-Bdynamic","-o",u8(executable)});
#else
            // Everything static but glibc and libvulkan.so.1 (the GPU driver's loader):
            // the build is one executable, with nothing beside it.
            link.insert(link.end(),{u8(rt),u8(menu),"-L"+u8(sdk/"lib"),"-Wl,-Bstatic","-lSDL3_ttf","-lfreetype","-lSDL3","-Wl,-Bdynamic",
                "-lvulkan","-static-libstdc++","-lpthread","-ldl","-lm","-lrt","-o",u8(executable)});
#endif
            command(link,port,toolDir,cc,cxx);
#ifdef _WIN32
            for(auto& e:fs::directory_iterator(sdk/"bin")) if(e.path().extension()==".dll")
                fs::copy_file(e.path(),release/e.path().filename(),fs::copy_options::overwrite_existing);
#endif
            update(5,"Publishing completed build…");if(!fs::is_regular_file(executable)) throw std::runtime_error("The linker did not produce the game executable");
            if(cancelled_) throw Cancelled{};
            {std::ofstream pointer(data/"current-build.new",std::ios::binary);pointer<<u8(executable)<<'\n'<<u8(game/path(config.guest))<<'\n';pointer.close();if(!pointer) throw std::runtime_error("Cannot publish game build");}
            fs::rename(data/"current-build.new",data/"current-build.txt");
            log("Build completed: "+u8(executable));log_=nullptr;
            {std::lock_guard lock(mutex_);status_.running=false;status_.success=true;status_.output=executable;status_.guest=game/path(config.guest);status_.message="Your game build is ready.";status_.done=1;status_.total=1;}
        }catch(const Cancelled&){log("Build cancelled");log_=nullptr;std::lock_guard lock(mutex_);status_.running=false;status_.cancelled=true;status_.message="Build cancelled. Your previous build is unchanged.";}
        catch(const BuildError& e){log(e.what());log(e.action);log_=nullptr;std::lock_guard lock(mutex_);status_.running=false;status_.failed=true;status_.issue=e.issue;status_.message=e.what();status_.action=e.action;}
        catch(const std::exception& e){log(e.what());log_=nullptr;std::lock_guard lock(mutex_);status_.running=false;status_.failed=true;status_.issue=BuildIssue::Tool;status_.message="The game build could not finish.";status_.action=e.what();}
    });
}
}
