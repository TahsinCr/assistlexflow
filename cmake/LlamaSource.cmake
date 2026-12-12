set(ASSISTLEXFLOW_LLAMA_REVISION "4f9c6e7bfd87267bc80fee13132d0c6227ccf247")
set(ASSISTLEXFLOW_LLAMA_SHA256 "80405a3639ec6e7625ef42cd3cd3b098e84b69a649759196ad48fee6cbd29777")
set(ASSISTLEXFLOW_LLAMA_ARCHIVE "" CACHE FILEPATH "Optional local copy of the pinned llama.cpp archive")

set(llama_archive "https://codeload.github.com/ggml-org/llama.cpp/tar.gz/${ASSISTLEXFLOW_LLAMA_REVISION}")
if(ASSISTLEXFLOW_LLAMA_ARCHIVE)
    get_filename_component(llama_archive "${ASSISTLEXFLOW_LLAMA_ARCHIVE}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
endif()

FetchContent_Declare(llama_cpp
    URL "${llama_archive}"
    URL_HASH "SHA256=${ASSISTLEXFLOW_LLAMA_SHA256}"
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
