#include "x87_track.hpp"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <deque>
#include <unordered_set>

namespace fl {

namespace {

std::string lower_str(std::string s) {
    for (char &ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

bool is_non_fp_win32_dll(const std::string &dll) {
    static const std::unordered_set<std::string> kDlls = {
        "kernel32.dll", "kernelbase.dll", "ntdll.dll", "user32.dll",
        "gdi32.dll", "advapi32.dll", "winmm.dll", "ddraw.dll",
        "dsound.dll", "dinput.dll", "dinput8.dll", "ole32.dll",
        "oleaut32.dll", "shell32.dll", "comctl32.dll", "comdlg32.dll",
        "ws2_32.dll", "wsock32.dll", "version.dll", "imm32.dll",
        "mmdevapi.dll", "msvfw32.dll", "avifil32.dll", "msacm32.dll",
        "d3d8.dll", "d3d9.dll", "opengl32.dll", "glu32.dll",
        "rpcrt4.dll", "shlwapi.dll", "winspool.drv", "mpr.dll",
    };
    return kDlls.count(lower_str(dll)) > 0;
}

bool known_crt_math_depth(const std::string &name, int &delta) {
    static const std::unordered_map<std::string, int> kCrt = {
        {"_ftol", -1}, {"_ftol2", -1}, {"_ftol2_sse", -1},
        {"_CIacos", 0}, {"_CIasin", 0}, {"_CIatan", 0}, {"_CIcos", 0},
        {"_CIcosh", 0}, {"_CIexp", 0}, {"_CIlog", 0}, {"_CIlog10", 0},
        {"_CIsin", 0}, {"_CIsinh", 0}, {"_CIsqrt", 0}, {"_CItan", 0}, {"_CItanh", 0},
        {"_CIatan2", -1}, {"_CIfmod", -1}, {"_CIpow", -1},
        {"acos", 1}, {"asin", 1}, {"atan", 1}, {"atan2", 1}, {"atof", 1},
        {"ceil", 1}, {"cos", 1}, {"cosh", 1}, {"exp", 1}, {"fabs", 1},
        {"floor", 1}, {"fmod", 1}, {"ldexp", 1}, {"log", 1}, {"log10", 1},
        {"pow", 1}, {"sin", 1}, {"sinh", 1}, {"sqrt", 1}, {"strtod", 1},
        {"tan", 1}, {"tanh", 1},
    };
    auto it = kCrt.find(name);
    if (it != kCrt.end()) { delta = it->second; return true; }
    return false;
}

uint8_t slot_bit(int depth, int st_idx) {
    return static_cast<uint8_t>(1u << ((st_idx - depth) & 7));
}

void op_slot_masks(const X87OpInfo &op, int d,
                   uint8_t &use_m, uint8_t &must_def_m, uint8_t &may_def_m, uint8_t &pop_m) {
    use_m = must_def_m = may_def_m = pop_m = 0;
    if (!op.is_x87) return;
    for (int i = 0; i < 8; ++i) {
        if (op.read_mask & (1u << i)) use_m |= slot_bit(d, i);
        if (op.must_write_mask & (1u << i)) must_def_m |= slot_bit(d, i);
        if (op.may_write_mask & (1u << i)) may_def_m |= slot_bit(d, i);
    }
    if (op.writes_pushed) {
        uint8_t pb = slot_bit(d + 1, 0);
        must_def_m |= pb;
        may_def_m |= pb;
    }
    if (op.delta == -1) {
        pop_m = slot_bit(d, 0);
    } else if (op.delta == -2) {
        pop_m = static_cast<uint8_t>(slot_bit(d, 0) | slot_bit(d, 1));
    }
}

} // namespace

bool is_mmx_insn(const cs_insn *i) {
    if (i->id == X86_INS_EMMS) return true;
    const cs_x86 &x = i->detail->x86;
    for (int k = 0; k < x.op_count; ++k) {
        if (x.operands[k].type == X86_OP_REG &&
            x.operands[k].reg >= X86_REG_MM0 && x.operands[k].reg <= X86_REG_MM7) {
            return true;
        }
    }
    return false;
}

X87OpInfo classify_x87(const cs_insn *i) {
    X87OpInfo info;
    const cs_x86 &x = i->detail->x86;
    uint8_t op = x.opcode[0];
    if (op < 0xd8 || op > 0xdf) return info;

    info.is_x87 = true;
    uint8_t modrm = x.modrm;
    {
        const uint8_t raw[2] = {op, modrm};
        uint8_t canon[2];
        if (x87_alias_canonical(raw, 2, canon)) {
            op = canon[0];
            modrm = canon[1];
        }
    }
    uint8_t mod = modrm >> 6, reg = (modrm >> 3) & 7, rm = modrm & 7;

    if (mod != 3) {
        bool has_mem = false;
        for (uint8_t k = 0; k < x.op_count; ++k) {
            if (x.operands[k].type == X86_OP_MEM) { has_mem = true; break; }
        }
        if (!has_mem) {
            info.supported = false;
            info.reject = "unsupported x87";
            return info;
        }
        if (op == 0xd8 || op == 0xdc || op == 0xda || op == 0xde) {
            info.read_mask = 1u << 0;
            if (reg == 2) {
                // fcom
            } else if (reg == 3) {
                info.delta = -1; // fcomp
            } else {
                info.must_write_mask = 1u << 0;
                info.may_write_mask = 1u << 0;
            }
            return info;
        }
        if (op == 0xd9) {
            if (reg == 0) { info.delta = 1; info.writes_pushed = true; return info; }
            if (reg == 2) { info.read_mask = 1u << 0; return info; }
            if (reg == 3) { info.read_mask = 1u << 0; info.delta = -1; return info; }
            if (reg == 5) { info.modifies_fcw = true; return info; }
            if (reg == 7) { return info; }
        } else if (op == 0xdb) {
            if (reg == 0 || reg == 5) { info.delta = 1; info.writes_pushed = true; return info; }
            if (reg == 2) { info.read_mask = 1u << 0; return info; }
            if (reg == 1 || reg == 3 || reg == 7) { info.read_mask = 1u << 0; info.delta = -1; return info; }
        } else if (op == 0xdd) {
            if (reg == 0) { info.delta = 1; info.writes_pushed = true; return info; }
            if (reg == 2) { info.read_mask = 1u << 0; return info; }
            if (reg == 1 || reg == 3) { info.read_mask = 1u << 0; info.delta = -1; return info; }
            if (reg == 7) { return info; }
        } else if (op == 0xdf) {
            if (reg == 0 || reg == 5) { info.delta = 1; info.writes_pushed = true; return info; }
            if (reg == 2) { info.read_mask = 1u << 0; return info; }
            if (reg == 3 || reg == 7) { info.read_mask = 1u << 0; info.delta = -1; return info; }
        }
        info.supported = false;
        info.reject = "unsupported x87";
        return info;
    }

    // Register forms (mod == 3)
    if (op == 0xd8) {
        info.read_mask = static_cast<uint8_t>((1u << 0) | (1u << rm));
        if (reg == 2) {
            // fcom st(i)
        } else if (reg == 3) {
            info.delta = -1; // fcomp st(i)
        } else {
            info.must_write_mask = 1u << 0;
            info.may_write_mask = 1u << 0;
        }
        return info;
    }
    if (op == 0xdc || op == 0xde) {
        if (op == 0xde && reg == 3 && rm == 1) {
            info.read_mask = (1u << 0) | (1u << 1);
            info.delta = -2;
            return info;
        }
        if (reg == 0 || reg == 1 || reg == 4 || reg == 5 || reg == 6 || reg == 7) {
            info.read_mask = static_cast<uint8_t>((1u << 0) | (1u << rm));
            if (op == 0xde) {
                info.delta = -1;
                if (rm != 0) {
                    info.must_write_mask = static_cast<uint8_t>(1u << rm);
                    info.may_write_mask = info.must_write_mask;
                }
            } else {
                info.must_write_mask = static_cast<uint8_t>(1u << rm);
                info.may_write_mask = info.must_write_mask;
            }
            return info;
        }
        info.supported = false;
        info.reject = "unsupported x87";
        return info;
    }
    if (op == 0xd9) {
        if (reg == 0) { // fld st(rm)
            info.read_mask = static_cast<uint8_t>(1u << rm);
            info.delta = 1;
            info.writes_pushed = true;
            return info;
        }
        if (reg == 1) { // fxch st(rm)
            if (rm != 0) {
                info.read_mask = static_cast<uint8_t>((1u << 0) | (1u << rm));
                info.must_write_mask = info.read_mask;
                info.may_write_mask = info.read_mask;
            }
            return info;
        }
        switch (modrm) {
            case 0xd0: return info; // fnop
            case 0xe0: case 0xe1: case 0xf0: case 0xfa: case 0xfc: case 0xfe: case 0xff:
                info.read_mask = 1u << 0;
                info.must_write_mask = 1u << 0;
                info.may_write_mask = 1u << 0;
                return info;
            case 0xe4: // ftst
                info.read_mask = 1u << 0;
                return info;
            case 0xe8: case 0xe9: case 0xea: case 0xeb: case 0xec: case 0xed: case 0xee:
                info.delta = 1;
                info.writes_pushed = true;
                return info;
            case 0xe5: // fxam
                info.supported = false;
                info.reject = "fxam";
                return info;
            case 0xf5: case 0xf8: case 0xfd: // fprem1, fprem, fscale
                info.read_mask = (1u << 0) | (1u << 1);
                info.must_write_mask = 1u << 0;
                info.may_write_mask = 1u << 0;
                return info;
            case 0xf1: case 0xf3: case 0xf9: // fyl2x, fpatan, fyl2xp1
                info.read_mask = (1u << 0) | (1u << 1);
                info.must_write_mask = 1u << 1;
                info.may_write_mask = 1u << 1;
                info.delta = -1;
                return info;
            case 0xf2: case 0xfb: // fptan, fsincos
                info.read_mask = 1u << 0;
                info.must_write_mask = 1u << 0;
                info.may_write_mask = 1u << 0;
                info.writes_pushed = true;
                info.delta = 1;
                return info;
            default:
                break;
        }
    }
    if (op == 0xdd) {
        if (reg == 0) { info.supported = false; info.reject = "ffree"; return info; }
        if (reg == 2) { // fst st(rm)
            if (rm != 0) {
                info.read_mask = 1u << 0;
                info.must_write_mask = static_cast<uint8_t>(1u << rm);
                info.may_write_mask = info.must_write_mask;
            }
            return info;
        }
        if (reg == 3) { // fstp st(rm)
            info.delta = -1;
            if (rm != 0) {
                info.read_mask = 1u << 0;
                info.must_write_mask = static_cast<uint8_t>(1u << rm);
                info.may_write_mask = info.must_write_mask;
            }
            return info;
        }
        if (reg == 4) { info.read_mask = static_cast<uint8_t>((1u << 0) | (1u << rm)); return info; }
        if (reg == 5) { info.read_mask = static_cast<uint8_t>((1u << 0) | (1u << rm)); info.delta = -1; return info; }
    }
    if (op == 0xda && modrm == 0xe9) {
        info.read_mask = (1u << 0) | (1u << 1);
        info.delta = -2;
        return info;
    }
    if ((op == 0xda || op == 0xdb) && reg <= 3) { // fcmov*
        info.read_mask = static_cast<uint8_t>((1u << 0) | (1u << rm));
        info.may_write_mask = 1u << 0;
        return info;
    }
    if (op == 0xdb && modrm == 0xe2) { return info; } // fnclex
    if (op == 0xdb && modrm == 0xe3) { info.supported = false; info.reject = "finit"; return info; }
    if ((op == 0xdb || op == 0xdf) && (reg == 5 || reg == 6)) { // fucomi/fcomi/fucomip/fcomip
        info.read_mask = static_cast<uint8_t>((1u << 0) | (1u << rm));
        if (op == 0xdf) info.delta = -1;
        return info;
    }
    if (op == 0xdf && modrm == 0xe0) { return info; } // fnstsw ax

    info.supported = false;
    info.reject = "unsupported x87";
    return info;
}

X87FuncCFG build_x87_cfg(const Image &img, const Analysis &ana,
                         const LiftOptions &opts, csh handle, uint32_t entry,
                         const std::map<uint32_t, cs_insn *> &body,
                         const std::set<uint32_t> &bad,
                         const std::set<uint32_t> &local_cases) {
    X87FuncCFG cfg;
    cfg.entry = entry;
    cfg.has_bad = !bad.empty();

    auto is_local_label = [&](uint32_t t) -> bool {
        if (!body.count(t) && !bad.count(t)) return false;
        return t == entry || !opts.overrides.count(t);
    };

    for (const auto &[pc, ins] : body) {
        X87InsnNode node;
        node.addr = pc;
        node.next_ip = pc + ins->size;
        const cs_x86 &x = ins->detail->x86;

        node.x87 = classify_x87(ins);
        if (node.x87.is_x87) {
            cfg.has_x87 = true;
            if (!node.x87.supported && cfg.early_reject.empty()) {
                cfg.early_reject = node.x87.reject ? node.x87.reject : "unsupported x87";
            }
        }
        if (is_mmx_insn(ins)) {
            cfg.has_mmx = true;
        }

        if (cs_insn_group(handle, ins, CS_GRP_RET)) {
            node.is_exit = true;
        } else if (ins->id == X86_INS_HLT || ins->id == X86_INS_INT3 || ins->id == X86_INS_UD2) {
            node.is_trap = true;
        } else if (ins->id == X86_INS_CALL) {
            if (x.op_count == 1 && x.operands[0].type == X86_OP_IMM) {
                uint32_t t = static_cast<uint32_t>(x.operands[0].imm);
                if (pop_ret_stub_reg(img, t) >= 0) {
                    node.is_exit = true;
                } else {
                    node.is_call = true;
                    node.call_target = t;
                    cfg.has_calls = true;
                    if (is_local_label(node.next_ip)) node.local_succs.push_back(node.next_ip);
                }
            } else {
                node.is_call = true;
                cfg.has_calls = true;
                if (x.op_count == 1 && x.operands[0].type == X86_OP_MEM &&
                    x.operands[0].mem.base == X86_REG_INVALID &&
                    x.operands[0].mem.index == X86_REG_INVALID) {
                    uint32_t disp = static_cast<uint32_t>(x.operands[0].mem.disp);
                    if (img.import_slots.count(disp)) node.iat_slot = disp;
                }
                if (is_local_label(node.next_ip)) node.local_succs.push_back(node.next_ip);
            }
        } else if (ins->id == X86_INS_JMP) {
            static const uint8_t longjmp_tail[] = {0x8b,0x62,0x10,0x83,0xc4,0x04,0xff,0x62,0x14};
            if (pc >= 6 && img.in_image(pc - 6, sizeof longjmp_tail) &&
                !std::memcmp(img.ptr(pc - 6), longjmp_tail, sizeof longjmp_tail)) {
                node.is_exit = true;
            } else if (x.op_count == 1 && x.operands[0].type == X86_OP_IMM) {
                uint32_t t = static_cast<uint32_t>(x.operands[0].imm);
                if (is_local_label(t)) {
                    node.local_succs.push_back(t);
                } else {
                    node.has_ext_tail = true;
                    node.tail_target = t;
                }
            } else {
                node.is_ijmp = true;
                node.has_ext_tail = true;
                bool is_iat = (x.op_count == 1 && x.operands[0].type == X86_OP_MEM &&
                               x.operands[0].mem.base == X86_REG_INVALID &&
                               x.operands[0].mem.index == X86_REG_INVALID &&
                               img.import_slots.count(static_cast<uint32_t>(x.operands[0].mem.disp)));
                if (is_iat) {
                    node.iat_slot = static_cast<uint32_t>(x.operands[0].mem.disp);
                }
                if (is_iat && local_cases.empty()) {
                    // Pure IAT thunk: jmp [IAT]
                } else if (ana.jump_tables.count(pc)) {
                    for (uint32_t t : local_cases) {
                        if (is_local_label(t)) node.local_succs.push_back(t);
                    }
                } else {
                    cfg.has_unresolved_ijmp = true;
                }
            }
        } else if (cs_insn_group(handle, ins, CS_GRP_JUMP) ||
                   ins->id == X86_INS_LOOP || ins->id == X86_INS_LOOPE ||
                   ins->id == X86_INS_LOOPNE || ins->id == X86_INS_JECXZ ||
                   ins->id == X86_INS_JCXZ) {
            uint32_t t = static_cast<uint32_t>(x.operands[0].imm);
            if (is_local_label(t)) {
                node.local_succs.push_back(t);
            } else {
                node.has_ext_tail = true;
                node.tail_target = t;
            }
            if (is_local_label(node.next_ip)) node.local_succs.push_back(node.next_ip);
        } else {
            if (is_local_label(node.next_ip)) node.local_succs.push_back(node.next_ip);
        }

        cfg.nodes.emplace(pc, std::move(node));
    }
    return cfg;
}

void analyze_x87_image(const Image &img,
                       const std::vector<X87FuncCFG> &cfgs,
                       std::unordered_map<uint32_t, int> &fn_net_depth,
                       std::unordered_map<uint32_t, X87FuncPlan> &plans) {
    // Map IAT slot VA -> ImportSlot*
    std::unordered_map<uint32_t, const ImportSlot *> iat_map;
    for (const auto &im : img.imports) {
        iat_map[im.slot_va] = &im;
    }

    auto resolve_call_delta = [&](uint32_t direct_target, uint32_t iat_slot, int &delta) -> bool {
        if (direct_target) {
            auto it = fn_net_depth.find(direct_target);
            if (it != fn_net_depth.end()) {
                delta = it->second;
                return true;
            }
            return false;
        }
        if (iat_slot) {
            auto it = iat_map.find(iat_slot);
            if (it != iat_map.end()) {
                const ImportSlot *im = it->second;
                if (im->guest_va) {
                    auto dit = fn_net_depth.find(im->guest_va);
                    if (dit != fn_net_depth.end()) {
                        delta = dit->second;
                        return true;
                    }
                    if (known_crt_math_depth(im->name, delta)) return true;
                    return false;
                }
                if (is_non_fp_win32_dll(im->dll)) {
                    delta = 0;
                    return true;
                }
                if (known_crt_math_depth(im->name, delta)) return true;
            }
        }
        return false;
    };

    // Pass 1: fixed-point propagation of fn_net_depth across all functions (including non-x87 wrappers).
    auto try_depth_pass = [&](const X87FuncCFG &cfg, X87FuncPlan &plan, bool allow_rebase) -> bool {
        plan = X87FuncPlan{};
        plan.has_x87 = cfg.has_x87;
        plan.has_calls = cfg.has_calls;

        if (cfg.has_bad) { plan.fallback_reason = "undecoded"; return false; }
        if (cfg.has_mmx) { plan.fallback_reason = "mmx"; return false; }
        if (!cfg.early_reject.empty()) { plan.fallback_reason = cfg.early_reject; return false; }
        if (cfg.has_unresolved_ijmp) { plan.fallback_reason = "indirect jump"; return false; }
        if (!cfg.nodes.count(cfg.entry)) { plan.fallback_reason = "undecoded"; return false; }

        std::deque<std::pair<uint32_t, int>> q;
        plan.depth_at[cfg.entry] = 0;
        q.push_back({cfg.entry, 0});

        int min_d = 0, max_d = 0;
        bool saw_ret = false;
        int ret_d = 0;
        bool ret_consistent = true;

        auto record_ret = [&](int rd) {
            if (!saw_ret) { saw_ret = true; ret_d = rd; }
            else if (ret_d != rd) { ret_consistent = false; }
        };

        while (!q.empty()) {
            auto [pc, d] = q.front();
            q.pop_front();

            if (d < -7 || d > 8) {
                plan.fallback_reason = "depth range";
                return false;
            }
            min_d = std::min(min_d, d);
            max_d = std::max(max_d, d);

            auto nit = cfg.nodes.find(pc);
            if (nit == cfg.nodes.end()) {
                plan.fallback_reason = "undecoded";
                return false;
            }
            const X87InsnNode &node = nit->second;

            if (node.is_ijmp) {
                if (!plan.has_dispatch_depth) {
                    plan.has_dispatch_depth = true;
                    plan.dispatch_depth = d;
                } else if (plan.dispatch_depth != d) {
                    plan.fallback_reason = "indirect jump";
                    return false;
                }
            }

            int d_after = d;
            if (node.x87.is_x87) {
                d_after = d + node.x87.delta;
                if (d_after < -7 || d_after > 8) {
                    plan.fallback_reason = "depth range";
                    return false;
                }
                min_d = std::min(min_d, d_after);
                max_d = std::max(max_d, d_after);
            } else if (node.is_call) {
                int cdelta = 0;
                if (resolve_call_delta(node.call_target, node.iat_slot, cdelta)) {
                    d_after = d + cdelta;
                    if (d_after < -7 || d_after > 8) {
                        plan.fallback_reason = "depth range";
                        return false;
                    }
                    min_d = std::min(min_d, d_after);
                    max_d = std::max(max_d, d_after);
                } else if (allow_rebase && d == 0) {
                    // Synced to Ctx at d==0; after the call we rebase rn_ftop0 = c->ftop and
                    // continue at relative depth 0. Per-PC ftag_hi resets to 0 after rebase.
                    plan.rebased_calls.insert(pc);
                    d_after = 0;
                } else {
                    plan.fallback_reason = "call depth";
                    return false;
                }
            }

            if (node.is_exit) {
                record_ret(d_after);
            }
            if (node.has_ext_tail) {
                int tdelta = 0;
                if (resolve_call_delta(node.tail_target, node.iat_slot, tdelta)) {
                    record_ret(d_after + tdelta);
                } else {
                    ret_consistent = false;
                }
            }

            for (uint32_t succ : node.local_succs) {
                auto sit = plan.depth_at.find(succ);
                if (sit == plan.depth_at.end()) {
                    plan.depth_at[succ] = d_after;
                    q.push_back({succ, d_after});
                } else if (sit->second != d_after) {
                    plan.fallback_reason = plan.rebased_calls.empty() ? "depth mismatch" : "call depth";
                    return false;
                }
            }
        }

        if (max_d - min_d > 8) {
            plan.fallback_reason = "depth range";
            return false;
        }

        plan.min_depth = min_d;
        plan.max_depth = max_d;
        plan.tracked = true;
        if (saw_ret && ret_consistent && plan.rebased_calls.empty()) {
            plan.has_net_depth = true;
            plan.net_depth = ret_d;
        }
        return true;
    };

    // Fixed-point loop to discover fn_net_depth across call chains.
    for (int iter = 0; iter < 16; ++iter) {
        bool changed = false;
        for (const auto &cfg : cfgs) {
            if (fn_net_depth.count(cfg.entry)) continue;
            X87FuncPlan tmp;
            if (try_depth_pass(cfg, tmp, false) && tmp.has_net_depth) {
                fn_net_depth[cfg.entry] = tmp.net_depth;
                changed = true;
            }
        }
        if (!changed) break;
    }

    // Pass 2: finalize plans for all functions that actually use x87.
    for (const auto &cfg : cfgs) {
        if (!cfg.has_x87) continue;
        X87FuncPlan plan;
        if (!try_depth_pass(cfg, plan, true)) {
            plans.emplace(cfg.entry, std::move(plan));
            continue;
        }

        // Build predecessor map for reachable nodes.
        std::unordered_map<uint32_t, std::vector<uint32_t>> preds;
        std::vector<uint32_t> reachable;
        reachable.reserve(plan.depth_at.size());
        for (const auto &[pc, _] : plan.depth_at) {
            reachable.push_back(pc);
            plan.dirty_at[pc] = 0;
            plan.ftag_hi_at[pc] = 0;
            plan.live_in[pc] = 0;
        }
        for (uint32_t pc : reachable) {
            const auto &node = cfg.nodes.at(pc);
            for (uint32_t s : node.local_succs) {
                if (plan.depth_at.count(s)) preds[s].push_back(pc);
            }
        }

        // Forward dataflow: dirty_at[pc]
        {
            std::deque<uint32_t> wl(reachable.begin(), reachable.end());
            std::unordered_set<uint32_t> in_wl(reachable.begin(), reachable.end());
            while (!wl.empty()) {
                uint32_t pc = wl.front();
                wl.pop_front();
                in_wl.erase(pc);

                const auto &node = cfg.nodes.at(pc);
                uint8_t d_in = plan.dirty_at[pc];
                uint8_t d_out = d_in;
                if (node.is_call) {
                    d_out = 0;
                } else if (node.x87.is_x87) {
                    uint8_t u, md, mayd, popm;
                    op_slot_masks(node.x87, plan.depth_at[pc], u, md, mayd, popm);
                    d_out = static_cast<uint8_t>((d_in | mayd) & ~popm);
                }

                for (uint32_t s : node.local_succs) {
                    if (!plan.depth_at.count(s)) continue;
                    uint8_t merged = static_cast<uint8_t>(plan.dirty_at[s] | d_out);
                    if (merged != plan.dirty_at[s]) {
                        plan.dirty_at[s] = merged;
                        if (in_wl.insert(s).second) wl.push_back(s);
                    }
                }
            }
        }

        // Forward dataflow: ftag_hi_at[pc] (highest positive level >= 1 set in c->ftag
        // by a call in the current rebase epoch and not yet cleared by a lower-depth sync).
        {
            std::deque<uint32_t> wl(reachable.begin(), reachable.end());
            std::unordered_set<uint32_t> in_wl(reachable.begin(), reachable.end());
            while (!wl.empty()) {
                uint32_t pc = wl.front();
                wl.pop_front();
                in_wl.erase(pc);

                const auto &node = cfg.nodes.at(pc);
                int hi_out = plan.ftag_hi_at[pc];
                if (node.is_call) {
                    if (plan.rebased_calls.count(pc)) {
                        hi_out = 0;
                    } else {
                        int cdelta = 0;
                        resolve_call_delta(node.call_target, node.iat_slot, cdelta);
                        hi_out = std::max(0, plan.depth_at[pc] + cdelta);
                    }
                }

                for (uint32_t s : node.local_succs) {
                    if (!plan.depth_at.count(s)) continue;
                    if (hi_out > plan.ftag_hi_at[s]) {
                        plan.ftag_hi_at[s] = hi_out;
                        if (in_wl.insert(s).second) wl.push_back(s);
                    }
                }
            }
        }

        // Union dirty and ftag_hi across all indirect jumps for dispatch:
        if (plan.has_dispatch_depth) {
            uint8_t dd = 0;
            int dhi = 0;
            for (uint32_t pc : reachable) {
                if (cfg.nodes.at(pc).is_ijmp) {
                    dd |= plan.dirty_at[pc];
                    dhi = std::max(dhi, plan.ftag_hi_at[pc]);
                }
            }
            plan.dispatch_dirty = dd;
            plan.dispatch_ftag_hi = dhi;
        }

        // Backward dataflow: live_in[pc]
        {
            std::deque<uint32_t> wl(reachable.begin(), reachable.end());
            std::unordered_set<uint32_t> in_wl(reachable.begin(), reachable.end());
            while (!wl.empty()) {
                uint32_t pc = wl.front();
                wl.pop_front();
                in_wl.erase(pc);

                const auto &node = cfg.nodes.at(pc);
                uint8_t l_in = 0;
                if (node.is_call) {
                    l_in = plan.dirty_at[pc];
                } else {
                    uint8_t l_out = 0;
                    for (uint32_t s : node.local_succs) {
                        if (plan.depth_at.count(s)) l_out |= plan.live_in[s];
                    }
                    if (node.is_exit || node.has_ext_tail) {
                        l_out |= node.is_ijmp ? plan.dispatch_dirty : plan.dirty_at[pc];
                    }
                    if (node.x87.is_x87) {
                        uint8_t u, md, mayd, popm;
                        op_slot_masks(node.x87, plan.depth_at[pc], u, md, mayd, popm);
                        l_in = static_cast<uint8_t>(u | (l_out & ~(md | popm)));
                    } else {
                        l_in = l_out;
                    }
                }

                if (l_in != plan.live_in[pc]) {
                    plan.live_in[pc] = l_in;
                    auto pit = preds.find(pc);
                    if (pit != preds.end()) {
                        for (uint32_t p : pit->second) {
                            if (in_wl.insert(p).second) wl.push_back(p);
                        }
                    }
                }
            }
        }

        // Compute used_slots for local declarations.
        uint8_t used = plan.live_in[cfg.entry] | plan.dispatch_dirty;
        for (uint32_t pc : reachable) {
            const auto &node = cfg.nodes.at(pc);
            used |= plan.dirty_at[pc] | plan.live_in[pc];
            if (node.x87.is_x87) {
                uint8_t u, md, mayd, popm;
                op_slot_masks(node.x87, plan.depth_at[pc], u, md, mayd, popm);
                used |= u | md | mayd;
            }
        }
        plan.used_slots = used;
        plans.emplace(cfg.entry, std::move(plan));
    }
}

} // namespace fl
