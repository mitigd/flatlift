#include "guest.h"
#include <map>

namespace DDraw {
static thread_local Guest *current;
Guest& guest() {
    if (!current) throw std::logic_error("DirectDraw call without guest context");
    return *current;
}
GuestScope::GuestScope(Guest& next) : previous_(current) { current = &next; }
GuestScope::~GuestScope() { current = previous_; }

uint32_t bind_method(const char *dll, const char *name, unsigned nargs,
                     HostInvoke invoke, std::shared_ptr<void> implementation) {
    static std::map<std::string, std::shared_ptr<void>> methods;
    std::string key = std::string(dll) + "!" + name;
    auto [it, inserted] = methods.emplace(key, implementation);
    (void)inserted;
    return win32_bind_host(dll, name, (int)nargs, invoke, it->second.get());
}
} // namespace DDraw
