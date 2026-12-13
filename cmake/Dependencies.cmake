# libdatachannel with static MbedTLS: no OpenSSL DLLs needed next to the app.
include(FetchContent)

set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0069 NEW)

set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(MSVC_STATIC_RUNTIME OFF CACHE BOOL "" FORCE)
FetchContent_Declare(MbedTLS
    URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    EXCLUDE_FROM_ALL
    OVERRIDE_FIND_PACKAGE)

set(USE_MBEDTLS ON CACHE BOOL "" FORCE)
set(NO_WEBSOCKET ON CACHE BOOL "" FORCE)
set(NO_MEDIA ON CACHE BOOL "" FORCE)
set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
set(NO_TESTS ON CACHE BOOL "" FORCE)
FetchContent_Declare(libdatachannel
    GIT_REPOSITORY https://github.com/paullouisageneau/libdatachannel.git
    GIT_TAG v0.25.0
    GIT_SHALLOW TRUE
    EXCLUDE_FROM_ALL)

FetchContent_MakeAvailable(MbedTLS)
# libdatachannel only compiles its DTLS part with this option, even without media.
foreach(lib mbedcrypto mbedx509 mbedtls)
    target_compile_definitions(${lib} PUBLIC MBEDTLS_SSL_DTLS_SRTP)
endforeach()
# libdatachannel expects the target name of its own find module.
if(NOT TARGET MbedTLS::MbedTLS)
    # IMPORTED, so that libdatachannel's install(EXPORT) rule does not apply.
    add_library(MbedTLS::MbedTLS INTERFACE IMPORTED GLOBAL)
    set_target_properties(MbedTLS::MbedTLS PROPERTIES
        INTERFACE_LINK_LIBRARIES "mbedtls;mbedx509;mbedcrypto")
endif()
FetchContent_MakeAvailable(libdatachannel)
