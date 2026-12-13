#include "../loop_opt.hpp"
#include "../local_opt.hpp"
#include "../../frontend/parser/parser.hpp"
#include "../../frontend/semantics/semantic_analyzer.hpp"
#include "../../hir/generator.hpp"
#include "../../lir/generator.hpp"
#include <cstdlib>
#include <iostream>

using namespace to_lang;
using namespace to_lang::lir;
using namespace to_lang::opt;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::cerr << "CHECK failed: " << #cond \
                << " at line " << __LINE__ << "\n"; \
            std::abort(); \
        } \
    } while (0)

// Топологический обход RPO
void test_rpo_order() {
    std::unordered_map<std::string, CFGBlock> cfg;
    cfg["B0"].label = "B0";
    cfg["B0"].successors = {"B1", "B2"};
    cfg["B1"].label = "B1";
    cfg["B1"].successors = {"B3"};
    cfg["B1"].predecessors = {"B0"};
    cfg["B2"].label = "B2";
    cfg["B2"].successors = {"B3"};
    cfg["B2"].predecessors = {"B0"};
    cfg["B3"].label = "B3";
    cfg["B3"].predecessors = {"B1", "B2"};

    auto rpo = LoopOptimizer::compute_rpo("B0", cfg);
    CHECK(rpo.size() == 4);
    CHECK(rpo.front() == "B0");
    CHECK(rpo.back() == "B3");

    std::cout << "[PASS] test_rpo_order" << std::endl;
}

// Доминаторы, обратные дуги и естественный цикл
void test_dominators_and_natural_loop() {
    std::unordered_map<std::string, CFGBlock> cfg;
    cfg["B0"].label = "B0";
    cfg["B0"].successors = {"B1"};
    cfg["B1"].label = "B1";
    cfg["B1"].successors = {"B2", "B3"};
    cfg["B1"].predecessors = {"B0", "B2"};
    cfg["B2"].label = "B2";
    cfg["B2"].successors = {"B1"};
    cfg["B2"].predecessors = {"B1"};
    cfg["B3"].label = "B3";
    cfg["B3"].predecessors = {"B1"};

    auto rpo = LoopOptimizer::compute_rpo("B0", cfg);
    auto doms = LoopOptimizer::compute_dominators("B0", cfg, rpo);

    CHECK(LoopOptimizer::dominates("B0", "B1", doms));
    CHECK(LoopOptimizer::dominates("B0", "B2", doms));
    CHECK(LoopOptimizer::dominates("B1", "B2", doms));
    CHECK(!LoopOptimizer::dominates("B2", "B1", doms));
    CHECK(LoopOptimizer::dominates("B1", "B3", doms));

    auto back_edges = LoopOptimizer::find_back_edges(cfg, doms);
    CHECK(back_edges.size() == 1);
    CHECK(back_edges[0].first == "B2");
    CHECK(back_edges[0].second == "B1");

    auto loop = LoopOptimizer::build_natural_loop("B2", "B1", cfg);
    CHECK(loop.blocks.size() == 2);
    CHECK(loop.blocks.count("B1") == 1);
    CHECK(loop.blocks.count("B2") == 1);
    CHECK(loop.blocks.count("B3") == 0);

    std::cout << "[PASS] test_dominators_and_natural_loop" << std::endl;
}

// Объединение циклов с общей головой
void test_merged_multi_latch_loop() {
    std::unordered_map<std::string, CFGBlock> cfg;
    cfg["B0"].label = "B0";
    cfg["B0"].successors = {"H"};
    cfg["H"].label = "H";
    cfg["H"].successors = {"L1", "L2", "EXIT"};
    cfg["H"].predecessors = {"B0", "L1", "L2"};
    cfg["L1"].label = "L1";
    cfg["L1"].successors = {"H"};
    cfg["L1"].predecessors = {"H"};
    cfg["L2"].label = "L2";
    cfg["L2"].successors = {"H"};
    cfg["L2"].predecessors = {"H"};
    cfg["EXIT"].label = "EXIT";
    cfg["EXIT"].predecessors = {"H"};

    auto rpo = LoopOptimizer::compute_rpo("B0", cfg);
    auto doms = LoopOptimizer::compute_dominators("B0", cfg, rpo);
    auto loops = LoopOptimizer::find_loops(cfg, rpo, doms);

    CHECK(loops.size() == 1);
    CHECK(loops[0].header == "H");
    CHECK(loops[0].latches.size() == 2);
    CHECK(loops[0].blocks.size() == 3);
    CHECK(loops[0].blocks.count("L1") == 1);
    CHECK(loops[0].blocks.count("L2") == 1);

    std::cout << "[PASS] test_merged_multi_latch_loop" << std::endl;
}

// Каскадный вынос цепочки инвариантов
void test_licm_chain() {
    auto fn = std::make_shared<LIRFunction>("test_loop_licm");

    fn->emit(Opcode::MOV, Operand::make_vreg(10), Operand::make_imm(100));
    fn->emit(Opcode::MOV, Operand::make_vreg(0), Operand::make_imm(0));
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "loop_header");

    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "loop_header");
    fn->emit(
        Opcode::CMP_LT,
        Operand::make_vreg(1),
        Operand::make_vreg(0),
        Operand::make_imm(10));
    fn->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(1),
        Operand::none(),
        "loop_body");
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "exit");

    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "loop_body");
    fn->emit(
        Opcode::MUL,
        Operand::make_vreg(20),
        Operand::make_vreg(10),
        Operand::make_imm(2));
    fn->emit(
        Opcode::ADD,
        Operand::make_vreg(21),
        Operand::make_vreg(20),
        Operand::make_imm(5));
    fn->emit(
        Opcode::ADD,
        Operand::make_vreg(0),
        Operand::make_vreg(0),
        Operand::make_vreg(21));
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "loop_header");

    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "exit");
    fn->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_vreg(0));
    fn->emit(Opcode::RET);

    bool changed = LoopOptimizer::hoist_loop_invariants(fn);
    CHECK(changed);

    int mul_pos = -1, add_pos = -1, header_pos = -1;
    for (int i = 0; i < static_cast<int>(fn->instructions.size()); ++i) {
        const auto& inst = fn->instructions[i];
        if (inst.op == Opcode::LABEL && inst.label_target == "loop_header") {
            header_pos = i;
        }
        if (inst.op == Opcode::MUL && inst.dst.vreg_id == 20) mul_pos = i;
        if (inst.op == Opcode::ADD && inst.dst.vreg_id == 21) add_pos = i;
    }
    CHECK(header_pos > 0);
    CHECK(mul_pos >= 0 && mul_pos < header_pos);
    CHECK(add_pos >= 0 && add_pos < header_pos);
    CHECK(mul_pos < add_pos);

    std::cout << "[PASS] test_licm_chain" << std::endl;
}

// Безопасность LICM (CALL, DIV, переносимые переменные)
void test_licm_safety() {
    auto fn = std::make_shared<LIRFunction>("test_licm_safety");

    fn->emit(Opcode::MOV, Operand::make_vreg(5), Operand::make_imm(1));
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "loop_header");

    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "loop_header");
    fn->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(5),
        Operand::none(),
        "loop_body");
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "exit");

    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "loop_body");
    // Чтение r0 после вызова
    fn->emit(
        Opcode::CALL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "ext_fn");
    fn->emit(Opcode::MOV, Operand::make_vreg(6), Operand::make_reg(RegID::R0));
    // Деление на неизвестный регистр
    fn->emit(
        Opcode::DIV,
        Operand::make_vreg(7),
        Operand::make_vreg(10),
        Operand::make_vreg(11));
    // Переменная жива на входе в header
    fn->emit(Opcode::MOV, Operand::make_vreg(5), Operand::make_imm(0));
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "loop_header");

    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "exit");
    fn->emit(Opcode::RET);

    bool changed = LoopOptimizer::hoist_loop_invariants(fn);
    CHECK(!changed);

    std::cout << "[PASS] test_licm_safety" << std::endl;
}

// Создание выделенного preheader
void test_licm_creates_preheader() {
    auto fn = std::make_shared<LIRFunction>("test_licm_preheader");

    fn->emit(Opcode::MOV, Operand::make_vreg(10), Operand::make_imm(7));
    fn->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(0),
        Operand::none(),
        "loop_header");
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "exit");

    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "loop_header");
    fn->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(1),
        Operand::none(),
        "loop_body");
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "exit");

    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "loop_body");
    fn->emit(
        Opcode::MUL,
        Operand::make_vreg(20),
        Operand::make_vreg(10),
        Operand::make_imm(3));
    fn->emit(
        Opcode::SUB,
        Operand::make_vreg(1),
        Operand::make_vreg(1),
        Operand::make_imm(1));
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "loop_header");

    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "exit");
    fn->emit(Opcode::RET);

    bool changed = LoopOptimizer::hoist_loop_invariants(fn);
    CHECK(changed);

    bool found_preheader = false;
    int ph_pos = -1, mul_pos = -1, header_pos = -1;
    for (int i = 0; i < static_cast<int>(fn->instructions.size()); ++i) {
        const auto& inst = fn->instructions[i];
        if (inst.op == Opcode::LABEL &&
            inst.label_target.find("preheader_") == 0) {
            found_preheader = true;
            ph_pos = i;
        }
        if (inst.op == Opcode::LABEL && inst.label_target == "loop_header") {
            header_pos = i;
        }
        if (inst.op == Opcode::MUL && inst.dst.vreg_id == 20) mul_pos = i;
    }
    CHECK(found_preheader);
    CHECK(ph_pos < mul_pos && mul_pos < header_pos);

    std::cout << "[PASS] test_licm_creates_preheader" << std::endl;
}

// Вложенные циклы: обновление blocks внешнего цикла и защита от выноса
void test_nested_loops_preheader_and_trampoline() {
    auto fn = std::make_shared<LIRFunction>("test_nested");

    // Внешний цикл: outer_hdr -> outer_latch (с JNZ в exit и fallthrough)
    fn->emit(Opcode::MOV, Operand::make_vreg(0), Operand::make_imm(0));
    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "outer_hdr");
    fn->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(1),
        Operand::none(),
        "inner_hdr");
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "inner_hdr");

    // Внутренний цикл перед outer_hdr не стоит, но имеет 2 входа -> preheader
    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "inner_hdr");
    fn->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(2),
        Operand::none(),
        "inner_body");
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "outer_latch");

    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "inner_body");
    // Инвариант для внутреннего, но зависит от переменной внешнего цикла v0
    fn->emit(
        Opcode::MUL,
        Operand::make_vreg(20),
        Operand::make_vreg(0),
        Operand::make_imm(2));
    // Зависит от v20 -> не должен выноситься перед outer_hdr
    fn->emit(
        Opcode::ADD,
        Operand::make_vreg(21),
        Operand::make_vreg(20),
        Operand::make_imm(1));
    fn->emit(
        Opcode::SUB,
        Operand::make_vreg(2),
        Operand::make_vreg(2),
        Operand::make_imm(1));
    fn->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "inner_hdr");

    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "outer_latch");
    fn->emit(
        Opcode::ADD,
        Operand::make_vreg(0),
        Operand::make_vreg(0),
        Operand::make_imm(1));
    fn->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(3),
        Operand::none(),
        "outer_hdr");
    fn->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "exit");
    fn->emit(Opcode::RET);

    bool changed = LoopOptimizer::hoist_loop_invariants(fn);
    CHECK(changed);

    int outer_pos = -1, mul_pos = -1, add21_pos = -1;
    for (int i = 0; i < static_cast<int>(fn->instructions.size()); ++i) {
        const auto& inst = fn->instructions[i];
        if (inst.op == Opcode::LABEL && inst.label_target == "outer_hdr") {
            outer_pos = i;
        }
        if (inst.op == Opcode::MUL && inst.dst.vreg_id == 20) mul_pos = i;
        if (inst.op == Opcode::ADD && inst.dst.vreg_id == 21) add21_pos = i;
    }
    CHECK(outer_pos >= 0);
    CHECK(mul_pos > outer_pos);
    CHECK(add21_pos > outer_pos);

    // Проверка трамплина при JNZ с fallthrough в header
    auto fn2 = std::make_shared<LIRFunction>("test_tramp");
    fn2->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(0),
        Operand::none(),
        "hdr");
    fn2->emit(
        Opcode::JMP,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "exit");
    fn2->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "loop_prev");
    fn2->emit(
        Opcode::MUL,
        Operand::make_vreg(10),
        Operand::make_vreg(5),
        Operand::make_imm(4));
    fn2->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(1),
        Operand::none(),
        "exit");
    fn2->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "hdr");
    fn2->emit(
        Opcode::JNZ,
        Operand::none(),
        Operand::make_vreg(2),
        Operand::none(),
        "loop_prev");
    fn2->emit(
        Opcode::LABEL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "exit");
    fn2->emit(Opcode::RET);

    CHECK(LoopOptimizer::hoist_loop_invariants(fn2));
    std::vector<std::string> order;
    auto cfg2 = CFGOptimizer::build_cfg_blocks(fn2, order);
    for (const auto& [_, bb] : cfg2) {
        int terms = 0;
        for (const auto& ins : bb.instructions) {
            if (ins.op == Opcode::JMP || ins.op == Opcode::JZ ||
                ins.op == Opcode::JNZ || ins.op == Opcode::RET) {
                ++terms;
            }
        }
        CHECK(terms <= 1);
    }
    CHECK(!LoopOptimizer::optimize_unit(nullptr));

    std::cout << "[PASS] test_nested_loops_preheader_and_trampoline"
        << std::endl;
}

// Сквозной LICM на программе TO
void test_real_to_program_licm() {
    const std::string src = R"(
        i64 compute(i64 n, i64 a) {
            i64 sum = 0;
            i64 i = 0;
            while (i < n) {
                i64 inv = a * 3 + 5;
                sum = sum + inv + i;
                i = i + 1;
            }
            return sum;
        }
    )";

    auto parse_res = parse_string(src);
    CHECK(parse_res.success && parse_res.root != nullptr);

    SemanticAnalyzer sem;
    bool sem_ok = sem.analyze(parse_res.root);
    CHECK(sem_ok);

    hir::HIRGenerator hir_gen;
    auto hir_unit = hir_gen.generate(parse_res.root);
    auto lir_unit = LIRGenerator::generate(hir_unit);

    LocalOptimizer::optimize_unit(lir_unit);
    CFGOptimizer::optimize_unit(lir_unit);

    bool hoisted = LoopOptimizer::optimize_unit(lir_unit);
    CHECK(hoisted);

    auto& fn = lir_unit->functions[0];
    int header_pos = -1;
    int mul_pos = -1;
    for (int i = 0; i < static_cast<int>(fn->instructions.size()); ++i) {
        const auto& inst = fn->instructions[i];
        if (inst.op == Opcode::LABEL &&
            inst.label_target.find("while_cond") != std::string::npos) {
            header_pos = i;
        }
        if (inst.op == Opcode::MUL) {
            mul_pos = i;
        }
    }
    CHECK(header_pos > 0);
    CHECK(mul_pos >= 0 && mul_pos < header_pos);

    std::cout << "[PASS] test_real_to_program_licm" << std::endl;
}

int main() {
    std::cout << "Running Loop Optimizations & Dominators Tests..."
        << std::endl;
    test_rpo_order();
    test_dominators_and_natural_loop();
    test_merged_multi_latch_loop();
    test_licm_chain();
    test_licm_safety();
    test_licm_creates_preheader();
    test_nested_loops_preheader_and_trampoline();
    test_real_to_program_licm();
    std::cout << "All Loop Optimization tests passed!" << std::endl;
    return 0;
}
