#include "Toolchain.h"
#include <archive.h>
#include <archive_entry.h>
#include <openssl/evp.h>
#include <array>
#include <cassert>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <thread>
namespace fs=std::filesystem;
using namespace launcher;
std::string hash(const fs::path& p){
    auto* ctx=EVP_MD_CTX_new();assert(ctx);assert(EVP_DigestInit_ex(ctx,EVP_sha256(),nullptr)==1);
    std::ifstream in(p,std::ios::binary);std::array<char,4096> b;
    while(in){in.read(b.data(),b.size());assert(EVP_DigestUpdate(ctx,b.data(),size_t(in.gcount()))==1);}
    unsigned char h[32];unsigned n=32;assert(EVP_DigestFinal_ex(ctx,h,&n)==1);EVP_MD_CTX_free(ctx);
    std::ostringstream out;for(auto c:h) out<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(c);return out.str();
}
void zip(const fs::path& p,const std::string& bad=""){
    auto* a=archive_write_new();assert(archive_write_set_format_zip(a)==ARCHIVE_OK);assert(archive_write_open_filename(a,p.c_str())==ARCHIVE_OK);
    auto entry=[&](const char* name,const char* data,const char* link=nullptr){
        auto* e=archive_entry_new();archive_entry_set_pathname(e,name);archive_entry_set_perm(e,0755);
        archive_entry_set_filetype(e,link?AE_IFLNK:AE_IFREG);
        if(link) archive_entry_set_symlink(e,link);
        std::string s=data;archive_entry_set_size(e,link?0:s.size());assert(archive_write_header(a,e)==ARCHIVE_OK);
        if(!link) assert(archive_write_data(a,s.data(),s.size())==la_ssize_t(s.size()));archive_entry_free(e);
    };
    entry("sdk/bin/clang","#!/bin/sh\nexit 0\n");entry("sdk/bin/clang++","","clang");
    if(bad=="traversal") entry("../escape","bad");
    if(bad=="symlink") entry("sdk/escape","","../../outside");
    if(bad=="duplicate") entry("sdk/bin/clang","replacement");
    assert(archive_write_close(a)==ARCHIVE_OK);archive_write_free(a);
}
ToolchainSpec spec(const fs::path& p){return {"test-clang","1","linux-x86_64","https://127.0.0.1:1/toolchain.zip",hash(p),fs::file_size(p),"bin/clang","bin/clang++"};}
void cached(const fs::path& home,const fs::path& archive,const ToolchainSpec& s){fs::create_directories(home/"downloads");fs::copy_file(archive,home/"downloads"/(s.sha256+".archive"),fs::copy_options::overwrite_existing);}
ToolStatus wait(Toolchain& t){
    auto until=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(t.status().busy() && std::chrono::steady_clock::now()<until) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    assert(!t.status().busy());return t.status();
}
int main(int argc,char** argv){
    if(argc==4 && std::string(argv[1])=="--install"){
        Toolchain t(ToolchainSpec::load(argv[2]),fs::path(argv[3]));t.install();
        while(t.status().busy()){auto s=t.status();std::cout<<int(s.state)<<" "<<s.done<<"/"<<s.total<<" "<<s.message<<std::endl;std::this_thread::sleep_for(std::chrono::milliseconds(30));}
        auto s=t.status();std::cout<<s.message<<std::endl;return s.state==ToolState::Ready?0:1;
    }
    auto root=fs::temp_directory_path()/("flatlift-tools-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));fs::create_directories(root);
    auto archive=root/"tools.zip";zip(archive);auto pin=spec(archive);auto home=root/fs::path(u8"shared tools — données");
    {
        Toolchain a(pin,home);assert(a.status().state==ToolState::Missing);assert(!fs::exists(home));
        cached(home,archive,pin);a.install();assert(wait(a).state==ToolState::Ready);assert(fs::is_regular_file(a.compiler()));
        Toolchain anotherPort(pin,home);assert(anotherPort.status().state==ToolState::Ready);assert(anotherPort.directory()==a.directory());
        anotherPort.install();assert(wait(anotherPort).state==ToolState::Ready);
        std::ofstream(a.directory()/".flatlift-complete")<<"wrong\n";assert(!a.detect());
        a.install();assert(wait(a).state==ToolState::Ready);
        auto v2=pin;v2.version="2";Toolchain upgraded(v2,home);assert(upgraded.status().state==ToolState::Missing);upgraded.install();assert(wait(upgraded).state==ToolState::Ready);assert(a.detect());
    }
    {
        auto concurrent=root/"concurrent";cached(concurrent,archive,pin);Toolchain a(pin,concurrent),b(pin,concurrent);a.install();b.install();assert(wait(a).state==ToolState::Ready);assert(wait(b).state==ToolState::Ready);
    }
    for(auto bad:{"traversal","symlink","duplicate"}){
        auto broken=root/(std::string(bad)+".zip");zip(broken,bad);auto s=spec(broken);auto h=root/bad;cached(h,broken,s);Toolchain t(s,h);t.install();auto status=wait(t);assert(status.state==ToolState::Failed);assert(!t.detect());assert(!fs::exists(root/"escape"));
    }
    {
        auto h=root/"cancel";cached(h,archive,pin);Toolchain t(pin,h);t.install();t.cancel();assert(wait(t).state==ToolState::Cancelled);assert(!t.detect());t.install();assert(wait(t).state==ToolState::Ready);
    }
    {
        auto h=root/"corrupt";cached(h,archive,pin);std::ofstream(h/"downloads"/(pin.sha256+".archive"),std::ios::app)<<"bad";Toolchain t(pin,h);t.install();assert(wait(t).state==ToolState::Failed);assert(!t.detect());
    }
    fs::remove_all(root);std::cout<<"Passed: cache reuse, repair, versions, concurrent installers, unsafe archives, cancellation/retry, corrupt downloads, Unicode paths\n";
}
