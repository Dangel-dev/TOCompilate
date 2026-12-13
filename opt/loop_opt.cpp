#include "loop_opt.hpp"
#include <algorithm>
#include <climits>
#include <queue>

namespace to_lang::opt {

    namespace {

        bool is_vreg(const lir::Operand& op) {
            return op.kind == lir::Operand::Kind::REG &&
                op.reg == lir::RegID::VREG;
        }

        // Операции без побочных эффектов для выноса в preheader
        bool is_safe_hoistable_op(const lir::Instruction& inst) {
            switch (inst.op) {
                case lir::Opcode::MOV:
                case lir::Opcode::ADD:
                case lir::Opcode::SUB:
                case lir::Opcode::MUL:
                case lir::Opcode::AND:
                case lir::Opcode::OR:
                case lir::Opcode::XOR:
                case lir::Opcode::SHL:
                case lir::Opcode::SHR:
                case lir::Opcode::NEG:
                case lir::Opcode::NOT:
                case lir::Opcode::CMP_EQ:
                case lir::Opcode::CMP_NE:
                case lir::Opcode::CMP_LT:
                case lir::Opcode::CMP_LE:
                case lir::Opcode::CMP_GT:
                case lir::Opcode::CMP_GE:
                    return true;
                case lir::Opcode::DIV:
                case lir::Opcode::MOD:
                    return inst.src2.kind == lir::Operand::Kind::IMM &&
                        inst.src2.imm_val != 0;
                default:
                    return false;
            }
        }

        bool is_terminator(lir::Opcode op) {
            return op == lir::Opcode::JMP || op == lir::Opcode::JZ ||
                op == lir::Opcode::JNZ || op == lir::Opcode::RET;
        }

        // Межблочный анализ живучести vreg
        std::unordered_map<std::string, std::unordered_set<int>>
        compute_live_in(
            const std::unordered_map<std::string, CFGBlock>& cfg,
            const std::vector<std::string>& block_order) {

            std::unordered_map<std::string, std::unordered_set<int>> use_map;
            std::unordered_map<std::string, std::unordered_set<int>> def_map;
            std::unordered_map<std::string, std::unordered_set<int>> live_in;
            std::unordered_map<std::string, std::unordered_set<int>> live_out;

            for (const auto& name : block_order) {
                auto it = cfg.find(name);
                if (it == cfg.end()) continue;
                auto& use = use_map[name];
                auto& def = def_map[name];

                auto mark_use = [&](const lir::Operand& op) {
                    if (is_vreg(op) && def.find(op.vreg_id) == def.end()) {
                        use.insert(op.vreg_id);
                    }
                };

                for (const auto& inst : it->second.instructions) {
                    mark_use(inst.src1);
                    mark_use(inst.src2);
                    if (inst.op == lir::Opcode::STORE) {
                        mark_use(inst.dst);
                    } else if (is_vreg(inst.dst)) {
                        def.insert(inst.dst.vreg_id);
                    }
                }
            }

            bool changed = true;
            while (changed) {
                changed = false;
                for (size_t idx = block_order.size(); idx > 0; --idx) {
                    const auto& name = block_order[idx - 1];
                    auto it = cfg.find(name);
                    if (it == cfg.end()) continue;

                    std::unordered_set<int> new_out;
                    for (const auto& succ : it->second.successors) {
                        const auto& s_in = live_in[succ];
                        new_out.insert(s_in.begin(), s_in.end());
                    }

                    std::unordered_set<int> new_in = use_map[name];
                    const auto& def = def_map[name];
                    for (int v : new_out) {
                        if (def.find(v) == def.end()) {
                            new_in.insert(v);
                        }
                    }

                    if (new_out != live_out[name] ||
                        new_in != live_in[name]) {
                        live_out[name] = std::move(new_out);
                        live_in[name] = std::move(new_in);
                        changed = true;
                    }
                }
            }

            return live_in;
        }

        // Поиск или создание preheader
        std::string ensure_preheader(
            const NaturalLoop& loop,
            std::unordered_map<std::string, CFGBlock>& cfg,
            std::vector<std::string>& block_order,
            int& preheader_counter,
            bool& created_new_block,
            std::string& created_trampoline) {

            created_new_block = false;
            created_trampoline.clear();
            auto h_it = cfg.find(loop.header);
            if (h_it == cfg.end()) return "";

            std::vector<std::string> outside_preds;
            for (const auto& pred : h_it->second.predecessors) {
                if (loop.blocks.find(pred) == loop.blocks.end()) {
                    auto p_it = cfg.find(pred);
                    if (p_it != cfg.end() && p_it->second.is_reachable) {
                        outside_preds.push_back(pred);
                    }
                }
            }

            if (outside_preds.size() == 1) {
                const auto& pred = outside_preds[0];
                const auto& succs = cfg[pred].successors;
                if (succs.size() == 1 && succs[0] == loop.header) {
                    return pred;
                }
            }

            auto make_unique_block_name = [&](const std::string& prefix) {
                std::string name = prefix + loop.header + "_" +
                    std::to_string(preheader_counter++);
                while (cfg.find(name) != cfg.end()) {
                    name = prefix + loop.header + "_" +
                        std::to_string(preheader_counter++);
                }
                return name;
            };

            std::string ph_name = make_unique_block_name("preheader_");

            auto h_pos_it = std::find(
                block_order.begin(),
                block_order.end(),
                loop.header);
            if (h_pos_it == block_order.end()) return "";

            // Фиксация fallthrough из блока цикла перед header
            if (h_pos_it != block_order.begin()) {
                const std::string prev_name = *(h_pos_it - 1);
                if (loop.blocks.find(prev_name) != loop.blocks.end()) {
                    auto& prev_insts = cfg[prev_name].instructions;
                    bool ends_uncond = !prev_insts.empty() &&
                        (prev_insts.back().op == lir::Opcode::JMP ||
                        prev_insts.back().op == lir::Opcode::RET);
                    bool ends_cond = !prev_insts.empty() &&
                        (prev_insts.back().op == lir::Opcode::JZ ||
                        prev_insts.back().op == lir::Opcode::JNZ);

                    if (ends_cond) {
                        // Трамплин сохраняет оба ребра JZ/JNZ
                        std::string tramp_name =
                            make_unique_block_name("tramp_");
                        CFGBlock tramp;
                        tramp.label = tramp_name;
                        tramp.is_reachable = true;
                        tramp.instructions.push_back({
                            lir::Opcode::JMP,
                            lir::Operand::none(),
                            lir::Operand::none(),
                            lir::Operand::none(),
                            loop.header,
                            ""});
                        cfg[tramp_name] = std::move(tramp);
                        block_order.insert(h_pos_it, tramp_name);
                        created_trampoline = tramp_name;
                        h_pos_it = std::find(
                            block_order.begin(),
                            block_order.end(),
                            loop.header);
                    } else if (!ends_uncond) {
                        prev_insts.push_back({
                            lir::Opcode::JMP,
                            lir::Operand::none(),
                            lir::Operand::none(),
                            lir::Operand::none(),
                            loop.header,
                            ""});
                    }
                }
            }

            // Перенаправление внешних переходов на preheader
            for (const auto& pred : outside_preds) {
                auto& p_insts = cfg[pred].instructions;
                if (!p_insts.empty()) {
                    auto& last = p_insts.back();
                    if ((last.op == lir::Opcode::JMP ||
                        last.op == lir::Opcode::JZ ||
                        last.op == lir::Opcode::JNZ) &&
                        last.label_target == loop.header) {
                        last.label_target = ph_name;
                    }
                }
            }

            CFGBlock ph;
            ph.label = ph_name;
            ph.is_reachable = true;
            cfg[ph_name] = std::move(ph);
            block_order.insert(h_pos_it, ph_name);

            created_new_block = true;
            return ph_name;
        }

    } // namespace

    void LoopOptimizer::rpo_dfs(
        const std::string& node,
        const std::unordered_map<std::string, CFGBlock>& cfg,
        std::unordered_set<std::string>& visited,
        std::vector<std::string>& post_order) {

        visited.insert(node);
        auto it = cfg.find(node);
        if (it != cfg.end()) {
            for (const auto& succ : it->second.successors) {
                if (visited.find(succ) == visited.end() &&
                    cfg.find(succ) != cfg.end()) {
                    rpo_dfs(succ, cfg, visited, post_order);
                }
            }
        }
        post_order.push_back(node);
    }

    std::vector<std::string> LoopOptimizer::compute_rpo(
        const std::string& entry,
        const std::unordered_map<std::string, CFGBlock>& cfg) {

        std::unordered_set<std::string> visited;
        std::vector<std::string> post_order;
        if (cfg.find(entry) != cfg.end()) {
            rpo_dfs(entry, cfg, visited, post_order);
        }
        std::reverse(post_order.begin(), post_order.end());
        return post_order;
    }

    std::unordered_map<std::string, std::unordered_set<std::string>>
    LoopOptimizer::compute_dominators(
        const std::string& entry,
        const std::unordered_map<std::string, CFGBlock>& cfg,
        const std::vector<std::string>& rpo_order) {

        std::unordered_map<std::string, std::unordered_set<std::string>> doms;
        std::unordered_set<std::string> all_nodes(
            rpo_order.begin(),
            rpo_order.end());

        for (const auto& name : rpo_order) {
            if (name == entry) {
                doms[name] = {entry};
            } else {
                doms[name] = all_nodes;
            }
        }

        // Итеративный расчёт Dom(n)
        bool changed = true;
        while (changed) {
            changed = false;

            for (const auto& name : rpo_order) {
                if (name == entry) continue;

                auto it = cfg.find(name);
                if (it == cfg.end()) continue;

                const auto& preds = it->second.predecessors;
                std::unordered_set<std::string> new_dom;
                bool first = true;

                for (const auto& p : preds) {
                    auto p_it = doms.find(p);
                    if (p_it == doms.end()) continue;

                    if (first) {
                        new_dom = p_it->second;
                        first = false;
                    } else {
                        std::unordered_set<std::string> intersect;
                        for (const auto& d : new_dom) {
                            if (p_it->second.find(d) != p_it->second.end()) {
                                intersect.insert(d);
                            }
                        }
                        new_dom = std::move(intersect);
                    }
                }

                if (first) continue;
                new_dom.insert(name);

                if (new_dom != doms[name]) {
                    doms[name] = std::move(new_dom);
                    changed = true;
                }
            }
        }

        return doms;
    }

    bool LoopOptimizer::dominates(
        const std::string& a,
        const std::string& b,
        const std::unordered_map<
            std::string,
            std::unordered_set<std::string>>& doms) {

        auto it = doms.find(b);
        if (it == doms.end()) return false;
        return it->second.find(a) != it->second.end();
    }

    std::vector<std::pair<std::string, std::string>>
    LoopOptimizer::find_back_edges(
        const std::unordered_map<std::string, CFGBlock>& cfg,
        const std::unordered_map<
            std::string,
            std::unordered_set<std::string>>& doms) {

        std::vector<std::pair<std::string, std::string>> back_edges;

        for (const auto& [u, bb] : cfg) {
            if (doms.find(u) == doms.end()) continue;
            for (const auto& v : bb.successors) {
                if (dominates(v, u, doms)) {
                    back_edges.emplace_back(u, v);
                }
            }
        }

        std::sort(back_edges.begin(), back_edges.end());
        back_edges.erase(
            std::unique(back_edges.begin(), back_edges.end()),
            back_edges.end());
        return back_edges;
    }

    NaturalLoop LoopOptimizer::build_natural_loop(
        const std::string& tail,
        const std::string& header,
        const std::unordered_map<std::string, CFGBlock>& cfg) {

        NaturalLoop loop;
        loop.header = header;
        loop.latch = tail;
        loop.latches.push_back(tail);

        loop.blocks.insert(header);
        loop.blocks.insert(tail);

        std::queue<std::string> worklist;
        if (tail != header) {
            worklist.push(tail);
        }

        while (!worklist.empty()) {
            std::string curr = worklist.front();
            worklist.pop();

            auto it = cfg.find(curr);
            if (it == cfg.end()) continue;

            for (const auto& pred : it->second.predecessors) {
                if (loop.blocks.find(pred) == loop.blocks.end()) {
                    loop.blocks.insert(pred);
                    worklist.push(pred);
                }
            }
        }

        return loop;
    }

    std::vector<NaturalLoop> LoopOptimizer::find_loops(
        const std::unordered_map<std::string, CFGBlock>& cfg,
        const std::vector<std::string>& rpo_order,
        const std::unordered_map<
            std::string,
            std::unordered_set<std::string>>& doms) {

        auto back_edges = find_back_edges(cfg, doms);
        std::unordered_map<std::string, NaturalLoop> merged_by_header;
        std::vector<std::string> header_order;

        // Объединение циклов с общей головой
        for (const auto& [tail, header] : back_edges) {
            auto single = build_natural_loop(tail, header, cfg);
            auto it = merged_by_header.find(header);
            if (it == merged_by_header.end()) {
                header_order.push_back(header);
                merged_by_header[header] = std::move(single);
            } else {
                it->second.latches.push_back(tail);
                it->second.blocks.insert(
                    single.blocks.begin(),
                    single.blocks.end());
            }
        }

        std::unordered_map<std::string, size_t> rpo_index;
        for (size_t i = 0; i < rpo_order.size(); ++i) {
            rpo_index[rpo_order[i]] = i;
        }

        std::vector<NaturalLoop> loops;
        loops.reserve(header_order.size());
        for (const auto& h : header_order) {
            loops.push_back(std::move(merged_by_header[h]));
        }

        auto rpo_of = [&](const std::string& h) -> size_t {
            auto it = rpo_index.find(h);
            return it != rpo_index.end() ? it->second : SIZE_MAX;
        };

        // Сортировка от внутренних к внешним
        std::sort(
            loops.begin(),
            loops.end(),
            [&](const NaturalLoop& a, const NaturalLoop& b) {
                if (a.blocks.size() != b.blocks.size()) {
                    return a.blocks.size() < b.blocks.size();
                }
                return rpo_of(a.header) > rpo_of(b.header);
            });

        return loops;
    }

    bool LoopOptimizer::hoist_loop_invariants(lir::LIRFunctionPtr fn) {
        if (!fn || fn->instructions.empty()) return false;

        std::vector<std::string> block_order;
        auto cfg = CFGOptimizer::build_cfg_blocks(fn, block_order);
        if (block_order.empty()) return false;

        std::string entry = block_order.front();
        CFGOptimizer::compute_reachability(entry, cfg);

        auto rpo = compute_rpo(entry, cfg);
        auto doms = compute_dominators(entry, cfg, rpo);
        auto loops = find_loops(cfg, rpo, doms);
        if (loops.empty()) return false;

        auto live_in = compute_live_in(cfg, block_order);

        bool overall_changed = false;
        int preheader_counter = 0;

        for (size_t li = 0; li < loops.size(); ++li) {
            auto& loop = loops[li];
            std::vector<std::string> loop_rpo;
            for (const auto& b : rpo) {
                if (loop.blocks.find(b) != loop.blocks.end()) {
                    loop_rpo.push_back(b);
                }
            }
            if (loop_rpo.empty()) continue;

            // Сбор определений и использований в цикле
            std::unordered_map<int, int> def_count;
            std::unordered_map<int, std::unordered_set<std::string>> use_blocks;

            for (const auto& bname : loop_rpo) {
                auto b_it = cfg.find(bname);
                if (b_it == cfg.end()) continue;
                for (const auto& inst : b_it->second.instructions) {
                    if (is_vreg(inst.src1)) {
                        use_blocks[inst.src1.vreg_id].insert(bname);
                    }
                    if (is_vreg(inst.src2)) {
                        use_blocks[inst.src2.vreg_id].insert(bname);
                    }
                    if (inst.op == lir::Opcode::STORE) {
                        if (is_vreg(inst.dst)) {
                            use_blocks[inst.dst.vreg_id].insert(bname);
                        }
                    } else if (is_vreg(inst.dst)) {
                        def_count[inst.dst.vreg_id]++;
                    }
                }
            }

            const auto& header_live_in = live_in[loop.header];
            std::vector<lir::Instruction> hoisted;

            bool round_changed = true;
            while (round_changed) {
                round_changed = false;

                for (const auto& bname : loop_rpo) {
                    auto b_it = cfg.find(bname);
                    if (b_it == cfg.end()) continue;

                    auto& instrs = b_it->second.instructions;
                    std::unordered_set<int> used_before_in_block;

                    for (auto it = instrs.begin(); it != instrs.end();) {
                        const auto& inst = *it;

                        bool can_hoist = false;
                        if (is_safe_hoistable_op(inst) && is_vreg(inst.dst)) {
                            int d = inst.dst.vreg_id;

                            auto op_is_inv =
                                [&](const lir::Operand& op) -> bool {
                                if (op.kind == lir::Operand::Kind::NONE ||
                                    op.kind == lir::Operand::Kind::IMM) {
                                    return true;
                                }
                                if (is_vreg(op)) {
                                    auto dc = def_count.find(op.vreg_id);
                                    return dc == def_count.end() ||
                                        dc->second == 0;
                                }
                                return false;
                            };

                            bool unique_def = (def_count[d] == 1);
                            bool not_live_at_header =
                                (header_live_in.find(d) ==
                                header_live_in.end());
                            bool no_prior_use_in_block =
                                (used_before_in_block.find(d) ==
                                used_before_in_block.end());

                            bool dominates_all_uses = true;
                            auto u_it = use_blocks.find(d);
                            if (u_it != use_blocks.end()) {
                                for (const auto& ub : u_it->second) {
                                    if (!dominates(bname, ub, doms)) {
                                        dominates_all_uses = false;
                                        break;
                                    }
                                }
                            }

                            if (unique_def && not_live_at_header &&
                                no_prior_use_in_block &&
                                dominates_all_uses &&
                                op_is_inv(inst.src1) &&
                                op_is_inv(inst.src2)) {
                                can_hoist = true;
                            }
                        }

                        if (can_hoist) {
                            auto hoisted_inst = inst;
                            hoisted_inst.comment = "Инвариант цикла";
                            int d = hoisted_inst.dst.vreg_id;
                            hoisted.push_back(std::move(hoisted_inst));

                            def_count[d] = 0;
                            it = instrs.erase(it);
                            round_changed = true;
                            overall_changed = true;
                            continue;
                        }

                        if (is_vreg(inst.src1)) {
                            used_before_in_block.insert(inst.src1.vreg_id);
                        }
                        if (is_vreg(inst.src2)) {
                            used_before_in_block.insert(inst.src2.vreg_id);
                        }
                        if (inst.op == lir::Opcode::STORE &&
                            is_vreg(inst.dst)) {
                            used_before_in_block.insert(inst.dst.vreg_id);
                        }
                        ++it;
                    }
                }
            }

            if (!hoisted.empty()) {
                bool created_new = false;
                std::string created_trampoline;
                std::string preheader = ensure_preheader(
                    loop,
                    cfg,
                    block_order,
                    preheader_counter,
                    created_new,
                    created_trampoline);
                if (!preheader.empty()) {
                    auto& p_insts = cfg[preheader].instructions;
                    auto insert_pos = p_insts.end();
                    if (!p_insts.empty() &&
                        is_terminator(p_insts.back().op)) {
                        insert_pos = p_insts.end() - 1;
                    }
                    p_insts.insert(
                        insert_pos,
                        hoisted.begin(),
                        hoisted.end());

                    if (created_new) {
                        if (!created_trampoline.empty()) {
                            loop.blocks.insert(created_trampoline);
                        }
                        // Обновляем охватывающие внешние циклы
                        for (size_t lj = li + 1; lj < loops.size(); ++lj) {
                            if (loops[lj].blocks.find(loop.header) !=
                                loops[lj].blocks.end()) {
                                loops[lj].blocks.insert(preheader);
                                if (!created_trampoline.empty()) {
                                    loops[lj].blocks.insert(created_trampoline);
                                }
                            }
                        }
                        entry = block_order.front();
                        CFGOptimizer::rebuild_edges(cfg, block_order);
                        CFGOptimizer::compute_reachability(entry, cfg);
                        rpo = compute_rpo(entry, cfg);
                        doms = compute_dominators(entry, cfg, rpo);
                        live_in = compute_live_in(cfg, block_order);
                    }
                }
            }
        }

        if (overall_changed) {
            fn->instructions.clear();
            for (size_t b_idx = 0; b_idx < block_order.size(); ++b_idx) {
                const auto& bname = block_order[b_idx];
                auto it = cfg.find(bname);
                if (it == cfg.end()) continue;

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

    bool LoopOptimizer::optimize_function(lir::LIRFunctionPtr fn) {
        return hoist_loop_invariants(fn);
    }

    bool LoopOptimizer::optimize_unit(lir::LIRTranslationUnitPtr unit) {
        if (!unit) return false;
        bool changed = false;
        for (auto& fn : unit->functions) {
            changed |= optimize_function(fn);
        }
        return changed;
    }

} // namespace to_lang::opt
