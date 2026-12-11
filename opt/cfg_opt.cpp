#include "cfg_opt.hpp"
#include <algorithm>
#include <optional>
#include <queue>
#include <unordered_set>

namespace to_lang::opt {

    bool CFGOptimizer::optimize_unit(lir::LIRTranslationUnitPtr unit) {
        if (!unit) return false;
        bool changed = false;
        for (auto& fn : unit->functions) {
            changed |= optimize_function(fn);
        }
        return changed;
    }

    // Перестроение рёбер CFG
    void CFGOptimizer::rebuild_edges(
        std::unordered_map<std::string, CFGBlock>& blocks,
        const std::vector<std::string>& block_order) {
        for (auto& [_, bb] : blocks) {
            bb.successors.clear();
            bb.predecessors.clear();
        }

        for (size_t i = 0; i < block_order.size(); ++i) {
            const auto& name = block_order[i];
            auto it = blocks.find(name);
            if (it == blocks.end()) continue;
            auto& bb = it->second;

            if (bb.instructions.empty()) {
                if (i + 1 < block_order.size()) {
                    bb.successors.push_back(block_order[i + 1]);
                }
                continue;
            }

            const auto& last = bb.instructions.back();
            if (last.op == lir::Opcode::RET) {
                // Выход из функции
            } else if (last.op == lir::Opcode::JMP) {
                bb.successors.push_back(last.label_target);
            } else if (last.op == lir::Opcode::JZ ||
                last.op == lir::Opcode::JNZ) {
                bb.successors.push_back(last.label_target);
                if (i + 1 < block_order.size() &&
                    block_order[i + 1] != last.label_target) {
                    bb.successors.push_back(block_order[i + 1]);
                }
            } else {
                if (i + 1 < block_order.size()) {
                    bb.successors.push_back(block_order[i + 1]);
                }
            }
        }

        for (const auto& name : block_order) {
            auto it = blocks.find(name);
            if (it == blocks.end()) continue;
            for (const auto& succ : it->second.successors) {
                auto succ_it = blocks.find(succ);
                if (succ_it != blocks.end()) {
                    succ_it->second.predecessors.push_back(name);
                }
            }
        }
    }

    // Разбиение функции на базовые блоки
    std::unordered_map<std::string, CFGBlock> CFGOptimizer::build_cfg_blocks(
        const lir::LIRFunctionPtr& fn,
        std::vector<std::string>& block_order) {

        std::unordered_map<std::string, CFGBlock> blocks;
        block_order.clear();

        if (!fn || fn->instructions.empty()) return blocks;

        std::unordered_set<std::string> used_labels;
        for (const auto& inst : fn->instructions) {
            if (inst.op == lir::Opcode::LABEL) {
                used_labels.insert(inst.label_target);
            }
        }

        int synth_suffix = 0;
        auto make_unique_label = [&](const std::string& base) {
            if (used_labels.find(base) == used_labels.end()) {
                used_labels.insert(base);
                return base;
            }
            std::string cand = base + "_" + std::to_string(synth_suffix++);
            while (used_labels.find(cand) != used_labels.end()) {
                cand = base + "_" + std::to_string(synth_suffix++);
            }
            used_labels.insert(cand);
            return cand;
        };

        std::string current_label = make_unique_label("entry_" + fn->name);
        CFGBlock current_bb;
        current_bb.label = current_label;
        bool has_explicit_label = false;

        for (size_t i = 0; i < fn->instructions.size(); ++i) {
            const auto& inst = fn->instructions[i];

            if (inst.op == lir::Opcode::LABEL) {
                if (!current_bb.instructions.empty() || has_explicit_label) {
                    blocks[current_bb.label] = std::move(current_bb);
                    block_order.push_back(current_label);
                    current_bb = CFGBlock();
                }
                current_label = inst.label_target;
                current_bb.label = current_label;
                has_explicit_label = true;
                continue;
            }

            current_bb.instructions.push_back(inst);

            if (inst.op == lir::Opcode::JMP || inst.op == lir::Opcode::JZ ||
                inst.op == lir::Opcode::JNZ || inst.op == lir::Opcode::RET) {
                blocks[current_bb.label] = std::move(current_bb);
                block_order.push_back(current_label);
                current_bb = CFGBlock();
                current_label = make_unique_label(
                    "block_" + std::to_string(i + 1));
                current_bb.label = current_label;
                has_explicit_label = false;
            }
        }

        if (!current_bb.instructions.empty() || has_explicit_label) {
            blocks[current_bb.label] = std::move(current_bb);
            block_order.push_back(current_label);
        }

        rebuild_edges(blocks, block_order);
        return blocks;
    }

    // Поиск достижимых блоков (BFS)
    void CFGOptimizer::compute_reachability(
        const std::string& entry_label,
        std::unordered_map<std::string, CFGBlock>& blocks) {
        for (auto& [_, bb] : blocks) {
            bb.is_reachable = false;
        }

        std::queue<std::string> q;
        std::unordered_set<std::string> visited;

        if (blocks.find(entry_label) != blocks.end()) {
            q.push(entry_label);
            visited.insert(entry_label);
        }

        while (!q.empty()) {
            std::string curr = q.front();
            q.pop();

            auto it = blocks.find(curr);
            if (it == blocks.end()) continue;
            it->second.is_reachable = true;

            for (const auto& succ : it->second.successors) {
                if (blocks.find(succ) != blocks.end() &&
                    visited.find(succ) == visited.end()) {
                    visited.insert(succ);
                    q.push(succ);
                }
            }
        }
    }

    // Удаление недостижимых блоков
    bool CFGOptimizer::eliminate_unreachable_blocks(
        std::unordered_map<std::string, CFGBlock>& blocks,
        std::vector<std::string>& block_order) {
        std::vector<std::string> dead;
        for (const auto& name : block_order) {
            auto it = blocks.find(name);
            if (it != blocks.end() && !it->second.is_reachable) {
                dead.push_back(name);
            }
        }

        if (dead.empty()) return false;

        for (const auto& d : dead) {
            blocks.erase(d);
        }

        std::vector<std::string> new_order;
        for (const auto& name : block_order) {
            if (blocks.find(name) != blocks.end()) {
                new_order.push_back(name);
            }
        }
        block_order = std::move(new_order);

        rebuild_edges(blocks, block_order);
        return true;
    }

    // Сворачивание константных переходов
    bool CFGOptimizer::fold_constant_branches(
        std::unordered_map<std::string, CFGBlock>& blocks) {
        bool changed = false;

        auto is_cmp_op = [](lir::Opcode op) {
            return op == lir::Opcode::CMP_EQ ||
                op == lir::Opcode::CMP_NE ||
                op == lir::Opcode::CMP_LT ||
                op == lir::Opcode::CMP_LE ||
                op == lir::Opcode::CMP_GT ||
                op == lir::Opcode::CMP_GE;
        };

        std::vector<std::string> block_names;
        block_names.reserve(blocks.size());
        for (const auto& [name, _] : blocks) {
            block_names.push_back(name);
        }
        std::sort(block_names.begin(), block_names.end());

        struct DeadCmpCandidate {
            std::string block_name;
            int vreg;
            size_t idx;
        };
        std::vector<DeadCmpCandidate> candidates;

        // Фаза 1: сворачивание константных JZ/JNZ
        for (const auto& name : block_names) {
            auto& bb = blocks.at(name);
            if (bb.instructions.empty()) continue;

            std::unordered_map<int, int64_t> local_consts;
            std::unordered_map<int, size_t> cmp_def_idx;

            auto get_val =
                [&](const lir::Operand& op) -> std::optional<int64_t> {
                if (op.kind == lir::Operand::Kind::IMM) {
                    return op.imm_val;
                }
                if (op.kind == lir::Operand::Kind::REG &&
                    op.reg == lir::RegID::VREG) {
                    auto it = local_consts.find(op.vreg_id);
                    if (it != local_consts.end()) return it->second;
                }
                return std::nullopt;
            };

            for (size_t idx = 0; idx + 1 < bb.instructions.size(); ++idx) {
                const auto& inst = bb.instructions[idx];
                if (inst.op != lir::Opcode::STORE &&
                    inst.dst.kind == lir::Operand::Kind::REG &&
                    inst.dst.reg == lir::RegID::VREG) {
                    int d = inst.dst.vreg_id;
                    local_consts.erase(d);
                    cmp_def_idx.erase(d);

                    if (inst.op == lir::Opcode::MOV) {
                        auto v = get_val(inst.src1);
                        if (v.has_value()) local_consts[d] = *v;
                    } else if (is_cmp_op(inst.op)) {
                        auto c1 = get_val(inst.src1);
                        auto c2 = get_val(inst.src2);
                        if (c1.has_value() && c2.has_value()) {
                            int64_t res = 0;
                            switch (inst.op) {
                                case lir::Opcode::CMP_EQ:
                                    res = (*c1 == *c2);
                                    break;
                                case lir::Opcode::CMP_NE:
                                    res = (*c1 != *c2);
                                    break;
                                case lir::Opcode::CMP_LT:
                                    res = (*c1 < *c2);
                                    break;
                                case lir::Opcode::CMP_LE:
                                    res = (*c1 <= *c2);
                                    break;
                                case lir::Opcode::CMP_GT:
                                    res = (*c1 > *c2);
                                    break;
                                case lir::Opcode::CMP_GE:
                                    res = (*c1 >= *c2);
                                    break;
                                default:
                                    break;
                            }
                            local_consts[d] = res;
                            cmp_def_idx[d] = idx;
                        }
                    }
                }
            }

            auto& last = bb.instructions.back();
            if (last.op == lir::Opcode::JZ || last.op == lir::Opcode::JNZ) {
                auto cond_val = get_val(last.src1);
                if (cond_val.has_value()) {
                    bool take_branch = (last.op == lir::Opcode::JZ)
                        ? (*cond_val == 0)
                        : (*cond_val != 0);
                    int cond_vreg =
                        (last.src1.kind == lir::Operand::Kind::REG &&
                        last.src1.reg == lir::RegID::VREG)
                            ? last.src1.vreg_id
                            : -1;

                    if (take_branch) {
                        last.op = lir::Opcode::JMP;
                        last.src1 = lir::Operand::none();
                        last.comment = "Константный переход";
                    } else {
                        bb.instructions.pop_back();
                    }

                    if (cond_vreg >= 0) {
                        auto cmp_it = cmp_def_idx.find(cond_vreg);
                        if (cmp_it != cmp_def_idx.end()) {
                            candidates.push_back(
                                {name, cond_vreg, cmp_it->second});
                        }
                    }

                    changed = true;
                }
            }
        }

        // Фаза 2: удаление неиспользуемых cmp
        auto inst_uses = [](const lir::Instruction& ins, int vreg) {
            auto uses = [vreg](const lir::Operand& o) {
                return o.kind == lir::Operand::Kind::REG &&
                    o.reg == lir::RegID::VREG &&
                    o.vreg_id == vreg;
            };
            return uses(ins.src1) || uses(ins.src2) ||
                (ins.op == lir::Opcode::STORE && uses(ins.dst));
        };

        for (const auto& cand : candidates) {
            auto& bb = blocks.at(cand.block_name);
            bool used_elsewhere = false;

            for (size_t k = cand.idx + 1; k < bb.instructions.size(); ++k) {
                if (inst_uses(bb.instructions[k], cand.vreg)) {
                    used_elsewhere = true;
                    break;
                }
            }

            if (!used_elsewhere) {
                for (const auto& other_name : block_names) {
                    if (other_name == cand.block_name) continue;
                    const auto& other_bb = blocks.at(other_name);
                    for (const auto& ins : other_bb.instructions) {
                        if (inst_uses(ins, cand.vreg)) {
                            used_elsewhere = true;
                            break;
                        }
                    }
                    if (used_elsewhere) break;
                }
            }

            if (!used_elsewhere && cand.idx < bb.instructions.size()) {
                bb.instructions.erase(
                    bb.instructions.begin() +
                    static_cast<ptrdiff_t>(cand.idx));
            }
        }

        return changed;
    }

    // Слияние линейных блоков
    bool CFGOptimizer::merge_linear_blocks(
        std::unordered_map<std::string, CFGBlock>& blocks,
        std::vector<std::string>& block_order) {
        bool changed = false;
        if (block_order.empty()) return false;
        const std::string entry_name = block_order.front();

        size_t i = 0;
        while (i < block_order.size()) {
            std::string b1_name = block_order[i];
            auto it1 = blocks.find(b1_name);
            if (it1 == blocks.end()) {
                ++i;
                continue;
            }

            auto& b1 = it1->second;
            bool b1_ends_cond = !b1.instructions.empty() &&
                (b1.instructions.back().op == lir::Opcode::JZ ||
                b1.instructions.back().op == lir::Opcode::JNZ);
            if (b1.successors.size() != 1 || b1_ends_cond) {
                ++i;
                continue;
            }

            std::string b2_name = b1.successors[0];
            if (b2_name == b1_name || b2_name == entry_name) {
                ++i;
                continue;
            }

            auto it2 = blocks.find(b2_name);
            if (it2 == blocks.end()) {
                ++i;
                continue;
            }

            auto& b2 = it2->second;
            if (b2.predecessors.size() != 1 ||
                b2.predecessors[0] != b1_name) {
                ++i;
                continue;
            }

            // Проверка неявного fallthrough из b2
            std::string fall_target;
            bool b2_ends_uncond = !b2.instructions.empty() &&
                (b2.instructions.back().op == lir::Opcode::RET ||
                b2.instructions.back().op == lir::Opcode::JMP);
            bool b2_ends_cond = !b2.instructions.empty() &&
                (b2.instructions.back().op == lir::Opcode::JZ ||
                b2.instructions.back().op == lir::Opcode::JNZ);
            if (!b2_ends_uncond && !b2.successors.empty()) {
                fall_target = b2.successors.back();
            }

            // Не сливать, если b2 кончается JZ/JNZ с несмежным fallthrough
            if (b2_ends_cond && !fall_target.empty()) {
                size_t next_idx = i + 1;
                if (next_idx < block_order.size() &&
                    block_order[next_idx] == b2_name) {
                    ++next_idx;
                }
                if (next_idx >= block_order.size() ||
                    block_order[next_idx] != fall_target) {
                    ++i;
                    continue;
                }
            }

            if (!b1.instructions.empty() &&
                b1.instructions.back().op == lir::Opcode::JMP &&
                b1.instructions.back().label_target == b2_name) {
                b1.instructions.pop_back();
            }

            b1.instructions.insert(
                b1.instructions.end(),
                b2.instructions.begin(),
                b2.instructions.end());
            b1.successors = b2.successors;

            blocks.erase(b2_name);
            block_order.erase(
                std::remove(
                    block_order.begin(),
                    block_order.end(),
                    b2_name),
                block_order.end());

            size_t b1_pos = 0;
            for (size_t k = 0; k < block_order.size(); ++k) {
                if (block_order[k] == b1_name) {
                    b1_pos = k;
                    break;
                }
            }

            if (!fall_target.empty()) {
                bool next_matches = (b1_pos + 1 < block_order.size() &&
                    block_order[b1_pos + 1] == fall_target);
                if (!next_matches) {
                    b1.instructions.push_back({
                        lir::Opcode::JMP,
                        lir::Operand::none(),
                        lir::Operand::none(),
                        lir::Operand::none(),
                        fall_target,
                        ""});
                }
            }

            rebuild_edges(blocks, block_order);
            changed = true;
            i = b1_pos;
        }

        return changed;
    }

    // Оптимизация CFG до схождения
    bool CFGOptimizer::optimize_function(lir::LIRFunctionPtr fn) {
        if (!fn || fn->instructions.empty()) return false;

        bool overall_changed = false;

        for (int iter = 0; iter < 10; ++iter) {
            std::vector<std::string> block_order;
            auto blocks = build_cfg_blocks(fn, block_order);
            if (blocks.empty()) break;

            bool changed = false;

            if (fold_constant_branches(blocks)) {
                changed = true;
            }

            rebuild_edges(blocks, block_order);
            compute_reachability(block_order.front(), blocks);

            if (eliminate_unreachable_blocks(blocks, block_order)) {
                changed = true;
            }
            if (merge_linear_blocks(blocks, block_order)) {
                changed = true;
            }

            if (!changed) break;
            overall_changed = true;

            // Восстановление инструкций из блоков
            fn->instructions.clear();
            for (size_t b_idx = 0; b_idx < block_order.size(); ++b_idx) {
                const auto& bname = block_order[b_idx];
                auto it = blocks.find(bname);
                if (it == blocks.end()) continue;

                if (!it->second.predecessors.empty() || b_idx > 0) {
                    lir::Instruction lbl;
                    lbl.op = lir::Opcode::LABEL;
                    lbl.label_target = bname;
                    fn->instructions.push_back(lbl);
                }

                for (const auto& inst : it->second.instructions) {
                    fn->instructions.push_back(inst);
                }
            }
        }

        return overall_changed;
    }

} // namespace to_lang::opt
