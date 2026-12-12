add_library(lexer lexer.c)
add_library(vector INTERFACE)
add_library(hashmap INTERFACE)
add_library(ast ast.c)
add_library(parser parser.c)
add_library(diagnostics diagnostics.c)
add_library(repl_history repl_history.c)

file(GLOB runtime_src CONFIGURE_DEPENDS "runtime/*.c")

add_library(runtime ${runtime_src})

target_include_directories(lexer PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_include_directories(vector INTERFACE utils)
target_include_directories(hashmap INTERFACE utils)
target_include_directories(ast PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_include_directories(parser PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_include_directories(diagnostics PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_include_directories(repl_history PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_include_directories(runtime PUBLIC ${PROJECT_SOURCE_DIR}/src/runtime)

target_link_libraries(lexer PUBLIC vector)
target_link_libraries(parser PUBLIC lexer ast vector diagnostics)
target_link_libraries(runtime PUBLIC parser ast)

find_library(GLISP_MATH_LIBRARY m)
if(GLISP_MATH_LIBRARY)
  target_link_libraries(runtime PUBLIC ${GLISP_MATH_LIBRARY})
endif()

target_compile_definitions(runtime
                           PRIVATE GLISP_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
