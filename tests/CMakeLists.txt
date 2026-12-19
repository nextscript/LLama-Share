function(llamashare_test name)
    add_executable(${name} ${name}.cpp)
    llamashare_target(${name})
    target_link_libraries(${name} PRIVATE llamashare_core Qt6::Test ${ARGN})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 300)
endfunction()

llamashare_test(tst_units)
# libjuice provides the TURN server for the relay test.
llamashare_test(tst_session llamashare_signaling_lib juice-static)
llamashare_test(tst_share llamashare_signaling_lib)
# Started by tst_share as a child process.
add_executable(fakemcp fakemcp.cpp)
llamashare_target(fakemcp)
target_link_libraries(fakemcp PRIVATE Qt6::Core)
add_dependencies(tst_share fakemcp)

if(LLAMASHARE_BUILD_APP)
    llamashare_test(tst_ui llamashare_ui llamashare_signaling_lib)
    add_dependencies(tst_ui fakemcp)
    target_sources(tst_ui PRIVATE ${CMAKE_SOURCE_DIR}/src/app/app.qrc)
    set_target_properties(tst_ui PROPERTIES AUTORCC ON)
    # offscreen: no windows and no changes to the real clipboard
    set_tests_properties(tst_ui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_FONTDIR=C:/Windows/Fonts")
endif()
