# The device simulator: the library and the reference device over stdin and stdout (POSIX)
add_executable(fnt_link_sim fnt_link_sim.c ../tests/reference.c)
target_include_directories(fnt_link_sim PRIVATE ../tests)
target_link_libraries(fnt_link_sim PRIVATE fnt_link)
