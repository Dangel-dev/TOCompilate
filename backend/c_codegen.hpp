//
// Created by dangel on 22.11.2026.
//

#ifndef TOC_C_CODEGEN_HPP
#define TOC_C_CODEGEN_HPP

#include "../lir/lir.hpp"
#include <string>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace to_lang::backend {

    // Генератор целевого кода Си на базе макросов псевдоассемблера
    class CCodeGenerator {
    public:
        static std::string generate_c(const lir::LIRTranslationUnitPtr& unit);

    private:
        std::stringstream out_;
        std::unordered_map<int64_t, std::string> const_globals_;
        std::vector<std::pair<int64_t, std::string>> ordered_consts_;

        void collect_constants(const lir::LIRTranslationUnitPtr& unit);
        void emit_header();
        void emit_globals(const lir::LIRTranslationUnitPtr& unit);
        void emit_forward_declarations(const lir::LIRTranslationUnitPtr& unit);
        void emit_function(const lir::LIRFunctionPtr& fn);
        void emit_main_wrapper(const lir::LIRTranslationUnitPtr& unit);

        std::string format_base_reg(lir::RegID reg) const;
        std::string format_operand_c(const lir::Operand& op) const;
        std::string prepare_operand_c(const lir::Operand& op, const std::string& tmp_reg);
    };

} // namespace to_lang::backend

#endif // TOC_C_CODEGEN_HPP
