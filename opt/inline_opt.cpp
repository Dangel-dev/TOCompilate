#include "inline_opt.hpp"
#include <algorithm>
#include <queue>

namespace to_lang::opt {

    namespace {

        bool is_vreg(const lir::Operand& op) {
            return op.kind == lir::Operand::Kind::REG &&
                op.reg == lir::RegID::VREG;
        }

        bool is_reg(const lir::Operand& op, lir::RegID id) {
            return op.kind == lir::Operand::Kind::REG && op.reg == id;
        }

        bool is_mem(const lir::Operand& op, lir::RegID base, int offset) {
            return op.kind == lir::Operand::Kind::MEM &&
                op.base_reg == base &&
                op.mem_offset == offset;
        }

        // Длина стандартного пролога LIR (0, 2 или 3)
        size_t detect_prologue_len(const std::vector<lir::Instruction>& instrs) {
            if (instrs.size() >= 2 &&
                instrs[0].op == lir::Opcode::STORE &&
                is_mem(instrs[0].dst, lir::RegID::SP, -8) &&
                is_reg(instrs[0].src1, lir::RegID::BP) &&
                instrs[1].op == lir::Opcode::MOV &&
                is_reg(instrs[1].dst, lir::RegID::BP) &&
                is_reg(instrs[1].src1, lir::RegID::SP)) {

                if (instrs.size() >= 3 &&
                    instrs[2].op == lir::Opcode::SUB &&
                    is_reg(instrs[2].dst, lir::RegID::SP) &&
                    is_reg(instrs[2].src1, lir::RegID::SP) &&
                    instrs[2].src2.kind == lir::Operand::Kind::IMM) {
                    return 3;
                }
                return 2;
            }
            return 0;
        }

        // Проверка стандартного эпилога перед RET
        bool is_standard_epilogue(
            const std::vector<lir::Instruction>& instrs,
            size_t i) {
            return i + 2 < instrs.size() &&
                instrs[i].op == lir::Opcode::MOV &&
                is_reg(instrs[i].dst, lir::RegID::SP) &&
                is_reg(instrs[i].src1, lir::RegID::BP) &&
                instrs[i + 1].op == lir::Opcode::LOAD &&
                is_reg(instrs[i + 1].dst, lir::RegID::BP) &&
                is_mem(instrs[i + 1].src1, lir::RegID::SP, -8) &&
                instrs[i + 2].op == lir::Opcode::RET;
        }

        // Синхронизация счётчика next_vreg_id
        void sync_next_vreg_id(const lir::LIRFunctionPtr& fn) {
            int max_id = fn->next_vreg_id - 1;
            auto check = [&](const lir::Operand& op) {
                if (is_vreg(op) && op.vreg_id > max_id) {
                    max_id = op.vreg_id;
                }
            };
            for (const auto& inst : fn->instructions) {
                check(inst.dst);
                check(inst.src1);
                check(inst.src2);
            }
            fn->next_vreg_id = max_id + 1;
        }

        // Расширение стекового кадра в прологе caller
        void update_caller_frame_prologue(
            const lir::LIRFunctionPtr& caller,
            int new_stack_size) {
            if (new_stack_size <= 0) return;

            auto& instrs = caller->instructions;
            size_t plen = detect_prologue_len(instrs);
            if (plen == 3) {
                instrs[2].src2.imm_val = new_stack_size;
            } else if (plen == 2) {
                lir::Instruction sub_sp{
                    lir::Opcode::SUB,
                    lir::Operand::make_reg(lir::RegID::SP),
                    lir::Operand::make_reg(lir::RegID::SP),
                    lir::Operand::make_imm(new_stack_size),
                    "",
                    "Выделение стека"
                };
                instrs.insert(instrs.begin() + 2, sub_sp);
            }
        }

        // Оценка числа операций подставляемого тела
        size_t estimate_inlined_ops(const lir::LIRFunctionPtr& callee) {
            const auto& instrs = callee->instructions;
            size_t start = detect_prologue_len(instrs);
            size_t ops = 0;

            for (size_t i = start; i < instrs.size(); ++i) {
                if (is_standard_epilogue(instrs, i)) {
                    i += 1;
                    continue;
                }
                if (instrs[i].op == lir::Opcode::LABEL) continue;
                if (instrs[i].op == lir::Opcode::RET) {
                    if (i + 1 < instrs.size()) {
                        ops += 1;
                    }
                    continue;
                }
                ops += 1;
            }
            return ops;
        }

    } // namespace

    size_t InlineOptimizer::count_operations(const lir::LIRFunctionPtr& fn) {
        if (!fn) return 0;
        size_t count = 0;
        for (const auto& inst : fn->instructions) {
            if (inst.op != lir::Opcode::LABEL) {
                ++count;
            }
        }
        return count;
    }

    CallGraph InlineOptimizer::build_call_graph(
        const lir::LIRTranslationUnitPtr& unit) {
        CallGraph cg;
        if (!unit) return cg;

        std::unordered_set<std::string> defined;
        for (const auto& fn : unit->functions) {
            if (!fn) continue;
            defined.insert(fn->name);
            cg.nodes.push_back(fn->name);
            cg.callees[fn->name];
        }

        for (const auto& fn : unit->functions) {
            if (!fn) continue;
            for (const auto& inst : fn->instructions) {
                if (inst.op == lir::Opcode::CALL &&
                    defined.find(inst.label_target) != defined.end()) {
                    cg.callees[fn->name].insert(inst.label_target);
                }
            }
        }

        return cg;
    }

    std::unordered_set<std::string> InlineOptimizer::find_recursive_functions(
        const CallGraph& cg) {
        std::unordered_set<std::string> recursive;

        for (const auto& start : cg.nodes) {
            std::queue<std::string> q;
            std::unordered_set<std::string> visited;

            auto it = cg.callees.find(start);
            if (it == cg.callees.end()) continue;

            for (const auto& next : it->second) {
                if (next == start) {
                    recursive.insert(start);
                    break;
                }
                if (visited.insert(next).second) {
                    q.push(next);
                }
            }

            if (recursive.count(start)) continue;

            while (!q.empty()) {
                std::string curr = q.front();
                q.pop();

                auto c_it = cg.callees.find(curr);
                if (c_it == cg.callees.end()) continue;

                for (const auto& next : c_it->second) {
                    if (next == start) {
                        recursive.insert(start);
                        break;
                    }
                    if (visited.insert(next).second) {
                        q.push(next);
                    }
                }
                if (recursive.count(start)) break;
            }
        }

        return recursive;
    }

    std::vector<std::string> InlineOptimizer::compute_bottom_up_order(
        const CallGraph& cg) {
        std::unordered_set<std::string> visited;
        std::vector<std::string> order;

        auto dfs = [&](auto&& self, const std::string& node) -> void {
            visited.insert(node);
            auto it = cg.callees.find(node);
            if (it != cg.callees.end()) {
                std::vector<std::string> sorted_callees(
                    it->second.begin(),
                    it->second.end());
                std::sort(sorted_callees.begin(), sorted_callees.end());
                for (const auto& next : sorted_callees) {
                    if (visited.find(next) == visited.end()) {
                        self(self, next);
                    }
                }
            }
            order.push_back(node);
        };

        for (const auto& node : cg.nodes) {
            if (visited.find(node) == visited.end()) {
                dfs(dfs, node);
            }
        }

        return order;
    }

    bool InlineOptimizer::inline_call_site(
        const lir::LIRFunctionPtr& caller,
        size_t call_idx,
        const lir::LIRFunctionPtr& callee,
        int site_id) {
        if (!caller || !callee || call_idx >= caller->instructions.size()) {
            return false;
        }
        if (caller->instructions[call_idx].op != lir::Opcode::CALL) {
            return false;
        }
        if (callee->frame.total_stack_size > 0 &&
            detect_prologue_len(caller->instructions) == 0) {
            return false;
        }

        sync_next_vreg_id(caller);

        const auto& src_instrs = callee->instructions;
        size_t start_idx = detect_prologue_len(src_instrs);

        // Подбор уникального префикса меток без коллизий
        std::unordered_set<std::string> existing_labels;
        for (const auto& inst : caller->instructions) {
            if (inst.op == lir::Opcode::LABEL) {
                existing_labels.insert(inst.label_target);
            }
        }

        int sid = site_id;
        std::string prefix;
        std::string exit_label;
        for (;;) {
            prefix = "inl_" + callee->name + "_" + std::to_string(sid) + "_";
            exit_label = prefix + "exit";
            bool collision =
                existing_labels.find(exit_label) != existing_labels.end();
            if (!collision) {
                for (size_t i = start_idx; i < src_instrs.size(); ++i) {
                    if (src_instrs[i].op == lir::Opcode::LABEL &&
                        existing_labels.find(
                            prefix + src_instrs[i].label_target) !=
                        existing_labels.end()) {
                        collision = true;
                        break;
                    }
                }
            }
            if (!collision) break;
            ++sid;
        }

        // Слияние стекового кадра при наличии слотов в callee
        int frame_shift = 0;
        bool caller_prologue_inserted = false;
        if (callee->frame.total_stack_size > 0) {
            frame_shift = (caller->frame.total_stack_size > 0)
                ? caller->frame.total_stack_size
                : 8;
            int new_total = frame_shift + callee->frame.total_stack_size;

            size_t prev_caller_size = caller->instructions.size();
            caller->frame.total_stack_size = new_total;
            for (const auto& slot : callee->frame.slots) {
                lir::StackSlot shifted = slot;
                shifted.name = prefix + slot.name;
                shifted.offset = slot.offset - frame_shift;
                caller->frame.slots.push_back(std::move(shifted));
            }
            update_caller_frame_prologue(caller, new_total);
            if (caller->instructions.size() > prev_caller_size) {
                caller_prologue_inserted = true;
            }
        }

        if (caller_prologue_inserted) {
            ++call_idx;
        }

        // Карта переименования меток callee
        std::unordered_map<std::string, std::string> label_map;
        for (size_t i = start_idx; i < src_instrs.size(); ++i) {
            if (src_instrs[i].op == lir::Opcode::LABEL) {
                label_map[src_instrs[i].label_target] =
                    prefix + src_instrs[i].label_target;
            }
        }

        // Карта переименования vreg и сдвига стековых смещений
        std::unordered_map<int, int> vreg_map;
        auto remap_operand = [&](lir::Operand& op) {
            if (is_vreg(op)) {
                auto it = vreg_map.find(op.vreg_id);
                if (it == vreg_map.end()) {
                    int fresh = caller->alloc_vreg();
                    vreg_map[op.vreg_id] = fresh;
                    op.vreg_id = fresh;
                } else {
                    op.vreg_id = it->second;
                }
            } else if (frame_shift > 0 &&
                op.kind == lir::Operand::Kind::MEM &&
                op.base_reg == lir::RegID::BP) {
                op.mem_offset -= frame_shift;
            }
        };

        std::vector<lir::Instruction> inlined_body;
        bool need_exit_label = false;

        for (size_t i = start_idx; i < src_instrs.size(); ++i) {
            if (is_standard_epilogue(src_instrs, i)) {
                i += 1;
                continue;
            }

            lir::Instruction inst = src_instrs[i];

            if (inst.op == lir::Opcode::RET) {
                if (i + 1 < src_instrs.size()) {
                    lir::Instruction jmp_exit{
                        lir::Opcode::JMP,
                        lir::Operand::none(),
                        lir::Operand::none(),
                        lir::Operand::none(),
                        exit_label,
                        "Выход из " + callee->name
                    };
                    inlined_body.push_back(std::move(jmp_exit));
                    need_exit_label = true;
                }
                continue;
            }

            remap_operand(inst.dst);
            remap_operand(inst.src1);
            remap_operand(inst.src2);

            if (inst.op == lir::Opcode::LABEL ||
                inst.op == lir::Opcode::JMP ||
                inst.op == lir::Opcode::JZ ||
                inst.op == lir::Opcode::JNZ) {
                auto lit = label_map.find(inst.label_target);
                if (lit != label_map.end()) {
                    inst.label_target = lit->second;
                }
            }

            inlined_body.push_back(std::move(inst));
        }

        if (need_exit_label) {
            lir::Instruction lbl{
                lir::Opcode::LABEL,
                lir::Operand::none(),
                lir::Operand::none(),
                lir::Operand::none(),
                exit_label,
                ""
            };
            inlined_body.push_back(std::move(lbl));
        }

        // Замена CALL на тело callee
        auto& dst_instrs = caller->instructions;
        dst_instrs.erase(
            dst_instrs.begin() + static_cast<ptrdiff_t>(call_idx));
        dst_instrs.insert(
            dst_instrs.begin() + static_cast<ptrdiff_t>(call_idx),
            inlined_body.begin(),
            inlined_body.end());

        return true;
    }

    bool InlineOptimizer::optimize_unit(
        lir::LIRTranslationUnitPtr unit,
        const InlineConfig& config) {
        if (!unit || unit->functions.empty()) return false;

        std::unordered_map<std::string, lir::LIRFunctionPtr> func_map;
        for (const auto& fn : unit->functions) {
            if (!fn) continue;
            func_map[fn->name] = fn;
        }

        auto cg = build_call_graph(unit);
        auto recursive_funcs = find_recursive_functions(cg);
        auto order = compute_bottom_up_order(cg);

        bool overall_changed = false;
        int site_counter = 0;

        for (const auto& caller_name : order) {
            auto caller_it = func_map.find(caller_name);
            if (caller_it == func_map.end()) continue;
            auto caller = caller_it->second;

            size_t idx = 0;
            while (idx < caller->instructions.size()) {
                const auto& inst = caller->instructions[idx];
                if (inst.op != lir::Opcode::CALL) {
                    ++idx;
                    continue;
                }

                const std::string target = inst.label_target;
                auto callee_it = func_map.find(target);
                if (callee_it == func_map.end()) {
                    ++idx;
                    continue;
                }

                // Защита от рекурсии
                if (target == caller->name ||
                    recursive_funcs.count(target) > 0) {
                    ++idx;
                    continue;
                }

                const auto& callee = callee_it->second;
                size_t callee_ops = count_operations(callee);
                size_t caller_ops = count_operations(caller);
                size_t added_ops = estimate_inlined_ops(callee);
                size_t extra_prologue =
                    (callee->frame.total_stack_size > 0 &&
                    detect_prologue_len(caller->instructions) == 2)
                        ? 1
                        : 0;

                // Эвристика N и M
                if (callee_ops < config.max_callee_size &&
                    caller_ops <= config.max_caller_size &&
                    (caller_ops - 1 + added_ops + extra_prologue) <=
                    config.max_caller_size) {

                    size_t before_len = caller->instructions.size();
                    if (inline_call_site(
                        caller,
                        idx,
                        callee,
                        site_counter++)) {
                        overall_changed = true;
                        size_t after_len = caller->instructions.size();
                        if (after_len >= before_len) {
                            idx += (after_len - before_len) + 1;
                        }
                        continue;
                    }
                }

                ++idx;
            }
        }

        return overall_changed;
    }

} // namespace to_lang::opt
