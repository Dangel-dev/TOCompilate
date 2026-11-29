add_library(backend_lib STATIC
    runtime/to_runtime.c
    c_codegen.cpp
)

target_include_directories(backend_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime
    ${CMAKE_SOURCE_DIR}/lir
    ${CMAKE_SOURCE_DIR}/hir
    ${CMAKE_SOURCE_DIR}/frontend
    ${CMAKE_SOURCE_DIR}/frontend/ast
    ${CMAKE_SOURCE_DIR}/frontend/parser
    ${CMAKE_SOURCE_DIR}/frontend/semantics
    ${CMAKE_SOURCE_DIR}/tools
)

target_link_libraries(backend_lib PUBLIC lir_lib hir_lib frontend_lib)

add_executable(test_codegen tests/test_codegen.cpp)
target_link_libraries(test_codegen PRIVATE backend_lib)

add_executable(to_codegen_cli src/main.cpp)
target_link_libraries(to_codegen_cli PRIVATE backend_lib)

add_test(NAME codegen COMMAND test_codegen WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
