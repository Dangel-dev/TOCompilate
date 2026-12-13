add_library(opt_lib STATIC
    local_opt.cpp
    cfg_opt.cpp
    loop_opt.cpp
    inline_opt.cpp
)

target_include_directories(opt_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/lir
    ${CMAKE_SOURCE_DIR}/hir
    ${CMAKE_SOURCE_DIR}/frontend
    ${CMAKE_SOURCE_DIR}/frontend/ast
    ${CMAKE_SOURCE_DIR}/frontend/parser
    ${CMAKE_SOURCE_DIR}/frontend/semantics
    ${CMAKE_SOURCE_DIR}/tools
)

target_link_libraries(opt_lib PUBLIC lir_lib hir_lib frontend_lib)

add_executable(test_opt_local tests/test_opt_local.cpp)
target_link_libraries(test_opt_local PRIVATE opt_lib)

add_executable(test_opt_cfg tests/test_opt_cfg.cpp)
target_link_libraries(test_opt_cfg PRIVATE opt_lib)

add_executable(test_opt_loops tests/test_opt_loops.cpp)
target_link_libraries(test_opt_loops PRIVATE opt_lib)

add_executable(test_opt_inline tests/test_opt_inline.cpp)
target_link_libraries(test_opt_inline PRIVATE opt_lib backend_lib)

add_executable(opt_cli src/main.cpp)
target_link_libraries(opt_cli PRIVATE opt_lib)

add_test(NAME opt_local COMMAND test_opt_local WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME opt_cfg COMMAND test_opt_cfg WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME opt_loops COMMAND test_opt_loops WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME opt_inline COMMAND test_opt_inline WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
