#include "local_opt.hpp"
#include <algorithm>
#include <limits>

namespace to_lang::opt {

    bool LocalOptimizer::optimize_unit(lir::LIRTranslationUnitPtr unit) {
        if (!unit) return false;
        bool changed = false;
        for (auto& fn : unit->functions) {
            changed |= optimize_function(fn);
        }
        return changed;
    }

    bool LocalOptimizer::optimize_function(lir::LIRFunctionPtr fn) {
        if (!fn || fn->instructions.empty()) return false;

        bool overall_changed = false;

        // Нарезка инструкций на базовые блоки
        std::vector<std::vector<lir::Instruction>> blocks;
        std::vector<lir::Instruction> current_block;

        for (const auto& inst : fn->instructions) {
            if (inst.op == lir::Opcode::LABEL && !current_block.empty()) {
                blocks.push_back(std::move(current_block));
                current_block.clear();
            }

            current_block.push_back(inst);

            if (inst.op == lir::Opcode::JMP || inst.op == lir::Opcode::JZ ||
                inst.op == lir::Opcode::JNZ || inst.op == lir::Opcode::RET) {
                blocks.push_back(std::move(current_block));
                current_block.clear();
            }
        }
        if (!current_block.empty()) {
            blocks.push_back(std::move(current_block));
        }

        const size_t num_blocks = blocks.size();
        std::unordered_map<std::string, size_t> label_to_block;
        for (size_t b = 0; b < num_blocks; ++b) {
            if (!blocks[b].empty() && blocks[b][0].op == lir::Opcode::LABEL) {
                label_to_block[blocks[b][0].label_target] = b;
            }
        }

        // Построение рёбер переходов между базовыми блоками для межблочной живучести
        std::vector<std::vector<size_t>> succs(num_blocks);
        for (size_t b = 0; b < num_blocks; ++b) {
            if (blocks[b].empty()) {
                if (b + 1 < num_blocks) succs[b].push_back(b + 1);
                continue;
            }
            const auto& last = blocks[b].back();
            if (last.op == lir::Opcode::RET) {
                // Выход из функции
            } else if (last.op == lir::Opcode::JMP) {
                auto it = label_to_block.find(last.label_target);
                if (it != label_to_block.end()) succs[b].push_back(it->second);
            } else if (last.op == lir::Opcode::JZ || last.op == lir::Opcode::JNZ) {
                auto it = label_to_block.find(last.label_target);
                if (it != label_to_block.end()) succs[b].push_back(it->second);
                if (b + 1 < num_blocks) succs[b].push_back(b + 1);
            } else {
                if (b + 1 < num_blocks) succs[b].push_back(b + 1);
            }
        }

        // Итеративная оптимизация до неподвижной точки
        for (int iter = 0; iter < 10; ++iter) {
            bool pass_changed = false;

            // Внутриблочное распространение и свёртка констант
            for (auto& bb : blocks) {
                std::unordered_map<int, int64_t> const_map;
                std::unordered_map<int, int> copy_map;
                pass_changed |= propagate_constants(bb, const_map, copy_map);
            }

            // Анализ живучести (use / def / live_in / live_out) по CFG
            std::vector<std::unordered_set<int>> use_set(num_blocks);
            std::vector<std::unordered_set<int>> def_set(num_blocks);
            for (size_t b = 0; b < num_blocks; ++b) {
                for (const auto& inst : blocks[b]) {
                    auto record_use = [&](const lir::Operand& op) {
                        if (op.kind == lir::Operand::Kind::REG && op.reg == lir::RegID::VREG) {
                            if (def_set[b].find(op.vreg_id) == def_set[b].end()) {
                                use_set[b].insert(op.vreg_id);
                            }
                        }
                    };
                    record_use(inst.src1);
                    record_use(inst.src2);
                    // Для STORE dst является адресом чтения, а не перезаписываемым результатом
                    if (inst.op == lir::Opcode::STORE) {
                        record_use(inst.dst);
                    } else if (inst.dst.kind == lir::Operand::Kind::REG && inst.dst.reg == lir::RegID::VREG) {
                        def_set[b].insert(inst.dst.vreg_id);
                    }
                }
            }

            std::vector<std::unordered_set<int>> live_in(num_blocks);
            std::vector<std::unordered_set<int>> live_out(num_blocks);
            bool liveness_changed = true;
            while (liveness_changed) {
                liveness_changed = false;
                for (int b = static_cast<int>(num_blocks) - 1; b >= 0; --b) {
                    std::unordered_set<int> new_out;
                    for (size_t s : succs[b]) {
                        new_out.insert(live_in[s].begin(), live_in[s].end());
                    }
                    std::unordered_set<int> new_in = use_set[b];
                    for (int v : new_out) {
                        if (def_set[b].find(v) == def_set[b].end()) {
                            new_in.insert(v);
                        }
                    }
                    if (new_out != live_out[b] || new_in != live_in[b]) {
                        live_out[b] = std::move(new_out);
                        live_in[b] = std::move(new_in);
                        liveness_changed = true;
                    }
                }
            }

            // Удаление мертвого кода в каждом базовом блоке с учетом live_out
            for (size_t b = 0; b < num_blocks; ++b) {
                pass_changed |= eliminate_dead_code(blocks[b], live_out[b]);
            }

            if (!pass_changed) break;
            overall_changed = true;
        }

        // Сборка инструкций обратно в функцию
        fn->instructions.clear();
        for (const auto& bb : blocks) {
            for (const auto& inst : bb) {
                fn->instructions.push_back(inst);
            }
        }

        return overall_changed;
    }

    std::optional<int64_t> LocalOptimizer::resolve_const(const lir::Operand& op,
                                                         const std::unordered_map<int, int64_t>& const_map) {
        if (op.kind == lir::Operand::Kind::IMM) {
            return op.imm_val;
        }
        if (op.kind == lir::Operand::Kind::REG && op.reg == lir::RegID::VREG) {
            auto it = const_map.find(op.vreg_id);
            if (it != const_map.end()) {
                return it->second;
            }
        }
        return std::nullopt;
    }

    bool LocalOptimizer::has_side_effects(const lir::Instruction& inst) {
        switch (inst.op) {
            case lir::Opcode::CALL:
            case lir::Opcode::CALL_PTR:
            case lir::Opcode::STORE:
            case lir::Opcode::RET:
            case lir::Opcode::JMP:
            case lir::Opcode::JZ:
            case lir::Opcode::JNZ:
            case lir::Opcode::LABEL:
                return true;
            default:
                break;
        }

        // Инструкция сохраняется при наличии побочных эффектов или записи в аппаратный регистр / память
        if (inst.dst.kind == lir::Operand::Kind::MEM) {
            return true;
        }
        if (inst.dst.kind == lir::Operand::Kind::REG && inst.dst.reg != lir::RegID::VREG) {
            return true;
        }

        return false;
    }

    bool LocalOptimizer::fold_and_simplify(lir::Instruction& inst,
                                           const std::unordered_map<int, int64_t>& const_map) {
        auto c1 = resolve_const(inst.src1, const_map);
        auto c2 = resolve_const(inst.src2, const_map);

        // Свёртка унарных операций
        if (c1.has_value() && (inst.op == lir::Opcode::NEG || inst.op == lir::Opcode::NOT)) {
            int64_t res = (inst.op == lir::Opcode::NEG)
                ? static_cast<int64_t>(0ULL - static_cast<uint64_t>(*c1))
                : (*c1 == 0 ? 1 : 0);
            inst.op = lir::Opcode::MOV;
            inst.src1 = lir::Operand::make_imm(res);
            inst.src2 = lir::Operand::none();
            inst.comment = "Константная свёртка";
            return true;
        }

        // Полная свёртка двух констант
        if (c1.has_value() && c2.has_value()) {
            int64_t v1 = *c1;
            int64_t v2 = *c2;
            int64_t res = 0;
            bool ok = true;

            switch (inst.op) {
                case lir::Opcode::ADD:
                    res = static_cast<int64_t>(static_cast<uint64_t>(v1) + static_cast<uint64_t>(v2));
                    break;
                case lir::Opcode::SUB:
                    res = static_cast<int64_t>(static_cast<uint64_t>(v1) - static_cast<uint64_t>(v2));
                    break;
                case lir::Opcode::MUL:
                    res = static_cast<int64_t>(static_cast<uint64_t>(v1) * static_cast<uint64_t>(v2));
                    break;
                case lir::Opcode::DIV:
                    if (v2 != 0 && !(v1 == std::numeric_limits<int64_t>::min() && v2 == -1)) {
                        res = v1 / v2;
                    } else {
                        ok = false;
                    }
                    break;
                case lir::Opcode::MOD:
                    if (v2 != 0 && !(v1 == std::numeric_limits<int64_t>::min() && v2 == -1)) {
                        res = v1 % v2;
                    } else {
                        ok = false;
                    }
                    break;
                case lir::Opcode::AND: res = v1 & v2; break;
                case lir::Opcode::OR:  res = v1 | v2; break;
                case lir::Opcode::XOR: res = v1 ^ v2; break;
                case lir::Opcode::SHL:
                    if (v2 >= 0 && v2 < 64) {
                        res = static_cast<int64_t>(
                            static_cast<uint64_t>(v1) << static_cast<uint64_t>(v2));
                    } else {
                        ok = false;
                    }
                    break;
                case lir::Opcode::SHR:
                    if (v2 >= 0 && v2 < 64) {
                        res = static_cast<int64_t>(
                            static_cast<uint64_t>(v1) >> static_cast<uint64_t>(v2));
                    } else {
                        ok = false;
                    }
                    break;
                case lir::Opcode::CMP_EQ: res = (v1 == v2); break;
                case lir::Opcode::CMP_NE: res = (v1 != v2); break;
                case lir::Opcode::CMP_LT: res = (v1 < v2); break;
                case lir::Opcode::CMP_LE: res = (v1 <= v2); break;
                case lir::Opcode::CMP_GT: res = (v1 > v2); break;
                case lir::Opcode::CMP_GE: res = (v1 >= v2); break;
                default: ok = false; break;
            }

            if (ok) {
                inst.op = lir::Opcode::MOV;
                inst.src1 = lir::Operand::make_imm(res);
                inst.src2 = lir::Operand::none();
                inst.comment = "Константная свёртка";
                return true;
            }
        }

        // Алгебраические тождества с правым константным операндом
        if (c2.has_value()) {
            int64_t v2 = *c2;

            if ((inst.op == lir::Opcode::ADD || inst.op == lir::Opcode::SUB ||
                 inst.op == lir::Opcode::OR || inst.op == lir::Opcode::XOR) && v2 == 0) {
                inst.op = lir::Opcode::MOV;
                inst.src2 = lir::Operand::none();
                inst.comment = "Алгебраическое упрощение с 0";
                return true;
            }
            if ((inst.op == lir::Opcode::MUL || inst.op == lir::Opcode::DIV) && v2 == 1) {
                inst.op = lir::Opcode::MOV;
                inst.src2 = lir::Operand::none();
                inst.comment = "Алгебраическое упрощение с 1";
                return true;
            }
            if ((inst.op == lir::Opcode::MUL || inst.op == lir::Opcode::AND) && v2 == 0) {
                inst.op = lir::Opcode::MOV;
                inst.src1 = lir::Operand::make_imm(0);
                inst.src2 = lir::Operand::none();
                inst.comment = "Алгебраическое зануление";
                return true;
            }
            if (inst.op == lir::Opcode::MUL && (v2 == 2 || v2 == 4 || v2 == 8 || v2 == 16)) {
                int shift = (v2 == 2) ? 1 : (v2 == 4 ? 2 : (v2 == 8 ? 3 : 4));
                inst.op = lir::Opcode::SHL;
                inst.src2 = lir::Operand::make_imm(shift);
                inst.comment = "Понижение силы MUL -> SHL";
                return true;
            }
        }

        // Коммутативные алгебраические тождества с левым константным операндом
        if (c1.has_value()) {
            int64_t v1 = *c1;

            if ((inst.op == lir::Opcode::ADD || inst.op == lir::Opcode::OR || inst.op == lir::Opcode::XOR) && v1 == 0) {
                inst.op = lir::Opcode::MOV;
                inst.src1 = inst.src2;
                inst.src2 = lir::Operand::none();
                inst.comment = "Алгебраическое упрощение с 0";
                return true;
            }
            if (inst.op == lir::Opcode::MUL && v1 == 1) {
                inst.op = lir::Opcode::MOV;
                inst.src1 = inst.src2;
                inst.src2 = lir::Operand::none();
                inst.comment = "Алгебраическое упрощение с 1";
                return true;
            }
            if ((inst.op == lir::Opcode::MUL || inst.op == lir::Opcode::AND) && v1 == 0) {
                inst.op = lir::Opcode::MOV;
                inst.src1 = lir::Operand::make_imm(0);
                inst.src2 = lir::Operand::none();
                inst.comment = "Алгебраическое зануление";
                return true;
            }
            if (inst.op == lir::Opcode::MUL && (v1 == 2 || v1 == 4 || v1 == 8 || v1 == 16)) {
                int shift = (v1 == 2) ? 1 : (v1 == 4 ? 2 : (v1 == 8 ? 3 : 4));
                inst.op = lir::Opcode::SHL;
                inst.src1 = inst.src2;
                inst.src2 = lir::Operand::make_imm(shift);
                inst.comment = "Понижение силы MUL -> SHL";
                return true;
            }
        }

        // Тождества над одинаковыми операндами
        if (inst.src1.kind == lir::Operand::Kind::REG && inst.src2.kind == lir::Operand::Kind::REG &&
            inst.src1.reg == inst.src2.reg && inst.src1.vreg_id == inst.src2.vreg_id) {

            if (inst.op == lir::Opcode::SUB || inst.op == lir::Opcode::XOR) {
                inst.op = lir::Opcode::MOV;
                inst.src1 = lir::Operand::make_imm(0);
                inst.src2 = lir::Operand::none();
                inst.comment = "Упрощение X - X / X ^ X";
                return true;
            }
            if (inst.op == lir::Opcode::AND || inst.op == lir::Opcode::OR) {
                inst.op = lir::Opcode::MOV;
                inst.src2 = lir::Operand::none();
                inst.comment = "Упрощение X & X / X | X";
                return true;
            }
        }

        return false;
    }

    bool LocalOptimizer::propagate_constants(std::vector<lir::Instruction>& instrs,
                                             std::unordered_map<int, int64_t>& const_map,
                                             std::unordered_map<int, int>& copy_map) {
        bool changed = false;

        for (auto& inst : instrs) {
            // Подстановка копий регистров в читаемые операнды
            auto subst_copy = [&](lir::Operand& op) {
                if (op.kind == lir::Operand::Kind::REG && op.reg == lir::RegID::VREG) {
                    auto it = copy_map.find(op.vreg_id);
                    if (it != copy_map.end() && it->second != op.vreg_id) {
                        op.vreg_id = it->second;
                        changed = true;
                    }
                }
            };
            subst_copy(inst.src1);
            subst_copy(inst.src2);
            if (inst.op == lir::Opcode::STORE) {
                subst_copy(inst.dst);
            }

            // Подстановка известных констант в читаемые операнды
            if (inst.op != lir::Opcode::LOAD &&
                inst.op != lir::Opcode::LEA &&
                inst.op != lir::Opcode::CALL_PTR) {
                auto c1 = resolve_const(inst.src1, const_map);
                if (c1.has_value() && inst.src1.kind == lir::Operand::Kind::REG) {
                    inst.src1 = lir::Operand::make_imm(*c1);
                    changed = true;
                }
            }
            if (inst.op != lir::Opcode::MOV) {
                auto c2 = resolve_const(inst.src2, const_map);
                if (c2.has_value() && inst.src2.kind == lir::Operand::Kind::REG) {
                    inst.src2 = lir::Operand::make_imm(*c2);
                    changed = true;
                }
            }

            // Сворачивание и упрощение
            changed |= fold_and_simplify(inst, const_map);

            // Инвалидация старых фактов и обновление таблиц при перезаписи vreg
            if (inst.op != lir::Opcode::STORE &&
                inst.dst.kind == lir::Operand::Kind::REG && inst.dst.reg == lir::RegID::VREG) {
                int dst_vreg = inst.dst.vreg_id;

                const_map.erase(dst_vreg);
                copy_map.erase(dst_vreg);
                for (auto it = copy_map.begin(); it != copy_map.end(); ) {
                    if (it->second == dst_vreg) {
                        it = copy_map.erase(it);
                    } else {
                        ++it;
                    }
                }

                if (inst.op == lir::Opcode::MOV) {
                    if (inst.src1.kind == lir::Operand::Kind::IMM) {
                        const_map[dst_vreg] = inst.src1.imm_val;
                    } else if (inst.src1.kind == lir::Operand::Kind::REG &&
                               inst.src1.reg == lir::RegID::VREG &&
                               inst.src1.vreg_id != dst_vreg) {
                        copy_map[dst_vreg] = inst.src1.vreg_id;
                    }
                }
            }
        }

        return changed;
    }

    bool LocalOptimizer::eliminate_dead_code(std::vector<lir::Instruction>& instrs,
                                             const std::unordered_set<int>& live_out) {
        // Обратный проход для нахождения неиспользуемых вычислений
        std::unordered_set<int> live_vregs = live_out;
        std::vector<bool> keep(instrs.size(), false);
        bool removed_any = false;

        for (int i = static_cast<int>(instrs.size()) - 1; i >= 0; --i) {
            const auto& inst = instrs[i];

            // Избыточное самоприсваивание mov vX, vX
            if (inst.op == lir::Opcode::MOV &&
                inst.dst.kind == lir::Operand::Kind::REG && inst.src1.kind == lir::Operand::Kind::REG &&
                inst.dst.reg == lir::RegID::VREG && inst.src1.reg == lir::RegID::VREG &&
                inst.dst.vreg_id == inst.src1.vreg_id) {
                removed_any = true;
                continue;
            }

            bool is_live = has_side_effects(inst);

            if (!is_live && inst.dst.kind == lir::Operand::Kind::REG && inst.dst.reg == lir::RegID::VREG) {
                if (live_vregs.find(inst.dst.vreg_id) != live_vregs.end()) {
                    is_live = true;
                }
            }

            if (is_live) {
                keep[i] = true;

                if (inst.op == lir::Opcode::STORE) {
                    if (inst.dst.kind == lir::Operand::Kind::REG && inst.dst.reg == lir::RegID::VREG) {
                        live_vregs.insert(inst.dst.vreg_id);
                    }
                } else if (inst.dst.kind == lir::Operand::Kind::REG && inst.dst.reg == lir::RegID::VREG) {
                    live_vregs.erase(inst.dst.vreg_id);
                }

                if (inst.src1.kind == lir::Operand::Kind::REG && inst.src1.reg == lir::RegID::VREG) {
                    live_vregs.insert(inst.src1.vreg_id);
                }
                if (inst.src2.kind == lir::Operand::Kind::REG && inst.src2.reg == lir::RegID::VREG) {
                    live_vregs.insert(inst.src2.vreg_id);
                }
            } else {
                removed_any = true;
            }
        }

        if (removed_any) {
            std::vector<lir::Instruction> filtered;
            for (size_t i = 0; i < instrs.size(); ++i) {
                if (keep[i]) {
                    filtered.push_back(instrs[i]);
                }
            }
            instrs = std::move(filtered);
        }

        return removed_any;
    }

} // namespace to_lang::opt
