//
// Created by dangel on 07.12.2026.
//

#ifndef TOC_OPT_CFG_OPT_HPP
#define TOC_OPT_CFG_OPT_HPP

#include "../lir/lir.hpp"
#include <string>
#include <vector>
#include <unordered_map>

namespace to_lang::opt {

    // Базовый блок CFG
    struct CFGBlock {
        std::string label;
        std::vector<lir::Instruction> instructions;
        std::vector<std::string> successors;
        std::vector<std::string> predecessors;
        bool is_reachable{false};
    };

    // Оптимизатор графа потока управления
    class CFGOptimizer {
    public:
        // Оптимизация функции
        static bool optimize_function(lir::LIRFunctionPtr fn);

        // Оптимизация модуля
        static bool optimize_unit(lir::LIRTranslationUnitPtr unit);

        // Вспомогательные методы анализа CFG
        static std::unordered_map<std::string, CFGBlock> build_cfg_blocks(
            const lir::LIRFunctionPtr& fn,
            std::vector<std::string>& block_order);
        static void rebuild_edges(
            std::unordered_map<std::string, CFGBlock>& blocks,
            const std::vector<std::string>& block_order);
        static void compute_reachability(
            const std::string& entry_label,
            std::unordered_map<std::string, CFGBlock>& blocks);
        static bool eliminate_unreachable_blocks(
            std::unordered_map<std::string, CFGBlock>& blocks,
            std::vector<std::string>& block_order);
        static bool fold_constant_branches(
            std::unordered_map<std::string, CFGBlock>& blocks);
        static bool merge_linear_blocks(
            std::unordered_map<std::string, CFGBlock>& blocks,
            std::vector<std::string>& block_order);
    };

} // namespace to_lang::opt

#endif // TOC_OPT_CFG_OPT_HPP
