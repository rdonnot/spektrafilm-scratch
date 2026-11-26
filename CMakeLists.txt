cmake_minimum_required(VERSION 3.20)
project(SpektraFilmSpa VERSION 0.1.0 LANGUAGES CXX)

if(POLICY CMP0177)
    cmake_policy(SET CMP0177 NEW)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---- SPA SDK ----------------------------------------------------------------
# SPA.h and SpaSuites.h come with the SCRATCH SDK from Assimilate and are not part of this
# repository. Put them next to this file, or pass -DSPA_INCLUDE_DIR=<folder with them>.
if(NOT DEFINED SPA_INCLUDE_DIR)
    set(SPA_INCLUDE_DIR "${CMAKE_SOURCE_DIR}")
endif()
if(NOT EXISTS "${SPA_INCLUDE_DIR}/SPA.h" OR NOT EXISTS "${SPA_INCLUDE_DIR}/SpaSuites.h")
    message(FATAL_ERROR "SPA.h / SpaSuites.h not found in ${SPA_INCLUDE_DIR}. They come with the "
                        "SCRATCH SDK from Assimilate: copy them there or set -DSPA_INCLUDE_DIR.")
endif()

# ---- Vulkan -----------------------------------------------------------------
find_package(Vulkan REQUIRED)
find_program(GLSLC_EXECUTABLE NAMES glslc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)

set(CORE_DIR "${CMAKE_SOURCE_DIR}/core")
set(OUT_DIR  "${CMAKE_BINARY_DIR}/$<CONFIG>")

# ---- Shaders (GLSL compute -> SPIR-V, same flags as the OFX build) ----------
file(GLOB SPEKTRA_SHADER_SOURCES CONFIGURE_DEPENDS "${CORE_DIR}/shaders/vulkan/*.comp")
set(SPEKTRA_SPV_FILES)
foreach(src IN LISTS SPEKTRA_SHADER_SOURCES)
    get_filename_component(name "${src}" NAME)
    set(spv "${CMAKE_BINARY_DIR}/shaders/${name}.spv")
    add_custom_command(
        OUTPUT "${spv}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/shaders"
        COMMAND "${GLSLC_EXECUTABLE}" -fshader-stage=compute "${src}" -o "${spv}"
        DEPENDS "${src}"
        VERBATIM)
    list(APPEND SPEKTRA_SPV_FILES "${spv}")
endforeach()
add_custom_target(SpektraShaders DEPENDS ${SPEKTRA_SPV_FILES})

set(SPEKTRA_DATA_FILES
    "${CORE_DIR}/generated/SpektraHanatos2025Spectra.f32"
    "${CORE_DIR}/generated/SpektraOutputGamutCompression.f32")

# ---- Renderer core (vendored spektrafilm-ofx Vulkan renderer + SPA patch) ---
add_library(SpektraCore STATIC
    "${CORE_DIR}/src/SpektraVulkanRenderer.cpp"
    "${CORE_DIR}/generated/SpektraGeneratedProfileCurves.cpp")
target_include_directories(SpektraCore PUBLIC "${CORE_DIR}/src" "${CORE_DIR}/generated")
target_compile_definitions(SpektraCore PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_link_libraries(SpektraCore PUBLIC Vulkan::Vulkan)
if(MSVC)
    target_compile_options(SpektraCore PRIVATE /O2 /bigobj /W3)
endif()
add_dependencies(SpektraCore SpektraShaders)

# Copies shaders/ and the .f32 tables next to a target's binary (the renderer
# looks for them beside the module).
function(spektra_copy_resources target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${target}>/shaders"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${SPEKTRA_SPV_FILES} "$<TARGET_FILE_DIR:${target}>/shaders"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${SPEKTRA_DATA_FILES} "$<TARGET_FILE_DIR:${target}>"
        VERBATIM)
endfunction()

# ---- GL <-> Vulkan bridge (shared by the plugin and the test harness) -------
add_library(SpektraBridge STATIC src/GlVkBridge.cpp)
target_include_directories(SpektraBridge PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(SpektraBridge PUBLIC SpektraCore OpenGL32)

# ---- The SPA plugin ---------------------------------------------------------
# (only once its sources exist, so the bridge/harness can be built on their own)
if(EXISTS "${CMAKE_SOURCE_DIR}/src/SpektraSpaPlugin.cpp" AND EXISTS "${CMAKE_SOURCE_DIR}/src/SpaParams.cpp")
add_library(SpektraFilmSpa SHARED
    src/SpektraSpaPlugin.cpp
    src/SpaParams.cpp)
set_target_properties(SpektraFilmSpa PROPERTIES PREFIX "" SUFFIX ".spa" OUTPUT_NAME "SpektraFilm")
target_include_directories(SpektraFilmSpa PRIVATE "${CMAKE_SOURCE_DIR}/src" "${SPA_INCLUDE_DIR}")
target_link_libraries(SpektraFilmSpa PRIVATE SpektraBridge)
if(MSVC)
    target_compile_options(SpektraFilmSpa PRIVATE /W3 /EHa /bigobj)
endif()
spektra_copy_resources(SpektraFilmSpa)
endif()

# ---- Offscreen GL test harness (parity + timing, no SCRATCH needed) ---------
if(EXISTS "${CMAKE_SOURCE_DIR}/tests/BridgeHarness.cpp")
    add_executable(SpektraBridgeHarness tests/BridgeHarness.cpp)
    target_link_libraries(SpektraBridgeHarness PRIVATE SpektraBridge)
    spektra_copy_resources(SpektraBridgeHarness)
endif()

# ---- Quality gate: current core vs golden references from the frozen baseline ----
# core_baseline/ is a frozen copy of core/src + core/shaders taken before the GPU
# optimisation work (docs/QUALITY_GATE.md). It defines the same spektrafilm::VulkanRenderer,
# so it lives in its own executable, with its own shaders, in <build>/<config>/baseline/.
set(BASELINE_DIR "${CMAKE_SOURCE_DIR}/core_baseline")
if(EXISTS "${BASELINE_DIR}/src/SpektraVulkanRenderer.cpp" AND EXISTS "${CMAKE_SOURCE_DIR}/tests/ReferenceDump.cpp")
    file(GLOB SPEKTRA_BASELINE_SHADER_SOURCES CONFIGURE_DEPENDS "${BASELINE_DIR}/shaders/vulkan/*.comp")
    set(SPEKTRA_BASELINE_SPV_FILES)
    foreach(src IN LISTS SPEKTRA_BASELINE_SHADER_SOURCES)
        get_filename_component(name "${src}" NAME)
        set(spv "${CMAKE_BINARY_DIR}/shaders_baseline/${name}.spv")
        add_custom_command(
            OUTPUT "${spv}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/shaders_baseline"
            COMMAND "${GLSLC_EXECUTABLE}" -fshader-stage=compute "${src}" -o "${spv}"
            DEPENDS "${src}"
            VERBATIM)
        list(APPEND SPEKTRA_BASELINE_SPV_FILES "${spv}")
    endforeach()
    add_custom_target(SpektraShadersBaseline DEPENDS ${SPEKTRA_BASELINE_SPV_FILES})

    add_library(SpektraCoreBaseline STATIC
        "${BASELINE_DIR}/src/SpektraVulkanRenderer.cpp"
        "${CORE_DIR}/generated/SpektraGeneratedProfileCurves.cpp")
    target_include_directories(SpektraCoreBaseline BEFORE PUBLIC "${BASELINE_DIR}/src" "${CORE_DIR}/generated")
    target_compile_definitions(SpektraCoreBaseline PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(SpektraCoreBaseline PUBLIC Vulkan::Vulkan)
    if(MSVC)
        target_compile_options(SpektraCoreBaseline PRIVATE /O2 /bigobj /W3)
    endif()
    add_dependencies(SpektraCoreBaseline SpektraShadersBaseline)

    add_executable(SpektraReferenceDump tests/ReferenceDump.cpp)
    target_link_libraries(SpektraReferenceDump PRIVATE SpektraCoreBaseline)
    target_include_directories(SpektraReferenceDump PRIVATE "${CMAKE_SOURCE_DIR}/tests")
    target_compile_definitions(SpektraReferenceDump PRIVATE SPEKTRA_BUILD_DIR="${CMAKE_BINARY_DIR}")
    set_target_properties(SpektraReferenceDump PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/Debug/baseline"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/Release/baseline"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_BINARY_DIR}/RelWithDebInfo/baseline")
    add_custom_command(TARGET SpektraReferenceDump POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:SpektraReferenceDump>/shaders"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${SPEKTRA_BASELINE_SPV_FILES} "$<TARGET_FILE_DIR:SpektraReferenceDump>/shaders"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${SPEKTRA_DATA_FILES} "$<TARGET_FILE_DIR:SpektraReferenceDump>"
        VERBATIM)
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/tests/QualityGate.cpp")
    add_executable(SpektraQualityGate tests/QualityGate.cpp)
    target_link_libraries(SpektraQualityGate PRIVATE SpektraBridge)
    target_include_directories(SpektraQualityGate PRIVATE "${CMAKE_SOURCE_DIR}/tests")
    target_compile_definitions(SpektraQualityGate PRIVATE SPEKTRA_BUILD_DIR="${CMAKE_BINARY_DIR}")
    spektra_copy_resources(SpektraQualityGate)
endif()

# ---- Grain A/B tool (opt-grain): one grain configuration -> float32 RGBA ----
if(EXISTS "${CMAKE_SOURCE_DIR}/tests/GrainCompare.cpp")
    add_executable(SpektraGrainCompare tests/GrainCompare.cpp)
    target_link_libraries(SpektraGrainCompare PRIVATE SpektraCore)
    target_include_directories(SpektraGrainCompare PRIVATE "${CMAKE_SOURCE_DIR}/tests")
    spektra_copy_resources(SpektraGrainCompare)
endif()

# ---- Control/parameter check against a fake SCRATCH Ctrl suite (no GPU) -----
if(EXISTS "${CMAKE_SOURCE_DIR}/src/SpaParams.cpp" AND EXISTS "${CMAKE_SOURCE_DIR}/tests/ParamsCheck.cpp")
    add_executable(SpektraParamsCheck tests/ParamsCheck.cpp src/SpaParams.cpp)
    target_include_directories(SpektraParamsCheck PRIVATE "${CMAKE_SOURCE_DIR}/src" "${SPA_INCLUDE_DIR}")
    target_link_libraries(SpektraParamsCheck PRIVATE SpektraCore)
endif()

# ---- Install into SCRATCH ---------------------------------------------------
if(NOT DEFINED SCRATCH_PLUGIN_DIR)
    set(SCRATCH_PLUGIN_DIR "C:/ProgramData/Assimilator/plugin64/SpektraFilm")
endif()
if(TARGET SpektraFilmSpa)
    install(TARGETS SpektraFilmSpa RUNTIME DESTINATION "${SCRATCH_PLUGIN_DIR}" LIBRARY DESTINATION "${SCRATCH_PLUGIN_DIR}")
endif()
install(FILES ${SPEKTRA_SPV_FILES} DESTINATION "${SCRATCH_PLUGIN_DIR}/shaders")
install(FILES ${SPEKTRA_DATA_FILES} DESTINATION "${SCRATCH_PLUGIN_DIR}")
