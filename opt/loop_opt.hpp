//
// Created by dangel on 13.12.2026.
//

#ifndef TOC_OPT_LOOP_OPT_HPP
#define TOC_OPT_LOOP_OPT_HPP

#include "../lir/lir.hpp"
#include "cfg_opt.hpp"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace to_lang::opt {

    // Структура естественного цикла
    struct NaturalLoop {
        std::string header;
        std::string latch;
        std::vector<std::string> latches;
        std::unordered_set<std::string> blocks;
    };

    // Оптимизатор циклов (RPO, Dominators, LICM)
    class LoopOptimizer {
    public:
        // Вычисление порядка RPO
        static std::vector<std::string> compute_rpo(
            const std::string& entry,
            const std::unordered_map<std::string, CFGBlock>& cfg);

        // Построение множеств доминаторов Dom(n)
        static std::unordered_map<
            std::string,
            std::unordered_set<std::string>> compute_dominators(
            const std::string& entry,
            const std::unordered_map<std::string, CFGBlock>& cfg,
            const std::vector<std::string>& rpo_order);

        // Проверка доминирования: a dom b
        static bool dominates(
            const std::string& a,
            const std::string& b,
            const std::unordered_map<
                std::string,
                std::unordered_set<std::string>>& doms);

        // Поиск обратных дуг
        static std::vector<std::pair<std::string, std::string>> find_back_edges(
            const std::unordered_map<std::string, CFGBlock>& cfg,
            const std::unordered_map<
                std::string,
                std::unordered_set<std::string>>& doms);

        // Построение тела естественного цикла
        static NaturalLoop build_natural_loop(
            const std::string& tail,
            const std::string& header,
            const std::unordered_map<std::string, CFGBlock>& cfg);

        // Поиск всех циклов функции
        static std::vector<NaturalLoop> find_loops(
            const std::unordered_map<std::string, CFGBlock>& cfg,
            const std::vector<std::string>& rpo_order,
            const std::unordered_map<
                std::string,
                std::unordered_set<std::string>>& doms);

        // Вынос инвариантов цикла (LICM)
        static bool hoist_loop_invariants(lir::LIRFunctionPtr fn);

        // Оптимизация функции
        static bool optimize_function(lir::LIRFunctionPtr fn);

        // Оптимизация модуля
        static bool optimize_unit(lir::LIRTranslationUnitPtr unit);

    private:
        static void rpo_dfs(
            const std::string& node,
            const std::unordered_map<std::string, CFGBlock>& cfg,
            std::unordered_set<std::string>& visited,
            std::vector<std::string>& post_order);
    };

} // namespace to_lang::opt

#endif // TOC_OPT_LOOP_OPT_HPP
