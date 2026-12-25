add_executable(lexer_tests lexer_tests.c)
add_executable(vector_tests vector_tests.c)
add_executable(hashmap_tests hashmap_tests.c)
add_executable(parser_tests parser_tests.c)
add_executable(runtime_tests runtime_tests.c)
add_executable(ansi_tests ansi_tests.c)
add_executable(vm_bytecode_tests vm_bytecode_tests.c)
add_executable(vm_tests vm_tests.c)
add_executable(compiler_tests compiler_tests.c)

target_link_libraries(lexer_tests PRIVATE lexer)
target_link_libraries(vector_tests PRIVATE vector)
target_link_libraries(hashmap_tests PRIVATE hashmap)
target_link_libraries(parser_tests PRIVATE parser)
target_link_libraries(runtime_tests PRIVATE runtime repl_history)
target_compile_definitions(runtime_tests
                           PRIVATE GLISP_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(ansi_tests PRIVATE vector)
target_link_libraries(vm_bytecode_tests PRIVATE runtime)
target_link_libraries(vm_tests PRIVATE runtime)
target_link_libraries(compiler_tests PRIVATE runtime)

add_test(NAME lexer_tests COMMAND lexer_tests)
add_test(NAME vector_tests COMMAND vector_tests)
add_test(NAME hashmap_tests COMMAND hashmap_tests)
add_test(NAME parser_tests COMMAND parser_tests)
add_test(NAME runtime_tests COMMAND runtime_tests)
set_tests_properties(runtime_tests PROPERTIES WORKING_DIRECTORY
                                              "${CMAKE_SOURCE_DIR}")
add_test(NAME ansi_tests COMMAND ansi_tests)
add_test(NAME vm_bytecode_tests COMMAND vm_bytecode_tests)
add_test(NAME vm_tests COMMAND vm_tests)
add_test(NAME compiler_tests COMMAND compiler_tests)
add_test(NAME gc_stress COMMAND glisp
                                ${CMAKE_CURRENT_SOURCE_DIR}/gc_stress.lisp)
set_tests_properties(gc_stress PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION
                                          "gc_stress ok")
add_test(NAME cli_argv COMMAND glisp ${CMAKE_CURRENT_SOURCE_DIR}/argv_test.lisp
                               first -- -v)
add_test(NAME cli_argv_eval
         COMMAND glisp -e "(assert (= (len *argv*) 2))"
                 ${CMAKE_CURRENT_SOURCE_DIR}/argv_test.lisp first -- -v)
add_test(NAME cli_argv_empty
         COMMAND glisp ${CMAKE_CURRENT_SOURCE_DIR}/argv_empty_test.lisp)
add_test(NAME vm_smoke COMMAND glisp --vm
                               ${CMAKE_CURRENT_SOURCE_DIR}/vm_smoke.lisp)
set_tests_properties(vm_smoke PROPERTIES PASS_REGULAR_EXPRESSION "vm_smoke ok")
add_test(NAME gc_stress_vm COMMAND glisp --vm
                                   ${CMAKE_CURRENT_SOURCE_DIR}/gc_stress.lisp)
set_tests_properties(gc_stress_vm PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION
                                             "gc_stress ok")
add_test(NAME cli_argv_vm COMMAND glisp --vm
                                  ${CMAKE_CURRENT_SOURCE_DIR}/argv_test.lisp
                                  first -- -v)
