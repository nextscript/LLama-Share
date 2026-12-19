add_library(llamashare_ui STATIC
    theme.h theme.cpp
    appsettings.h appsettings.cpp
    settingsdialog.h settingsdialog.cpp
    tunnel.h tunnel.cpp
    appcontext.h appcontext.cpp
    modepage.h modepage.cpp
    mcpdialogs.h mcpdialogs.cpp
    mcppage.h mcppage.cpp
    filespage.h filespage.cpp
    guestdialog.h guestdialog.cpp
    hostpage.h hostpage.cpp
    clientpage.h clientpage.cpp
    mainwindow.h mainwindow.cpp)
llamashare_target(llamashare_ui)
target_include_directories(llamashare_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(llamashare_ui PUBLIC llamashare_core llamashare_signaling_lib Qt6::Widgets Qt6::Svg)
if(WIN32)
    target_link_libraries(llamashare_ui PRIVATE crypt32 wintrust)
endif()

add_executable(LlamaShare WIN32 main.cpp app.qrc)
if(WIN32)
    target_sources(LlamaShare PRIVATE app.rc)
endif()
llamashare_target(LlamaShare)
set_target_properties(LlamaShare PROPERTIES AUTORCC ON
    MACOSX_BUNDLE ON MACOSX_BUNDLE_GUI_IDENTIFIER io.github.llamashare
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION} MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION})
target_link_libraries(LlamaShare PRIVATE llamashare_ui)
