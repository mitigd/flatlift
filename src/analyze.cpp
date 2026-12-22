#include "image.hpp"
#include <capstone/capstone.h>
#include <bit>
#include <deque>
#include <unordered_map>
#include <unordered_set>

namespace fl {

namespace {
bool is_ret_or_stop(const cs_insn *i, csh h) {
    if (cs_insn_group(h, i, CS_GRP_RET)) return true;
    switch (i->id) {
        case X86_INS_HLT:
        case X86_INS_INT3:
        case X86_INS_UD2:
        case X86_INS_IRETD:
        case X86_INS_RETF:
            return true;
        default:
            return false;
    }
}

std::vector<uint32_t> read_jump_table(const Image &img, uint32_t table_addr, int bound) {
    std::vector<uint32_t> out;
    int limit = bound >= 0 ? bound : 1024;
    for (int k = 0; k < limit; ++k) {
        uint32_t slot = table_addr + 4u * static_cast<uint32_t>(k);
        if (!img.in_image(slot, 4)) break;
        uint32_t v = img.u32(slot);
        if (img.in_code(v)) {
            out.push_back(v);
        } else if (bound < 0) {
            break;
        }
    }
    return out;
}

// A table indexed by a negated register (msvcrt memmove: cmp ecx,8; jae; neg ecx;
// jmp [T+ecx*4]) holds its targets at T, T-4, ... T-4*bound.
std::vector<uint32_t> read_jump_table_down(const Image &img, uint32_t table_addr, int bound) {
    std::vector<uint32_t> out;
    for (int k = 0; k <= bound; ++k) {
        uint32_t slot = table_addr - 4u * static_cast<uint32_t>(k);
        if (!img.in_image(slot, 4)) break;
        uint32_t v = img.u32(slot);
        if (img.in_code(v)) out.push_back(v);
    }
    return out;
}

struct FlowState {
    std::unordered_map<x86_reg, int> last_cmp;
    std::unordered_map<x86_reg, int> negated;
    std::unordered_map<x86_reg, x86_reg> scaled_index;
    x86_reg last_cmp_reg = X86_REG_INVALID;

    void apply_condition(x86_insn insn, bool taken) {
        if (last_cmp_reg == X86_REG_INVALID) return;
        auto it = last_cmp.find(last_cmp_reg);
        if (it == last_cmp.end()) return;
        const int bound = it->second;
        switch (insn) {
        case X86_INS_JB:
        case X86_INS_JCXZ:
        case X86_INS_JECXZ:
            if (taken) it->second = bound - 1;
            break;
        case X86_INS_JAE:
            if (!taken) it->second = bound - 1;
            break;
        case X86_INS_JBE:
            if (!taken && bound > 0) it->second = bound - 1;
            break;
        case X86_INS_JA:
            if (!taken) it->second = bound;
            break;
        default:
            break;
        }
    }
};
} // namespace

Analysis analyze_image(const Image &img) {
    Analysis ana;
    csh handle{};
    if (cs_open(CS_ARCH_X86, CS_MODE_32, &handle) != CS_ERR_OK) return ana;
    cs_option(handle, CS_OPT_DETAIL, CS_OPT_ON);

    cs_insn *insn = cs_malloc(handle);
    std::deque<uint32_t> work;
    std::unordered_set<uint32_t> visited_blocks;
    std::unordered_set<uint32_t> seen_insns;
    std::unordered_map<uint32_t, FlowState> block_state;

    auto add_func = [&](uint32_t a, SeedKind kind) {
        if (!img.in_code(a)) return;
        auto it = ana.funcs.find(a);
        if (it == ana.funcs.end()) {
            ana.funcs[a] = kind;
            if (visited_blocks.insert(a).second) work.push_back(a);
        } else if (static_cast<uint8_t>(kind) < static_cast<uint8_t>(it->second)) {
            it->second = kind;
        }
    };

    auto add_block = [&](uint32_t a) {
        if (!img.in_code(a)) return;
        if (visited_blocks.insert(a).second) work.push_back(a);
    };

    auto add_block_with_state = [&](uint32_t a, const FlowState &state) {
        if (!img.in_code(a)) return;
        if (visited_blocks.insert(a).second) {
            block_state[a] = state;
            work.push_back(a);
        }
    };

    add_func(img.entry, SeedKind::Entry);
    for (const auto &[addr, _] : img.symbols) {
        add_func(addr, SeedKind::Symbol);
    }
    for (uint32_t a : img.addr_taken) {
        add_func(a, SeedKind::Data);
    }

    while (!work.empty()) {
        uint32_t pc = work.front();
        work.pop_front();
        FlowState flow;
        auto bstate = block_state.find(pc);
        if (bstate != block_state.end()) {
            flow = std::move(bstate->second);
            block_state.erase(bstate);
        }
        std::unordered_map<x86_reg, int> last_cmp = flow.last_cmp;
        std::unordered_map<x86_reg, int> negated = flow.negated; // index registers that hold -[0, bound]
        // Register holding index*4 from `lea reg,[index*4]`, used by Watcom's
        // `lea eax,[eax*4]; jmp [eax+table]` jump tables.
        std::unordered_map<x86_reg, x86_reg> scaled_index = flow.scaled_index;
        x86_reg last_cmp_reg = flow.last_cmp_reg;
        // Inline dispatch tables contain instructions rather than pointers:
        // and eax,0xf0; add eax,base; jmp eax (LEGO Island's movie decoder).
        x86_reg inline_reg = X86_REG_INVALID;
        uint32_t inline_mask = 0, inline_base = 0;
        int inline_stage = 0;

        while (img.in_code(pc) && !seen_insns.count(pc)) {
            const uint8_t *code = img.ptr(pc);
            size_t avail = std::min<size_t>(16, img.end - pc);
            uint64_t addr = pc;
            if (!cs_disasm_iter(handle, &code, &avail, &addr, insn)) {
                uint8_t alias[2];
                const uint8_t *ap = alias;
                size_t an = 2;
                uint64_t aa = pc;
                if (!x87_alias_canonical(img.ptr(pc), std::min<size_t>(16, img.end - pc), alias) ||
                    !cs_disasm_iter(handle, &ap, &an, &aa, insn)) break;
            }

            seen_insns.insert(pc);
            ana.insn_count++;

            const cs_x86 &x = insn->detail->x86;
            {
                cs_regs regs_read{}, regs_write{};
                uint8_t nread = 0, nwrite = 0;
                if (cs_regs_access(handle, insn, regs_read, &nread, regs_write, &nwrite) == CS_ERR_OK) {
                    for (uint8_t wi = 0; wi < nwrite; ++wi) scaled_index.erase(static_cast<x86_reg>(regs_write[wi]));
                }
                if (insn->id == X86_INS_LEA && x.op_count == 2 &&
                    x.operands[0].type == X86_OP_REG && x.operands[0].size == 4 &&
                    x.operands[1].type == X86_OP_MEM) {
                    const auto &m = x.operands[1].mem;
                    if (m.base == X86_REG_INVALID && m.index != X86_REG_INVALID &&
                        m.scale == 4 && m.disp == 0) {
                        scaled_index[x.operands[0].reg] = m.index;
                    }
                } else if ((insn->id == X86_INS_SHL || insn->id == X86_INS_SAL) &&
                           x.op_count == 2 && x.operands[0].type == X86_OP_REG &&
                           x.operands[0].size == 4 && x.operands[1].type == X86_OP_IMM &&
                           x.operands[1].imm == 2) {
                    /* shl reg,2; jmp [reg+table]: reg is the byte offset of an index-4 table. */
                    scaled_index[x.operands[0].reg] = x.operands[0].reg;
                }
            }
            if (inline_stage == 1 && insn->id == X86_INS_ADD && x.op_count == 2 &&
                x.operands[0].type == X86_OP_REG && x.operands[0].reg == inline_reg &&
                x.operands[0].size == 4 && x.operands[1].type == X86_OP_IMM) {
                inline_base = static_cast<uint32_t>(x.operands[1].imm);
                inline_stage = 2;
            } else if (!(inline_stage == 2 && insn->id == X86_INS_JMP && x.op_count == 1 &&
                         x.operands[0].type == X86_OP_REG && x.operands[0].reg == inline_reg)) {
                inline_stage = 0;
                if (insn->id == X86_INS_AND && x.op_count == 2 &&
                    x.operands[0].type == X86_OP_REG && x.operands[0].size == 4 &&
                    x.operands[1].type == X86_OP_IMM) {
                    uint32_t mask = static_cast<uint32_t>(x.operands[1].imm);
                    // Bound discovery to at most 256 nearby instruction slots.
                    if (mask <= 0xffff && std::popcount(mask) <= 8) {
                        inline_reg = x.operands[0].reg;
                        inline_mask = mask;
                        inline_stage = 1;
                    }
                }
            }
            // Track simple jump table bounds (cmp reg, imm / and reg, mask).
            if (insn->id == X86_INS_CMP && x.op_count == 2 &&
                x.operands[0].type == X86_OP_REG && x.operands[1].type == X86_OP_IMM) {
                last_cmp[x.operands[0].reg] = static_cast<int>(x.operands[1].imm);
                last_cmp_reg = x.operands[0].reg;
            } else if (insn->id == X86_INS_AND && x.op_count == 2 &&
                       x.operands[0].type == X86_OP_REG && x.operands[1].type == X86_OP_IMM) {
                uint32_t mask = static_cast<uint32_t>(x.operands[1].imm);
                if ((mask & (mask + 1u)) == 0 && mask < 4096) {
                    last_cmp[x.operands[0].reg] = static_cast<int>(mask);
                    last_cmp_reg = x.operands[0].reg;
                }
            } else if (insn->id == X86_INS_NEG && x.op_count == 1 && x.operands[0].type == X86_OP_REG) {
                auto it = last_cmp.find(x.operands[0].reg);
                if (it != last_cmp.end() && it->second >= 0 && it->second < 4096) {
                    negated[x.operands[0].reg] = it->second;
                    last_cmp.erase(it);
                }
            }

            // Record code pointers referenced as immediates (e.g. callbacks passed on stack).
            if (!cs_insn_group(handle, insn, CS_GRP_JUMP) && !cs_insn_group(handle, insn, CS_GRP_CALL)) {
                for (uint8_t k = 0; k < x.op_count; ++k) {
                    if (x.operands[k].type == X86_OP_IMM) {
                        uint32_t imm = static_cast<uint32_t>(x.operands[k].imm);
                        // Instruction immediates need not appear in the data-pointer scan
                        // (a pushed callback is commonly at an unaligned byte offset).
                        if (img.in_code(imm) && (img.addr_taken.count(imm) ||
                            insn->id == X86_INS_PUSH || insn->id == X86_INS_MOV)) {
                            add_func(imm, SeedKind::Data);
                        }
                    } else if (insn->id == X86_INS_LEA && x.operands[k].type == X86_OP_MEM) {
                        const auto &m = x.operands[k].mem;
                        if (m.base == X86_REG_INVALID && m.index == X86_REG_INVALID) {
                            uint32_t imm = static_cast<uint32_t>(m.disp);
                            if (img.in_code(imm)) add_func(imm, SeedKind::Data);
                        }
                    }
                }
            }

            if (is_ret_or_stop(insn, handle)) break;

            if (cs_insn_group(handle, insn, CS_GRP_CALL)) {
                last_cmp.clear();
                negated.clear();
                last_cmp_reg = X86_REG_INVALID;
                if (x.op_count == 1 && x.operands[0].type == X86_OP_IMM) {
                    uint32_t t = static_cast<uint32_t>(x.operands[0].imm);
                    add_func(t, SeedKind::Call);
                    if (pop_ret_stub_reg(img, t) >= 0) break; // returns from this function; bytes after are data
                }
            } else if (cs_insn_group(handle, insn, CS_GRP_JUMP) ||
                       insn->id == X86_INS_LOOP || insn->id == X86_INS_LOOPE ||
                       insn->id == X86_INS_LOOPNE || insn->id == X86_INS_JECXZ ||
                       insn->id == X86_INS_JCXZ) {
                if (x.op_count == 1 && x.operands[0].type == X86_OP_IMM) {
                    FlowState target_state;
                    target_state.last_cmp = last_cmp;
                    target_state.negated = negated;
                    target_state.scaled_index = scaled_index;
                    target_state.last_cmp_reg = last_cmp_reg;
                    target_state.apply_condition(static_cast<x86_insn>(insn->id), true);
                    add_block_with_state(static_cast<uint32_t>(x.operands[0].imm), target_state);
                    if (insn->id == X86_INS_JMP) break;
                    FlowState fall_state;
                    fall_state.last_cmp = last_cmp;
                    fall_state.negated = negated;
                    fall_state.scaled_index = scaled_index;
                    fall_state.last_cmp_reg = last_cmp_reg;
                    fall_state.apply_condition(static_cast<x86_insn>(insn->id), false);
                    last_cmp = std::move(fall_state.last_cmp);
                    negated = std::move(fall_state.negated);
                    scaled_index = std::move(fall_state.scaled_index);
                    last_cmp_reg = fall_state.last_cmp_reg;
                } else {
                    if (inline_stage == 2) {
                        std::vector<uint32_t> targets;
                        uint32_t subset = inline_mask;
                        for (;;) {
                            uint32_t target = inline_base + subset;
                            if (!img.in_code(target)) { targets.clear(); break; }
                            targets.push_back(target);
                            if (subset == 0) break;
                            subset = (subset - 1u) & inline_mask;
                        }
                        if (!targets.empty()) {
                            ana.jump_tables[pc] = targets;
                            for (uint32_t target : targets) add_block(target);
                        }
                    }
                    if (x.op_count == 1 && x.operands[0].type == X86_OP_MEM) {
                        const auto &m = x.operands[0].mem;
                        x86_reg index_reg = X86_REG_INVALID;
                        uint32_t table_addr = static_cast<uint32_t>(m.disp);
                        if (m.base == X86_REG_INVALID && m.index != X86_REG_INVALID && m.scale == 4) {
                            index_reg = m.index;
                        } else if (m.index == X86_REG_INVALID && m.base != X86_REG_INVALID) {
                            auto scaled = scaled_index.find(m.base);
                            if (scaled != scaled_index.end()) index_reg = scaled->second;
                        }
                        if (index_reg != X86_REG_INVALID) {
                            int bound = -1;
                            auto it = last_cmp.find(index_reg);
                            if (it != last_cmp.end() && it->second >= 0) bound = it->second + 1;
                            auto neg = negated.find(index_reg);
                            auto targets = neg != negated.end()
                                ? read_jump_table_down(img, table_addr, neg->second)
                                : read_jump_table(img, table_addr, bound);
                            if (!targets.empty()) {
                                ana.jump_tables[pc] = targets;
                                for (uint32_t t : targets) add_block(t);
                            }
                        }
                    }
                    break;
                }
            }

            pc += insn->size;
        }
    }

    cs_free(insn, 1);
    cs_close(&handle);
    return ana;
}

} // namespace fl
