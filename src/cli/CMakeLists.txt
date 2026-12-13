add_executable(llamashare-cli main.cpp)
llamashare_target(llamashare-cli)
target_link_libraries(llamashare-cli PRIVATE llamashare_core)
