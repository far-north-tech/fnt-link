# libFuzzer targets (Clang). Configure with -DCMAKE_C_COMPILER=clang -DFNT_LINK_FUZZ=ON; the library is instrumented
# through the -fsanitize=fuzzer-no-link option the top-level file adds.
foreach(name fuzz_frame fuzz_device)
    add_executable(${name} ${name}.c ../tests/reference.c)
    target_include_directories(${name} PRIVATE ../tests)
    target_link_libraries(${name} PRIVATE fnt_link)
    target_link_options(${name} PRIVATE -fsanitize=fuzzer)
endforeach()
