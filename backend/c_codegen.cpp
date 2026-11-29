#include "c_codegen.hpp"
#include <cstdio>

namespace to_lang::backend {

    static std::string escape_c_string(const std::string& s) {
        std::string res;
        res.reserve(s.size());
        for (unsigned char c : s) {
            switch (c) {
                case '\\': res += "\\\\"; break;
                case '"':  res += "\\\""; break;
                case '\n': res += "\\n"; break;
                case '\r': res += "\\r"; break;
                case '\t': res += "\\t"; break;
                case '\0': res += "\\0"; break;
                default:
                    if (c < 0x20 || c == 0x7f) {
                        char buf[5];
                        std::snprintf(buf, sizeof(buf), "\\%03o", c);
                        res += buf;
                    } else {
                        res += static_cast<char>(c);
                    }
                    break;
            }
        }
        return res;
    }

    // Трансляция модуля LIR в Си-код с глобальными константами и макросами ВМ
    std::string CCodeGenerator::generate_c(const lir::LIRTranslationUnitPtr& unit) {
        if (!unit) return "";
        CCodeGenerator gen;

        gen.collect_constants(unit);
        gen.emit_header();
        gen.emit_globals(unit);
        gen.emit_forward_declarations(unit);

        for (const auto& fn : unit->functions) {
            gen.emit_function(fn);
        }

        gen.emit_main_wrapper(unit);

        return gen.out_.str();
    }

    // Сбор всех непосредственных констант для выноса в глобальные объекты
    void CCodeGenerator::collect_constants(const lir::LIRTranslationUnitPtr& unit) {
        auto add_imm = [&](const lir::Operand& op) {
            if (op.kind == lir::Operand::Kind::IMM) {
                if (const_globals_.find(op.imm_val) == const_globals_.end()) {
                    std::string name = "g_const_" + std::to_string(ordered_consts_.size());
                    const_globals_[op.imm_val] = name;
                    ordered_consts_.push_back({op.imm_val, name});
                }
            }
        };

        for (const auto& fn : unit->functions) {
            for (const auto& inst : fn->instructions) {
                add_imm(inst.dst);
                add_imm(inst.src1);
                add_imm(inst.src2);
            }
        }
    }

    void CCodeGenerator::emit_header() {
        out_ << "#include \"to_runtime.h\"\n\n";
    }

    void CCodeGenerator::emit_globals(const lir::LIRTranslationUnitPtr& unit) {
        out_ << "// Глобальные объекты и строковые константы\n";

        for (size_t i = 0; i < unit->string_literals.size(); ++i) {
            const auto& [lbl, text] = unit->string_literals[i];
            out_ << "static const char " << lbl << "[] = \""
                << escape_c_string(text) << "\";\n";
        }

        for (const auto& [val, name] : ordered_consts_) {
            out_ << "static const uint64_t " << name << " = "
                << static_cast<uint64_t>(val) << "ULL;\n";
        }

        if (!unit->string_literals.empty() || !ordered_consts_.empty()) {
            out_ << "\n";
        }
    }

    void CCodeGenerator::emit_forward_declarations(const lir::LIRTranslationUnitPtr& unit) {
        out_ << "// Предварительные объявления\n";

        for (const auto& fn : unit->functions) {
            out_ << "void to_func_" << fn->name << "(void);\n";
        }
        out_ << "\n";
    }

    std::string CCodeGenerator::format_base_reg(lir::RegID reg) const {
        if (reg == lir::RegID::BP) return "bp";
        if (reg == lir::RegID::SP) return "sp";
        return "r[" + std::to_string(static_cast<int>(reg)) + "]";
    }

    std::string CCodeGenerator::format_operand_c(const lir::Operand& op) const {
        switch (op.kind) {
            case lir::Operand::Kind::NONE:
                return "";
            case lir::Operand::Kind::REG:
                if (op.reg == lir::RegID::VREG) {
                    return "v" + std::to_string(op.vreg_id);
                }
                return format_base_reg(op.reg);
            case lir::Operand::Kind::IMM:
                return std::to_string(op.imm_val);
            case lir::Operand::Kind::MEM:
                return format_base_reg(op.base_reg);
        }
        return "0";
    }

    // Подготовка операнда: константы загружаются из глобальной памяти через R_ADDR + R_LOAD
    std::string CCodeGenerator::prepare_operand_c(const lir::Operand& op, const std::string& tmp_reg) {
        if (op.kind == lir::Operand::Kind::IMM) {
            const std::string& gname = const_globals_.at(op.imm_val);
            out_ << "    R_ADDR(" << tmp_reg << ", " << gname << ");\n";
            out_ << "    R_LOAD(" << tmp_reg << ", " << tmp_reg << ");\n";
            return tmp_reg;
        }
        return format_operand_c(op);
    }

    // Генерация тела функции (без параметров, только макросы псевдоассемблера)
    void CCodeGenerator::emit_function(const lir::LIRFunctionPtr& fn) {
        out_ << "// Функция: " << fn->name << " (кадр: " << fn->frame.total_stack_size << " байт)\n";
        out_ << "void to_func_" << fn->name << "(void) {\n";
        out_ << "    uint64_t _c1 = 0, _c2 = 0;\n";

        if (fn->next_vreg_id > 0) {
            out_ << "    uint64_t ";
            for (int i = 0; i < fn->next_vreg_id; ++i) {
                out_ << "v" << i << " = 0";
                if (i + 1 < fn->next_vreg_id) out_ << ", ";
            }
            out_ << ";\n";
        }
        out_ << "\n";

        for (const auto& inst : fn->instructions) {
            if (inst.op == lir::Opcode::LABEL) {
                out_ << "R_LABEL(" << inst.label_target << ")\n";
                continue;
            }

            switch (inst.op) {
                case lir::Opcode::MOV: {
                    if (inst.dst.kind == lir::Operand::Kind::MEM) {
                        std::string s1 = prepare_operand_c(inst.src1, "_c1");
                        out_ << "    R_STORE_OFF(" << format_base_reg(inst.dst.base_reg)
                            << ", " << inst.dst.mem_offset << ", " << s1 << ");";
                    } else if (inst.src1.kind == lir::Operand::Kind::MEM) {
                        out_ << "    R_LOAD_OFF(" << format_operand_c(inst.dst)
                            << ", " << format_base_reg(inst.src1.base_reg)
                            << ", " << inst.src1.mem_offset << ");";
                    } else {
                        std::string s1 = prepare_operand_c(inst.src1, "_c1");
                        out_ << "    R_MOV(" << format_operand_c(inst.dst) << ", " << s1 << ");";
                    }
                    break;
                }
                case lir::Opcode::ADD: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_ADD(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::SUB: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_SUB(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::MUL: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_MUL(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::DIV: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_DIV(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::MOD: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_MOD(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::AND: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_AND(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::OR: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_OR(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::XOR: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_XOR(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::SHL: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_SHL(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::SHR: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_SHR(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::NEG: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    out_ << "    R_NEG(" << format_operand_c(inst.dst) << ", " << s1 << ");";
                    break;
                }
                case lir::Opcode::NOT: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    out_ << "    R_NOT(" << format_operand_c(inst.dst) << ", " << s1 << ");";
                    break;
                }
                case lir::Opcode::CMP_EQ: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_CMP_EQ(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::CMP_NE: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_CMP_NE(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::CMP_LT: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_CMP_LT(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::CMP_LE: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_CMP_LE(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::CMP_GT: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_CMP_GT(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::CMP_GE: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    std::string s2 = prepare_operand_c(inst.src2, "_c2");
                    out_ << "    R_CMP_GE(" << format_operand_c(inst.dst) << ", " << s1 << ", " << s2 << ");";
                    break;
                }
                case lir::Opcode::JMP:
                    out_ << "    R_JMP(" << inst.label_target << ");";
                    break;
                case lir::Opcode::JZ: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    out_ << "    R_JZ(" << s1 << ", " << inst.label_target << ");";
                    break;
                }
                case lir::Opcode::JNZ: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    out_ << "    R_JNZ(" << s1 << ", " << inst.label_target << ");";
                    break;
                }
                case lir::Opcode::CALL:
                    if (inst.label_target == "printi") {
                        out_ << "    R_CALL(to_runtime_printi);";
                    } else if (inst.label_target == "prints") {
                        out_ << "    R_CALL(to_runtime_prints);";
                    } else {
                        out_ << "    R_CALL(to_func_" << inst.label_target << ");";
                    }
                    break;
                case lir::Opcode::CALL_PTR:
                    out_ << "    R_CALL_PTR(" << format_operand_c(inst.src1) << ");";
                    break;
                case lir::Opcode::RET:
                    out_ << "    R_RET();";
                    break;
                case lir::Opcode::LOAD:
                    if (inst.src1.kind == lir::Operand::Kind::MEM) {
                        out_ << "    R_LOAD_OFF(" << format_operand_c(inst.dst) << ", "
                             << format_base_reg(inst.src1.base_reg) << ", "
                             << inst.src1.mem_offset << ");";
                    } else {
                        out_ << "    R_LOAD(" << format_operand_c(inst.dst) << ", " << format_operand_c(inst.src1) << ");";
                    }
                    break;
                case lir::Opcode::STORE: {
                    std::string s1 = prepare_operand_c(inst.src1, "_c1");
                    if (inst.dst.kind == lir::Operand::Kind::MEM) {
                        out_ << "    R_STORE_OFF(" << format_base_reg(inst.dst.base_reg) << ", "
                             << inst.dst.mem_offset << ", " << s1 << ");";
                    } else {
                        out_ << "    R_STORE(" << format_operand_c(inst.dst) << ", " << s1 << ");";
                    }
                    break;
                }
                case lir::Opcode::LEA:
                    if (inst.src1.kind == lir::Operand::Kind::MEM) {
                        out_ << "    R_LEA_OFF(" << format_operand_c(inst.dst) << ", "
                             << format_base_reg(inst.src1.base_reg) << ", "
                             << inst.src1.mem_offset << ");";
                    } else {
                        out_ << "    R_MOV(" << format_operand_c(inst.dst) << ", " << format_operand_c(inst.src1) << ");";
                    }
                    break;
                default:
                    break;
            }

            if (!inst.comment.empty()) {
                out_ << " // " << inst.comment;
            }
            out_ << "\n";
        }

        out_ << "}\n\n";
    }

    // Обёртка точки входа: перенос argc, argv в r[0], r[1]
    void CCodeGenerator::emit_main_wrapper(const lir::LIRTranslationUnitPtr& unit) {
        bool has_main = false;
        for (const auto& fn : unit->functions) {
            if (fn->name == "main") {
                has_main = true;
                break;
            }
        }

        if (has_main) {
            out_ << "// Точка входа: обертка над main\n";
            out_ << "TO_MAIN_WRAPPER(to_func_main)\n";
        }
    }

} // namespace to_lang::backend
