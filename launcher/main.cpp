#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>
#include "Toolchain.h"
#include "Build.h"
#include <memory>
#include <sstream>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

extern "C" const char *const fl_game_name;
namespace fs = std::filesystem;
fs::path pathUtf8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

namespace {
struct Theme {
    SDL_Color background{21,27,34,255}, surface{29,38,48,255}, raised{38,52,64,255};
    SDL_Color border{53,68,78,255}, text{228,233,235,255}, muted{166,180,188,255};
    SDL_Color accent{155,217,199,255}, accentText{20,43,39,255}, hero{38,63,70,255};
    // Home page and sidebar text; an empty value hides that line.
    std::string tagline = "Your game. A new beginning.";
    std::string homeLabel = "YOUR LIBRARY, YOUR JOURNEY", homeTitle = "Welcome back";
    std::string heroLabel = "A NEW CHAPTER", heroNote = "Your original game files. Built for this machine.";
    std::string sidebarNote = "Made for your next playthrough.", sidebarFooter = "Your game, built here.";
    fs::path artwork;
    float artworkAlign = .5f; // which part of artwork taller than the panel stays: 0 top, 1 bottom
    void load(const fs::path& path, bool required) {
        std::ifstream in(path);
        if (!in) { if (required) throw std::runtime_error("Cannot open theme: " + path.string()); return; }
        std::map<std::string, SDL_Color*> colors{
            {"background", &background}, {"surface", &surface}, {"raised", &raised},
            {"border", &border}, {"text", &text}, {"muted", &muted},
            {"accent", &accent}, {"accent_text", &accentText}, {"hero", &hero}};
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line.front() == '#') continue;
            auto sep = line.find('=');
            if (sep == std::string::npos) throw std::runtime_error("Expected key=value in theme");
            auto key = line.substr(0, sep), value = line.substr(sep + 1);
            std::map<std::string, std::string*> texts{{"tagline", &tagline},
                {"home_label", &homeLabel}, {"home_title", &homeTitle}, {"hero_label", &heroLabel},
                {"hero_note", &heroNote}, {"sidebar_note", &sidebarNote}, {"sidebar_footer", &sidebarFooter}};
            if (auto t = texts.find(key); t != texts.end()) *t->second = value;
            else if (key == "artwork") artwork = path.parent_path() / pathUtf8(value);
            else if (key == "artwork_align") {
                if (value == "top") artworkAlign = 0; else if (value == "center") artworkAlign = .5f;
                else if (value == "bottom") artworkAlign = 1; else throw std::runtime_error("artwork_align must be top, center or bottom");
            }
            else if (auto it = colors.find(key); it != colors.end()) {
                if (value.size() != 7 || value[0] != '#' ||
                    value.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
                    throw std::runtime_error("Expected #RRGGBB for theme color " + key);
                auto n = std::stoul(value.substr(1), nullptr, 16);
                *it->second = {Uint8(n >> 16), Uint8(n >> 8), Uint8(n), 255};
            } else throw std::runtime_error("Unknown theme key: " + key);
        }
    }
};

SDL_Color mix(SDL_Color a, SDL_Color b, float t) {
    return {Uint8(a.r+(b.r-a.r)*t), Uint8(a.g+(b.g-a.g)*t), Uint8(a.b+(b.b-a.b)*t), 255};
}
std::string utf8(const fs::path& p) {
    auto s = p.u8string(); return std::string(s.begin(), s.end());
}
// SDL dialogs may complete on a different thread. Only the main loop owns UI state.
std::mutex dialogMutex;
bool dialogPending = false, dialogDone = false;
std::vector<std::string> dialogPaths;
std::string dialogError;
void SDLCALL folderChosen(void*, const char* const* paths, int) {
    std::lock_guard lock(dialogMutex);
    dialogPaths.clear();
    for (auto p = paths; p && *p; ++p) dialogPaths.push_back(*p);
    dialogError = paths ? "" : SDL_GetError();
    dialogDone = true;
}
std::string lowerExtension(const fs::path& p) {
    auto ext = p.extension().string();
    for (auto& ch : ext) ch = char(std::tolower((unsigned char)ch));
    return ext;
}
bool isDiscImage(const fs::path& p) { return lowerExtension(p) == ".iso" || lowerExtension(p) == ".cue"; }

struct Label { SDL_Texture* texture{}; float w{}, h{}; };
struct Button { std::string id; SDL_FRect rect; };
enum class Page { Home, Setup, Build };

struct App {
    SDL_Window* window{};
    SDL_Renderer* renderer{};
    SDL_Texture* art{};
    Theme theme;
    std::string name = fl_game_name && *fl_game_name ? fl_game_name : "Game";
    fs::path fontPath;
    std::map<int, TTF_Font*> fonts, fallbacks; // fallback: symbols Noto Sans lacks (arrows, check mark)
    std::map<std::pair<int,std::string>, Label> labels;
    std::map<SDL_JoystickID, SDL_Gamepad*> gamepads;
    std::vector<Button> buttons;
    std::string focus = "nav0", activate;
    float width = 1240, height = 800, dpi = 1, scaleX = 1, mouseX = -1, mouseY = -1;
    bool running = true, padInput = false, keyboardInput = true, browsing = false, drawingBrowser = false;
    Page page = Page::Home;
    fs::path dataHome, gameHome, browsePath;
    bool pickingGame = false, pickingDisc = false;
    std::vector<fs::path> discs; // drive D: images in disc order; compiled into the build's cd.c
    int directoryPage = 0, axisDirection = 0;
    Uint64 axisNext = 0;
    std::string notice;
    std::vector<fs::path> directories;
    std::unique_ptr<launcher::BuildTools> tools;
    launcher::Build build;
    launcher::PublishedBuild published; // what Play game starts
    std::string buildFeedback;
    fs::path portRoot, flatliftRoot;
    bool toolPrompt = false, drawingTools = false;
    double progress = 0;
    void beginBuild() {
        if (!tools || tools->status().state != launcher::ToolState::Ready) {toolPrompt=true;focus="download";return;}
        buildFeedback.clear();
        page=Page::Build;focus="cancel";
        // No local Flatlift folder: build with the downloaded runtime.
        auto flatlift=flatliftRoot.empty() && tools->runtime()?tools->runtime()->directory():flatliftRoot;
        build.start(portRoot,flatlift,gameHome,dataHome,tools->compiler(),discs);
    }
    // Start the finished build: original executable as argument, game folder as cwd.
    void playGame() {
        if(!published) return;
        const std::string exe=utf8(published.executable),guest=utf8(published.guest),cwd=utf8(published.guest.parent_path());
        SDL_PropertiesID props=SDL_CreateProperties();
        const auto started=launcher::inDirectory(props,cwd,{exe,guest});
        std::vector<const char*> args;for(auto& a:started) args.push_back(a.c_str());args.push_back(nullptr);
        SDL_SetPointerProperty(props,SDL_PROP_PROCESS_CREATE_ARGS_POINTER,(void*)args.data());
        SDL_SetBooleanProperty(props,SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN,true);
        SDL_Environment* env=launcher::childEnvironment();
        SDL_SetPointerProperty(props,SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER,env);
        SDL_Process* process=SDL_CreateProcessWithProperties(props);
        SDL_DestroyProperties(props);SDL_DestroyEnvironment(env);
        if(!process) {buildFeedback="Could not start "+name+": "+SDL_GetError();return;}
        SDL_DestroyProcess(process); // detached: the game keeps running
        buildFeedback=name+" is starting…";
    }

    ~App() {
        for (auto& [id,pad] : gamepads) { (void)id; SDL_CloseGamepad(pad); }
        for (auto& [key,label] : labels) { (void)key; SDL_DestroyTexture(label.texture); }
        for (auto& [size,font] : fonts) { (void)size; TTF_CloseFont(font); }
        for (auto& [size,font] : fallbacks) { (void)size; TTF_CloseFont(font); }
        SDL_DestroyTexture(art);
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
    }
    void color(SDL_Color c) { SDL_SetRenderDrawColor(renderer,c.r,c.g,c.b,c.a); }
    void rect(SDL_FRect r, SDL_Color c, float radius = 0) {
        color(c);
        if (radius == 0) { SDL_RenderFillRect(renderer, &r); return; }
        SDL_FColor fc{c.r/255.f,c.g/255.f,c.b/255.f,c.a/255.f};
        rounded(r,radius,[&](float){return fc;});
    }
    // A rounded rectangle whose colour varies across it (shade: x -> colour).
    template<class Shade>
    void rounded(SDL_FRect r, float radius, Shade shade) {
        radius = std::min({radius,r.w/2,r.h/2});
        auto vertex=[&](float px,float py){return SDL_Vertex{{px,py},shade(px),{0,0}};};
        std::array<SDL_Vertex,37> vertices{};
        std::array<int,108> indices{};
        vertices[0] = vertex(r.x+r.w/2,r.y+r.h/2);
        const std::array<SDL_FPoint,4> corners{{{r.x+r.w-radius,r.y+radius},
            {r.x+r.w-radius,r.y+r.h-radius},{r.x+radius,r.y+r.h-radius},{r.x+radius,r.y+radius}}};
        for(int corner=0;corner<4;++corner) for(int step=0;step<=8;++step) {
            int i=corner*9+step;
            float angle=(corner*90-90+step*90.f/8)*3.14159265f/180;
            vertices[size_t(i+1)]=vertex(corners[size_t(corner)].x+std::cos(angle)*radius,
                corners[size_t(corner)].y+std::sin(angle)*radius);
            indices[size_t(i*3)]=0;indices[size_t(i*3+1)]=i+1;indices[size_t(i*3+2)]=(i+1)%36+1;
        }
        SDL_RenderGeometry(renderer,nullptr,vertices.data(),int(vertices.size()),indices.data(),int(indices.size()));
    }
    // Paints the parts of r outside its rounded corners with c, so a square image drawn
    // in r gets the same corners as the panels around it.
    void cornerMask(SDL_FRect r, float radius, SDL_Color c) {
        radius = std::min({radius,r.w/2,r.h/2});
        SDL_FColor fc{c.r/255.f,c.g/255.f,c.b/255.f,c.a/255.f};
        // Each corner: its outer point, then the arc from one edge to the other.
        const std::array<std::array<float,4>,4> corners{{{r.x,r.y,r.x+radius,r.y+radius},{r.x+r.w,r.y,r.x+r.w-radius,r.y+radius},
            {r.x+r.w,r.y+r.h,r.x+r.w-radius,r.y+r.h-radius},{r.x,r.y+r.h,r.x+radius,r.y+r.h-radius}}};
        const std::array<float,4> start{180,270,0,90};
        for (size_t k=0;k<4;++k) {
            std::array<SDL_Vertex,10> v{};std::array<int,24> idx{};
            v[0]={{corners[k][0],corners[k][1]},fc,{0,0}};
            for (int step=0;step<=8;++step) {
                float a=(start[k]+step*90.f/8)*3.14159265f/180;
                v[size_t(step+1)]={{corners[k][2]+std::cos(a)*radius,corners[k][3]+std::sin(a)*radius},fc,{0,0}};
                if (step<8) {idx[size_t(step*3)]=0;idx[size_t(step*3+1)]=step+1;idx[size_t(step*3+2)]=step+2;}
            }
            SDL_RenderGeometry(renderer,nullptr,v.data(),int(v.size()),idx.data(),int(idx.size()));
        }
    }
    Label& label(const std::string& text, int size) {
        size = size <= 12 ? 14 : size <= 15 ? 16 : size;
        int px = std::max(1,int(std::round(size*dpi)));
        auto key = std::make_pair(px,text);
        if (auto it = labels.find(key); it != labels.end()) return it->second;
        if (!fonts.contains(px)) {
            fonts[px] = TTF_OpenFont(utf8(fontPath).c_str(),float(px));
            if (!fonts[px]) throw std::runtime_error(SDL_GetError());
            TTF_SetFontHinting(fonts[px],TTF_HINTING_LIGHT); // vertical-only: crisp lines without distorted shapes
            if (TTF_Font* fallback = TTF_OpenFont(utf8(fontPath.parent_path()/"fallback.ttf").c_str(),float(px))) {
                TTF_SetFontHinting(fallback,TTF_HINTING_LIGHT);
                TTF_AddFallbackFont(fonts[px],fallback);
                fallbacks[px] = fallback;
            }
        }
        SDL_Surface* surface = TTF_RenderText_Blended(fonts[px],text.c_str(),text.size(),{255,255,255,255});
        if (!surface) throw std::runtime_error(SDL_GetError());
        Label result{SDL_CreateTextureFromSurface(renderer,surface),float(surface->w)/scaleX,float(surface->h)/dpi};
        SDL_DestroySurface(surface);
        if (!result.texture) throw std::runtime_error(SDL_GetError());
        // Glyphs are already antialiased at output resolution; do not filter them again.
        SDL_SetTextureScaleMode(result.texture,SDL_SCALEMODE_NEAREST);
        return labels.emplace(std::move(key),result).first->second;
    }
    void text(std::string value, float x, float y, int size, SDL_Color c, float maxWidth = 10000) {
        if (value.empty()) return;
        if (label(value,size).w > maxWidth) {
            while (!value.empty() && label(value+"…",size).w > maxWidth) {
                size_t last = value.size()-1;
                while (last && (Uint8(value[last]) & 0xc0) == 0x80) --last;
                value.resize(last);
            }
            value += "…";
        }
        auto& l = label(value,size);
        SDL_SetTextureColorMod(l.texture,c.r,c.g,c.b);SDL_SetTextureAlphaMod(l.texture,c.a);
        SDL_FRect dst{std::round(x*scaleX)/scaleX,std::round(y*dpi)/dpi,l.w,l.h};
        SDL_RenderTexture(renderer,l.texture,nullptr,&dst);
    }
    float paragraph(const std::string& value,float x,float y,int size,SDL_Color c,float maxWidth,int maxLines=5) {
        std::istringstream words(value);std::string word,line;
        int count=0;float advance=std::ceil(label("Ag",size).h)+6;
        while(words>>word) {
            auto next=line.empty()?word:line+" "+word;
            if(!line.empty() && label(next,size).w>maxWidth) {
                text(line,x,y,size,c,maxWidth);y+=advance;
                if(++count>=maxLines) return y;
                line=word;
            } else line=std::move(next);
        }
        if(!line.empty()) {text(line,x,y,size,c,maxWidth);y+=advance;}
        return y;
    }
    void line(float x, float y, float x2, float y2, SDL_Color c) {
        color(c); SDL_RenderLine(renderer,x,y,x2,y2);
    }
    void panel(SDL_FRect r) {
        rect(r,theme.border,14); rect({r.x+1,r.y+1,r.w-2,r.h-2},theme.surface,13);
    }
    bool button(std::string id, std::string title, SDL_FRect r, bool primary = false) {
        const bool interactive = (!browsing && !toolPrompt) || drawingBrowser || drawingTools;
        bool hover = !keyboardInput && mouseX >= r.x && mouseX < r.x+r.w && mouseY >= r.y && mouseY < r.y+r.h;
        bool selected = interactive && (focus == id || hover);
        if (interactive) buttons.push_back({id,r});
        rect(r,selected ? (primary ? theme.text : theme.accent) : (primary ? theme.accent : theme.border),9);
        if (primary && selected) rect({r.x+2,r.y+2,r.w-4,r.h-4},theme.accent,7);
        if (!primary) rect({r.x+1.5f,r.y+1.5f,r.w-3,r.h-3},selected ? theme.raised : theme.surface,8);
        float tw = std::min(label(title,15).w,r.w-24);
        text(title,r.x+(r.w-tw)/2,r.y+(r.h-label(title,15).h)/2,15,
             primary ? theme.accentText : theme.text,r.w-24);
        return interactive && activate == id;
    }
    void navigate(int direction) {
        if (buttons.empty()) return;
        auto it = std::find_if(buttons.begin(),buttons.end(),[&](const Button& b){ return b.id == focus; });
        int index = it == buttons.end() ? 0 : int(it-buttons.begin());
        index = (index+direction+int(buttons.size()))%int(buttons.size());
        focus = buttons[size_t(index)].id; keyboardInput = true;
    }
    void changePage(int delta) {
        if (browsing || toolPrompt) return;
        page = Page((int(page)+delta+3)%3); focus = "nav"+std::to_string(int(page));
    }
    void back() {
        if (toolPrompt) {toolPrompt=false;focus="tools";}
        else if (browsing) { browsing = false; focus = pickingDisc ? "add-disc" : pickingGame ? "game" : "data"; }
        else { page = Page::Home; focus = "start"; }
    }
    void openBrowser(bool game, bool disc = false) {
        pickingGame = game; pickingDisc = disc; browsing = true; drawingBrowser = false;
        browsePath = disc ? (discs.empty() ? gameHome : discs.back().parent_path()) : game ? gameHome : dataHome;
        if (browsePath.empty()) {
            const char* home = SDL_GetUserFolder(SDL_FOLDER_HOME);
            browsePath = home ? pathUtf8(home) : fs::current_path();
        }
        directoryPage = 0; focus = disc ? "dir0" : "choose"; scanDirectory();
    }
    void scanDirectory() {
        directories.clear(); notice.clear();
        std::vector<fs::path> images;
        std::error_code ec;
        fs::directory_iterator it(browsePath,fs::directory_options::skip_permission_denied,ec), end;
        if (ec) { notice = "Cannot read this folder: "+ec.message(); return; }
        for (; it != end; it.increment(ec)) {
            if (ec) { notice = "Some folders could not be read"; break; }
            auto filename = utf8(it->path().filename());
            if (!filename.empty() && filename[0] != '.' && it->is_directory(ec)) directories.push_back(it->path());
            else if (pickingDisc && it->is_regular_file(ec) && isDiscImage(it->path())) images.push_back(it->path());
        }
        std::sort(directories.begin(),directories.end());
        std::sort(images.begin(),images.end());
        directories.insert(directories.end(),images.begin(),images.end()); // folders first, then disc images
    }
    void selectedFolder(const fs::path& path) {
        if (pickingGame) {gameHome = path; suggestDiscs();}
        else {dataHome = path; published = launcher::publishedBuild(dataHome);}
        browsing = false; notice.clear(); focus = pickingGame ? "game" : "data";
    }
    void addDisc(const fs::path& path) {
        if (std::find(discs.begin(),discs.end(),path) == discs.end()) discs.push_back(path);
        browsing = false; notice.clear(); focus = "add-disc";
    }
    // A fresh game folder: offer the CD images beside the game (CUE sheets over loose ISOs).
    void suggestDiscs() {
        if (!discs.empty() || gameHome.empty()) return;
        std::error_code ec;
        std::vector<fs::path> cues, isos;
        for (fs::directory_iterator it(gameHome,ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec) || !isDiscImage(it->path())) continue;
            (lowerExtension(it->path()) == ".iso" ? isos : cues).push_back(it->path());
        }
        std::sort(cues.begin(),cues.end()); std::sort(isos.begin(),isos.end());
        discs = cues.empty() ? isos : cues;
    }
    void orb(SDL_FRect r) {
        // Original procedural backdrop: the same fallback works for any port.
        float cx = r.x+r.w*0.83f, cy = r.y+r.h*0.43f;
        SDL_Rect clip{int(r.x),int(r.y),int(r.w),int(r.h)};
        SDL_SetRenderClipRect(renderer,&clip);
        for (int ring = 0; ring < 7; ++ring) {
            float radius = 72+ring*25;
            SDL_Color c = mix(theme.hero,theme.accent,0.12f+ring*0.025f);
            for (int i = 0; i < 160; ++i) {
                float a = float(i)*6.2831853f/160, b = float(i+1)*6.2831853f/160;
                auto point = [&](float t){ return SDL_FPoint{cx+std::cos(t)*radius+std::sin(t)*radius*.26f,cy+std::sin(t)*radius*.72f}; };
                auto p = point(a), q = point(b); line(p.x,p.y,q.x,q.y,c);
            }
        }
        for (int i = 0; i < 4; ++i) {
            float y = r.y+r.h-65+i*18;
            line(r.x+r.w*.53f,y,r.x+r.w,y-100,mix(theme.hero,theme.accent,.13f));
        }
        SDL_SetRenderClipRect(renderer,nullptr);
    }
    void shell() {
        bool wide = width >= 1050;
        if (wide) {
            rect({0,0,224,height},theme.surface);
            int size = 26; // long names shrink to fit before they are cut off
            while (size > 18 && label(name,size).w > 180) --size;
            text(name,28,31+(26-size)*.7f,size,theme.text,180);
            text("GAME LAUNCHER",29,73,10,theme.muted);
            line(24,112,200,112,theme.border);
        } else {
            text(name,24,19,24,theme.text,230);
        }
        const std::array<std::string,3> nav{"Home","Setup","Build"};
        for (int i = 0; i < 3; ++i) {
            SDL_FRect r = wide ? SDL_FRect{16,139.f+i*57,192,45} : SDL_FRect{width-420+i*134,19,126,40};
            if (button("nav"+std::to_string(i),nav[size_t(i)],r,int(page)==i)) {
                page = Page(i); focus = "nav"+std::to_string(i);
            }
        }
        if (wide) {
            paragraph(theme.sidebarNote,28,height-145,13,theme.muted,208,3);
            text(theme.sidebarFooter,28,height-77,11,theme.muted,208);
        }
        float x = wide ? 264.f : 24.f;
        line(wide?224:0,height-48,width,height-48,theme.border);
        text(padInput ? "D-pad / stick: move    South: select    East: back    LB / RB: screens" :
             "Tab / arrows: move    Enter: select    Esc: back",x,height-31,11,theme.muted,width-x-24);
    }
    void home(float x, float y, float w, float h) {
        text(theme.homeLabel,x,y,11,theme.accent);
        text(theme.homeTitle,x,y+27,28,theme.text);
        SDL_FRect hero{x,y+84,w,h-266};
        rect(hero,theme.hero,17);
        if (art) {
            float aw,ah; SDL_GetTextureSize(art,&aw,&ah);
            float scale = std::max(hero.w/aw,hero.h/ah);
            SDL_FRect src{(aw-hero.w/scale)/2,(ah-hero.h/scale)*theme.artworkAlign,hero.w/scale,hero.h/scale};
            SDL_RenderTexture(renderer,art,&src,&hero);
            cornerMask(hero,17,theme.background);
            // Darken the art behind the text on the left, fading out across the panel.
            const SDL_Color bg=theme.background;
            rounded(hero,17,[&](float px){
                float t=std::clamp((px-hero.x)/(hero.w*.6f),0.f,1.f);
                return SDL_FColor{bg.r/255.f,bg.g/255.f,bg.b/255.f,.82f-.62f*t};
            });
        } else orb(hero);
        auto heroText=[&](const std::string& value,float tx,float ty,int size,SDL_Color c,float maxWidth){
            if (art) text(value,tx+1.5f,ty+1.5f,size,SDL_Color{0,0,0,170},maxWidth);
            text(value,tx,ty,size,c,maxWidth);
        };
        heroText(theme.heroLabel,x+28,hero.y+27,11,theme.accent,10000);
        heroText(name,x+26,hero.y+66,width>=1050?54:44,theme.text,w-52);
        heroText(theme.tagline,x+28,hero.y+138,16,theme.text,w-56);
        heroText(theme.heroNote,x+28,hero.y+hero.h-46,12,art?theme.text:theme.muted,w-56);
        float cy = hero.y+hero.h+18;
        panel({x,cy,w,89});
        rect({x+20,cy+25,7,7},theme.accent,3);
        const bool ready=tools && tools->status().state==launcher::ToolState::Ready;
        text(ready?"Build tools are ready":"Let’s get you set up",x+40,cy+15,16,theme.text,w-80);
        text(ready?"Your shared toolchain is installed. Choose your game files to build.":"Download build tools once and reuse them across your games.",
             x+40,cy+47,12,theme.muted,w-64);
        if (button("start",gameHome.empty()?"Set up game  →":"Continue setup  →",{x,y+h-58,211,46},true)) {
            page=Page::Setup; focus="game";
        }
        const bool built=bool(published) && !build.status().running;
        if (button("tools",built?"Play game":ready?"Build game":"Get build tools",{x+225,y+h-58,205,46},ready)) {
            if(built) playGame();
            else if(ready && !gameHome.empty() && !dataHome.empty()) beginBuild();
            else if(ready) {page=Page::Setup;focus="game";}
            else {toolPrompt=true;focus="download";}
        }
    }
    void folderCard(const std::string& id, const std::string& heading, const std::string& help,
                    const fs::path& value, float x, float y, float w, bool compact = false) {
        // Compact (short windows): no help line, so the disc list still fits.
        panel({x,y,w,compact?84.f:124.f});
        text(heading,x+20,y+16,18,theme.text,w-190);
        if (!compact) text(help,x+20,y+48,12,theme.muted,w-40);
        text(value.empty()?"No folder selected":utf8(value),x+20,y+(compact?51:83),12,value.empty()?theme.muted:theme.accent,w-42);
        if (button(id,"Choose folder",{x+w-166,y+13,146,36})) openBrowser(id=="game");
    }
    // Drive D: images, built into the game. Returns the card's bottom edge.
    float discCard(float x, float y, float w, float bottom) {
        const int fit = std::max(1,int((bottom-y-58)/30));
        const int shown = std::min(int(discs.size()),fit);
        float h = 58 + std::max(1,shown)*30 + (int(discs.size())>shown ? 18 : 0);
        panel({x,y,w,h});
        text("03   Game discs",x+20,y+16,18,theme.text,w-190);
        if (button("add-disc","Add disc",{x+w-166,y+11,146,36})) openBrowser(false,true);
        if (discs.empty()) text("No discs selected. The port's default disc setup is used.",x+20,y+56,12,theme.muted,w-40);
        int remove = -1;
        for (int i=0;i<shown;++i) {
            float ry = y+52+i*30;
            text("Disc "+std::to_string(i+1),x+20,ry+4,12,theme.muted);
            text(utf8(discs[size_t(i)]),x+84,ry+4,12,theme.accent,w-84-120);
            if (button("disc"+std::to_string(i),"Remove",{x+w-106,ry,86,26})) remove=i;
        }
        if (int(discs.size())>shown) text("+"+std::to_string(discs.size()-size_t(shown))+" more (enlarge the window to edit)",x+20,y+h-26,11,theme.muted,w-40);
        if (remove>=0) { discs.erase(discs.begin()+remove); focus = discs.empty() ? "add-disc" : "disc"+std::to_string(std::min(remove,int(discs.size())-1)); }
        return y+h;
    }
    void setup(float x, float y, float w, float h) {
        text("MAKE YOURSELF AT HOME",x,y,11,theme.accent);
        text("Set up "+name,x,y+27,28,theme.text,w);
        text("A place for your build. A path to your game.",x,y+71,14,theme.muted,w);
        const bool compact = h < 600;
        const float step = compact ? 96 : 138;
        folderCard("data","01   Build & data folder","Keep generated files separate from your installed game.",dataHome,x,y+105,w,compact);
        folderCard("game","02   Original game files","Select an existing installation of "+name+".",gameHome,x,y+105+step,w,compact);
        float note=discCard(x,y+105+2*step,w,y+h-58-34);
        bool ready=tools && tools->status().state==launcher::ToolState::Ready;
        text(ready?"Build tools are ready. Your original files stay untouched.":"Build tools are downloaded once and shared across all your ports.",x,note+10,12,theme.muted,w);
        if (button("build",ready?"Build game  →":"Get build tools  →",{x,y+h-58,228,46},true)) beginBuild();
        if(ready && button("tools","Build tools",{x+242,y+h-58,150,46})) {toolPrompt=true;focus="later";}
    }
    void task(float x, float y, float w, float h) {
        auto state=build.status();
        if(focus=="cancel" && !state.running) focus=state.success?"play":"build"; // Cancel is gone
        if(state.success && published.executable!=state.output) published=launcher::publishedBuild(dataHome);
        text("GAME BUILD",x,y,11,theme.accent);
        text(state.failed?"Build needs attention":state.running?"Building "+name:state.success?"Ready for your next chapter":state.cancelled?"Build cancelled":"Build "+name,x,y+27,28,theme.text,w);
        text(state.failed?"The build stopped. Details and the next step are below.":state.message,x,y+73,16,theme.text,w);
        if(state.failed) {
            panel({x,y+116,w,h-206});
            text("BUILD COULD NOT START",x+24,y+139,14,theme.accent,w-48);
            float next=paragraph(state.message,x+24,y+179,22,theme.text,w-48,3);
            paragraph(state.action,x+24,next+20,16,theme.text,w-48,std::max(1,int((y+h-110-next-20)/25)));
            if(!buildFeedback.empty()) text(buildFeedback,x,y+h-91,14,theme.accent,w);
            bool location=state.issue==launcher::BuildIssue::GameFolder || state.issue==launcher::BuildIssue::DataFolder;
            if(button("fix-build",location?"Choose folder":"Back to Setup",{x,y+h-58,210,46},true)) {
                page=Page::Setup;focus="game";
                if(location) openBrowser(state.issue==launcher::BuildIssue::GameFolder);
            }
            if(button("copy-build","Copy details",{x+224,y+h-58,180,46})) {
                std::string details=state.message+"\n"+state.action;
                for(const auto& item:state.log) details+="\n"+item;
                buildFeedback=SDL_SetClipboardText(details.c_str())?"Build details copied.":"Could not copy build details.";
            }
            return;
        }
        const std::array<std::string,6> stages{"Check game files","Check dependencies","Recompile game","Compile sources","Link game","Publish build"};
        bool wide=width>=1050;
        float tw=wide?286:w;
        panel({x,y+116,tw,wide?318.f:142.f});
        for(int i=0;i<6;++i) {
            float sx=x+18+(wide?0:(i/3)*(w/2)), sy=y+136+(wide?i*49:(i%3)*38);
            text(state.success || i<state.stage?"✓":std::to_string(i+1),sx,sy,15,i<=state.stage?theme.accent:theme.muted);
            text(stages[size_t(i)],sx+28,sy,16,i==state.stage?theme.text:theme.muted,tw/float(wide?1:2)-55);
        }
        float lx=wide?x+304:x,ly=wide?y+116:y+276,lw=wide?w-304:w,lh=wide?318:std::max(70.f,h-398);
        panel({lx,ly,lw,lh});text("BUILD LOG",lx+18,ly+16,10,theme.accent);
        int lines=std::max(1,int((lh-60)/24));
        size_t start=state.log.size()>size_t(lines)?state.log.size()-size_t(lines):0;
        for(size_t i=start;i<state.log.size();++i) text(state.log[i],lx+18,ly+44+float(i-start)*24,14,theme.text,lw-36);
        float by=y+h-106;rect({x,by,w,4},theme.raised,2);
        if(state.total) {float done=float(state.done)/float(state.total);rect({x,by,w*done,4},theme.accent,2);text(std::to_string(state.done)+" / "+std::to_string(state.total),x,by+13,11,theme.muted);}
        else if(state.running) {float offset=float(SDL_GetTicks()%1600)/1600;rect({x+(w-70)*offset,by,70,4},theme.accent,2);}
        if(!buildFeedback.empty()) text(buildFeedback,x+90,by+13,11,theme.accent,w-90);
        float rx=x+224;
        if(state.running) {if(button("cancel","Cancel build",{x,y+h-58,190,46})) build.cancel();}
        else if(state.success) {
            if(button("play","Play game",{x,y+h-58,210,46},true)) playGame();
            if(button("build","Rebuild",{rx,y+h-58,150,46})) beginBuild();
            rx+=164;
        }
        else if(button("build","Build game",{x,y+h-58,210,46},true)) beginBuild();
        if(button("return","Back to Home",{rx,y+h-58,180,46})) {page=Page::Home;focus="start";}
    }
    void toolDialog() {
        if(!tools) return;
        drawingTools=true;buttons.clear();
        auto state=tools->status();bool ready=state.state==launcher::ToolState::Ready;
        rect({0,0,width,height},{0,0,0,180});
        float w=std::min(700.f,width-64),h=390,x=(width-w)/2,y=(height-h)/2;
        panel({x,y,w,h});
        text(ready?"Your build tools are ready":state.busy()?"Getting your build tools ready":"Build tools for "+name,x+28,y+25,24,theme.text,w-56);
        text(ready?"Already installed. You can build without downloading again.":"Download these tools once and reuse them across your games.",x+28,y+72,13,theme.muted,w-56);
        text(state.message,x+28,y+112,14,state.state==launcher::ToolState::Failed?theme.text:theme.accent,w-56);
        text("Shared location",x+28,y+153,11,theme.muted);
        text(utf8(tools->compiler().directory().parent_path()),x+28,y+175,11,theme.muted,w-56);
        if(state.busy()) {
            float pw=w-56;rect({x+28,y+224,pw,6},theme.raised,3);
            if(state.total) {
                float amount=std::min(1.f,float(state.done)/float(state.total));
                rect({x+28,y+224,pw*amount,6},theme.accent,3);
                text(state.state==launcher::ToolState::Extracting?"Extracting archive":std::to_string(state.done/1048576)+" / "+std::to_string(state.total/1048576)+" MB",x+28,y+245,12,theme.muted,w-56);
            } else {float offset=float(SDL_GetTicks()%1600)/1600;rect({x+28+(pw-80)*offset,y+224,80,6},theme.accent,3);}
            if(button("stop-tools","Cancel",{x+28,y+h-72,150,44})) tools->cancel();
            if(button("later","Continue browsing",{x+192,y+h-72,190,44})) {toolPrompt=false;focus="tools";}
        } else if(ready) {
            if(button("tools-ready","Continue to build",{x+28,y+h-72,210,44},true)) {toolPrompt=false;page=Page::Setup;focus="game";}
            if(button("later","Close",{x+252,y+h-72,130,44})) {toolPrompt=false;focus="tools";}
        } else {
            text("GitHub download · "+std::to_string((tools->bytes()+524288)/1048576)+" MB",x+28,y+224,13,theme.muted,w-56);
            if(button("download",state.state==launcher::ToolState::Failed?"Retry download":"Download tools",{x+28,y+h-72,210,44},true)) {tools->install();focus="stop-tools";}
            if(button("later","Not now",{x+252,y+h-72,130,44})) {toolPrompt=false;focus="tools";}
        }
        drawingTools=false;
    }
    void browser() {
        drawingBrowser=true; buttons.clear();
        rect({0,0,width,height},{0,0,0,175});
        float w=std::min(740.f,width-64), h=526, x=(width-w)/2, y=(height-h)/2;
        panel({x,y,w,h});
        text(pickingDisc?"Add a game disc (ISO or CUE)":pickingGame?"Choose game folder":"Choose build & data folder",x+24,y+20,22,theme.text,w-48);
        text(utf8(browsePath),x+24,y+61,12,theme.muted,w-48);
        if (button("up","↑ Parent folder",{x+24,y+94,164,35})) {
            auto parent=browsePath.parent_path(); if(!parent.empty()) browsePath=parent;
            directoryPage=0;scanDirectory();
        }
        if (button("system","System picker…",{x+w-194,y+94,170,35})) {
            bool open = false;
            { std::lock_guard lock(dialogMutex); if (!dialogPending) { dialogPending=true; open=true; } }
            static const SDL_DialogFileFilter discFilter[]={{"Disc images (ISO, CUE)","iso;cue"}};
            if (open && pickingDisc) SDL_ShowOpenFileDialog(folderChosen,nullptr,window,discFilter,1,utf8(browsePath).c_str(),true);
            else if (open) SDL_ShowOpenFolderDialog(folderChosen,nullptr,window,utf8(browsePath).c_str(),false);
        }
        for (int row=0;row<6;++row) {
            int index=directoryPage*6+row;
            if(index>=int(directories.size())) break;
            fs::path child=directories[size_t(index)];
            const bool image=pickingDisc && isDiscImage(child) && !fs::is_directory(child);
            if(button("dir"+std::to_string(row),utf8(child.filename())+(image?"":"  /"),{x+24,y+145+row*40,w-48,34})) {
                if(image) {addDisc(child);break;}
                browsePath=child;directoryPage=0;scanDirectory();focus=pickingDisc?"dir0":"choose";break;
            }
        }
        if(directories.empty()) text(notice.empty()?(pickingDisc?"No folders or disc images here":"No visible subfolders"):notice,x+24,y+159,13,theme.muted,w-48);
        if(directoryPage>0 && button("previous","← Previous",{x+24,y+394,134,33})) --directoryPage;
        if((directoryPage+1)*6<int(directories.size()) && button("next","Next →",{x+w-158,y+394,134,33})) ++directoryPage;
        if(!pickingDisc && button("choose","Use this folder",{x+24,y+h-71,192,46},true)) selectedFolder(browsePath);
        if(button("close","Cancel",{pickingDisc?x+24:x+230,y+h-71,126,46})) back();
        drawingBrowser=false;
    }
    void frame() {
        int ww,wh,pw,ph; SDL_GetWindowSize(window,&ww,&wh); SDL_GetRenderOutputSize(renderer,&pw,&ph);
        if(ww<=0 || wh<=0 || pw<=0 || ph<=0) return;
        width=float(ww); height=float(wh);
        float nextX=float(pw)/width, nextDpi=float(ph)/height;
        if(nextX!=scaleX || nextDpi!=dpi || labels.size()>400) {
            for(auto& [key,l]:labels) { (void)key;SDL_DestroyTexture(l.texture); }
            labels.clear();
        }
        scaleX=nextX; dpi=nextDpi;
        // Draw directly to the drawable pixels. A logical-resolution intermediate
        // would shrink the high-DPI glyphs, then stretch them back to the display.
        SDL_SetRenderLogicalPresentation(renderer,0,0,SDL_LOGICAL_PRESENTATION_DISABLED);
        SDL_SetRenderScale(renderer,scaleX,dpi);
        color(theme.background); SDL_RenderClear(renderer); buttons.clear();
        shell();
        float x=width>=1050?264:24,y=width>=1050?34:94,w=width-x-32,h=height-y-66;
        if(page==Page::Home) home(x,y,w,h);
        if(page==Page::Setup) setup(x,y,w,h);
        if(page==Page::Build) task(x,y,w,h);
        if(browsing) browser();
        if(toolPrompt) toolDialog();
        if(std::none_of(buttons.begin(),buttons.end(),[&](const Button& b){return b.id==focus;}))
            if(!buttons.empty()) focus=buttons.front().id;
        activate.clear();
    }
    void event(SDL_Event e) {
        SDL_ConvertEventToRenderCoordinates(renderer,&e);
        if(e.type==SDL_EVENT_QUIT) running=false;
        if(e.type==SDL_EVENT_MOUSE_MOTION) {mouseX=e.motion.x;mouseY=e.motion.y;keyboardInput=false;padInput=false;}
        if(e.type==SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button==SDL_BUTTON_LEFT) {
            keyboardInput=false;padInput=false;
            for(const auto& b:buttons) if(e.button.x>=b.rect.x && e.button.x<b.rect.x+b.rect.w && e.button.y>=b.rect.y && e.button.y<b.rect.y+b.rect.h) { activate=b.id;focus=b.id;break; }
        }
        if(e.type==SDL_EVENT_KEY_DOWN) {
            keyboardInput=true;padInput=false;
            if(e.key.key==SDLK_TAB) navigate((e.key.mod & SDL_KMOD_SHIFT)?-1:1);
            if(e.key.key==SDLK_UP) navigate(-1);
            if(e.key.key==SDLK_DOWN) navigate(1);
            if(!e.key.repeat) {
                if(e.key.key==SDLK_RETURN || e.key.key==SDLK_SPACE) activate=focus;
                if(e.key.key==SDLK_ESCAPE) back();
                if(e.key.key==SDLK_LEFT) changePage(-1);
                if(e.key.key==SDLK_RIGHT) changePage(1);
            }
        }
        if(e.type==SDL_EVENT_GAMEPAD_ADDED) {
            if(!gamepads.contains(e.gdevice.which))
                if(auto* pad=SDL_OpenGamepad(e.gdevice.which)) gamepads[e.gdevice.which]=pad;
        }
        if(e.type==SDL_EVENT_GAMEPAD_REMOVED) {
            if(auto it=gamepads.find(e.gdevice.which);it!=gamepads.end()) {SDL_CloseGamepad(it->second);gamepads.erase(it);}
            axisDirection=0;axisNext=0;
        }
        if(e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            keyboardInput=true;padInput=true;
            switch(e.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_DPAD_UP:navigate(-1);break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN:navigate(1);break;
                case SDL_GAMEPAD_BUTTON_SOUTH:activate=focus;break;
                case SDL_GAMEPAD_BUTTON_EAST:back();break;
                case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:changePage(-1);break;
                case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:changePage(1);break;
                default:break;
            }
        }
    }
    void tick() {
        { std::lock_guard lock(dialogMutex);
            if(dialogDone) {
                if(pickingDisc) for(auto& p:dialogPaths) addDisc(pathUtf8(p));
                else if(!dialogPaths.empty()) selectedFolder(pathUtf8(dialogPaths.front()));
                if(!dialogError.empty()) {notice=(pickingDisc?"File picker: ":"Folder picker: ")+dialogError;SDL_Log("%s",notice.c_str());}
                dialogDone=false;dialogPending=false;
            }
        }
        int direction=0;
        for(auto& [id,pad]:gamepads) {
            (void)id; int value=SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFTY);
            if(std::abs(value)>16000) {direction=value>0?1:-1;break;}
        }
        Uint64 now=SDL_GetTicks();
        if(direction && (direction!=axisDirection || now>=axisNext)) {
            navigate(direction);keyboardInput=true;padInput=true;
            axisNext=now+(direction!=axisDirection?350:110);
        }
        axisDirection=direction;

    }
};
} // namespace

int main(int argc,char** argv) {
    int result=0;
    if(!SDL_Init(SDL_INIT_VIDEO|SDL_INIT_GAMEPAD) || !TTF_Init()) {SDL_Log("%s",SDL_GetError());return 1;}
    try {
        App app;
        int width=1240,height=800;
        std::string screenshot,themePath,toolchainPath,runtimePath,screen="home";
        double quitAfter=0;
        for(int i=1;i<argc;++i) {
            std::string arg=argv[i];
            if(arg=="--help") {SDL_Log("--theme FILE --toolchain FILE --runtime FILE --port DIR --flatlift DIR --screen home|setup|build --width N --height N --screenshot FILE.bmp --quit-after SECONDS");return 0;}
            if(i+1>=argc) throw std::runtime_error("Missing value for "+arg);
            std::string value=argv[++i];
            if(arg=="--theme") themePath=value;
            else if(arg=="--toolchain") toolchainPath=value;
            else if(arg=="--runtime") runtimePath=value;
            else if(arg=="--port") app.portRoot=fs::absolute(pathUtf8(value));
            else if(arg=="--flatlift") app.flatliftRoot=fs::absolute(pathUtf8(value));
            else if(arg=="--screen") screen=value;
            else if(arg=="--width") width=std::stoi(value);
            else if(arg=="--height") height=std::stoi(value);
            else if(arg=="--screenshot") screenshot=value;
            else if(arg=="--quit-after") quitAfter=std::stod(value);
            else throw std::runtime_error("Unknown argument: "+arg);
        }
        if(screen!="home" && screen!="setup" && screen!="build") throw std::runtime_error("Unknown screen: "+screen);
        app.theme.load(themePath.empty()?pathUtf8(SDL_GetBasePath())/"assets/port/theme.ini":pathUtf8(themePath),!themePath.empty());
        app.fontPath=pathUtf8(SDL_GetBasePath())/"assets/font.ttf";
        auto base=pathUtf8(SDL_GetBasePath());
        app.dataHome=base/"build";
        // The AppImage's own folder is read-only: keep builds beside the .AppImage file.
        if(const char* image=std::getenv("APPIMAGE");image && *image && std::getenv("FLATLIFT_APPIMAGE")) {
            app.dataHome=fs::absolute(pathUtf8(image));
            app.dataHome+=".data";
        }
        // A build from an earlier session: offer Play game and remember its game folder.
        if((app.published=launcher::publishedBuild(app.dataHome)) && app.gameHome.empty()) {
            app.gameHome=app.published.guest.parent_path();
            app.suggestDiscs();
        }
        if(app.portRoot.empty() && fs::is_regular_file(base/"source/port-build.ini")) app.portRoot=base/"source";
        if(app.portRoot.empty() && fs::is_regular_file(base/"port-build.ini")) app.portRoot=base;
        if(app.flatliftRoot.empty()) {
            if(const char* root=std::getenv("FLATLIFT_ROOT");root && *root) app.flatliftRoot=fs::absolute(pathUtf8(root));
            else if(fs::is_directory(base/"flatlift")) app.flatliftRoot=base/"flatlift"; // bundled beside the launcher
            else if(!app.portRoot.empty() && fs::is_directory(app.portRoot/"third_party/flatlift/runtime"))
                app.flatliftRoot=app.portRoot/"third_party/flatlift"; // a port checkout with its submodule
        }
        // Without a local Flatlift folder, the runtime is downloaded with the compiler.
        std::optional<launcher::ToolchainSpec> runtime;
        if(!runtimePath.empty()) runtime=launcher::ToolchainSpec::load(pathUtf8(runtimePath));
        else if(app.flatliftRoot.empty()) runtime=launcher::ToolchainSpec::runtimeForHost();
        if(app.flatliftRoot.empty() && !runtime) throw std::runtime_error("No Flatlift runtime: use --flatlift DIR or --runtime FILE");
        if(!runtimePath.empty()) app.flatliftRoot.clear();
        app.tools=std::make_unique<launcher::BuildTools>(toolchainPath.empty()?launcher::ToolchainSpec::currentHost():launcher::ToolchainSpec::load(pathUtf8(toolchainPath)),
            runtime,launcher::flatliftHome());
        app.toolPrompt=app.tools->status().state!=launcher::ToolState::Ready;
        if(app.toolPrompt) app.focus="download";
        std::string title=app.name+" · Launcher";
        app.window=SDL_CreateWindow(title.c_str(),std::max(820,width),std::max(640,height),SDL_WINDOW_RESIZABLE|SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if(!app.window) throw std::runtime_error(SDL_GetError());
        SDL_SetWindowMinimumSize(app.window,820,640);
        app.renderer=SDL_CreateRenderer(app.window,screenshot.empty()?nullptr:"software");
        if(!app.renderer) throw std::runtime_error(SDL_GetError());
        SDL_SetRenderDrawBlendMode(app.renderer,SDL_BLENDMODE_BLEND);
        SDL_SetRenderVSync(app.renderer,1);
        if(!app.theme.artwork.empty()) {
            SDL_Surface* surface=SDL_LoadSurface(utf8(app.theme.artwork).c_str()); // BMP or PNG
            if(surface) {app.art=SDL_CreateTextureFromSurface(app.renderer,surface);SDL_DestroySurface(surface);}
            else SDL_Log("Artwork unavailable, using procedural fallback: %s",SDL_GetError());
        }
        int count=0;auto* ids=SDL_GetGamepads(&count);
        for(int i=0;i<count;++i) if(auto* pad=SDL_OpenGamepad(ids[i])) app.gamepads[ids[i]]=pad;
        SDL_free(ids);
        if(screen=="setup") app.page=Page::Setup;
        if(screen=="build") app.page=Page::Build;
        SDL_Log("%s launcher | SDL %d.%d.%d | renderer: %s",app.name.c_str(),SDL_VERSIONNUM_MAJOR(SDL_GetVersion()),SDL_VERSIONNUM_MINOR(SDL_GetVersion()),SDL_VERSIONNUM_MICRO(SDL_GetVersion()),SDL_GetRendererName(app.renderer));
        Uint64 start=SDL_GetTicks();
        while(app.running) {
            SDL_Event event;
            while(SDL_PollEvent(&event)) app.event(event);
            app.tick();app.frame();
            if(!screenshot.empty()) {
                SDL_Surface* surface=SDL_RenderReadPixels(app.renderer,nullptr);
                if(!surface) throw std::runtime_error(SDL_GetError());
                bool saved=SDL_SaveBMP(surface,screenshot.c_str());SDL_DestroySurface(surface);
                if(!saved) throw std::runtime_error(SDL_GetError());
                app.running=false;
            }
            SDL_RenderPresent(app.renderer);
            if(quitAfter>0 && (SDL_GetTicks()-start)/1000.0>=quitAfter) app.running=false;
            SDL_Delay(16);
        }
    } catch(const std::exception& e) {SDL_Log("Launcher: %s",e.what());result=1;}
    TTF_Quit();SDL_Quit();
    return result;
}
