#include "parser.hpp"
#include <cstdio>

extern int yyparse();
extern int yylineno;
extern int g_col_no;
extern void yyrestart(FILE*);

struct yy_buffer_state;
extern yy_buffer_state* yy_scan_string(const char* str);
extern void yy_delete_buffer(yy_buffer_state* buffer);

to_lang::ProgramNodePtr g_program_root = nullptr;
std::string g_parse_error = "";
int g_error_line = 0;

namespace to_lang {

    static void reset_parser_state() {
        g_program_root = nullptr;
        g_parse_error.clear();
        g_error_line = 0;
        yylineno = 1;
        g_col_no = 1;
    }

    static ParseResult finalize_parse_result(int parse_status) {
        ParseResult res;
        if (parse_status == 0 && g_parse_error.empty() &&
            g_program_root != nullptr) {
            res.success = true;
            res.root = g_program_root;
        } else {
            res.success = false;
            res.error_message = g_parse_error.empty()
                ? "Syntax error"
                : g_parse_error;
            res.error_line = g_error_line > 0 ? g_error_line : yylineno;
        }
        return res;
    }

    ParseResult parse_file(const std::string& filepath) {
        reset_parser_state();

        FILE* f = fopen(filepath.c_str(), "r");
        if (!f) {
            f = fopen(("../" + filepath).c_str(), "r");
        }
        if (!f) {
            f = fopen(("../../" + filepath).c_str(), "r");
        }
        if (!f) {
            ParseResult res;
            res.success = false;
            res.error_message = "Cannot open file: " + filepath;
            return res;
        }

        yyrestart(f);
        int parse_status = yyparse();
        fclose(f);

        return finalize_parse_result(parse_status);
    }

    ParseResult parse_string(const std::string& source_code) {
        reset_parser_state();

        yy_buffer_state* buffer = yy_scan_string(source_code.c_str());
        int parse_status = yyparse();
        yy_delete_buffer(buffer);

        return finalize_parse_result(parse_status);
    }

} // namespace to_lang

