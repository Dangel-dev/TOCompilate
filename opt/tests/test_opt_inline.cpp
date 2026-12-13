#include "../inline_opt.hpp"
#include "../local_opt.hpp"
#include "../cfg_opt.hpp"
#include "../loop_opt.hpp"
#include "../../backend/c_codegen.hpp"
#include "../../frontend/parser/parser.hpp"
#include "../../frontend/semantics/semantic_analyzer.hpp"
#include "../../hir/generator.hpp"
#include "../../lir/generator.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>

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

// Простая подстановка и переименование vreg
void test_basic_inline() {
    auto unit = std::make_shared<LIRTranslationUnit>("basic_inline");

    auto callee = std::make_shared<LIRFunction>("add_one");
    callee->emit(
        Opcode::MOV,
        Operand::make_vreg(0),
        Operand::make_reg(RegID::R0));
    callee->emit(
        Opcode::ADD,
        Operand::make_vreg(1),
        Operand::make_vreg(0),
        Operand::make_imm(1));
    callee->emit(
        Opcode::MOV,
        Operand::make_reg(RegID::R0),
        Operand::make_vreg(1));
    callee->emit(Opcode::RET);

    auto caller = std::make_shared<LIRFunction>("main");
    caller->emit(Opcode::MOV, Operand::make_vreg(0), Operand::make_imm(41));
    caller->emit(
        Opcode::MOV,
        Operand::make_reg(RegID::R0),
        Operand::make_vreg(0));
    caller->emit(
        Opcode::CALL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "add_one");
    caller->emit(
        Opcode::MOV,
        Operand::make_vreg(1),
        Operand::make_reg(RegID::R0));
    caller->emit(
        Opcode::MOV,
        Operand::make_reg(RegID::R0),
        Operand::make_vreg(1));
    caller->emit(Opcode::RET);

    unit->add_function(callee);
    unit->add_function(caller);

    InlineConfig cfg;
    cfg.max_callee_size = 20;
    cfg.max_caller_size = 100;

    bool changed = InlineOptimizer::optimize_unit(unit, cfg);
    CHECK(changed);

    bool has_call = false;
    bool has_add = false;
    for (const auto& inst : caller->instructions) {
        if (inst.op == Opcode::CALL && inst.label_target == "add_one") {
            has_call = true;
        }
        if (inst.op == Opcode::ADD) has_add = true;
    }
    CHECK(!has_call);
    CHECK(has_add);

    std::cout << "[PASS] test_basic_inline" << std::endl;
}

// Пороги эвристики N и M
void test_inline_heuristics_N_and_M() {
    auto make_unit = []() {
        auto unit = std::make_shared<LIRTranslationUnit>("heur_test");

        auto helper = std::make_shared<LIRFunction>("helper");
        helper->emit(
            Opcode::MOV,
            Operand::make_vreg(0),
            Operand::make_reg(RegID::R0));
        helper->emit(
            Opcode::ADD,
            Operand::make_vreg(1),
            Operand::make_vreg(0),
            Operand::make_imm(1));
        helper->emit(
            Opcode::ADD,
            Operand::make_vreg(2),
            Operand::make_vreg(1),
            Operand::make_imm(2));
        helper->emit(
            Opcode::ADD,
            Operand::make_vreg(3),
            Operand::make_vreg(2),
            Operand::make_imm(3));
        helper->emit(
            Opcode::MOV,
            Operand::make_reg(RegID::R0),
            Operand::make_vreg(3));
        helper->emit(Opcode::RET);

        auto caller = std::make_shared<LIRFunction>("main");
        for (int i = 0; i < 3; ++i) {
            caller->emit(
                Opcode::MOV,
                Operand::make_reg(RegID::R0),
                Operand::make_imm(i));
            caller->emit(
                Opcode::CALL,
                Operand::none(),
                Operand::none(),
                Operand::none(),
                "helper");
            caller->emit(
                Opcode::MOV,
                Operand::make_vreg(i),
                Operand::make_reg(RegID::R0));
        }
        caller->emit(Opcode::RET);

        unit->add_function(helper);
        unit->add_function(caller);
        return unit;
    };

    // Случай N = 5 < 6: запрет подстановки
    {
        auto u = make_unit();
        InlineConfig cfg{5, 100};
        bool changed = InlineOptimizer::optimize_unit(u, cfg);
        CHECK(!changed);
    }

    // Случай N = 10, M = 15: влезает 1 вызов
    {
        auto u = make_unit();
        InlineConfig cfg{10, 15};
        bool changed = InlineOptimizer::optimize_unit(u, cfg);
        CHECK(changed);

        int remaining_calls = 0;
        for (const auto& inst : u->functions[1]->instructions) {
            if (inst.op == Opcode::CALL && inst.label_target == "helper") {
                ++remaining_calls;
            }
        }
        CHECK(remaining_calls == 2);
        CHECK(InlineOptimizer::count_operations(u->functions[1]) <= 15);
    }

    std::cout << "[PASS] test_inline_heuristics_N_and_M" << std::endl;
}

// Защита от прямой и взаимной рекурсии
void test_recursion_protection() {
    auto unit = std::make_shared<LIRTranslationUnit>("rec_test");

    auto self_rec = std::make_shared<LIRFunction>("self_rec");
    self_rec->emit(
        Opcode::CALL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "self_rec");
    self_rec->emit(Opcode::RET);

    auto ping = std::make_shared<LIRFunction>("ping");
    ping->emit(
        Opcode::CALL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "pong");
    ping->emit(Opcode::RET);

    auto pong = std::make_shared<LIRFunction>("pong");
    pong->emit(
        Opcode::CALL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "ping");
    pong->emit(Opcode::RET);

    auto main_fn = std::make_shared<LIRFunction>("main");
    main_fn->emit(
        Opcode::CALL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "self_rec");
    main_fn->emit(
        Opcode::CALL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "ping");
    main_fn->emit(Opcode::RET);

    unit->add_function(self_rec);
    unit->add_function(ping);
    unit->add_function(pong);
    unit->add_function(main_fn);

    auto cg = InlineOptimizer::build_call_graph(unit);
    auto rec = InlineOptimizer::find_recursive_functions(cg);
    CHECK(rec.count("self_rec") == 1);
    CHECK(rec.count("ping") == 1);
    CHECK(rec.count("pong") == 1);
    CHECK(rec.count("main") == 0);

    bool changed = InlineOptimizer::optimize_unit(unit, InlineConfig{100, 1000});
    CHECK(!changed);

    std::cout << "[PASS] test_recursion_protection" << std::endl;
}

// Отказ от подстановки CALL_PTR
void test_skip_indirect_call_ptr() {
    auto unit = std::make_shared<LIRTranslationUnit>("call_ptr_test");

    auto target = std::make_shared<LIRFunction>("target");
    target->emit(Opcode::MOV, Operand::make_reg(RegID::R0), Operand::make_imm(7));
    target->emit(Opcode::RET);

    auto main_fn = std::make_shared<LIRFunction>("main");
    main_fn->emit(
        Opcode::CALL_PTR,
        Operand::none(),
        Operand::make_vreg(0),
        Operand::none());
    main_fn->emit(Opcode::RET);

    unit->add_function(target);
    unit->add_function(main_fn);

    bool changed = InlineOptimizer::optimize_unit(unit, InlineConfig{100, 1000});
    CHECK(!changed);

    bool still_has_call_ptr = false;
    for (const auto& inst : main_fn->instructions) {
        if (inst.op == Opcode::CALL_PTR) still_has_call_ptr = true;
    }
    CHECK(still_has_call_ptr);

    std::cout << "[PASS] test_skip_indirect_call_ptr" << std::endl;
}

// Транзитивный bottom-up инлайнинг и слияние стека
void test_transitive_and_stack_frame_inline() {
    auto unit = std::make_shared<LIRTranslationUnit>("transitive_stack");

    auto leaf = std::make_shared<LIRFunction>("leaf");
    leaf->frame.allocate_slot("x", 8);
    leaf->emit(
        Opcode::STORE,
        Operand::make_mem(RegID::SP, -8),
        Operand::make_reg(RegID::BP));
    leaf->emit(
        Opcode::MOV,
        Operand::make_reg(RegID::BP),
        Operand::make_reg(RegID::SP));
    leaf->emit(
        Opcode::SUB,
        Operand::make_reg(RegID::SP),
        Operand::make_reg(RegID::SP),
        Operand::make_imm(8));
    leaf->emit(
        Opcode::STORE,
        Operand::make_mem(RegID::BP, -8),
        Operand::make_imm(42));
    leaf->emit(
        Opcode::LOAD,
        Operand::make_reg(RegID::R0),
        Operand::make_mem(RegID::BP, -8));
    leaf->emit(
        Opcode::MOV,
        Operand::make_reg(RegID::SP),
        Operand::make_reg(RegID::BP));
    leaf->emit(
        Opcode::LOAD,
        Operand::make_reg(RegID::BP),
        Operand::make_mem(RegID::SP, -8));
    leaf->emit(Opcode::RET);

    auto mid = std::make_shared<LIRFunction>("mid");
    mid->emit(
        Opcode::STORE,
        Operand::make_mem(RegID::SP, -8),
        Operand::make_reg(RegID::BP));
    mid->emit(
        Opcode::MOV,
        Operand::make_reg(RegID::BP),
        Operand::make_reg(RegID::SP));
    mid->emit(
        Opcode::CALL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "leaf");
    mid->emit(
        Opcode::MOV,
        Operand::make_reg(RegID::SP),
        Operand::make_reg(RegID::BP));
    mid->emit(
        Opcode::LOAD,
        Operand::make_reg(RegID::BP),
        Operand::make_mem(RegID::SP, -8));
    mid->emit(Opcode::RET);

    auto top = std::make_shared<LIRFunction>("top");
    top->emit(
        Opcode::STORE,
        Operand::make_mem(RegID::SP, -8),
        Operand::make_reg(RegID::BP));
    top->emit(
        Opcode::MOV,
        Operand::make_reg(RegID::BP),
        Operand::make_reg(RegID::SP));
    top->emit(
        Opcode::CALL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "mid");
    top->emit(
        Opcode::MOV,
        Operand::make_reg(RegID::SP),
        Operand::make_reg(RegID::BP));
    top->emit(
        Opcode::LOAD,
        Operand::make_reg(RegID::BP),
        Operand::make_mem(RegID::SP, -8));
    top->emit(Opcode::RET);

    // Отказ инлайнить функцию со стеком в caller без пролога
    auto unit_no_pro = std::make_shared<LIRTranslationUnit>("no_pro");
    auto bad_caller = std::make_shared<LIRFunction>("bad");
    bad_caller->emit(
        Opcode::CALL,
        Operand::none(),
        Operand::none(),
        Operand::none(),
        "leaf");
    bad_caller->emit(Opcode::RET);
    unit_no_pro->add_function(leaf);
    unit_no_pro->add_function(bad_caller);
    CHECK(!InlineOptimizer::optimize_unit(unit_no_pro, InlineConfig{50, 200}));

    unit->add_function(leaf);
    unit->add_function(mid);
    unit->add_function(top);

    bool changed = InlineOptimizer::optimize_unit(unit, InlineConfig{50, 200});
    CHECK(changed);
    CHECK(top->frame.total_stack_size == 24);

    bool has_call = false;
    bool has_shifted_mem = false;
    for (const auto& inst : top->instructions) {
        if (inst.op == Opcode::CALL) has_call = true;
        if (inst.dst.kind == Operand::Kind::MEM &&
            inst.dst.base_reg == RegID::BP &&
            inst.dst.mem_offset == -24) {
            has_shifted_mem = true;
        }
    }
    CHECK(!has_call);
    CHECK(has_shifted_mem);

    std::cout << "[PASS] test_transitive_and_stack_frame_inline" << std::endl;
}

// Повторный вызов, ветвления и ранние RET
void test_multiple_inline_with_branches_and_early_ret() {
    const std::string src = R"(
        i32 clamp_pos(i32 x) {
            if (x < 0) {
                return 0;
            }
            return x + 10;
        }

        i32 main(i32 argc, ptr$ ptr$ char \ \ argv) {
            i32 a = clamp_pos(5);
            i32 b = clamp_pos(0 - 3);
            printi(a + b);
            return 0;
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

    bool inlined = InlineOptimizer::optimize_unit(
        lir_unit,
        InlineConfig{40, 300});
    CHECK(inlined);

    LIRFunctionPtr main_fn;
    for (const auto& fn : lir_unit->functions) {
        if (fn->name == "main") main_fn = fn;
    }
    CHECK(main_fn != nullptr);

    std::unordered_set<std::string> seen_labels;
    for (const auto& inst : main_fn->instructions) {
        CHECK(!(inst.op == Opcode::CALL && inst.label_target == "clamp_pos"));
        if (inst.op == Opcode::LABEL) {
            bool inserted = seen_labels.insert(inst.label_target).second;
            CHECK(inserted);
        }
    }

    // Повторный прогон не должен вызывать коллизии меток
    InlineOptimizer::optimize_unit(lir_unit, InlineConfig{40, 300});

    // Сквозная проверка компиляции и исполнения
    LocalOptimizer::optimize_unit(lir_unit);
    CFGOptimizer::optimize_unit(lir_unit);
    LoopOptimizer::optimize_unit(lir_unit);
    LocalOptimizer::optimize_unit(lir_unit);

    std::string c_code = backend::CCodeGenerator::generate_c(lir_unit);
    std::ofstream out("generated_inline_test.c");
    out << c_code;
    out.close();

    int compile_res = -1;
#ifndef _WIN32
    std::ifstream chibicc_check("tools/chibicc/chibicc");
    if (chibicc_check.good()) {
        compile_res = std::system(
            "./tools/chibicc/chibicc -Ibackend/runtime "
            "generated_inline_test.c backend/runtime/to_runtime.c "
            "-o test_inline_run");
    } else {
        compile_res = std::system(
            "gcc -Ibackend/runtime generated_inline_test.c "
            "backend/runtime/to_runtime.c -o test_inline_run");
    }
    CHECK(compile_res == 0);
    int run_res = std::system("./test_inline_run > test_inline_out.txt");
    CHECK(run_res == 0);
#else
    compile_res = std::system(
        "gcc -Ibackend/runtime generated_inline_test.c "
        "backend/runtime/to_runtime.c -o test_inline_run.exe");
    CHECK(compile_res == 0);
    int run_res = std::system(".\\test_inline_run.exe > test_inline_out.txt");
    CHECK(run_res == 0);
#endif

    std::ifstream out_check("test_inline_out.txt");
    std::string out_content(
        (std::istreambuf_iterator<char>(out_check)),
        std::istreambuf_iterator<char>());
    CHECK(out_content.find("15") != std::string::npos);

    std::remove("generated_inline_test.c");
    std::remove("test_inline_out.txt");
#ifndef _WIN32
    std::remove("test_inline_run");
#else
    std::remove("test_inline_run.exe");
#endif

    std::cout << "[PASS] test_multiple_inline_with_branches_and_early_ret"
        << std::endl;
}

// Инлайн малых функций в examples/string_utils.to
void test_string_utils_inline() {
    auto parse_res = parse_file("examples/string_utils.to");
    CHECK(parse_res.success && parse_res.root != nullptr);

    SemanticAnalyzer sem;
    bool sem_ok = sem.analyze(parse_res.root);
    CHECK(sem_ok);

    hir::HIRGenerator hir_gen;
    auto hir_unit = hir_gen.generate(parse_res.root);
    auto lir_unit = LIRGenerator::generate(hir_unit);

    LocalOptimizer::optimize_unit(lir_unit);

    bool inlined = InlineOptimizer::optimize_unit(
        lir_unit,
        InlineConfig{20, 200});
    CHECK(inlined);

    for (const auto& fn : lir_unit->functions) {
        if (fn->name == "main") {
            for (const auto& inst : fn->instructions) {
                CHECK(!(inst.op == Opcode::CALL &&
                    inst.label_target == "is_even"));
                CHECK(!(inst.op == Opcode::CALL &&
                    inst.label_target == "power_of_two"));
            }
        }
    }

    std::cout << "[PASS] test_string_utils_inline" << std::endl;
}

int main() {
    std::cout << "Running Interprocedural Inline Tests..." << std::endl;
    test_basic_inline();
    test_inline_heuristics_N_and_M();
    test_recursion_protection();
    test_skip_indirect_call_ptr();
    test_transitive_and_stack_frame_inline();
    test_multiple_inline_with_branches_and_early_ret();
    test_string_utils_inline();
    std::cout << "All Inline tests passed!" << std::endl;
    return 0;
}
