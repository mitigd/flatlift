#pragma once
#include "image.hpp"
#include <capstone/capstone.h>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fl {

struct X87OpInfo {
    bool is_x87 = false;
    bool supported = true;
    const char *reject = nullptr;
    int delta = 0;               // +1 push, -1 pop, -2 pop2, 0 unchanged
    uint8_t read_mask = 0;       // bit i => reads st(i) before op
    uint8_t must_write_mask = 0; // bit i => unconditionally writes st(i) before pop
    uint8_t may_write_mask = 0;  // bit i => may write st(i) before pop
    bool writes_pushed = false;  // writes new st(0) at depth + 1
    bool modifies_fcw = false;   // fldcw
};

X87OpInfo classify_x87(const cs_insn *i);
bool is_mmx_insn(const cs_insn *i);

struct X87InsnNode {
    uint32_t addr = 0;
    uint32_t next_ip = 0;
    X87OpInfo x87;
    bool is_call = false;
    bool is_exit = false;      // ret, pop_ret_stub, longjmp tail
    bool is_trap = false;      // hlt, int3, ud2
    bool is_ijmp = false;      // indirect jmp (dispatch)
    bool has_ext_tail = false; // jumps to external function or dispatch fallback
    uint32_t call_target = 0;  // direct call target (if any)
    uint32_t iat_slot = 0;     // indirect call/jmp IAT slot VA (if any)
    uint32_t tail_target = 0;  // direct external tail-call target (if any)
    std::vector<uint32_t> local_succs;
};

struct X87FuncCFG {
    uint32_t entry = 0;
    bool has_x87 = false;
    bool has_calls = false;
    bool has_bad = false;
    bool has_mmx = false;
    bool has_unresolved_ijmp = false;
    std::string early_reject;
    std::map<uint32_t, X87InsnNode> nodes;
};

struct X87FuncPlan {
    bool tracked = false;
    bool has_x87 = false;
    bool has_calls = false;
    std::string fallback_reason;
    int min_depth = 0;
    int max_depth = 0;
    bool has_net_depth = false;
    int net_depth = 0;
    bool has_dispatch_depth = false;
    int dispatch_depth = 0;
    uint8_t dispatch_dirty = 0;
    int dispatch_ftag_hi = 0;
    uint8_t used_slots = 0;
    std::unordered_set<uint32_t> rebased_calls;
    std::unordered_map<uint32_t, int> depth_at;
    std::unordered_map<uint32_t, int> ftag_hi_at;
    std::unordered_map<uint32_t, uint8_t> dirty_at;
    std::unordered_map<uint32_t, uint8_t> live_in;
};

X87FuncCFG build_x87_cfg(const Image &img, const Analysis &ana,
                         const LiftOptions &opts, csh handle, uint32_t entry,
                         const std::map<uint32_t, cs_insn *> &body,
                         const std::set<uint32_t> &bad,
                         const std::set<uint32_t> &local_cases);

void analyze_x87_image(const Image &img,
                       const std::vector<X87FuncCFG> &cfgs,
                       std::unordered_map<uint32_t, int> &fn_net_depth,
                       std::unordered_map<uint32_t, X87FuncPlan> &plans);

} // namespace fl
