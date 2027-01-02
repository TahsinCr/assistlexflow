cmake_minimum_required(VERSION 3.24)
project(AssistLexFlow VERSION 1.1.1 LANGUAGES C CXX)

include(GNUInstallDirs)
include(FetchContent)
include(CTest)

option(ALF_BUILD_SHARED "Build assistlexflow as a shared library" OFF)
option(ALF_BUILD_LLAMA "Fetch and build bundled llama-server" ON)
option(ALF_BACKEND_DL "Build llama.cpp backends as dynamically loaded plugins (CPU + Vulkan/Metal + optional CUDA)" OFF)
option(ALF_ENABLE_CLI "Build assistlexflow CLI binary" ON)
option(ALF_ENABLE_MODEL_DOWNLOAD "Enable platform-native HTTPS model downloads in C++ model_manager" ON)
option(ALF_USE_LINKED_CURL "Link directly against libcurl instead of dynamic dlopen on POSIX/Android" OFF)
option(ALF_ENABLE_NODE_BINDING "Build Node.js N-API native addon" OFF)
option(ASSISTLEXFLOW_BUILD_TESTS "Build AssistLexFlow unit and integration tests" ON)
option(ASSISTLEXFLOW_BUILD_BENCHMARKS "Build AssistLexFlow benchmark suite" ON)

set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(ALF_BACKEND_DL)
    set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
    set(ALF_BUILD_SHARED ON CACHE BOOL "" FORCE)
    set(GGML_BACKEND_DL ON CACHE BOOL "" FORCE)
    set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
endif()

if(ALF_BUILD_LLAMA)
    if(GGML_VULKAN)
        find_package(SPIRV-Headers CONFIG QUIET)
        if(NOT SPIRV-Headers_FOUND)
            FetchContent_Declare(
                spirv_headers
                URL https://github.com/KhronosGroup/SPIRV-Headers/archive/ad9184e76a66b1001c29db9b0a3e87f646c64de0.tar.gz
                DOWNLOAD_EXTRACT_TIMESTAMP TRUE
            )
            FetchContent_GetProperties(spirv_headers)
            if(NOT spirv_headers_POPULATED)
                if(POLICY CMP0169)
                    cmake_policy(SET CMP0169 OLD)
                endif()
                FetchContent_Populate(spirv_headers)
            endif()
            file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/_spirv_headers_cfg/SPIRV-HeadersConfig.cmake"
                "if(NOT TARGET SPIRV-Headers::SPIRV-Headers)\n"
                "    add_library(SPIRV-Headers::SPIRV-Headers INTERFACE IMPORTED)\n"
                "    set_target_properties(SPIRV-Headers::SPIRV-Headers PROPERTIES INTERFACE_INCLUDE_DIRECTORIES \"${spirv_headers_SOURCE_DIR}/include\")\n"
                "endif()\n"
                "set(SPIRV-Headers_FOUND TRUE)\n"
            )
            set(SPIRV-Headers_DIR "${CMAKE_CURRENT_BINARY_DIR}/_spirv_headers_cfg" CACHE PATH "" FORCE)
            set(GGML_VULKAN_SPIRV_INCLUDE_DIR "${spirv_headers_SOURCE_DIR}/include" CACHE PATH "" FORCE)
        endif()
    endif()

    include(cmake/LlamaSource.cmake)
    set(LLAMA_BUILD_COMMIT "${ASSISTLEXFLOW_LLAMA_REVISION}")
    set(LLAMA_BUILD_NUMBER 0)
    set(LLAMA_BUILD_COMMON ON)
    set(LLAMA_BUILD_SERVER ON)
    set(LLAMA_BUILD_TOOLS ON)
    set(LLAMA_BUILD_TESTS OFF)
    set(LLAMA_BUILD_EXAMPLES OFF)
    set(LLAMA_BUILD_UI OFF)
    set(LLAMA_USE_PREBUILT_UI OFF)
    set(LLAMA_OPENSSL OFF)
    set(LLAMA_USE_SYSTEM_GGML OFF)
    if(ALF_BACKEND_DL)
        set(GGML_BACKEND_DL ON CACHE BOOL "" FORCE)
        set(GGML_BACKEND_DIR "" CACHE PATH "" FORCE)
    else()
        set(GGML_BACKEND_DL OFF)
    endif()
    FetchContent_MakeAvailable(llama_cpp)
    if(ALF_BACKEND_DL)
        if(APPLE)
            set(_ALF_DL_ORIGIN "@loader_path")
        elseif(UNIX)
            set(_ALF_DL_ORIGIN "$ORIGIN")
        endif()
        if(DEFINED _ALF_DL_ORIGIN)
            if(TARGET llama-server)
                set_target_properties(llama-server PROPERTIES
                    INSTALL_RPATH "${_ALF_DL_ORIGIN};${_ALF_DL_ORIGIN}/../${CMAKE_INSTALL_LIBDIR};${_ALF_DL_ORIGIN}/../_libs")
            endif()
            foreach(_t IN ITEMS llama ggml ggml-base llama-server-impl mtmd ggml-cpu ggml-vulkan ggml-metal ggml-cuda)
                if(TARGET ${_t})
                    set_target_properties(${_t} PROPERTIES
                        INSTALL_RPATH "${_ALF_DL_ORIGIN};${_ALF_DL_ORIGIN}/../${CMAKE_INSTALL_LIBDIR};${_ALF_DL_ORIGIN}/../_libs")
                endif()
            endforeach()
        endif()
        if(TARGET llama-server-impl)
            install(TARGETS llama-server-impl
                LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
                RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
            )
        endif()
    endif()
else()
    set(_ALF_VENDOR_DIR "")
    foreach(_cand IN ITEMS
        "${CMAKE_CURRENT_SOURCE_DIR}/build/cpu/_deps/llama_cpp-src/vendor"
        "${CMAKE_CURRENT_SOURCE_DIR}/build/cuda/_deps/llama_cpp-src/vendor"
        "${CMAKE_CURRENT_SOURCE_DIR}/build/vulkan/_deps/llama_cpp-src/vendor"
        "${CMAKE_CURRENT_SOURCE_DIR}/build/metal/_deps/llama_cpp-src/vendor")
        if(EXISTS "${_cand}/cpp-httplib/httplib.cpp" AND EXISTS "${_cand}/nlohmann/json.hpp")
            set(_ALF_VENDOR_DIR "${_cand}")
            break()
        endif()
    endforeach()
    if(NOT _ALF_VENDOR_DIR)
        if(POLICY CMP0169)
            cmake_policy(SET CMP0169 OLD)
        endif()
        include(cmake/LlamaSource.cmake)
        FetchContent_GetProperties(llama_cpp)
        if(NOT llama_cpp_POPULATED)
            FetchContent_Populate(llama_cpp)
        endif()
        set(_ALF_VENDOR_DIR "${llama_cpp_SOURCE_DIR}/vendor")
    endif()

    find_package(Threads REQUIRED)
    add_library(alf_nlohmann INTERFACE)
    add_library(vendor::nlohmann ALIAS alf_nlohmann)
    target_include_directories(alf_nlohmann INTERFACE "${_ALF_VENDOR_DIR}")

    add_library(alf_cpp_httplib STATIC
        "${_ALF_VENDOR_DIR}/cpp-httplib/httplib.cpp"
        "${_ALF_VENDOR_DIR}/cpp-httplib/httplib.h"
    )
    add_library(vendor::cpp-httplib ALIAS alf_cpp_httplib)
    if(MSVC)
        target_compile_options(alf_cpp_httplib PRIVATE /w)
    else()
        target_compile_options(alf_cpp_httplib PRIVATE -w)
    endif()
    target_include_directories(alf_cpp_httplib PUBLIC "${_ALF_VENDOR_DIR}")
    target_link_libraries(alf_cpp_httplib PRIVATE Threads::Threads)
    if(WIN32 AND NOT MSVC)
        target_link_libraries(alf_cpp_httplib PUBLIC ws2_32)
    endif()
    target_compile_features(alf_cpp_httplib PRIVATE cxx_std_17)
    target_compile_definitions(alf_cpp_httplib PRIVATE
        CPPHTTPLIB_FORM_URL_ENCODED_PAYLOAD_MAX_LENGTH=1048576
        CPPHTTPLIB_LISTEN_BACKLOG=512
        CPPHTTPLIB_REQUEST_URI_MAX_LENGTH=32768
        CPPHTTPLIB_TCP_NODELAY=1
    )
endif()

if(ALF_BUILD_SHARED)
    set(_ALF_LIB_TYPE SHARED)
else()
    set(_ALF_LIB_TYPE STATIC)
endif()

set(_ALF_CATALOG_JSON "${CMAKE_CURRENT_SOURCE_DIR}/manifests/models.catalog.json")
set(_ALF_CATALOG_HDR "${CMAKE_CURRENT_BINARY_DIR}/generated/alf_catalog_embed.hpp")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_ALF_CATALOG_JSON}")
file(READ "${_ALF_CATALOG_JSON}" _ALF_CATALOG_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _ALF_CATALOG_BYTES "${_ALF_CATALOG_HEX}")
string(LENGTH "${_ALF_CATALOG_HEX}" _ALF_CATALOG_HEX_LEN)
math(EXPR _ALF_CATALOG_LEN "${_ALF_CATALOG_HEX_LEN} / 2")
file(WRITE "${_ALF_CATALOG_HDR}"
    "#pragma once\n"
    "#include <cstddef>\n"
    "static constexpr unsigned char kEmbeddedModelsCatalogBytes[] = {\n${_ALF_CATALOG_BYTES}\n};\n"
    "static inline const char * kEmbeddedModelsCatalogJson = reinterpret_cast<const char *>(kEmbeddedModelsCatalogBytes);\n"
    "static constexpr std::size_t kEmbeddedModelsCatalogJsonSize = ${_ALF_CATALOG_LEN}u;\n"
)

add_library(assistlexflow ${_ALF_LIB_TYPE}
    src/optimizer.cpp
    src/relay.cpp
    src/local_server.cpp
    src/client.cpp
    src/system.cpp
    src/http_downloader.cpp
    src/model_manager.cpp
    src/c_api.cpp
)
add_library(assistlexflow::assistlexflow ALIAS assistlexflow)
add_library(alf::assistlexflow ALIAS assistlexflow)
target_compile_features(assistlexflow PUBLIC cxx_std_20)
set(_alf_header "${CMAKE_CURRENT_SOURCE_DIR}/include/assistlexflow/assistlexflow.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_alf_header}")
foreach(part MAJOR MINOR PATCH)
    file(STRINGS "${_alf_header}" line REGEX "^#define ALF_ABI_VERSION_${part} [0-9]+$")
    string(REGEX MATCH "[0-9]+$" ALF_ABI_${part} "${line}")
endforeach()
set_target_properties(assistlexflow PROPERTIES
    CXX_EXTENSIONS OFF
    VERSION ${ALF_ABI_MAJOR}.${ALF_ABI_MINOR}.${ALF_ABI_PATCH}
    SOVERSION ${ALF_ABI_MAJOR}
    WINDOWS_EXPORT_ALL_SYMBOLS ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)

if(ALF_BUILD_SHARED)
    target_compile_definitions(assistlexflow PRIVATE ALF_BUILD_SHARED)
    if(WIN32)
        set_target_properties(assistlexflow PROPERTIES OUTPUT_NAME "assistlexflow-${ALF_ABI_MAJOR}")
        target_compile_definitions(assistlexflow PUBLIC ALF_USE_SHARED)
    endif()
endif()

target_include_directories(assistlexflow
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(assistlexflow
    PRIVATE
        $<BUILD_INTERFACE:vendor::cpp-httplib>
        $<BUILD_INTERFACE:vendor::nlohmann>
)
target_compile_definitions(assistlexflow PRIVATE
    "ALF_CATALOG_EMBED_HEADER=\"${_ALF_CATALOG_HDR}\""
)
if(ALF_ENABLE_MODEL_DOWNLOAD)
    target_compile_definitions(assistlexflow PRIVATE ALF_ENABLE_MODEL_DOWNLOAD)
    if(APPLE AND IOS)
        enable_language(OBJCXX)
        target_sources(assistlexflow PRIVATE src/http_downloader_apple.mm)
        set_source_files_properties(src/http_downloader_apple.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
        target_compile_definitions(assistlexflow PRIVATE ALF_USE_NSURLSESSION)
        target_link_libraries(assistlexflow PRIVATE "-framework Foundation")
    elseif(ALF_USE_LINKED_CURL AND NOT WIN32)
        find_package(CURL REQUIRED)
        target_compile_definitions(assistlexflow PRIVATE ALF_USE_LINKED_CURL)
        target_link_libraries(assistlexflow PRIVATE CURL::libcurl)
    endif()
endif()
if(WIN32)
    target_link_libraries(assistlexflow PRIVATE ws2_32)
    if(ALF_ENABLE_MODEL_DOWNLOAD)
        target_link_libraries(assistlexflow PRIVATE winhttp)
    endif()
elseif(UNIX AND NOT APPLE)
    target_link_libraries(assistlexflow PRIVATE ${CMAKE_DL_LIBS})
endif()

target_compile_definitions(assistlexflow
    PRIVATE
        CPPHTTPLIB_TCP_NODELAY=1
        CPPHTTPLIB_LISTEN_BACKLOG=512
)

if(MSVC)
    target_compile_options(assistlexflow PRIVATE /W4 /utf-8)
else()
    target_compile_options(assistlexflow PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(ALF_ENABLE_CLI)
    add_executable(assistlexflow_cli
        src/main.cpp
    )
    target_compile_features(assistlexflow_cli PRIVATE cxx_std_20)
    set_target_properties(assistlexflow_cli PROPERTIES
        CXX_EXTENSIONS OFF
        OUTPUT_NAME assistlexflow
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    target_link_libraries(assistlexflow_cli
        PRIVATE
            assistlexflow
            vendor::nlohmann
    )
    if(MSVC)
        target_compile_options(assistlexflow_cli PRIVATE /W4 /utf-8)
    else()
        target_compile_options(assistlexflow_cli PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

if(ASSISTLEXFLOW_BUILD_TESTS AND BUILD_TESTING)
    add_executable(assistlexflow_tests
        tests/test_main.cpp
        tests/test_optimizer.cpp
        tests/test_relay.cpp
        tests/test_local_server.cpp
        tests/test_system.cpp
        tests/test_c_api.cpp
        tests/test_model_manager.cpp
    )
    target_compile_features(assistlexflow_tests PRIVATE cxx_std_20)
    set_target_properties(assistlexflow_tests PROPERTIES
        CXX_EXTENSIONS OFF
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    target_link_libraries(assistlexflow_tests
        PRIVATE
            assistlexflow
            vendor::cpp-httplib
            vendor::nlohmann
    )
    target_include_directories(assistlexflow_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    if(WIN32)
        target_link_libraries(assistlexflow_tests PRIVATE ws2_32)
    endif()
    if(MSVC)
        target_compile_options(assistlexflow_tests PRIVATE /W4 /utf-8)
    else()
        target_compile_options(assistlexflow_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME assistlexflow_tests COMMAND assistlexflow_tests)

    add_executable(alf_c99_smoke_test
        tests/c99_smoke_test.c
    )
    set_target_properties(alf_c99_smoke_test PROPERTIES
        C_STANDARD 99
        C_EXTENSIONS OFF
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    target_link_libraries(alf_c99_smoke_test PRIVATE assistlexflow)
    add_test(NAME alf_c99_smoke_test COMMAND alf_c99_smoke_test)
endif()

if(ASSISTLEXFLOW_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

if(ALF_ENABLE_NODE_BINDING)
    add_subdirectory(bindings/node)
endif()

# ----------------------------------------------------------------------------
# Install & Package Config Rules
# ----------------------------------------------------------------------------
if(APPLE)
    set(ALF_INSTALL_ORIGIN "@loader_path")
elseif(UNIX)
    set(ALF_INSTALL_ORIGIN "$ORIGIN")
endif()
if(DEFINED ALF_INSTALL_ORIGIN)
    set_target_properties(assistlexflow PROPERTIES INSTALL_RPATH "${ALF_INSTALL_ORIGIN}")
endif()

set(ALF_EXPORT_ARGS)
if(ALF_BUILD_SHARED)
    list(APPEND ALF_EXPORT_ARGS EXPORT AssistLexFlowTargets)
endif()
install(TARGETS assistlexflow ${ALF_EXPORT_ARGS}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
if(ALF_BUILD_SHARED)
    include(CMakePackageConfigHelpers)
    set(ALF_CMAKE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/AssistLexFlow")
    configure_package_config_file(
        cmake/AssistLexFlowConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/AssistLexFlowConfig.cmake"
        INSTALL_DESTINATION "${ALF_CMAKE_INSTALL_DIR}"
    )
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/AssistLexFlowConfigVersion.cmake"
        COMPATIBILITY SameMajorVersion
    )
    install(EXPORT AssistLexFlowTargets NAMESPACE alf:: DESTINATION "${ALF_CMAKE_INSTALL_DIR}")
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/AssistLexFlowConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/AssistLexFlowConfigVersion.cmake"
        DESTINATION "${ALF_CMAKE_INSTALL_DIR}"
    )
endif()

if(ALF_ENABLE_CLI)
    if(DEFINED ALF_INSTALL_ORIGIN)
        set_target_properties(assistlexflow_cli PROPERTIES
            INSTALL_RPATH "${ALF_INSTALL_ORIGIN}/../${CMAKE_INSTALL_LIBDIR};${ALF_INSTALL_ORIGIN}/../_libs")
    endif()
    install(TARGETS assistlexflow_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(TARGET assistlexflow_node)
    if(WIN32)
        set(ALF_NODE_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}")
    else()
        set(ALF_NODE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/assistlexflow")
        if(DEFINED ALF_INSTALL_ORIGIN)
            set_target_properties(assistlexflow_node PROPERTIES INSTALL_RPATH "${ALF_INSTALL_ORIGIN}/..;${ALF_INSTALL_ORIGIN}")
        endif()
    endif()
    install(TARGETS assistlexflow_node
        LIBRARY DESTINATION "${ALF_NODE_INSTALL_DIR}"
        RUNTIME DESTINATION "${ALF_NODE_INSTALL_DIR}"
    )
endif()

install(DIRECTORY include/assistlexflow DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

set(ALF_INSTALL_DATA_DIR "${CMAKE_INSTALL_DATADIR}/assistlexflow")
install(FILES
    LICENSE
    NOTICE
    COPYRIGHT
    README.md
    README-TR.md
    CHANGELOG.md
    CONTRIBUTING.md
    SECURITY.md
    DESTINATION "${ALF_INSTALL_DATA_DIR}"
)
install(DIRECTORY docs/ DESTINATION "${ALF_INSTALL_DATA_DIR}/docs")
install(FILES
    manifests/models.catalog.json
    manifests/upstream.lock.json
    DESTINATION "${ALF_INSTALL_DATA_DIR}/manifests"
)
install(DIRECTORY manifests/licenses/ DESTINATION "${ALF_INSTALL_DATA_DIR}/manifests/licenses")
