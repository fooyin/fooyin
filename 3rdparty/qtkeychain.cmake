find_package(Qt6Keychain QUIET)
if(TARGET Qt6Keychain::Qt6Keychain)
    message(STATUS "Using system QtKeychain")
    return()
endif()

message(STATUS "Using 3rd-party QtKeychain")

function(setup_qtkeychain)
    include(FetchContent)

    set(fooyin_shared_libs ${BUILD_SHARED_LIBS})
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTING OFF)
    set(BUILD_TRANSLATIONS OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)

    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    FetchContent_Declare(
        qtkeychain
        URL https://github.com/frankosterfeld/qtkeychain/archive/refs/tags/0.18.0.tar.gz
        URL_HASH SHA256=837af59f2b950760a73eff81ccae817f7d3051183b447438dc610bb984a41691
        EXCLUDE_FROM_ALL
    )
    FetchContent_MakeAvailable(qtkeychain)

    set_property(CACHE BUILD_SHARED_LIBS PROPERTY VALUE ${fooyin_shared_libs})

    configure_file(${qtkeychain_SOURCE_DIR}/qtkeychain/keychain.h
                   ${qtkeychain_BINARY_DIR}/qtkeychain/qt6keychain/keychain.h COPYONLY)
    add_library(Qt6Keychain::Qt6Keychain ALIAS qt6keychain)
endfunction()

setup_qtkeychain()
