add_library(llamashare_core STATIC
    protocol.h protocol.cpp
    invitation.h invitation.cpp
    requestfilter.h requestfilter.cpp
    agentconfig.h agentconfig.cpp
    iceconfig.h iceconfig.cpp
    peerlink.h peerlink.cpp
    signalingclient.h signalingclient.cpp
    llamaserver.h llamaserver.cpp
    hostbridge.h hostbridge.cpp
    hostsession.h hostsession.cpp
    localhttpserver.h localhttpserver.cpp
    clientbridge.h clientbridge.cpp
    clientsession.h clientsession.cpp)
llamashare_target(llamashare_core)
target_include_directories(llamashare_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# nlohmann::ordered_json preserves the key order of tool schemas; QJson reorders them.
target_include_directories(llamashare_core SYSTEM PRIVATE
    ${libdatachannel_SOURCE_DIR}/deps/json/single_include)
target_link_libraries(llamashare_core
    PUBLIC Qt6::Core Qt6::Network Qt6::WebSockets
    PRIVATE datachannel-static)
