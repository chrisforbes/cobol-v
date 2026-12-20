cmake_minimum_required(VERSION 3.20)
project(cobolv VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Source files for core logic
set(CORE_SOURCES
    src/lexer.cpp
    src/parser.cpp
    src/semantics.cpp
    src/emitter.cpp
    src/emitter_types.cpp
    src/emitter_statements.cpp
    src/emitter_gpu_ops.cpp
    src/emitter_expressions.cpp
    src/builtins.cpp
)

set(HEADERS
    include/lexer.hpp
    include/parser.hpp
    include/emitter.hpp
)

# Main executable
add_executable(cobolv src/main.cpp)
target_link_libraries(cobolv PRIVATE cobolv_core)

# Testing
include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/heads/main.zip
)
FetchContent_Declare(
  spirv_headers
  GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Headers.git
  GIT_TAG main
)
FetchContent_Declare(
  amber
  GIT_REPOSITORY https://github.com/google/amber.git
  GIT_TAG main
)
# For Windows: do not override the build's shared runtime settings
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(AMBER_SKIP_TESTS ON CACHE BOOL "" FORCE)
set(AMBER_SKIP_SPIRV_TOOLS ON CACHE BOOL "" FORCE)
set(AMBER_SKIP_SHADERC ON CACHE BOOL "" FORCE)
set(AMBER_SKIP_LODEPNG ON CACHE BOOL "" FORCE)
set(AMBER_SKIP_SAMPLES OFF CACHE BOOL "" FORCE)
set(SPIRV-Headers_SOURCE_DIR ${spirv_headers_SOURCE_DIR} CACHE STRING "" FORCE)

FetchContent_MakeAvailable(googletest spirv_headers)

FetchContent_GetProperties(amber)
if(NOT amber_POPULATED)
    FetchContent_Populate(amber)
    # Patch Amber samples to make image_diff optional (requires lodepng)
    file(READ "${amber_SOURCE_DIR}/samples/CMakeLists.txt" AMBER_SAMPLES_CMAKELISTS)
    if(NOT AMBER_SAMPLES_CMAKELISTS MATCHES "if\\(AMBER_ENABLE_LODEPNG\\)")
        string(REPLACE "set(IMAGE_DIFF_SOURCES" "if(AMBER_ENABLE_LODEPNG)\nset(IMAGE_DIFF_SOURCES" AMBER_SAMPLES_CMAKELISTS "${AMBER_SAMPLES_CMAKELISTS}")
        string(REPLACE "set_target_properties(image_diff PROPERTIES OUTPUT_NAME \"image_diff\")" "set_target_properties(image_diff PROPERTIES OUTPUT_NAME \"image_diff\")\nendif()" AMBER_SAMPLES_CMAKELISTS "${AMBER_SAMPLES_CMAKELISTS}")
        file(WRITE "${amber_SOURCE_DIR}/samples/CMakeLists.txt" "${AMBER_SAMPLES_CMAKELISTS}")
    endif()
    add_subdirectory(${amber_SOURCE_DIR} ${amber_BINARY_DIR})
endif()

enable_testing()

# Core library
add_library(cobolv_core ${CORE_SOURCES} ${HEADERS})
target_include_directories(cobolv_core PUBLIC 
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${spirv_headers_SOURCE_DIR}/include
)

add_executable(test_lexer tests/test_lexer.cpp)
target_link_libraries(test_lexer PRIVATE cobolv_core gtest_main)

add_executable(test_parser tests/test_parser.cpp)
target_link_libraries(test_parser PRIVATE cobolv_core gtest_main)

add_executable(test_emitter tests/test_emitter.cpp)
target_link_libraries(test_emitter PRIVATE cobolv_core gtest_main)

add_executable(test_e2e tests/test_e2e.cpp)
target_link_libraries(test_e2e PRIVATE cobolv_core gtest_main)

include(GoogleTest)
gtest_discover_tests(test_lexer)
gtest_discover_tests(test_parser)
gtest_discover_tests(test_emitter)
gtest_discover_tests(test_e2e)

add_executable(spirv_debug_dump src/spirv_debug_dump.cpp)

# Demo Application Target: vkcube_cobol
if (WIN32)
    find_package(Vulkan REQUIRED)

    if (Vulkan_FOUND)
        # Custom commands to compile COBOL-V shaders to SPIR-V SPV binaries
        # We use the generated cobolv compiler executable target to drive dependency tracking.
        add_custom_command(
            OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cube_vs.spv"
            COMMAND cobolv -g "${CMAKE_CURRENT_SOURCE_DIR}/demo/cube_vs.cob" "${CMAKE_CURRENT_BINARY_DIR}/cube_vs.spv"
            DEPENDS cobolv "${CMAKE_CURRENT_SOURCE_DIR}/demo/cube_vs.cob"
            COMMENT "Compiling COBOL-V Vertex Shader to SPIR-V"
        )

        add_custom_command(
            OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cube_fs.spv"
            COMMAND cobolv -g "${CMAKE_CURRENT_SOURCE_DIR}/demo/cube_fs.cob" "${CMAKE_CURRENT_BINARY_DIR}/cube_fs.spv"
            DEPENDS cobolv "${CMAKE_CURRENT_SOURCE_DIR}/demo/cube_fs.cob"
            COMMENT "Compiling COBOL-V Fragment Shader to SPIR-V"
        )

        # Executable Target using the custom generated .spv files
        add_executable(vkcube_cobol 
            demo/main.cpp 
            "${CMAKE_CURRENT_BINARY_DIR}/cube_vs.spv"
            "${CMAKE_CURRENT_BINARY_DIR}/cube_fs.spv"
        )
        
        target_link_libraries(vkcube_cobol PRIVATE Vulkan::Vulkan)
        
        # Copy the compiled .spv files next to the output executable for portable runtime resolution
        add_custom_command(
            TARGET vkcube_cobol POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_BINARY_DIR}/cube_vs.spv" "$<TARGET_FILE_DIR:vkcube_cobol>/cube_vs.spv"
            COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_BINARY_DIR}/cube_fs.spv" "$<TARGET_FILE_DIR:vkcube_cobol>/cube_fs.spv"
            COMMENT "Copying compiled SPIR-V shaders next to vkcube_cobol executable"
        )

        # Ray Tracing in One Weekend port: headless ray query runner plus one shader per chapter.
        file(GLOB RTIOW_SHADERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/demo/rtiow/*.cob")
        # The shaders double as regression tests for the compiler, so validate them too.
        find_program(SPIRV_VAL spirv-val HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")
        set(RTIOW_VALIDATE "")
        if (SPIRV_VAL)
            set(RTIOW_VALIDATE COMMAND "${SPIRV_VAL}" --target-env vulkan1.1spv1.4)
        endif()
        set(RTIOW_SPVS "")
        foreach(cob ${RTIOW_SHADERS})
            get_filename_component(name "${cob}" NAME_WE)
            set(spv "${CMAKE_CURRENT_BINARY_DIR}/rtiow/${name}.spv")
            add_custom_command(
                OUTPUT "${spv}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/rtiow"
                COMMAND cobolv "${cob}" "${spv}"
                ${RTIOW_VALIDATE} "$<$<BOOL:${SPIRV_VAL}>:${spv}>"
                DEPENDS cobolv "${cob}"
                COMMENT "Compiling RTIOW shader ${name}"
            )
            list(APPEND RTIOW_SPVS "${spv}")
        endforeach()
        add_executable(rtiow_runner demo/rtiow/runner.cpp ${RTIOW_SPVS})
        target_link_libraries(rtiow_runner PRIVATE Vulkan::Vulkan)

        # Buffer Device Address tree traversal demo (zero descriptor sets)
        set(BDA_TREE_SPV "${CMAKE_CURRENT_BINARY_DIR}/bda_tree/tree_search.spv")
        set(BDA_TREE_VALIDATE "")
        if (SPIRV_VAL)
            set(BDA_TREE_VALIDATE COMMAND "${SPIRV_VAL}" --target-env vulkan1.2)
        endif()
        add_custom_command(
            OUTPUT "${BDA_TREE_SPV}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/bda_tree"
            COMMAND cobolv "${CMAKE_CURRENT_SOURCE_DIR}/demo/bda_tree/tree_search.cob" "${BDA_TREE_SPV}"
            ${BDA_TREE_VALIDATE} "$<$<BOOL:${SPIRV_VAL}>:${BDA_TREE_SPV}>"
            DEPENDS cobolv "${CMAKE_CURRENT_SOURCE_DIR}/demo/bda_tree/tree_search.cob"
            COMMENT "Compiling BDA tree shader tree_search"
        )
        add_executable(bda_tree_runner demo/bda_tree/runner.cpp "${BDA_TREE_SPV}")
        target_link_libraries(bda_tree_runner PRIVATE Vulkan::Vulkan)

        # Parallel List Ranking demo (IS TYPEDEF / TYPE + BDA, zero descriptor sets)
        set(BDA_LIST_RANK_SPV "${CMAKE_CURRENT_BINARY_DIR}/bda_list_rank/list_rank.spv")
        add_custom_command(
            OUTPUT "${BDA_LIST_RANK_SPV}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/bda_list_rank"
            COMMAND cobolv "${CMAKE_CURRENT_SOURCE_DIR}/demo/bda_list_rank/list_rank.cob" "${BDA_LIST_RANK_SPV}"
            ${BDA_TREE_VALIDATE} "$<$<BOOL:${SPIRV_VAL}>:${BDA_LIST_RANK_SPV}>"
            DEPENDS cobolv "${CMAKE_CURRENT_SOURCE_DIR}/demo/bda_list_rank/list_rank.cob"
            COMMENT "Compiling BDA list ranking shader list_rank"
        )
        add_executable(bda_list_rank_runner demo/bda_list_rank/runner.cpp "${BDA_LIST_RANK_SPV}")
        target_link_libraries(bda_list_rank_runner PRIVATE Vulkan::Vulkan)

        # Self-hosted COBOL-V compiler running as a Vulkan compute shader
        set(SELFHOST_STAGE1_SPV "${CMAKE_CURRENT_BINARY_DIR}/selfhost/stage1.spv")
        add_custom_command(
            OUTPUT "${SELFHOST_STAGE1_SPV}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/selfhost"
            COMMAND cobolv "${CMAKE_CURRENT_SOURCE_DIR}/demo/selfhost/cobolv_self.cob" "${SELFHOST_STAGE1_SPV}"
            ${BDA_TREE_VALIDATE} "$<$<BOOL:${SPIRV_VAL}>:${SELFHOST_STAGE1_SPV}>"
            DEPENDS cobolv "${CMAKE_CURRENT_SOURCE_DIR}/demo/selfhost/cobolv_self.cob"
            COMMENT "Compiling self-hosted COBOL-V compiler (stage 1)"
        )
        add_executable(selfhost_runner demo/selfhost/runner.cpp "${SELFHOST_STAGE1_SPV}")
        target_link_libraries(selfhost_runner PRIVATE Vulkan::Vulkan)
    endif()
endif()
