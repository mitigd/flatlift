#include "image.hpp"
#include "x87_track.hpp"
#include <algorithm>
#include <capstone/capstone.h>
#include <cctype>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace fl {

namespace {

struct Unsupported : std::runtime_error {
    using std::runtime_error::runtime_error;
};

constexpr const char *REG32[8] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
constexpr const char *FLAGS[7] = {"cf", "zf", "sf", "of", "pf", "df", "af"};

// A C string literal's contents: Windows paths carry backslashes.
static std::string c_escape(const std::string &s) {
    std::string out;
    for (char ch : s) {
        if (ch == '\\' || ch == '"') out += '\\';
        out += ch;
    }
    return out;
}
std::string hex32(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%xu", v);
    return b;
}

std::string hexraw(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "%x", v);
    return b;
}

/* Leave unchanged generated files untouched so their timestamps stay stable for
 * incremental builds (and the caller can tell whether anything was rewritten). */
bool write_if_changed(const std::filesystem::path &path, const std::string &data) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(path, ec)) {
        std::ifstream in(path, std::ios::binary);
        if (in) {
            std::string old((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (old == data) return false;
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    return true;
}

const char *reg32_name(x86_reg r) {
    switch (r) {
        case X86_REG_EAX: return "eax";
        case X86_REG_ECX: return "ecx";
        case X86_REG_EDX: return "edx";
        case X86_REG_EBX: return "ebx";
        case X86_REG_ESP: return "esp";
        case X86_REG_EBP: return "ebp";
        case X86_REG_ESI: return "esi";
        case X86_REG_EDI: return "edi";
        default: return nullptr;
    }
}

const char *reg16_parent(x86_reg r) {
    switch (r) {
        case X86_REG_AX: return "eax";
        case X86_REG_CX: return "ecx";
        case X86_REG_DX: return "edx";
        case X86_REG_BX: return "ebx";
        case X86_REG_SP: return "esp";
        case X86_REG_BP: return "ebp";
        case X86_REG_SI: return "esi";
        case X86_REG_DI: return "edi";
        default: return nullptr;
    }
}

/* Flat Win32 selectors (Wine/NT values). ES, DS and SS always hold the flat data
 * selector, CS the flat code selector, FS the TEB selector; GS is null. */
int seg_selector(x86_reg r) {
    switch (r) {
        case X86_REG_CS: return 0x1b;
        case X86_REG_DS: case X86_REG_ES: case X86_REG_SS: return 0x23;
        case X86_REG_FS: return 0x3b;
        case X86_REG_GS: return 0;
        default: return -1;
    }
}

const char *reg8_lo_parent(x86_reg r) {
    switch (r) {
        case X86_REG_AL: return "eax";
        case X86_REG_CL: return "ecx";
        case X86_REG_DL: return "edx";
        case X86_REG_BL: return "ebx";
        default: return nullptr;
    }
}

const char *reg8_hi_parent(x86_reg r) {
    switch (r) {
        case X86_REG_AH: return "eax";
        case X86_REG_CH: return "ecx";
        case X86_REG_DH: return "edx";
        case X86_REG_BH: return "ebx";
        default: return nullptr;
    }
}

const char *cond_expr(unsigned id) {
    switch (id) {
        case X86_INS_JO:  case X86_INS_SETO:  case X86_INS_CMOVO:  return "of";
        case X86_INS_JNO: case X86_INS_SETNO: case X86_INS_CMOVNO: return "!of";
        case X86_INS_JB:  case X86_INS_SETB:  case X86_INS_CMOVB:  return "cf";
        case X86_INS_JAE: case X86_INS_SETAE: case X86_INS_CMOVAE: return "!cf";
        case X86_INS_JE:  case X86_INS_SETE:  case X86_INS_CMOVE:  return "zf";
        case X86_INS_JNE: case X86_INS_SETNE: case X86_INS_CMOVNE: return "!zf";
        case X86_INS_JBE: case X86_INS_SETBE: case X86_INS_CMOVBE: return "(cf||zf)";
        case X86_INS_JA:  case X86_INS_SETA:  case X86_INS_CMOVA:  return "(!cf&&!zf)";
        case X86_INS_JS:  case X86_INS_SETS:  case X86_INS_CMOVS:  return "sf";
        case X86_INS_JNS: case X86_INS_SETNS: case X86_INS_CMOVNS: return "!sf";
        case X86_INS_JP:  case X86_INS_SETP:  case X86_INS_CMOVP:  return "pf";
        case X86_INS_JNP: case X86_INS_SETNP: case X86_INS_CMOVNP: return "!pf";
        case X86_INS_JL:  case X86_INS_SETL:  case X86_INS_CMOVL:  return "(sf!=of)";
        case X86_INS_JGE: case X86_INS_SETGE: case X86_INS_CMOVGE: return "(sf==of)";
        case X86_INS_JLE: case X86_INS_SETLE: case X86_INS_CMOVLE: return "(zf||sf!=of)";
        case X86_INS_JG:  case X86_INS_SETG:  case X86_INS_CMOVG:  return "(!zf&&sf==of)";
        default: return nullptr;
    }
}

std::string mask_hex(int sz) {
    return sz == 1 ? "0xffu" : (sz == 2 ? "0xffffu" : "0xffffffffu");
}

std::string sign_hex(int sz) {
    return sz == 1 ? "0x80u" : (sz == 2 ? "0x8000u" : "0x80000000u");
}

std::string save_ctx() {
    std::string s;
    for (int k = 0; k < 8; ++k) s += "c->r[" + std::to_string(k) + "]=" + REG32[k] + "; ";
    for (int k = 0; k < 7; ++k) s += std::string("c->") + FLAGS[k] + "=" + FLAGS[k] + "; ";
    return s;
}

std::string save_regs() {
    std::string s;
    for (int k = 0; k < 8; ++k) s += "c->r[" + std::to_string(k) + "]=" + REG32[k] + "; ";
    return s;
}

std::string load_regs() {
    std::string s;
    for (int k = 0; k < 8; ++k) s += std::string(REG32[k]) + "=c->r[" + std::to_string(k) + "]; ";
    return s;
}

std::string load_ctx() {
    std::string s;
    for (int k = 0; k < 8; ++k) s += std::string(REG32[k]) + "=c->r[" + std::to_string(k) + "]; ";
    for (int k = 0; k < 7; ++k) s += std::string(FLAGS[k]) + "=c->" + FLAGS[k] + "; ";
    return s;
}

std::string zsp(int sz) {
    std::string M = mask_hex(sz), S = sign_hex(sz);
    return "zf=(res&" + M + ")==0; sf=(res&" + S + ")!=0; pf=par(res);";
}

std::string arith_expr(unsigned id, int sz) {
    std::string M = mask_hex(sz), S = sign_hex(sz);
    switch (id) {
        case X86_INS_ADD: case X86_INS_XADD:
            return "res=(t1+t2)&" + M + "; af=((t1^t2^res)>>4)&1; cf=((uint64_t)t1+t2)>" + M +
                   "; of=((~(t1^t2))&(t1^res)&" + S + ")!=0; " + zsp(sz);
        case X86_INS_ADC:
            return "res=(t1+t2+cf)&" + M + "; af=((t1^t2^res)>>4)&1; cf=((uint64_t)t1+t2+cf)>" + M +
                   "; of=((~(t1^t2))&(t1^res)&" + S + ")!=0; " + zsp(sz);
        case X86_INS_SUB: case X86_INS_CMP:
            return "res=(t1-t2)&" + M + "; af=((t1^t2^res)>>4)&1; cf=t1<t2; of=((t1^t2)&(t1^res)&" + S + ")!=0; " + zsp(sz);
        case X86_INS_SBB:
            return "res=(t1-t2-cf)&" + M + "; af=((t1^t2^res)>>4)&1; cf=(uint64_t)t1<(uint64_t)t2+cf; of=((t1^t2)&(t1^res)&" + S + ")!=0; " + zsp(sz);
        case X86_INS_AND: case X86_INS_TEST:
            return "res=(t1&t2)&" + M + "; cf=0; of=0; af=0; " + zsp(sz);
        case X86_INS_OR:
            return "res=(t1|t2)&" + M + "; cf=0; of=0; af=0; " + zsp(sz);
        case X86_INS_XOR:
            return "res=(t1^t2)&" + M + "; cf=0; of=0; af=0; " + zsp(sz);
        default:
            throw Unsupported("arith");
    }
}

struct FuncEmitter {
    const Image &img;
    const Analysis &ana;
    const std::set<uint32_t> &lifted_set;
    const LiftOptions &opts;
    csh handle;
    uint32_t entry = 0;
    uint32_t cur_addr = 0;
    /* Self-modifying code: an instruction in a writable code section (or in a range of
     * FL_LIVE_CODE="lo-hi,lo-hi", hex) may have its immediate and displacement fields
     * patched at run time, so those are read from guest memory when it executes.
     * Opcodes and instruction lengths are taken as lifted. */
    bool live_imm() const {
        static std::vector<std::pair<uint32_t, uint32_t>> rg = [] {
            std::vector<std::pair<uint32_t, uint32_t>> v;
            if (const char *e = std::getenv("FL_LIVE_CODE")) {
                const char *q = e;
                while (*q) {
                    char *end; unsigned long lo = std::strtoul(q, &end, 16);
                    if (*end != '-') break;
                    unsigned long hi = std::strtoul(end + 1, &end, 16);
                    v.push_back({(uint32_t)lo, (uint32_t)hi});
                    q = (*end == ',') ? end + 1 : end;
                    if (q == end && *q) break;
                }
            }
            return v;
        }();
        if (!cur_insn) return false;
        uint32_t a = (uint32_t)cur_insn->address, e = a + cur_insn->size;
        if (img.in_writable_code(a, cur_insn->size)) return true;
        for (auto &r : rg) if (a < r.second && e > r.first) return true;
        return false;
    }
    std::set<uint32_t> labels;
    std::set<uint32_t> all_cases;
    std::vector<std::string> out;
    std::vector<std::string> traps;
    bool need_dispatch = false;
    const cs_insn *cur_insn = nullptr;
    std::set<uint32_t> resume_cases;
    bool need_resume = false;
    bool need_loop_checkpoint = false;
    const X87FuncPlan *x87_plan = nullptr;

    bool x87_active() const {
        return x87_plan && x87_plan->tracked && x87_plan->depth_at.count(cur_addr);
    }

    static std::string fslot(int d, int i) {
        return "f" + std::to_string((i - d) & 7);
    }

    static std::string fpush_slot(int d) {
        return "f" + std::to_string((-(d + 1)) & 7);
    }

    std::string x87_sync(int d, uint8_t dirty, int ftag_hi) const {
        if (!x87_plan || !x87_plan->tracked) return "";
        std::string s;
        for (int k = 0; k < 8; ++k) {
            if (dirty & (1u << k)) {
                if (k == 0) s += "c->st[rn_ftop0]=f0; ";
                else s += "c->st[(rn_ftop0+" + std::to_string(k) + "u)&7u]=f" + std::to_string(k) + "; ";
            }
        }
        if (d != 0 || x87_plan->has_calls) {
            unsigned off = static_cast<unsigned>((-d) & 7);
            if (off == 0) s += "c->ftop=rn_ftop0; ";
            else s += "c->ftop=(rn_ftop0+" + std::to_string(off) + "u)&7u; ";
        }
        uint32_t set_m = 0, clr_m = 0;
        for (int L = 1; L <= d; ++L) set_m |= 1u << ((-L) & 7);
        int clr_hi = std::max(0, ftag_hi);
        for (int L = d + 1; L <= clr_hi; ++L) clr_m |= 1u << ((-L) & 7);
        if (set_m && clr_m) {
            s += "c->ftag=(c->ftag&~ftag_rot(" + hex32(clr_m) + ",rn_ftop0))|ftag_rot(" + hex32(set_m) + ",rn_ftop0); ";
        } else if (set_m) {
            s += "c->ftag|=ftag_rot(" + hex32(set_m) + ",rn_ftop0); ";
        } else if (clr_m) {
            s += "c->ftag&=~ftag_rot(" + hex32(clr_m) + ",rn_ftop0); ";
        }
        return s;
    }

    std::string x87_reload(uint8_t live, bool reload_fcw) const {
        if (!x87_plan || !x87_plan->tracked) return "";
        std::string s;
        if (reload_fcw) s += "rn_fsingle=((c->fcw>>8)&3)==0; ";
        for (int k = 0; k < 8; ++k) {
            if (live & (1u << k)) {
                if (k == 0) s += "f0=c->st[rn_ftop0]; ";
                else s += "f" + std::to_string(k) + "=c->st[(rn_ftop0+" + std::to_string(k) + "u)&7u]; ";
            }
        }
        return s;
    }

    bool is_real_func(uint32_t a) const {
        auto it = ana.funcs.find(a);
        return it != ana.funcs.end() && it->second != SeedKind::Data;
    }

    std::string ea_expr(const x86_op_mem &m) const {
        std::string s;
        auto add = [&](const std::string &part) {
            if (!s.empty()) s += "+";
            s += part;
        };
        if (m.segment == X86_REG_FS) add("c->fs");
        else if (m.segment == X86_REG_GS) add("c->gs");
        else if (m.segment != X86_REG_INVALID && m.segment != X86_REG_DS &&
                 m.segment != X86_REG_SS && m.segment != X86_REG_ES && m.segment != X86_REG_CS) {
            throw Unsupported("segment");
        }
        if (m.base != X86_REG_INVALID) {
            const char *b = reg32_name(m.base);
            if (!b) throw Unsupported("non-32bit base");
            add(b);
        }
        if (m.index != X86_REG_INVALID) {
            const char *idx = reg32_name(m.index);
            if (!idx) throw Unsupported("non-32bit index");
            add(m.scale == 1 ? std::string(idx) : std::string(idx) + "*" + std::to_string(m.scale));
        }
        const auto *en = cur_insn ? &cur_insn->detail->x86.encoding : nullptr;
        if (en && en->disp_size && live_imm()) {
            const std::string at = hex32(static_cast<uint32_t>(cur_insn->address) + en->disp_offset);
            if (en->disp_size == 1) add("(uint32_t)(int8_t)mld(rn_m," + at + ",1)");
            else if (en->disp_size == 4) add("mld(rn_m," + at + ",4)");
            else throw Unsupported("live 16-bit displacement");
        } else if (m.disp != 0 || s.empty()) {
            add(hex32(static_cast<uint32_t>(m.disp)));
        }
        return "(uint32_t)(" + s + ")";
    }

    std::string read_op(const cs_x86_op &op, int imm_sz = 0) {
        if (op.type == X86_OP_IMM) {
            int sz = imm_sz ? imm_sz : op.size;
            if (cur_insn && cur_insn->detail->x86.encoding.imm_size && live_imm()) {
                const auto &en = cur_insn->detail->x86.encoding;
                const std::string at = hex32(cur_addr + en.imm_offset);
                /* imm8 into a wider operand is sign-extended (83 /r ib, 6a ib, 6b /r ib). */
                if (en.imm_size == 1 && sz > 1) {
                    const std::string mask = sz == 2 ? "&0xffffu" : "";
                    return "((uint32_t)(int8_t)mld(rn_m," + at + ",1)" + mask + ")";
                }
                return "mld(rn_m," + at + "," + std::to_string(en.imm_size) + ")";
            }
            uint32_t v = static_cast<uint32_t>(op.imm);
            if (sz == 1) v &= 0xffu;
            else if (sz == 2) v &= 0xffffu;
            return hex32(v);
        }
        if (op.type == X86_OP_REG) {
            if (const char *r = reg32_name(op.reg)) return r;
            if (const char *r = reg16_parent(op.reg)) return std::string("(") + r + "&0xffffu)";
            if (const char *r = reg8_lo_parent(op.reg)) return std::string("(") + r + "&0xffu)";
            if (const char *r = reg8_hi_parent(op.reg)) return std::string("((") + r + ">>8)&0xffu)";
            if (int sel = seg_selector(op.reg); sel >= 0) return hex32(static_cast<uint32_t>(sel));
            throw Unsupported("reg read");
        }
        if (op.type == X86_OP_MEM) {
            out.push_back("ea=" + ea_expr(op.mem) + "; CHK(ea," + std::to_string(op.size) + "," + hex32(cur_addr) + ");");
            return "mld(rn_m,ea," + std::to_string(op.size) + ")";
        }
        throw Unsupported("operand");
    }

    std::string write_op(const cs_x86_op &op, const std::string &val, bool reuse_ea = false) {
        if (op.type == X86_OP_REG) {
            if (const char *r = reg32_name(op.reg)) return std::string(r) + "=" + val + ";";
            if (const char *r = reg16_parent(op.reg)) return std::string(r) + "=(" + r + "&0xffff0000u)|((" + val + ")&0xffffu);";
            if (const char *r = reg8_lo_parent(op.reg)) return std::string(r) + "=(" + r + "&0xffffff00u)|((" + val + ")&0xffu);";
            if (const char *r = reg8_hi_parent(op.reg)) return std::string(r) + "=(" + r + "&0xffff00ffu)|(((" + val + ")&0xffu)<<8);";
            if (int sel = seg_selector(op.reg); sel >= 0) {
                // Only reloading the flat selector a register already holds can be modelled.
                if (op.reg == X86_REG_CS) throw Unsupported("reg write");
                return "if (((" + val + ")&0xffffu)!=" + hex32(static_cast<uint32_t>(sel)) + ") TRAP(" + hex32(cur_addr) +
                       ",\"segment load of a non-flat selector\");";
            }
            throw Unsupported("reg write");
        }
        if (op.type == X86_OP_MEM) {
            std::string pre = reuse_ea ? "" : ("ea=" + ea_expr(op.mem) + "; CHK(ea," + std::to_string(op.size) + "," + hex32(cur_addr) + "); ");
            return pre + "mst(rn_m,ea," + val + "," + std::to_string(op.size) + ");";
        }
        throw Unsupported("operand");
    }

    std::string tail_call(uint32_t target, bool direct, bool use_dispatch_sync = false) {
        need_resume = true;
        std::string sync;
        if (x87_plan && x87_plan->tracked) {
            if (use_dispatch_sync && x87_plan->has_dispatch_depth) {
                sync = x87_sync(x87_plan->dispatch_depth, x87_plan->dispatch_dirty, x87_plan->dispatch_ftag_hi);
            } else if (x87_plan->depth_at.count(cur_addr)) {
                sync = x87_sync(x87_plan->depth_at.at(cur_addr), x87_plan->dirty_at.at(cur_addr), x87_plan->ftag_hi_at.at(cur_addr));
            }
        }
        std::string call = direct ? ("f_" + hexraw(target) + "(c);") : ("rn_call(c," + hex32(target) + ");");
        return "{ " + sync + save_ctx() + call + " if (c->jump_target && !c->halt) { " + load_ctx() + "goto resume; } return; }";
    }

    std::string jump_to(uint32_t t, const char *cond = nullptr, bool from_dispatch = false) {
        std::string s;
        // An overridden entry is reached only through its routed f_ (never by a goto from code it shares).
        if (labels.count(t) && (t == entry || !opts.overrides.count(t))) {
            s = "goto L" + hexraw(t) + ";";
            if (!from_dispatch && t <= cur_addr) {
                // Guest polling loops observe writes by other threads. A
                // periodic external checkpoint also prevents the C compiler
                // from caching their memory loads indefinitely. The checkpoint
                // neither reads nor writes guest flags, so only registers are
                // saved: storing flags here would keep every flag computation
                // that reaches a loop edge alive.
                need_loop_checkpoint = true;
                s = "{ if ((++rn_loop_ticks & 1023u)==0) { " + save_regs() +
                    "rn_thread_checkpoint(c); " + load_regs() + "if (c->halt) return; } " + s + " }";
            }
        }
        else if (lifted_set.count(t)) s = tail_call(t, true, from_dispatch);
        else s = tail_call(t, false, from_dispatch);
        return cond ? (std::string("if (") + cond + ") " + s) : s;
    }

    void emit_call(const std::string &target_expr, uint32_t direct, uint32_t next_ip) {
        resume_cases.insert(next_ip);
        need_resume = true;
        std::string sync = x87_active()
            ? x87_sync(x87_plan->depth_at.at(cur_addr), x87_plan->dirty_at.at(cur_addr), x87_plan->ftag_hi_at.at(cur_addr))
            : "";
        out.push_back("CHK(esp-4,4," + hex32(cur_addr) + "); esp-=4; mst(rn_m,esp," + hex32(next_ip) + ",4); " + sync + save_ctx());
        if (direct) out.push_back("f_" + hexraw(direct) + "(c);");
        else out.push_back("rn_call(c," + target_expr + ");");
        std::string reload;
        if (x87_active()) {
            if (x87_plan->rebased_calls.count(cur_addr)) reload += "rn_ftop0=c->ftop; ";
            auto lit = x87_plan->live_in.find(next_ip);
            reload += x87_reload(lit != x87_plan->live_in.end() ? lit->second : 0, true);
        }
        out.push_back(load_ctx() + "if (c->halt) return; if (c->jump_target) goto resume; if (c->ret!=" + hex32(next_ip) + ") TRAP(" + hex32(cur_addr) + ",\"return address changed\"); " + reload);
    }

    void emit_x87_tracked(const cs_insn *i, int d) {
        const cs_x86 &x = i->detail->x86;
        uint8_t op = x.opcode[0];
        uint8_t modrm = x.modrm;
        {
            const uint8_t raw[2] = {op, modrm};
            uint8_t canon[2];
            if (x87_alias_canonical(raw, 2, canon)) { op = canon[0]; modrm = canon[1]; }
        }
        uint8_t mod = modrm >> 6, reg = (modrm >> 3) & 7, rm = modrm & 7;
        std::string at = hex32(cur_addr);
        std::string s0 = fslot(d, 0);
        std::string s1 = fslot(d, 1);
        std::string sp = fpush_slot(d);
        auto rnd = [](const std::string &ex) { return "fround_s(rn_fsingle," + ex + ")"; };
        auto top_expr = [&]() {
            unsigned off = static_cast<unsigned>((-d) & 7);
            return off == 0 ? std::string("rn_ftop0") : ("(rn_ftop0+" + std::to_string(off) + "u)&7u");
        };

        auto emit_ar = [&](const std::string &v) -> std::string {
            switch (reg) {
                case 0: return s0 + "=" + rnd("FADD(" + s0 + "," + v + ")") + ";";
                case 1: return s0 + "=" + rnd("FMUL(" + s0 + "," + v + ")") + ";";
                case 2: case 3: return "fcom(c," + s0 + "," + v + ");";
                case 4: return s0 + "=" + rnd("FSUB(" + s0 + "," + v + ")") + ";";
                case 5: return s0 + "=" + rnd("FSUB(" + v + "," + s0 + ")") + ";";
                case 6: return s0 + "=" + rnd("FDIV(" + s0 + "," + v + ")") + ";";
                case 7: return s0 + "=" + rnd("FDIV(" + v + "," + s0 + ")") + ";";
                default: throw Unsupported(i->mnemonic);
            }
        };

        if (mod != 3) {
            const x86_op_mem *mem = nullptr;
            for (uint8_t k = 0; k < x.op_count; ++k) {
                if (x.operands[k].type == X86_OP_MEM) { mem = &x.operands[k].mem; break; }
            }
            if (!mem) throw Unsupported(i->mnemonic);
            out.push_back("ea=" + ea_expr(*mem) + ";");
            auto ck = [&](int n) { return "CHK(ea," + std::to_string(n) + "," + at + ");"; };
            if (op == 0xd8 || op == 0xdc) {
                int n = (op == 0xd8) ? 4 : 8;
                out.push_back(ck(n) + " { double v=" + (n == 4 ? "mldfx" : "mlddx") + "(rn_m,ea); " + emit_ar("v") + " }");
                return;
            }
            if (op == 0xda || op == 0xde) {
                int n = (op == 0xda) ? 4 : 2;
                out.push_back(ck(n) + " { double v=(int" + std::to_string(8 * n) + "_t)mld(rn_m,ea," + std::to_string(n) + "); " + emit_ar("v") + " }");
                return;
            }
            if (op == 0xd9) {
                if (reg == 0) { out.push_back(ck(4) + " " + sp + "=mldfx(rn_m,ea);"); return; }
                if (reg == 2 || reg == 3) { out.push_back(ck(4) + " mstf(rn_m,ea,fst32(c," + s0 + "));"); return; }
                if (reg == 5) { out.push_back(ck(2) + " c->fcw=mld(rn_m,ea,2); rn_fsingle=((c->fcw>>8)&3)==0;"); return; }
                if (reg == 7) { out.push_back(ck(2) + " mst(rn_m,ea,c->fcw,2);"); return; }
            } else if (op == 0xdb) {
                if (reg == 0) { out.push_back(ck(4) + " " + sp + "=(int32_t)mld(rn_m,ea,4);"); return; }
                if (reg == 1) { out.push_back(ck(4) + " mst(rn_m,ea,(uint32_t)fist(c," + s0 + ",32,1),4);"); return; }
                if (reg == 2 || reg == 3) { out.push_back(ck(4) + " mst(rn_m,ea,(uint32_t)fist(c," + s0 + ",32,0),4);"); return; }
                if (reg == 5) { out.push_back(ck(10) + " " + sp + "=mldext(rn_m,ea);"); return; }
                if (reg == 7) { out.push_back(ck(10) + " mstext(rn_m,ea," + s0 + ");"); return; }
            } else if (op == 0xdd) {
                if (reg == 0) { out.push_back(ck(8) + " " + sp + "=mlddx(rn_m,ea);"); return; }
                if (reg == 1) { out.push_back(ck(8) + " mst64(rn_m,ea,(uint64_t)fist(c," + s0 + ",64,1));"); return; }
                if (reg == 2 || reg == 3) { out.push_back(ck(8) + " mstd(rn_m,ea," + s0 + ");"); return; }
                if (reg == 7) { out.push_back(ck(2) + " mst(rn_m,ea,fstsw_top(c," + top_expr() + "),2);"); return; }
            } else if (op == 0xdf) {
                if (reg == 0) { out.push_back(ck(2) + " " + sp + "=(int16_t)mld(rn_m,ea,2);"); return; }
                if (reg == 2 || reg == 3) { out.push_back(ck(2) + " mst(rn_m,ea,(uint32_t)fist(c," + s0 + ",16,0),2);"); return; }
                if (reg == 5) { out.push_back(ck(8) + " " + sp + "=(double)(int64_t)mld64(rn_m,ea);"); return; }
                if (reg == 7) { out.push_back(ck(8) + " mst64(rn_m,ea,(uint64_t)fist(c," + s0 + ",64,0));"); return; }
            }
            throw Unsupported(i->mnemonic);
        }

        std::string sk = fslot(d, rm);
        if (op == 0xd8) {
            out.push_back(emit_ar(sk));
            return;
        }
        if (op == 0xdc || op == 0xde) {
            if (op == 0xde && reg == 3 && rm == 1) {
                out.push_back("fcom(c," + s0 + "," + s1 + ");");
                return;
            }
            std::string ex;
            if (reg == 0) ex = "FADD(" + sk + "," + s0 + ")";
            else if (reg == 1) ex = "FMUL(" + sk + "," + s0 + ")";
            else if (reg == 4) ex = "FSUB(" + s0 + "," + sk + ")";
            else if (reg == 5) ex = "FSUB(" + sk + "," + s0 + ")";
            else if (reg == 6) ex = "FDIV(" + s0 + "," + sk + ")";
            else if (reg == 7) ex = "FDIV(" + sk + "," + s0 + ")";
            else throw Unsupported(i->mnemonic);
            if (op == 0xde && rm == 0) out.push_back("(void)(" + ex + ");");
            else out.push_back(sk + "=" + rnd(ex) + ";");
            return;
        }
        if (op == 0xd9) {
            if (reg == 0) { out.push_back(sp + "=" + sk + ";"); return; }
            if (reg == 1) { if (rm != 0) out.push_back("{ double v=" + s0 + "; " + s0 + "=" + sk + "; " + sk + "=v; }"); return; }
            switch (modrm) {
                case 0xd0: return; // fnop
                case 0xe0: out.push_back(s0 + "=-" + s0 + ";"); return;
                case 0xe1: out.push_back(s0 + "=fabs(" + s0 + ");"); return;
                case 0xe4: out.push_back("fcom(c," + s0 + ",0.0);"); return;
                case 0xe8: out.push_back(sp + "=1.0;"); return;
                case 0xe9: out.push_back(sp + "=3.32192809488736234787;"); return;
                case 0xea: out.push_back(sp + "=1.44269504088896340736;"); return;
                case 0xeb: out.push_back(sp + "=3.14159265358979323846;"); return;
                case 0xec: out.push_back(sp + "=0.30102999566398119521;"); return;
                case 0xed: out.push_back(sp + "=0.69314718055994530942;"); return;
                case 0xee: out.push_back(sp + "=0.0;"); return;
                case 0xf5: out.push_back(s0 + "=fprem_val(c," + s0 + "," + s1 + ",1);"); return;
                case 0xf8: out.push_back(s0 + "=fprem_val(c," + s0 + "," + s1 + ",0);"); return;
                case 0xfd: out.push_back(s0 + "=fscale_val(c," + s0 + "," + s1 + ");"); return;
                case 0xf0: out.push_back(s0 + "=" + rnd("fx1(c," + s0 + ",exp2(" + s0 + ")-1.0)") + ";"); return;
                case 0xf1: out.push_back(s1 + "=" + rnd("fx2(c," + s0 + "," + s1 + "," + s1 + "*log2(" + s0 + "))") + ";"); return;
                case 0xf2: out.push_back(s0 + "=" + rnd("fx1(c," + s0 + ",tan(" + s0 + "))") + "; " + sp + "=1.0; c->fsw&=~FC2;"); return;
                case 0xf3: out.push_back(s1 + "=" + rnd("fx2(c," + s1 + "," + s0 + ",atan2(" + s1 + "," + s0 + "))") + ";"); return;
                case 0xf9: out.push_back(s1 + "=" + rnd("fx2(c," + s0 + "," + s1 + "," + s1 + "*log2(" + s0 + "+1.0))") + ";"); return;
                case 0xfa: out.push_back(s0 + "=" + rnd("fx1(c," + s0 + ",FSQRT(" + s0 + "))") + ";"); return;
                case 0xfb: out.push_back("{ double v=" + s0 + "; " + s0 + "=" + rnd("fx1(c,v,sin(v))") + "; " + sp + "=fx1(c,v,cos(v)); c->fsw&=~FC2; }"); return;
                case 0xfc: out.push_back(s0 + "=" + rnd("fx1(c," + s0 + ",frnd(c," + s0 + "))") + ";"); return;
                case 0xfe: out.push_back(s0 + "=" + rnd("fx1(c," + s0 + ",sin(" + s0 + "))") + "; c->fsw&=~FC2;"); return;
                case 0xff: out.push_back(s0 + "=" + rnd("fx1(c," + s0 + ",cos(" + s0 + "))") + "; c->fsw&=~FC2;"); return;
                default: break;
            }
        }
        if (op == 0xdd) {
            if (reg == 2 || reg == 3) { if (rm != 0) out.push_back(sk + "=" + s0 + ";"); return; }
            if (reg == 4 || reg == 5) { out.push_back("fucom(c," + s0 + "," + sk + ");"); return; }
        }
        if (op == 0xda && modrm == 0xe9) { out.push_back("fucom(c," + s0 + "," + s1 + ");"); return; }
        if ((op == 0xda || op == 0xdb) && mod >= 3) {
            std::string cond;
            if (op == 0xda) {
                switch (reg) { case 0: cond = "cf"; break; case 1: cond = "zf"; break; case 2: cond = "(cf||zf)"; break; case 3: cond = "pf"; break; default: break; }
            } else {
                switch (reg) { case 0: cond = "!cf"; break; case 1: cond = "!zf"; break; case 2: cond = "(!cf&&!zf)"; break; case 3: cond = "!pf"; break; default: break; }
            }
            if (!cond.empty()) { out.push_back("if (" + cond + ") " + s0 + "=" + sk + ";"); return; }
        }
        if (op == 0xdb && modrm == 0xe2) {
            out.push_back("c->fsw&=~0x80ffu;");
            return;
        }
        if ((op == 0xdb || op == 0xdf) && (reg == 5 || reg == 6)) {
            out.push_back("{ double a=" + s0 + ", v=" + sk + "; if (a!=a||v!=v) zf=pf=cf=1; else { zf=a==v; cf=a<v; pf=0; } of=sf=0; }");
            return;
        }
        if (op == 0xdf && modrm == 0xe0) {
            out.push_back("eax=(eax&0xffff0000u)|fstsw_top(c," + top_expr() + ");");
            return;
        }
        throw Unsupported(i->mnemonic);
    }

    void emit_x87(const cs_insn *i) {
        if (x87_active()) {
            emit_x87_tracked(i, x87_plan->depth_at.at(cur_addr));
            return;
        }
        const cs_x86 &x = i->detail->x86;
        uint8_t op = x.opcode[0];
        uint8_t modrm = x.modrm;
        {   /* undocumented register forms (fstpnce = D9 D8+i, ...) run as their documented twins */
            const uint8_t raw[2] = {op, modrm};
            uint8_t canon[2];
            if (x87_alias_canonical(raw, 2, canon)) { op = canon[0]; modrm = canon[1]; }
        }
        uint8_t mod = modrm >> 6, reg = (modrm >> 3) & 7, rm = modrm & 7;
        std::string at = hex32(cur_addr);

        static const char *ar[8] = {
            "fset(c,0,FADD(*fr(c,0),v));", "fset(c,0,FMUL(*fr(c,0),v));",
            "fcom(c,*fr(c,0),v);", "fcom(c,*fr(c,0),v); fpop(c);",
            "fset(c,0,FSUB(*fr(c,0),v));", "fset(c,0,FSUB(v,*fr(c,0)));",
            "fset(c,0,FDIV(*fr(c,0),v));", "fset(c,0,FDIV(v,*fr(c,0)));"
        };

        if (mod != 3) {
            const x86_op_mem *mem = nullptr;
            for (uint8_t k = 0; k < x.op_count; ++k) {
                if (x.operands[k].type == X86_OP_MEM) { mem = &x.operands[k].mem; break; }
            }
            if (!mem) throw Unsupported(i->mnemonic);
            out.push_back("ea=" + ea_expr(*mem) + ";");
            auto ck = [&](int n) { return "CHK(ea," + std::to_string(n) + "," + at + ");"; };
            if (op == 0xd8 || op == 0xdc) {
                int n = (op == 0xd8) ? 4 : 8;
                out.push_back(ck(n) + " { double v=" + (n == 4 ? "mldfx" : "mlddx") + "(rn_m,ea); " + ar[reg] + " }");
                return;
            }
            if (op == 0xda || op == 0xde) {
                int n = (op == 0xda) ? 4 : 2;
                out.push_back(ck(n) + " { double v=(int" + std::to_string(8 * n) + "_t)mld(rn_m,ea," + std::to_string(n) + "); " + ar[reg] + " }");
                return;
            }
            if (op == 0xd9) {
                if (reg == 0) { out.push_back(ck(4) + " fpush(c,mldfx(rn_m,ea));"); return; }
                if (reg == 2) { out.push_back(ck(4) + " mstf(rn_m,ea,fst32(c,*fr(c,0)));"); return; }
                if (reg == 3) { out.push_back(ck(4) + " mstf(rn_m,ea,fst32(c,*fr(c,0))); fpop(c);"); return; }
                if (reg == 5) { out.push_back(ck(2) + " c->fcw=mld(rn_m,ea,2);"); return; }
                if (reg == 7) { out.push_back(ck(2) + " mst(rn_m,ea,c->fcw,2);"); return; }
            } else if (op == 0xdb) {
                if (reg == 0) { out.push_back(ck(4) + " fpush(c,(int32_t)mld(rn_m,ea,4));"); return; }
                if (reg == 1) { out.push_back(ck(4) + " mst(rn_m,ea,(uint32_t)fist(c,*fr(c,0),32,1),4); fpop(c);"); return; }
                if (reg == 2) { out.push_back(ck(4) + " mst(rn_m,ea,(uint32_t)fist(c,*fr(c,0),32,0),4);"); return; }
                if (reg == 3) { out.push_back(ck(4) + " mst(rn_m,ea,(uint32_t)fist(c,*fr(c,0),32,0),4); fpop(c);"); return; }
                if (reg == 5) { out.push_back(ck(10) + " fpush(c,mldext(rn_m,ea));"); return; }
                if (reg == 7) { out.push_back(ck(10) + " mstext(rn_m,ea,*fr(c,0)); fpop(c);"); return; }
            } else if (op == 0xdd) {
                if (reg == 0) { out.push_back(ck(8) + " fpush(c,mlddx(rn_m,ea));"); return; }
                if (reg == 1) { out.push_back(ck(8) + " mst64(rn_m,ea,(uint64_t)fist(c,*fr(c,0),64,1)); fpop(c);"); return; }
                if (reg == 2) { out.push_back(ck(8) + " mstd(rn_m,ea,*fr(c,0));"); return; }
                if (reg == 3) { out.push_back(ck(8) + " mstd(rn_m,ea,*fr(c,0)); fpop(c);"); return; }
                if (reg == 7) { out.push_back(ck(2) + " mst(rn_m,ea,fstsw(c),2);"); return; }
            } else if (op == 0xdf) {
                if (reg == 0) { out.push_back(ck(2) + " fpush(c,(int16_t)mld(rn_m,ea,2));"); return; }
                if (reg == 2) { out.push_back(ck(2) + " mst(rn_m,ea,(uint32_t)fist(c,*fr(c,0),16,0),2);"); return; }
                if (reg == 3) { out.push_back(ck(2) + " mst(rn_m,ea,(uint32_t)fist(c,*fr(c,0),16,0),2); fpop(c);"); return; }
                if (reg == 5) { out.push_back(ck(8) + " fpush(c,(double)(int64_t)mld64(rn_m,ea));"); return; }
                if (reg == 7) { out.push_back(ck(8) + " mst64(rn_m,ea,(uint64_t)fist(c,*fr(c,0),64,0)); fpop(c);"); return; }
            }
            throw Unsupported(i->mnemonic);
        }

        std::string ks = std::to_string(rm);
        if (op == 0xd8) {
            out.push_back("{ double v=*fr(c," + ks + "); " + ar[reg] + " }");
            return;
        }
        if (op == 0xdc || op == 0xde) {
            if (op == 0xde && reg == 3 && rm == 1) {
                out.push_back("fcom(c,*fr(c,0),*fr(c,1)); fpop(c); fpop(c);");
                return;
            }
            std::string ex;
            if (reg == 0) ex = "FADD(*fr(c," + ks + "),*fr(c,0))";
            else if (reg == 1) ex = "FMUL(*fr(c," + ks + "),*fr(c,0))";
            else if (reg == 4) ex = "FSUB(*fr(c,0),*fr(c," + ks + "))";
            else if (reg == 5) ex = "FSUB(*fr(c," + ks + "),*fr(c,0))";
            else if (reg == 6) ex = "FDIV(*fr(c,0),*fr(c," + ks + "))";
            else if (reg == 7) ex = "FDIV(*fr(c," + ks + "),*fr(c,0))";
            else throw Unsupported(i->mnemonic);
            out.push_back("fset(c," + ks + "," + ex + ");" + (op == 0xde ? " fpop(c);" : ""));
            return;
        }
        if (op == 0xd9) {
            if (reg == 0) { out.push_back("{ double v=*fr(c," + ks + "); fpush(c,v); }"); return; }
            if (reg == 1) { out.push_back("{ double v=*fr(c,0); *fr(c,0)=*fr(c," + ks + "); *fr(c," + ks + ")=v; }"); return; }
            switch (modrm) {
                case 0xd0: return; // fnop
                case 0xe0: out.push_back("*fr(c,0)=-*fr(c,0);"); return;
                case 0xe1: out.push_back("*fr(c,0)=fabs(*fr(c,0));"); return;
                case 0xe4: out.push_back("fcom(c,*fr(c,0),0.0);"); return;
                case 0xe8: out.push_back("fpush(c,1.0);"); return;
                case 0xe9: out.push_back("fpush(c,3.32192809488736234787);"); return;
                case 0xea: out.push_back("fpush(c,1.44269504088896340736);"); return;
                case 0xeb: out.push_back("fpush(c,3.14159265358979323846);"); return;
                case 0xec: out.push_back("fpush(c,0.30102999566398119521);"); return;
                case 0xed: out.push_back("fpush(c,0.69314718055994530942);"); return;
                case 0xee: out.push_back("fpush(c,0.0);"); return;
                case 0xe5: out.push_back("fxam_op(c);"); return;
                case 0xf5: out.push_back("fprem_op(c, 1);"); return;
                case 0xf8: out.push_back("fprem_op(c, 0);"); return;
                case 0xfd: out.push_back("fscale_op(c);"); return;
                case 0xf0: out.push_back("fset(c,0,fx1(c,*fr(c,0),exp2(*fr(c,0))-1.0));"); return;
                case 0xf1: out.push_back("fset(c,1,fx2(c,*fr(c,0),*fr(c,1),*fr(c,1)*log2(*fr(c,0)))); fpop(c);"); return;
                case 0xf2: out.push_back("fset(c,0,fx1(c,*fr(c,0),tan(*fr(c,0)))); fpush(c,1.0); c->fsw&=~FC2;"); return;
                case 0xf3: out.push_back("fset(c,1,fx2(c,*fr(c,1),*fr(c,0),atan2(*fr(c,1),*fr(c,0)))); fpop(c);"); return;
                case 0xf9: out.push_back("fset(c,1,fx2(c,*fr(c,0),*fr(c,1),*fr(c,1)*log2(*fr(c,0)+1.0))); fpop(c);"); return;
                case 0xfa: out.push_back("fset(c,0,fx1(c,*fr(c,0),FSQRT(*fr(c,0))));"); return;
                case 0xfb: out.push_back("{ double v=*fr(c,0); fset(c,0,fx1(c,v,sin(v))); fpush(c,fx1(c,v,cos(v))); c->fsw&=~FC2; }"); return;
                case 0xfc: out.push_back("fset(c,0,fx1(c,*fr(c,0),frnd(c,*fr(c,0))));"); return;
                case 0xfe: out.push_back("fset(c,0,fx1(c,*fr(c,0),sin(*fr(c,0)))); c->fsw&=~FC2;"); return;
                case 0xff: out.push_back("fset(c,0,fx1(c,*fr(c,0),cos(*fr(c,0)))); c->fsw&=~FC2;"); return;
                default: break;
            }
        }
        if (op == 0xdd) {
            if (reg == 0) { out.push_back("ffree(c," + ks + ");"); return; }
            if (reg == 2) { out.push_back("*fr(c," + ks + ")=*fr(c,0);"); return; }
            if (reg == 3) { out.push_back("*fr(c," + ks + ")=*fr(c,0); fpop(c);"); return; }
            if (reg == 4) { out.push_back("fucom(c,*fr(c,0),*fr(c," + ks + "));"); return; }
            if (reg == 5) { out.push_back("fucom(c,*fr(c,0),*fr(c," + ks + ")); fpop(c);"); return; }
        }
        if (op == 0xda && modrm == 0xe9) { out.push_back("fucom(c,*fr(c,0),*fr(c,1)); fpop(c); fpop(c);"); return; }
        if ((op == 0xda || op == 0xdb) && mod >= 3) {
            std::string cond;
            if (op == 0xda) {
                switch (reg) { case 0: cond = "cf"; break; case 1: cond = "zf"; break; case 2: cond = "(cf||zf)"; break; case 3: cond = "pf"; break; default: break; }
            } else {
                switch (reg) { case 0: cond = "!cf"; break; case 1: cond = "!zf"; break; case 2: cond = "(!cf&&!zf)"; break; case 3: cond = "!pf"; break; default: break; }
            }
            if (!cond.empty()) { out.push_back("if (" + cond + ") *fr(c,0)=*fr(c," + ks + ");"); return; }
        }
        if (op == 0xdb && (modrm == 0xe2 || modrm == 0xe3)) {
            out.push_back(modrm == 0xe2 ? "c->fsw&=~0x80ffu;" : "finit(c);");
            return;
        }
        if ((op == 0xdb || op == 0xdf) && (reg == 5 || reg == 6)) {
            out.push_back("{ double a=*fr(c,0), v=*fr(c," + ks + "); if (a!=a||v!=v) zf=pf=cf=1; else { zf=a==v; cf=a<v; pf=0; } of=sf=0; }" +
                          std::string(op == 0xdf ? " fpop(c);" : ""));
            return;
        }
        if (op == 0xdf && modrm == 0xe0) {
            out.push_back("eax=(eax&0xffff0000u)|fstsw(c);");
            return;
        }
        throw Unsupported(i->mnemonic);
    }

    /* MMX: MM0-7 live in c->mm[] (runtime/rt.h has the packed helpers and the x87
     * aliasing rules). Returns false for instructions without an MM register. */
    static int mm_index(x86_reg r) {
        return r >= X86_REG_MM0 && r <= X86_REG_MM7 ? static_cast<int>(r - X86_REG_MM0) : -1;
    }
    /* A 64-bit (or, for a 4-byte memory operand, zero-extended 32-bit) MMX source. */
    std::string mmx_src(const cs_x86_op &op) {
        if (op.type == X86_OP_REG && mm_index(op.reg) >= 0) return "c->mm[" + std::to_string(mm_index(op.reg)) + "]";
        if (op.type == X86_OP_IMM) return "(uint64_t)(" + read_op(op, 1) + "&0xffu)";
        if (op.type == X86_OP_MEM && (op.size == 8 || op.size == 4)) {
            out.push_back("ea=" + ea_expr(op.mem) + "; CHK(ea," + std::to_string(op.size) + "," + hex32(cur_addr) + ");");
            return op.size == 8 ? std::string("mld64(rn_m,ea)") : std::string("(uint64_t)mld(rn_m,ea,4)");
        }
        throw Unsupported("mmx operand");
    }
    bool emit_mmx(const cs_insn *i) {
        const cs_x86 &x = i->detail->x86;
        unsigned id = i->id;
        if (id == X86_INS_EMMS) { out.push_back("mmx_emms(c);"); return true; }
        bool any = false;
        for (int k = 0; k < x.op_count; ++k)
            if (x.operands[k].type == X86_OP_REG && mm_index(x.operands[k].reg) >= 0) any = true;
        if (!any) return false;
        const cs_x86_op &d = x.operands[0];
        const int dm = d.type == X86_OP_REG ? mm_index(d.reg) : -1;
        const std::string at = hex32(cur_addr);

        if (id == X86_INS_MOVD) {
            if (dm >= 0) {                                         /* movd mm, r32/m32 */
                const cs_x86_op &s = x.operands[1];
                std::string v = s.type == X86_OP_REG ? "(uint64_t)" + read_op(s) : mmx_src(s);
                out.push_back("mmx_set(c," + std::to_string(dm) + "," + v + ");");
            } else {                                               /* movd r32/m32, mm */
                out.push_back("mmx_enter(c); " + write_op(d, "(uint32_t)c->mm[" + std::to_string(mm_index(x.operands[1].reg)) + "]"));
            }
            return true;
        }
        if (id == X86_INS_MOVQ) {
            if (dm >= 0) {
                out.push_back("mmx_set(c," + std::to_string(dm) + "," + mmx_src(x.operands[1]) + ");");
            } else if (d.type == X86_OP_MEM) {
                out.push_back("ea=" + ea_expr(d.mem) + "; CHK(ea,8," + at + "); mmx_enter(c); mst64(rn_m,ea,c->mm[" +
                              std::to_string(mm_index(x.operands[1].reg)) + "]);");
            } else {
                throw Unsupported("movq form");
            }
            return true;
        }

        static const std::map<unsigned, const char *> binop = {
            {X86_INS_PADDB, "mx_paddb"}, {X86_INS_PADDW, "mx_paddw"}, {X86_INS_PADDD, "mx_paddd"}, {X86_INS_PADDQ, "mx_paddq"},
            {X86_INS_PSUBB, "mx_psubb"}, {X86_INS_PSUBW, "mx_psubw"}, {X86_INS_PSUBD, "mx_psubd"}, {X86_INS_PSUBQ, "mx_psubq"},
            {X86_INS_PADDSB, "mx_paddsb"}, {X86_INS_PADDSW, "mx_paddsw"}, {X86_INS_PADDUSB, "mx_paddusb"}, {X86_INS_PADDUSW, "mx_paddusw"},
            {X86_INS_PSUBSB, "mx_psubsb"}, {X86_INS_PSUBSW, "mx_psubsw"}, {X86_INS_PSUBUSB, "mx_psubusb"}, {X86_INS_PSUBUSW, "mx_psubusw"},
            {X86_INS_PCMPEQB, "mx_pcmpeqb"}, {X86_INS_PCMPEQW, "mx_pcmpeqw"}, {X86_INS_PCMPEQD, "mx_pcmpeqd"},
            {X86_INS_PCMPGTB, "mx_pcmpgtb"}, {X86_INS_PCMPGTW, "mx_pcmpgtw"}, {X86_INS_PCMPGTD, "mx_pcmpgtd"},
            {X86_INS_PMULLW, "mx_pmullw"}, {X86_INS_PMULHW, "mx_pmulhw"}, {X86_INS_PMADDWD, "mx_pmaddwd"},
            {X86_INS_PAND, "mx_pand"}, {X86_INS_PANDN, "mx_pandn"}, {X86_INS_POR, "mx_por"}, {X86_INS_PXOR, "mx_pxor"},
            {X86_INS_PSLLW, "mx_psllw"}, {X86_INS_PSLLD, "mx_pslld"}, {X86_INS_PSLLQ, "mx_psllq"},
            {X86_INS_PSRLW, "mx_psrlw"}, {X86_INS_PSRLD, "mx_psrld"}, {X86_INS_PSRLQ, "mx_psrlq"},
            {X86_INS_PSRAW, "mx_psraw"}, {X86_INS_PSRAD, "mx_psrad"},
            {X86_INS_PUNPCKLBW, "mx_punpcklbw"}, {X86_INS_PUNPCKLWD, "mx_punpcklwd"}, {X86_INS_PUNPCKLDQ, "mx_punpckldq"},
            {X86_INS_PUNPCKHBW, "mx_punpckhbw"}, {X86_INS_PUNPCKHWD, "mx_punpckhwd"}, {X86_INS_PUNPCKHDQ, "mx_punpckhdq"},
            {X86_INS_PACKSSWB, "mx_packsswb"}, {X86_INS_PACKSSDW, "mx_packssdw"}, {X86_INS_PACKUSWB, "mx_packuswb"},
        };
        auto it = binop.find(id);
        if (it == binop.end() || dm < 0 || x.op_count != 2) throw Unsupported(i->mnemonic);
        const std::string src = mmx_src(x.operands[1]);
        out.push_back("mmx_set(c," + std::to_string(dm) + "," + it->second + "(c->mm[" + std::to_string(dm) + "]," + src + "));");
        return true;
    }

    void emit_insn(const cs_insn *i) {
        cur_addr = static_cast<uint32_t>(i->address);
        cur_insn = i;
        const cs_x86 &x = i->detail->x86;
        uint8_t op0 = x.opcode[0];
        if (op0 >= 0xd8 && op0 <= 0xdf) {
            emit_x87(i);
            return;
        }

        unsigned id = i->id;
        if (id == X86_INS_NOP || id == X86_INS_ENDBR32 || id == X86_INS_PAUSE || id == X86_INS_WAIT) return;
        if (emit_mmx(i)) return;

        int sz = x.op_count ? x.operands[0].size : 4;
        std::string M = mask_hex(sz), S = sign_hex(sz), at = hex32(cur_addr);

        // String instructions (rep/repe/repne movs/stos/lods/cmps/scas)
        if ((id == X86_INS_MOVSB || id == X86_INS_MOVSW || id == X86_INS_MOVSD ||
             id == X86_INS_STOSB || id == X86_INS_STOSW || id == X86_INS_STOSD ||
             id == X86_INS_LODSB || id == X86_INS_LODSW || id == X86_INS_LODSD ||
             id == X86_INS_CMPSB || id == X86_INS_CMPSW || id == X86_INS_CMPSD ||
             id == X86_INS_SCASB || id == X86_INS_SCASW || id == X86_INS_SCASD) &&
            (op0 == 0xa4 || op0 == 0xa5 || op0 == 0xa6 || op0 == 0xa7 ||
             op0 == 0xaa || op0 == 0xab || op0 == 0xac || op0 == 0xad || op0 == 0xae || op0 == 0xaf)) {
            int n = (op0 & 1) == 0 ? 1 : (x.prefix[2] == 0x66 ? 2 : 4);
            std::string d = "(df?-" + std::to_string(n) + ":" + std::to_string(n) + ")";
            std::string acc = n == 1 ? "(eax&0xffu)" : (n == 2 ? "(eax&0xffffu)" : "eax");
            std::string step;
            bool is_movs = (op0 == 0xa4 || op0 == 0xa5);
            bool is_stos = (op0 == 0xaa || op0 == 0xab);
            bool is_lods = (op0 == 0xac || op0 == 0xad);
            bool is_cmps = (op0 == 0xa6 || op0 == 0xa7);
            if (is_movs) {
                step = "CHK(esi," + std::to_string(n) + "," + at + "); CHK(edi," + std::to_string(n) + "," + at +
                       "); mst(rn_m,edi,mld(rn_m,esi," + std::to_string(n) + ")," + std::to_string(n) + "); esi+=" + d + "; edi+=" + d + ";";
            } else if (is_stos) {
                step = "CHK(edi," + std::to_string(n) + "," + at + "); mst(rn_m,edi," + acc + "," + std::to_string(n) + "); edi+=" + d + ";";
            } else if (is_lods) {
                step = "CHK(esi," + std::to_string(n) + "," + at + "); t1=mld(rn_m,esi," + std::to_string(n) + "); " +
                       (n == 4 ? "eax=t1;" : (n == 2 ? "eax=(eax&0xffff0000u)|t1;" : "eax=(eax&0xffffff00u)|t1;")) + " esi+=" + d + ";";
            } else if (is_cmps) {
                step = "CHK(esi," + std::to_string(n) + "," + at + "); CHK(edi," + std::to_string(n) + "," + at +
                       "); t1=mld(rn_m,esi," + std::to_string(n) + "); t2=mld(rn_m,edi," + std::to_string(n) + "); esi+=" + d + "; edi+=" + d + "; " + arith_expr(X86_INS_CMP, n);
            } else {
                step = "CHK(edi," + std::to_string(n) + "," + at + "); t1=" + acc + "; t2=mld(rn_m,edi," + std::to_string(n) +
                       "); edi+=" + d + "; " + arith_expr(X86_INS_CMP, n);
            }
            uint8_t rep = x.prefix[0];
            if (!rep) {
                /* Capstone drops a repne (0xf2) prefix on string instructions it considers
                 * redundant, so recover F2/F3 from the raw encoding. */
                for (int k = 0; k + 1 < i->size; ++k) {
                    if (i->bytes[k] == 0xf2 || i->bytes[k] == 0xf3) { rep = i->bytes[k]; break; }
                }
            }
            if (!rep) {
                out.push_back(step);
            } else if (is_movs || is_stos || is_lods) {
                if (is_movs && n == 4) {
                    out.push_back("if (RN_BULK && !df && ecx && ecx<=rn_sz/4 && (uint32_t)(esi-LOW)<=rn_sz-ecx*4 && (uint32_t)(edi-LOW)<=rn_sz-ecx*4 "
                                  "&& (edi+ecx*4<=esi || esi+ecx*4<=edi)) { memcpy(rn_m+edi,rn_m+esi,ecx*4); esi+=ecx*4; edi+=ecx*4; ecx=0; }");
                }
                out.push_back("while (ecx) { " + step + " ecx--; }");
            } else {
                out.push_back("while (ecx) { " + step + " ecx--; " + (rep == 0xf3 ? "if (!zf) break;" : "if (zf) break;") + " }");
            }
            return;
        }

        switch (id) {
            case X86_INS_XLATB: {
                out.push_back("CHK(ebx+(eax&0xffu),1," + at + "); eax=(eax&0xffffff00u)|mld(rn_m,ebx+(eax&0xffu),1);");
                return;
            }
            case X86_INS_MOV: case X86_INS_MOVZX: {
                std::string v = read_op(x.operands[1], sz);
                out.push_back(write_op(x.operands[0], v));
                return;
            }
            case X86_INS_MOVSX: {
                int s2 = x.operands[1].size;
                std::string v = read_op(x.operands[1]);
                out.push_back(write_op(x.operands[0], "(uint32_t)(int32_t)(int" + std::to_string(8 * s2) + "_t)(" + v + ")"));
                return;
            }
            case X86_INS_LEA:
                out.push_back(write_op(x.operands[0], ea_expr(x.operands[1].mem)));
                return;
            case X86_INS_CMPXCHG: {
                std::string a = read_op(x.operands[0]);
                out.push_back("t1=(eax&" + M + "); t2=" + a + "; " + arith_expr(X86_INS_CMP, sz));
                std::string b = read_op(x.operands[1]);
                out.push_back("if (zf) { t1=" + b + "; " + write_op(x.operands[0], "t1", x.operands[0].type == X86_OP_MEM) + " } else { eax=(eax&~" + M + ")|(t2&" + M + "); }");
                return;
            }
            case X86_INS_XADD: {
                std::string b = read_op(x.operands[1]);
                out.push_back("t2=" + b + ";");
                std::string a = read_op(x.operands[0]);
                out.push_back("t1=" + a + "; " + arith_expr(X86_INS_ADD, sz));
                out.push_back(write_op(x.operands[0], "res", x.operands[0].type == X86_OP_MEM));
                out.push_back(write_op(x.operands[1], "t1"));
                return;
            }
            case X86_INS_XCHG: {
                std::string a = read_op(x.operands[0]);
                out.push_back("t1=" + a + ";");
                std::string b = read_op(x.operands[1]);
                out.push_back("t2=" + b + ";");
                out.push_back(write_op(x.operands[0], "t2"));
                out.push_back(write_op(x.operands[1], "t1"));
                return;
            }
            case X86_INS_BSWAP: {
                std::string a = read_op(x.operands[0]);
                out.push_back("t1=" + a + "; " + write_op(x.operands[0], "__builtin_bswap32(t1)"));
                return;
            }
            case X86_INS_CVTTSD2SI:
                if (x.operands[1].type == X86_OP_MEM) {
                    out.push_back("ea=" + ea_expr(x.operands[1].mem) + "; CHK(ea,8," + at + "); " +
                                  write_op(x.operands[0], "(uint32_t)(int32_t)mldd(rn_m,ea)"));
                    return;
                }
                throw Unsupported("cvttsd2si reg");
            case X86_INS_CVTTSS2SI:
                if (x.operands[1].type == X86_OP_MEM) {
                    out.push_back("ea=" + ea_expr(x.operands[1].mem) + "; CHK(ea,4," + at + "); " +
                                  write_op(x.operands[0], "(uint32_t)(int32_t)mldf(rn_m,ea)"));
                    return;
                }
                throw Unsupported("cvttss2si reg");
            case X86_INS_CBW:  out.push_back("eax=(eax&0xffff0000u)|((uint16_t)(int16_t)(int8_t)eax);"); return;
            case X86_INS_AAM: { // AH = AL / imm8, AL = AL % imm8; SF/ZF/PF from AL (CF/OF/AF cleared, as Intel CPUs do)
                std::string b = hex32(i->bytes[1]);
                out.push_back(std::string("t1=eax&0xffu; ") + (i->bytes[1] ? "" : "TRAP(" + at + ",\"divide error\"); ") +
                              "eax=(eax&0xffff0000u)|((t1/" + b + ")<<8)|(t1%" + b + "); res=eax&0xffu; cf=of=af=0; " + zsp(1));
                return;
            }
            case X86_INS_AAD: { // AL = (AL + AH * imm8) & 0xff, AH = 0; SF/ZF/PF from AL
                std::string b = hex32(i->bytes[1]);
                out.push_back("t1=((eax&0xffu)+((eax>>8)&0xffu)*" + b + ")&0xffu; eax=(eax&0xffff0000u)|t1; res=t1; cf=of=af=0; " + zsp(1));
                return;
            }
            case X86_INS_CWDE: out.push_back("eax=(uint32_t)(int32_t)(int16_t)eax;"); return;
            case X86_INS_CWD:  out.push_back("edx=(edx&0xffff0000u)|((eax&0x8000u)?0xffffu:0u);"); return;
            case X86_INS_CDQ:  out.push_back("edx=(eax&0x80000000u)?0xffffffffu:0u;"); return;

            case X86_INS_ADD: case X86_INS_ADC: case X86_INS_SUB: case X86_INS_SBB:
            case X86_INS_AND: case X86_INS_OR:  case X86_INS_XOR: case X86_INS_CMP: case X86_INS_TEST: {
                std::string b = read_op(x.operands[1], sz);
                out.push_back("t2=" + b + ";");
                std::string a = read_op(x.operands[0]);
                out.push_back("t1=" + a + "; " + arith_expr(id, sz));
                if (id != X86_INS_CMP && id != X86_INS_TEST) {
                    out.push_back(write_op(x.operands[0], "res", x.operands[0].type == X86_OP_MEM));
                }
                return;
            }
            case X86_INS_INC: case X86_INS_DEC: case X86_INS_NEG: case X86_INS_NOT: {
                std::string a = read_op(x.operands[0]);
                out.push_back("t1=" + a + ";");
                if (id == X86_INS_INC) out.push_back("res=(t1+1)&" + M + "; of=res==" + S + "; af=((t1^res)>>4)&1; " + zsp(sz));
                else if (id == X86_INS_DEC) out.push_back("res=(t1-1)&" + M + "; of=t1==" + S + "; af=((t1^res)>>4)&1; " + zsp(sz));
                else if (id == X86_INS_NEG) out.push_back("res=(0u-t1)&" + M + "; cf=t1!=0; of=t1==" + S + "; af=((t1^res)>>4)&1; " + zsp(sz));
                else out.push_back("res=(~t1)&" + M + ";");
                out.push_back(write_op(x.operands[0], "res", x.operands[0].type == X86_OP_MEM));
                return;
            }
            case X86_INS_SHL: case X86_INS_SAL: case X86_INS_SHR: case X86_INS_SAR:
            case X86_INS_ROL: case X86_INS_ROR: case X86_INS_RCL: case X86_INS_RCR: {
                std::string cnt = x.op_count > 1 ? read_op(x.operands[1]) : "1u";
                out.push_back("n=(" + cnt + ")&31u;");
                std::string a = read_op(x.operands[0]);
                int bits = 8 * sz;
                std::string bs = std::to_string(bits);
                out.push_back("t1=" + a + "; if (n) {");
                if (id == X86_INS_SHL || id == X86_INS_SAL) {
                    out.push_back("res=(uint32_t)(((uint64_t)t1<<n)&" + M + "); cf=n<=" + bs + "?(int)((((uint64_t)t1)>>(" + bs + "-n))&1):0; of=((res&" + S + ")!=0)^cf; af=0; " + zsp(sz));
                } else if (id == X86_INS_SHR) {
                    out.push_back("res=(uint32_t)((uint64_t)t1>>n); cf=(int)(((uint64_t)t1>>(n-1))&1); of=(t1&" + S + ")!=0; af=0; " + zsp(sz));
                } else if (id == X86_INS_SAR) {
                    out.push_back("res=(uint32_t)(((int64_t)(int" + bs + "_t)t1)>>n)&" + M + "; cf=(int)((((int64_t)(int" + bs + "_t)t1)>>(n-1))&1); of=0; af=0; " + zsp(sz));
                } else if (id == X86_INS_ROL) {
                    out.push_back("k=n%" + bs + "; res=k?((t1<<k)|(t1>>(" + bs + "-k)))&" + M + ":t1; cf=res&1; of=((res&" + S + ")!=0)^cf;");
                } else if (id == X86_INS_ROR) {
                    out.push_back("k=n%" + bs + "; res=k?((t1>>k)|(t1<<(" + bs + "-k)))&" + M + ":t1; cf=(res&" + S + ")!=0; of=((res^(res<<1))&" + S + ")!=0;");
                } else if (id == X86_INS_RCL) {
                    out.push_back("res=t1; for (k=n%" + std::to_string(bits + 1) + "; k; k--) { uint32_t hi=(res&" + S + ")!=0; res=((res<<1)|cf)&" + M + "; cf=hi; } of=((res&" + S + ")!=0)^cf;");
                } else {
                    out.push_back("of=((t1&" + S + ")!=0)^cf; res=t1; for (k=n%" + std::to_string(bits + 1) + "; k; k--) { uint32_t lo=res&1; res=(res>>1)|(cf?" + S + ":0); cf=lo; }");
                }
                out.push_back(write_op(x.operands[0], "res", x.operands[0].type == X86_OP_MEM));
                out.push_back("}");
                return;
            }
            case X86_INS_SHLD: case X86_INS_SHRD: {
                if (sz != 4) throw Unsupported("shld/shrd16");
                out.push_back("n=(" + read_op(x.operands[2]) + ")&31u; t2=" + read_op(x.operands[1]) + ";");
                std::string a = read_op(x.operands[0]);
                out.push_back("t1=" + a + "; if (n) {");
                if (id == X86_INS_SHLD) out.push_back("res=(t1<<n)|(t2>>(32-n)); cf=(t1>>(32-n))&1; of=((res^t1)&0x80000000u)!=0; " + zsp(4));
                else out.push_back("res=(t1>>n)|(t2<<(32-n)); cf=(t1>>(n-1))&1; of=((res^t1)&0x80000000u)!=0; " + zsp(4));
                out.push_back(write_op(x.operands[0], "res", x.operands[0].type == X86_OP_MEM));
                out.push_back("}");
                return;
            }
            case X86_INS_IMUL:
                if (x.op_count >= 2) {
                    std::string b = (x.op_count == 3) ? read_op(x.operands[2], sz) : read_op(x.operands[1]);
                    out.push_back("t2=" + b + ";");
                    std::string a = (x.op_count == 3) ? read_op(x.operands[1]) : read_op(x.operands[0]);
                    std::string bs = std::to_string(8 * sz);
                    out.push_back("w=(int64_t)(int" + bs + "_t)(" + a + ")*(int64_t)(int" + bs + "_t)t2; cf=of=(w!=(int64_t)(int" + bs + "_t)w);");
                    out.push_back(write_op(x.operands[0], "(uint32_t)w"));
                    return;
                }
                [[fallthrough]];
            case X86_INS_MUL: case X86_INS_DIV: case X86_INS_IDIV: {
                out.push_back("t1=" + read_op(x.operands[0]) + ";");
                if (sz == 4) {
                    if (id == X86_INS_MUL) out.push_back("u=(uint64_t)eax*t1; eax=(uint32_t)u; edx=(uint32_t)(u>>32); cf=of=edx!=0;");
                    else if (id == X86_INS_IMUL) out.push_back("w=(int64_t)(int32_t)eax*(int32_t)t1; eax=(uint32_t)w; edx=(uint32_t)((uint64_t)w>>32); cf=of=(w!=(int64_t)(int32_t)w);");
                    else if (id == X86_INS_DIV) out.push_back("u=((uint64_t)edx<<32)|eax; if (!t1 || u/t1>0xffffffffu) TRAP(" + at + ",\"divide error\"); eax=(uint32_t)(u/t1); edx=(uint32_t)(u%t1);");
                    else out.push_back("w=(int64_t)(((uint64_t)edx<<32)|eax); if (!t1 || (w==INT64_MIN && (int32_t)t1==-1)) TRAP(" + at + ",\"divide error\"); { int64_t q=w/(int32_t)t1; if (q!=(int32_t)q) TRAP(" + at + ",\"divide error\"); eax=(uint32_t)q; edx=(uint32_t)(w%(int32_t)t1); }");
                } else if (sz == 2) {
                    if (id == X86_INS_MUL) out.push_back("u=(eax&0xffffu)*(uint64_t)t1; eax=(eax&0xffff0000u)|(uint32_t)(u&0xffff); edx=(edx&0xffff0000u)|(uint32_t)((u>>16)&0xffff); cf=of=(u>>16)!=0;");
                    else if (id == X86_INS_IMUL) out.push_back("w=(int64_t)(int16_t)eax*(int16_t)t1; eax=(eax&0xffff0000u)|(uint32_t)(w&0xffff); edx=(edx&0xffff0000u)|(uint32_t)((w>>16)&0xffff); cf=of=(w!=(int16_t)w);");
                    else if (id == X86_INS_DIV) out.push_back("u=((edx&0xffffu)<<16)|(eax&0xffffu); if (!t1 || u/t1>0xffffu) TRAP(" + at + ",\"divide error\"); eax=(eax&0xffff0000u)|(uint32_t)(u/t1); edx=(edx&0xffff0000u)|(uint32_t)(u%t1);");
                    else out.push_back("w=(int32_t)(((edx&0xffffu)<<16)|(eax&0xffffu)); if (!t1) TRAP(" + at + ",\"divide error\"); { int64_t q=w/(int16_t)t1; if (q!=(int16_t)q) TRAP(" + at + ",\"divide error\"); eax=(eax&0xffff0000u)|(uint32_t)(q&0xffff); edx=(edx&0xffff0000u)|(uint32_t)((w%(int16_t)t1)&0xffff); }");
                } else {
                    if (id == X86_INS_MUL) out.push_back("u=(eax&0xffu)*t1; eax=(eax&0xffff0000u)|(uint32_t)(u&0xffff); cf=of=(u>>8)!=0;");
                    else if (id == X86_INS_IMUL) out.push_back("w=(int8_t)eax*(int8_t)t1; eax=(eax&0xffff0000u)|(uint32_t)(w&0xffff); cf=of=(w!=(int8_t)w);");
                    else if (id == X86_INS_DIV) out.push_back("u=eax&0xffffu; if (!t1 || u/t1>0xffu) TRAP(" + at + ",\"divide error\"); eax=(eax&0xffff0000u)|(uint32_t)((u%t1)<<8)|(uint32_t)(u/t1);");
                    else out.push_back("w=(int16_t)eax; if (!t1) TRAP(" + at + ",\"divide error\"); { int64_t q=w/(int8_t)t1; if (q!=(int8_t)q) TRAP(" + at + ",\"divide error\"); eax=(eax&0xffff0000u)|(uint32_t)(((w%(int8_t)t1)&0xff)<<8)|(uint32_t)(q&0xff); }");
                }
                return;
            }
            case X86_INS_PUSH: {
                // Immediates and segment registers push a dword unless operand-size prefixed.
                bool dword_default = x.operands[0].type == X86_OP_IMM ||
                                     (x.operands[0].type == X86_OP_REG && seg_selector(x.operands[0].reg) >= 0);
                int n = dword_default ? (x.prefix[2] == 0x66 ? 2 : 4) : x.operands[0].size;
                std::string v = read_op(x.operands[0], n);
                out.push_back("t1=" + v + "; CHK(esp-" + std::to_string(n) + "," + std::to_string(n) + "," + at + "); esp-=" + std::to_string(n) + "; mst(rn_m,esp,t1," + std::to_string(n) + ");");
                return;
            }
            case X86_INS_POP: {
                int n = x.operands[0].size;
                if (x.operands[0].type == X86_OP_REG && seg_selector(x.operands[0].reg) >= 0) n = x.prefix[2] == 0x66 ? 2 : 4;
                out.push_back("CHK(esp," + std::to_string(n) + "," + at + "); t1=mld(rn_m,esp," + std::to_string(n) + "); esp+=" + std::to_string(n) + "; " + write_op(x.operands[0], "t1"));
                return;
            }
            case X86_INS_PUSHAL:
                out.push_back("t1=esp; CHK(esp-32,32," + at + "); mst(rn_m,esp-4,eax,4); mst(rn_m,esp-8,ecx,4); mst(rn_m,esp-12,edx,4); mst(rn_m,esp-16,ebx,4); mst(rn_m,esp-20,t1,4); mst(rn_m,esp-24,ebp,4); mst(rn_m,esp-28,esi,4); mst(rn_m,esp-32,edi,4); esp-=32;");
                return;
            case X86_INS_PUSHAW:
                out.push_back("t1=esp; CHK(esp-16,16," + at + "); mst(rn_m,esp-2,eax,2); mst(rn_m,esp-4,ecx,2); mst(rn_m,esp-6,edx,2); mst(rn_m,esp-8,ebx,2); mst(rn_m,esp-10,t1,2); mst(rn_m,esp-12,ebp,2); mst(rn_m,esp-14,esi,2); mst(rn_m,esp-16,edi,2); esp-=16;");
                return;
            case X86_INS_POPAL:
                out.push_back("CHK(esp,32," + at + "); edi=mld(rn_m,esp,4); esi=mld(rn_m,esp+4,4); ebp=mld(rn_m,esp+8,4); ebx=mld(rn_m,esp+16,4); edx=mld(rn_m,esp+20,4); ecx=mld(rn_m,esp+24,4); eax=mld(rn_m,esp+28,4); esp+=32;");
                return;
            case X86_INS_POPAW:
                out.push_back("CHK(esp,16," + at + "); t1=mld(rn_m,esp,2); edi=(edi&0xffff0000u)|t1; t1=mld(rn_m,esp+2,2); esi=(esi&0xffff0000u)|t1; t1=mld(rn_m,esp+4,2); ebp=(ebp&0xffff0000u)|t1; t1=mld(rn_m,esp+8,2); ebx=(ebx&0xffff0000u)|t1; t1=mld(rn_m,esp+10,2); edx=(edx&0xffff0000u)|t1; t1=mld(rn_m,esp+12,2); ecx=(ecx&0xffff0000u)|t1; t1=mld(rn_m,esp+14,2); eax=(eax&0xffff0000u)|t1; esp+=16;");
                return;
            case X86_INS_LEAVE:
                out.push_back("esp=ebp; CHK(esp,4," + at + "); ebp=mld(rn_m,esp,4); esp+=4;");
                return;
            case X86_INS_ENTER: {
                if (sz != 4) throw Unsupported("enter16");
                uint32_t alloc = x.operands[0].type == X86_OP_IMM
                    ? (static_cast<uint32_t>(x.operands[0].imm) & 0xffffu) : 0;
                uint32_t level = x.op_count > 1 && x.operands[1].type == X86_OP_IMM
                    ? (static_cast<uint32_t>(x.operands[1].imm) & 0x1fu) : 0;
                out.push_back("CHK(esp-4,4," + at + "); esp-=4; mst(rn_m,esp,ebp,4); t1=esp;");
                for (uint32_t l = 1; l < level; ++l)
                    out.push_back("ebp-=4; CHK(ebp,4," + at + "); t2=mld(rn_m,ebp,4); CHK(esp-4,4," + at + "); esp-=4; mst(rn_m,esp,t2,4);");
                if (level > 0)
                    out.push_back("CHK(esp-4,4," + at + "); esp-=4; mst(rn_m,esp,t1,4);");
                out.push_back("ebp=t1; esp-=" + std::to_string(alloc) + ";");
                return;
            }
            case X86_INS_PUSHFD: case X86_INS_PUSHF: {
                int n = (id == X86_INS_PUSHF) ? 2 : 4;
                out.push_back("t1=(uint32_t)(cf|2|(pf<<2)|(af<<4)|(zf<<6)|(sf<<7)|(df<<10)|(of<<11)|c->eflx); CHK(esp-" + std::to_string(n) + "," + std::to_string(n) + "," + at + "); esp-=" + std::to_string(n) + "; mst(rn_m,esp,t1," + std::to_string(n) + ");");
                return;
            }
            case X86_INS_POPFD: case X86_INS_POPF: {
                int n = (id == X86_INS_POPF) ? 2 : 4;
                // Ring-3-writable system flags, kept in c->eflx for PUSHF: NT, plus AC and ID for POPFD
                // (CPUID detection toggles ID). IF/IOPL/TF writes are not modelled.
                uint32_t sysmask = n == 2 ? 0x4000u : 0x244000u;
                out.push_back("CHK(esp," + std::to_string(n) + "," + at + "); t1=mld(rn_m,esp," + std::to_string(n) + "); esp+=" + std::to_string(n) + "; cf=t1&1; pf=(t1>>2)&1; af=(t1>>4)&1; zf=(t1>>6)&1; sf=(t1>>7)&1; df=(t1>>10)&1; of=(t1>>11)&1; " +
                               "c->eflx=(c->eflx&~" + hex32(sysmask) + ")|(t1&" + hex32(sysmask) + ");");
                return;
            }
            case X86_INS_LAHF: out.push_back("eax=(eax&0xffff00ffu)|(((uint32_t)(cf|2|(pf<<2)|(af<<4)|(zf<<6)|(sf<<7)))<<8);"); return;
            case X86_INS_SAHF: out.push_back("t1=(eax>>8)&0xffu; cf=t1&1; pf=(t1>>2)&1; af=(t1>>4)&1; zf=(t1>>6)&1; sf=(t1>>7)&1;"); return;
            case X86_INS_CLC: out.push_back("cf=0;"); return;
            case X86_INS_STC: out.push_back("cf=1;"); return;
            case X86_INS_CMC: out.push_back("cf=!cf;"); return;
            case X86_INS_CLD: out.push_back("df=0;"); return;
            case X86_INS_STD: out.push_back("df=1;"); return;
            case X86_INS_BT: case X86_INS_BTS: case X86_INS_BTR: case X86_INS_BTC: {
                int bits = 8 * sz;
                out.push_back("n=(" + read_op(x.operands[1]) + ")&" + std::to_string(bits - 1) + "u;");
                std::string a = read_op(x.operands[0]);
                out.push_back("t1=" + a + "; cf=(t1>>n)&1;");
                if (id != X86_INS_BT) {
                    const char *ex = id == X86_INS_BTS ? "t1|(1u<<n)" : (id == X86_INS_BTR ? "t1&~(1u<<n)" : "t1^(1u<<n)");
                    out.push_back("res=" + std::string(ex) + "; " + write_op(x.operands[0], "res", x.operands[0].type == X86_OP_MEM));
                }
                return;
            }
            case X86_INS_BSF: case X86_INS_BSR: {
                std::string a = read_op(x.operands[1]);
                out.push_back("t1=" + a + "; zf=(t1==0); if (t1) { " +
                              write_op(x.operands[0], id == X86_INS_BSF ? "__builtin_ctz(t1)" : "(31-__builtin_clz(t1))") + " }");
                return;
            }
            case X86_INS_CALL: {
                uint32_t next_ip = cur_addr + i->size;
                if (x.operands[0].type == X86_OP_IMM) {
                    uint32_t t = static_cast<uint32_t>(x.operands[0].imm);
                    if (int r = pop_ret_stub_reg(img, t); r >= 0) {
                        // call {pop r32; ret}: r32 = return address, then the stub's ret returns from us.
                        static const char *regs[8] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
                        std::string sync = x87_active() ? x87_sync(x87_plan->depth_at.at(cur_addr), x87_plan->dirty_at.at(cur_addr), x87_plan->ftag_hi_at.at(cur_addr)) : "";
                        out.push_back(std::string(regs[r]) + "=" + hex32(next_ip) + "; CHK(esp,4," + at + "); c->ret=mld(rn_m,esp,4); esp+=4; " + sync + "goto done;");
                        return;
                    }
                    emit_call(hex32(t), lifted_set.count(t) ? t : 0, next_ip);
                } else {
                    std::string v = read_op(x.operands[0]);
                    out.push_back("t1=" + v + ";");
                    emit_call("t1", 0, next_ip);
                }
                return;
            }
            case X86_INS_RET: {
                uint32_t popn = (x.op_count && x.operands[0].type == X86_OP_IMM) ? static_cast<uint32_t>(x.operands[0].imm) : 0;
                std::string sync = x87_active() ? x87_sync(x87_plan->depth_at.at(cur_addr), x87_plan->dirty_at.at(cur_addr), x87_plan->ftag_hi_at.at(cur_addr)) : "";
                out.push_back("CHK(esp,4," + at + "); c->ret=mld(rn_m,esp,4); esp+=4+" + std::to_string(popn) + "; " + sync + "goto done;");
                return;
            }
            case X86_INS_JMP: {
                // MSVC CRT longjmp restores ESP from the jump buffer, then
                // jumps to its saved EIP. Propagate that transfer up the native
                // call stack instead of dispatching an interior code address.
                static const uint8_t longjmp_tail[] = {0x8b,0x62,0x10,0x83,0xc4,0x04,0xff,0x62,0x14};
                if (cur_addr >= 6 && img.in_image(cur_addr - 6, sizeof longjmp_tail) &&
                    !std::memcmp(img.ptr(cur_addr - 6), longjmp_tail, sizeof longjmp_tail)) {
                    std::string target = read_op(x.operands[0]);
                    std::string sync = x87_active() ? x87_sync(x87_plan->depth_at.at(cur_addr), x87_plan->dirty_at.at(cur_addr), x87_plan->ftag_hi_at.at(cur_addr)) : "";
                    out.push_back("c->jump_target=" + target + "; " + sync + "goto done;");
                    return;
                }
                if (x.operands[0].type == X86_OP_IMM) {
                    out.push_back(jump_to(static_cast<uint32_t>(x.operands[0].imm)));
                } else {
                    std::string v = read_op(x.operands[0]);
                    out.push_back("t1=" + v + "; goto dispatch;");
                    need_dispatch = true;
                }
                return;
            }
            case X86_INS_JECXZ:
                out.push_back(jump_to(static_cast<uint32_t>(x.operands[0].imm), "ecx==0"));
                return;
            case X86_INS_JCXZ:
                out.push_back(jump_to(static_cast<uint32_t>(x.operands[0].imm), "(uint16_t)ecx==0"));
                return;
            case X86_INS_LOOP:
                out.push_back("ecx--; " + jump_to(static_cast<uint32_t>(x.operands[0].imm), "ecx!=0"));
                return;
            case X86_INS_LOOPE:
                out.push_back("ecx--; " + jump_to(static_cast<uint32_t>(x.operands[0].imm), "ecx!=0&&zf"));
                return;
            case X86_INS_LOOPNE:
                out.push_back("ecx--; " + jump_to(static_cast<uint32_t>(x.operands[0].imm), "ecx!=0&&!zf"));
                return;
            case X86_INS_INT:
                if (x.op_count == 1 && x.operands[0].type == X86_OP_IMM && x.operands[0].imm == 0x80) {
                    out.push_back("{ " + save_ctx() + "rn_syscall(c); " + load_ctx() + "if (c->halt) return; }");
                    return;
                }
                throw Unsupported("int");
            case X86_INS_RDTSC:
                out.push_back("{ uint64_t ts=rn_rdtsc(c); eax=(uint32_t)ts; edx=(uint32_t)(ts>>32); }");
                return;
            case X86_INS_CPUID:
                out.push_back("rn_cpuid(c,&eax,&ebx,&ecx,&edx);");
                return;
            case X86_INS_UD2: case X86_INS_INT3: case X86_INS_HLT:
                out.push_back("TRAP(" + at + ",\"" + std::string(i->mnemonic) + "\");");
                return;
            default:
                break;
        }

        // Conditional jumps, SETcc, CMOVcc
        if (const char *ce = cond_expr(id)) {
            if (cs_insn_group(handle, i, CS_GRP_JUMP)) {
                out.push_back(jump_to(static_cast<uint32_t>(x.operands[0].imm), ce));
                return;
            }
            if (std::string(i->mnemonic).rfind("set", 0) == 0) {
                out.push_back(write_op(x.operands[0], std::string("(") + ce + "?1u:0u)"));
                return;
            }
            if (std::string(i->mnemonic).rfind("cmov", 0) == 0) {
                std::string v = read_op(x.operands[1]);
                out.push_back("t1=" + v + "; if (" + std::string(ce) + ") { " + write_op(x.operands[0], "t1") + " }");
                return;
            }
        }

        throw Unsupported(i->mnemonic);
    }
};

void discover_body(const Image &img, const Analysis &ana,
                   const std::vector<uint32_t> &real_entries,
                   csh handle, uint32_t entry,
                   std::map<uint32_t, cs_insn *> &body,
                   std::set<uint32_t> &bad,
                   std::set<uint32_t> &local_cases) {
    std::vector<uint32_t> todo = {entry};
    while (!todo.empty()) {
        uint32_t pc = todo.back();
        todo.pop_back();
        while (img.in_code(pc) && !body.count(pc) && !bad.count(pc)) {
            cs_insn *ins = nullptr;
            size_t cnt = cs_disasm(handle, img.ptr(pc), std::min<size_t>(16, img.end - pc), pc, 1, &ins);
            uint8_t alias[2];
            if ((cnt == 0 || !ins) && x87_alias_canonical(img.ptr(pc), std::min<size_t>(16, img.end - pc), alias))
                cnt = cs_disasm(handle, alias, 2, pc, 1, &ins);
            if (cnt == 0 || !ins) {
                bad.insert(pc);
                break;
            }
            body[pc] = ins;
            const cs_x86 &x = ins->detail->x86;
            if (cs_insn_group(handle, ins, CS_GRP_RET) ||
                ins->id == X86_INS_HLT || ins->id == X86_INS_INT3 || ins->id == X86_INS_UD2) {
                break;
            }
            if (ins->id == X86_INS_CALL && x.op_count == 1 && x.operands[0].type == X86_OP_IMM &&
                pop_ret_stub_reg(img, static_cast<uint32_t>(x.operands[0].imm)) >= 0) {
                break;
            }
            if (cs_insn_group(handle, ins, CS_GRP_JUMP) ||
                ins->id == X86_INS_LOOP || ins->id == X86_INS_LOOPE ||
                ins->id == X86_INS_LOOPNE || ins->id == X86_INS_JECXZ ||
                ins->id == X86_INS_JCXZ) {
                if (x.op_count == 1 && x.operands[0].type == X86_OP_IMM) {
                    uint32_t t = static_cast<uint32_t>(x.operands[0].imm);
                    auto it = ana.funcs.find(t);
                    bool tail = (t != entry) && (it != ana.funcs.end() && it->second != SeedKind::Data);
                    if (!tail) todo.push_back(t);
                    if (ins->id == X86_INS_JMP) break;
                } else {
                    bool is_iat = (x.op_count == 1 && x.operands[0].type == X86_OP_MEM &&
                                   x.operands[0].mem.base == X86_REG_INVALID &&
                                   x.operands[0].mem.index == X86_REG_INVALID &&
                                   img.import_slots.count(static_cast<uint32_t>(x.operands[0].mem.disp)));
                    if (is_iat) break;
                    auto jt = ana.jump_tables.find(pc);
                    if (jt != ana.jump_tables.end()) {
                        for (uint32_t t : jt->second) {
                            local_cases.insert(t);
                            auto it = ana.funcs.find(t);
                            bool tail = (t != entry) && (it != ana.funcs.end() && it->second != SeedKind::Data);
                            if (!tail) todo.push_back(t);
                        }
                    }
                    // Also include aligned addr_taken pointers between this entry and next real function.
                    auto nxt_it = std::upper_bound(real_entries.begin(), real_entries.end(), entry);
                    uint32_t nxt = (nxt_it != real_entries.end()) ? *nxt_it : img.end;
                    for (auto it = img.addr_taken_aligned.upper_bound(entry);
                         it != img.addr_taken_aligned.end() && *it < nxt; ++it) {
                        auto fit = ana.funcs.find(*it);
                        if (fit == ana.funcs.end() || fit->second == SeedKind::Data) {
                            local_cases.insert(*it);
                            todo.push_back(*it);
                        }
                    }
                    break;
                }
            }
            pc += ins->size;
        }
    }
}

LiftReport lift_image_impl(const Image &img, const Analysis &ana,
                           const std::string &out_dir, const LiftOptions &opts,
                           std::unordered_map<uint32_t, int> &fn_net_depth) {
    std::filesystem::create_directories(out_dir);

    csh handle{};
    if (cs_open(CS_ARCH_X86, CS_MODE_32, &handle) != CS_ERR_OK) return {};
    cs_option(handle, CS_OPT_DETAIL, CS_OPT_ON);

    // Collect real function entries (used for tail-call boundary detection).
    std::vector<uint32_t> real_entries;
    std::set<uint32_t> lifted_set;
    for (const auto &[a, k] : ana.funcs) {
        lifted_set.insert(a);
        if (k != SeedKind::Data) real_entries.push_back(a);
    }

    // Pass 1: build compact CFGs for x87 stack-depth analysis across the image.
    std::unordered_map<uint32_t, X87FuncPlan> x87_plans;
    if (opts.x87_track) {
        std::vector<X87FuncCFG> cfgs;
        cfgs.reserve(ana.funcs.size());
        for (const auto &[entry, _] : ana.funcs) {
            std::map<uint32_t, cs_insn *> body;
            std::set<uint32_t> bad, local_cases;
            discover_body(img, ana, real_entries, handle, entry, body, bad, local_cases);
            cfgs.push_back(build_x87_cfg(img, ana, opts, handle, entry, body, bad, local_cases));
            for (auto &[__, ins] : body) cs_free(ins, 1);
        }
        analyze_x87_image(img, cfgs, fn_net_depth, x87_plans);
    }

    struct LiftedFn {
        uint32_t entry;
        SeedKind kind;
        std::string code;
        std::vector<std::pair<uint32_t, uint16_t>> cover;
        std::vector<std::string> traps;
        bool x87_has = false;
        bool x87_tracked = false;
        std::string x87_fallback_reason;
    };

    std::vector<LiftedFn> results;
    std::unordered_set<uint32_t> inside_real_insn;
    LiftReport rep;

    for (const auto &[entry, kind] : ana.funcs) {
        std::map<uint32_t, cs_insn *> body;
        std::set<uint32_t> bad, local_cases;
        discover_body(img, ana, real_entries, handle, entry, body, bad, local_cases);

        const X87FuncPlan *plan = nullptr;
        if (auto pit = x87_plans.find(entry); pit != x87_plans.end()) {
            plan = &pit->second;
        }

        FuncEmitter em{img, ana, lifted_set, opts, handle, entry, entry, {}, {}, {}, {}, false, nullptr, {}, false, false, plan};
        for (const auto &[a, _] : body) em.labels.insert(a);
        for (uint32_t a : bad) em.labels.insert(a);
        for (uint32_t t : local_cases) {
            if (em.labels.count(t)) em.all_cases.insert(t);
        }

        std::vector<uint32_t> order(em.labels.begin(), em.labels.end());
        for (size_t idx = 0; idx < order.size(); ++idx) {
            uint32_t a = order[idx];
            em.out.push_back("L" + hexraw(a) + ":;");
            auto bit = body.find(a);
            if (bit == body.end()) {
                em.out.push_back("TRAP(" + hex32(a) + ",\"cannot decode\");");
                em.traps.push_back("decode");
                continue;
            }
            cs_insn *ins = bit->second;
            if (opts.annotate) {
                em.out.push_back("/* " + hexraw(a) + ": " + ins->mnemonic + " " + ins->op_str + " */");
            }
            size_t mark = em.out.size();
            try {
                em.emit_insn(ins);
            } catch (const Unsupported &u) {
                em.out.resize(mark);
                std::string desc = std::string(ins->mnemonic) + " " + ins->op_str;
                em.out.push_back("TRAP(" + hex32(a) + ",\"not lifted: " + desc + "\");");
                em.traps.push_back(u.what());
            }

            uint32_t nxt = a + ins->size;
            bool ends = cs_insn_group(handle, ins, CS_GRP_RET) ||
                        ins->id == X86_INS_JMP || ins->id == X86_INS_HLT ||
                        ins->id == X86_INS_INT3 || ins->id == X86_INS_UD2;
            if (!ends && !em.labels.count(nxt)) {
                em.out.push_back("TRAP(" + hex32(nxt) + ",\"ran off decoded body\");");
            } else if (!ends && (idx + 1 >= order.size() || order[idx + 1] != nxt)) {
                em.out.push_back("goto L" + hexraw(nxt) + ";");
            }
        }

        if (em.need_dispatch) {
            std::string sw = "dispatch: switch (t1) { ";
            for (uint32_t t : em.all_cases) {
                sw += "case " + hex32(t) + ": " + em.jump_to(t, nullptr, true) + " ";
            }
            std::string dsync;
            if (plan && plan->tracked && plan->has_dispatch_depth) {
                dsync = em.x87_sync(plan->dispatch_depth, plan->dispatch_dirty, plan->dispatch_ftag_hi);
            }
            sw += "} { " + dsync + save_ctx() + "rn_call(c,t1); if (c->jump_target && !c->halt) { " + load_ctx() + "goto resume; } return; }";
            em.need_resume = true;
            em.out.push_back(sw);
        }
        if (em.need_resume) {
            std::string sw = "resume: if (esp < rn_entry_esp) switch (c->jump_target) { ";
            for (uint32_t t : em.resume_cases) {
                if (em.labels.count(t)) {
                    std::string xreload;
                    if (plan && plan->tracked && plan->depth_at.count(t)) {
                        int dr = plan->depth_at.at(t);
                        unsigned off = static_cast<unsigned>(dr & 7);
                        xreload = off == 0
                            ? "rn_ftop0=c->ftop; "
                            : ("rn_ftop0=(c->ftop+" + std::to_string(off) + "u)&7u; ");
                        auto lit = plan->live_in.find(t);
                        xreload += em.x87_reload(lit != plan->live_in.end() ? lit->second : 0, true);
                    }
                    sw += "case " + hex32(t) + ": c->jump_target=0; " + xreload + "goto L" + hexraw(t) + "; ";
                }
            }
            sw += "} return;";
            em.out.push_back(sw);
        }

        std::ostringstream fn;
        auto sym = img.symbols.find(entry);
        if (sym != img.symbols.end()) fn << "/* " << sym->second << " */\n";
        auto ovr = opts.overrides.find(entry);
        if (ovr != opts.overrides.end()) {
            // Routed to port code (overrides/...): f_ is the door every caller uses; the body is orig_.
            const std::string &sym = ovr->second.sym;
            fn << "/* override: " << ovr->second.where << " */\n";
            fn << "void ovr_" << sym << "(Ctx *c);\n";
            fn << "void f_" << hexraw(entry) << "(Ctx *c) { ovr_" << sym << "(c); }\n";
            fn << "void orig_" << sym << "(Ctx *c) {\n";
        } else {
            fn << "void f_" << hexraw(entry) << "(Ctx *c) {\n";
        }
        fn << "  uint32_t eax=c->r[0], ecx=c->r[1], edx=c->r[2], ebx=c->r[3], esp=c->r[4], ebp=c->r[5], esi=c->r[6], edi=c->r[7];\n";
        fn << "  int cf=c->cf, zf=c->zf, sf=c->sf, of=c->of, pf=c->pf, df=c->df, af=c->af;\n";
        fn << "  uint8_t *const rn_m=c->mem; const uint32_t rn_sz=c->memsz-LOW; (void)rn_m; (void)rn_sz;\n";
        fn << "  uint32_t ea=0, t1=0, t2=0, res=0, n=0, k=0; uint64_t u=0; int64_t w=0;\n";
        fn << "  (void)ea;(void)t1;(void)t2;(void)res;(void)n;(void)k;(void)u;(void)w;\n";
        if (em.need_resume) fn << "  const uint32_t rn_entry_esp=esp;\n";
        if (em.need_loop_checkpoint) fn << "  uint32_t rn_loop_ticks=0;\n";
        if (plan && plan->tracked) {
            fn << "  uint32_t rn_ftop0=c->ftop; int rn_fsingle=((c->fcw>>8)&3)==0; (void)rn_ftop0; (void)rn_fsingle;\n";
            if (plan->used_slots) {
                fn << "  double ";
                bool first = true;
                for (int k = 0; k < 8; ++k) {
                    if (plan->used_slots & (1u << k)) {
                        if (!first) fn << ", ";
                        fn << "f" << k << "=0.0";
                        first = false;
                    }
                }
                fn << ";\n";
            }
            auto lit = plan->live_in.find(entry);
            if (lit != plan->live_in.end() && lit->second) {
                fn << "  " << em.x87_reload(lit->second, false) << "\n";
            }
        }
        fn << "  goto L" << hexraw(entry) << ";\n";
        for (const auto &line : em.out) fn << "  " << line << "\n";
        fn << "done: " << save_ctx() << "return;\n";
        // Nothing reads guest flags after a halt, and every memory check can
        // reach this exit: storing flags here would keep every flag
        // computation in the function alive.
        fn << "trap: c->halt=1; " << save_regs() << "return;\n}\n\n";

        LiftedFn lf{entry, kind, fn.str(), {}, std::move(em.traps),
                    plan != nullptr && plan->has_x87,
                    plan != nullptr && plan->tracked,
                    plan ? plan->fallback_reason : ""};
        if (kind != SeedKind::Data) {
            for (const auto &[a, ins] : body) {
                lf.cover.push_back({a, ins->size});
                for (uint16_t off = 1; off < ins->size; ++off) inside_real_insn.insert(a + off);
            }
        }
        for (auto &[_, ins] : body) cs_free(ins, 1);
        results.push_back(std::move(lf));
    }

    cs_close(&handle);

    std::ostringstream fh, ft;
    fh << "#pragma once\n#define RN_LIFTED\n#include \"rt.h\"\n";

    std::vector<uint32_t> kept;
    std::vector<std::string> chunk_text;
    size_t cur_lines = 0;
    auto open_chunk = [&]() {
        chunk_text.emplace_back("#include \"funcs.h\"\n\n");
        cur_lines = 0;
    };
    open_chunk();

    for (const auto &r : results) {
        if (r.kind == SeedKind::Data && inside_real_insn.count(r.entry)) {
            rep.dropped_data_seeds++;
            continue;
        }
        if (cur_lines >= opts.chunk_lines) open_chunk();
        kept.push_back(r.entry);
        fh << "void f_" << hexraw(r.entry) << "(Ctx *c);\n";
        chunk_text.back() += r.code;
        cur_lines += static_cast<size_t>(std::count(r.code.begin(), r.code.end(), '\n'));
        for (const auto &t : r.traps) rep.traps_by_reason[t]++;
        if (r.x87_has) {
            if (r.x87_tracked) rep.x87_tracked++;
            else {
                rep.x87_fallback++;
                rep.x87_fallback_by_reason[r.x87_fallback_reason]++;
            }
        }
    }
    rep.functions = kept.size();
    rep.chunks = chunk_text.size();

    ft << "#include \"funcs.h\"\n\n";
    ft << "const uint32_t rn_image_entry = " << hex32(img.entry) << ";\n";
    ft << "const uint32_t rn_image_count = 1u;\n";
    ft << "const RnImage rn_images[] = {\n";
    ft << "  {\"" << c_escape(img.name) << "\", \"" << c_escape(img.path) << "\", " << hex32(img.base) << ", "
       << hex32(img.end - img.base) << ", " << hex32(img.entry) << ", " << (img.is_dll ? 1 : 0) << "},\n";
    ft << "};\n";
    ft << "const uint32_t rn_init_count = 1u;\n";
    ft << "const uint32_t rn_init_order[] = {0u};\n";
    ft << "const uint32_t rn_fn_count = " << kept.size() << "u;\n";
    ft << "const uint32_t rn_fn_addr[] = {";
    for (size_t i = 0; i < kept.size(); ++i) ft << (i ? "," : "") << hex32(kept[i]);
    ft << "};\n";
    ft << "void (*const rn_fn_ptr[])(Ctx *) = {";
    for (size_t i = 0; i < kept.size(); ++i) ft << (i ? "," : "") << "f_" << hexraw(kept[i]);
    ft << "};\n";
    ft << "const uint32_t rn_import_count = " << img.imports.size() << "u;\n";
    ft << "const RnImport rn_imports[] = {\n";
    for (const auto &im : img.imports) {
        ft << "  {" << hex32(im.slot_va) << ", " << hex32(im.guest_va) << ", \"" << im.dll << "\", \"" << im.name << "\"},\n";
    }
    if (img.imports.empty()) ft << "  {0, 0, \"\", \"\"}\n";
    ft << "};\n";

    std::set<std::string> written;
    for (size_t i = 0; i < chunk_text.size(); ++i) {
        char name[64];
        std::snprintf(name, sizeof name, "guest_%03zu.c", i);
        write_if_changed(std::filesystem::path(out_dir) / name, chunk_text[i]);
        written.insert(name);
    }
    for (const auto &e : std::filesystem::directory_iterator(out_dir)) {
        auto fn = e.path().filename().string();
        if (fn.rfind("guest_", 0) == 0 && !written.count(fn)) std::filesystem::remove(e.path());
    }
    write_if_changed(std::filesystem::path(out_dir) / "funcs.h", fh.str());
    write_if_changed(std::filesystem::path(out_dir) / "table.c", ft.str());

    return rep;
}

} // namespace

LiftReport lift_image(const Image &img, const Analysis &ana,
                      const std::string &out_dir, const LiftOptions &opts) {
    std::unordered_map<uint32_t, int> fn_net_depth;
    return lift_image_impl(img, ana, out_dir, opts, fn_net_depth);
}

LiftReport lift_images(std::vector<Image> &imgs, const std::string &out_dir,
                       const LiftOptions &opts) {
    std::filesystem::create_directories(out_dir);
    std::set<std::string> old_chunks;
    for (const auto &e : std::filesystem::directory_iterator(out_dir)) {
        auto fn = e.path().filename().string();
        if (fn.rfind("guest_", 0) == 0) old_chunks.insert(fn);
    }

    // Index images by lowercase name.
    std::map<std::string, size_t> by_name;
    for (size_t i = 0; i < imgs.size(); ++i) by_name[imgs[i].name] = i;

    auto lower = [](std::string s) {
        for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };

    // Resolve dll!name (or #ordinal) across guest images, following export forwarders
    // (including forwarders into host DLLs like kernel32 -> ntdll.RtlAllocateHeap!).
    struct Resolved { uint32_t va = 0; std::string host_dll, host_name; };
    std::function<Resolved(const std::string &, const std::string &, uint32_t, int)> resolve =
        [&](const std::string &dll, const std::string &name, uint32_t ord, int depth) -> Resolved {
        if (depth > 6) return {};
        std::string ldll = lower(dll);
        auto it = by_name.find(ldll);
        if (it == by_name.end()) return {0, ldll, name};
        const Image &target = imgs[it->second];
        const ExportEntry *ee = nullptr;
        if (!name.empty() && name[0] != '#') {
            auto ni = target.exports_by_name.find(name);
            if (ni != target.exports_by_name.end()) ee = &ni->second;
        } else {
            auto oi = target.exports_by_ord.find(ord);
            if (oi != target.exports_by_ord.end()) ee = &oi->second;
        }
        if (!ee) return {0, ldll, name};
        if (!ee->forwarder.empty()) {
            auto dot = ee->forwarder.find('.');
            if (dot == std::string::npos) return {};
            std::string fdll = lower(ee->forwarder.substr(0, dot)) + ".dll";
            std::string fname = ee->forwarder.substr(dot + 1);
            if (!fname.empty() && fname[0] == '#') {
                return resolve(fdll, "", static_cast<uint32_t>(std::stoul(fname.substr(1))), depth + 1);
            }
            return resolve(fdll, fname, 0, depth + 1);
        }
        return {ee->va, "", ""};
    };

    // Wire guest-to-guest imports and collect dependency graph for DllMain init order.
    std::vector<std::set<size_t>> deps(imgs.size());
    std::vector<ImportSlot> all_imports;
    size_t guest_resolved = 0, host_unresolved = 0;
    for (size_t i = 0; i < imgs.size(); ++i) {
        for (auto &im : imgs[i].imports) {
            Resolved r = resolve(im.dll, im.name, im.ordinal, 0);
            if (r.va) {
                im.guest_va = r.va;
                guest_resolved++;
                auto dit = by_name.find(lower(im.dll));
                if (dit != by_name.end() && dit->second != i) deps[i].insert(dit->second);
            } else {
                if (!r.host_dll.empty()) {
                    im.dll = r.host_dll;
                    im.name = r.host_name;
                }
                host_unresolved++;
            }
            all_imports.push_back(im);
        }
    }
    std::printf("flatlift: multi-image (%zu images): %zu guest imports resolved, %zu host imports\n",
                imgs.size(), guest_resolved, host_unresolved);

    // Topological order: dependencies first, main exe last.
    std::vector<uint32_t> init_order;
    std::vector<bool> vis(imgs.size(), false);
    std::function<void(size_t)> dfs = [&](size_t i) {
        if (vis[i]) return;
        vis[i] = true;
        for (size_t d : deps[i]) dfs(d);
        init_order.push_back(static_cast<uint32_t>(i));
    };
    for (size_t i = 1; i < imgs.size(); ++i) dfs(i);
    dfs(0);

    // Lift each image into a temporary subdir and merge into unified chunks + table.
    std::ostringstream fh, ft;
    fh << "#pragma once\n#define RN_LIFTED\n#include \"rt.h\"\n";

    LiftReport total_rep;
    std::vector<uint32_t> all_kept;
    std::set<std::string> new_chunks;
    size_t chunk_idx = 0;

    std::unordered_map<uint32_t, int> shared_fn_depths;
    for (uint32_t i : init_order) {
        Analysis ana = analyze_image(imgs[i]);
        std::string tmp_dir = out_dir + "/.tmp_" + std::to_string(i);
        LiftReport r = lift_image_impl(imgs[i], ana, tmp_dir, opts, shared_fn_depths);
        total_rep.functions += r.functions;
        total_rep.dropped_data_seeds += r.dropped_data_seeds;
        total_rep.failed += r.failed;
        total_rep.x87_tracked += r.x87_tracked;
        total_rep.x87_fallback += r.x87_fallback;
        for (const auto &[k, v] : r.x87_fallback_by_reason) total_rep.x87_fallback_by_reason[k] += v;
        for (const auto &[k, v] : r.traps_by_reason) total_rep.traps_by_reason[k] += v;

        // Move guest chunks to unified numbering, keeping unchanged outputs intact.
        std::vector<std::filesystem::path> chunks;
        for (const auto &e : std::filesystem::directory_iterator(tmp_dir)) {
            if (e.path().filename().string().rfind("guest_", 0) == 0) chunks.push_back(e.path());
        }
        std::sort(chunks.begin(), chunks.end());
        for (const auto &cp : chunks) {
            char name[64];
            std::snprintf(name, sizeof name, "guest_%03zu.c", chunk_idx++);
            std::string text;
            {
                std::ifstream in(cp, std::ios::binary);
                text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            }
            write_if_changed(std::filesystem::path(out_dir) / name, text);
            new_chunks.insert(name);
        }

        // Collect lifted function addresses from tmp_dir/funcs.h
        {
            std::ifstream tfh(tmp_dir + "/funcs.h");
            std::string line;
            while (std::getline(tfh, line)) {
                if (line.rfind("void f_", 0) == 0) {
                    fh << line << "\n";
                    auto p = line.find('(');
                    all_kept.push_back(static_cast<uint32_t>(std::stoul(line.substr(7, p - 7), nullptr, 16)));
                }
            }
        } // closed first: Windows can't delete an open file
        std::filesystem::remove_all(tmp_dir);
    }
    for (const auto &fn : old_chunks)
        if (!new_chunks.count(fn)) std::filesystem::remove(std::filesystem::path(out_dir) / fn);

    std::sort(all_kept.begin(), all_kept.end());
    total_rep.chunks = chunk_idx;

    ft << "#include \"funcs.h\"\n\n";
    ft << "const uint32_t rn_image_entry = " << hex32(imgs[0].entry) << ";\n";
    ft << "const uint32_t rn_image_count = " << imgs.size() << "u;\n";
    ft << "const RnImage rn_images[] = {\n";
    for (const auto &im : imgs) {
        ft << "  {\"" << c_escape(im.name) << "\", \"" << c_escape(im.path) << "\", " << hex32(im.base) << ", "
           << hex32(im.end - im.base) << ", " << hex32(im.entry) << ", " << (im.is_dll ? 1 : 0) << "},\n";
    }
    ft << "};\n";
    ft << "const uint32_t rn_init_count = " << init_order.size() << "u;\n";
    ft << "const uint32_t rn_init_order[] = {";
    for (size_t i = 0; i < init_order.size(); ++i) ft << (i ? "," : "") << init_order[i] << "u";
    ft << "};\n";
    ft << "const uint32_t rn_fn_count = " << all_kept.size() << "u;\n";
    ft << "const uint32_t rn_fn_addr[] = {";
    for (size_t i = 0; i < all_kept.size(); ++i) ft << (i ? "," : "") << hex32(all_kept[i]);
    ft << "};\n";
    ft << "void (*const rn_fn_ptr[])(Ctx *) = {";
    for (size_t i = 0; i < all_kept.size(); ++i) ft << (i ? "," : "") << "f_" << hexraw(all_kept[i]);
    ft << "};\n";
    ft << "const uint32_t rn_import_count = " << all_imports.size() << "u;\n";
    ft << "const RnImport rn_imports[] = {\n";
    for (const auto &im : all_imports) {
        ft << "  {" << hex32(im.slot_va) << ", " << hex32(im.guest_va) << ", \"" << im.dll << "\", \"" << im.name << "\"},\n";
    }
    if (all_imports.empty()) ft << "  {0, 0, \"\", \"\"}\n";
    ft << "};\n";

    write_if_changed(std::filesystem::path(out_dir) / "funcs.h", fh.str());
    write_if_changed(std::filesystem::path(out_dir) / "table.c", ft.str());

    return total_rep;
}

} // namespace fl
