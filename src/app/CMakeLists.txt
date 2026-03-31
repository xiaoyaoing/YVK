set(YVK_APP_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/App/Application.h
    ${CMAKE_CURRENT_SOURCE_DIR}/App/Application.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/App/GuiRenderPass.cpp
)

add_library(yvk_app STATIC ${YVK_APP_SOURCES})
target_compile_definitions(yvk_app PUBLIC GLM_FORCE_DEPTH_ZERO_TO_ONE)
target_include_directories(yvk_app PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${SHADER_DIR}
    $<BUILD_INTERFACE:${Y_VK_THIRD_PARTY_DIR}/DirectXShaderCompiler/include>
)
target_link_libraries(yvk_app PUBLIC
    yvk_rendercore
    yvk_engine
    yvk_scene
    yvk_rhi
    yvk_platform
)

add_subdirectory(editor)
