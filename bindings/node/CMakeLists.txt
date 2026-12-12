cmake_minimum_required(VERSION 3.24)

find_path(NODE_API_INCLUDE_DIR node_api.h
    PATHS /usr/include/node /usr/local/include/node
)

if(NODE_API_INCLUDE_DIR)
    add_library(assistlexflow_node SHARED
        "${CMAKE_CURRENT_SOURCE_DIR}/src/alf_napi.c"
    )
    set_target_properties(assistlexflow_node PROPERTIES
        PREFIX ""
        SUFFIX ".node"
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
    )
    target_include_directories(assistlexflow_node PRIVATE
        "${NODE_API_INCLUDE_DIR}"
        "${CMAKE_SOURCE_DIR}/include"
    )
    target_link_libraries(assistlexflow_node PRIVATE assistlexflow)
    if(MSVC)
        target_compile_options(assistlexflow_node PRIVATE /W4 /utf-8)
    else()
        target_compile_options(assistlexflow_node PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    if(WIN32)
        find_library(NODE_API_LIBRARY NAMES node REQUIRED)
        target_link_libraries(assistlexflow_node PRIVATE "${NODE_API_LIBRARY}")
    elseif(APPLE)
        set_target_properties(assistlexflow_node PROPERTIES
            LINK_FLAGS "-undefined dynamic_lookup"
        )
    endif()
else()
    message(FATAL_ERROR "Node-API headers not found. Set NODE_API_INCLUDE_DIR or disable ALF_ENABLE_NODE_BINDING.")
endif()
