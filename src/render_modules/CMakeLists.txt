function(yvk_setup_renderer_target target_name)
    target_include_directories(${target_name} PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${SHADER_DIR}
        $<BUILD_INTERFACE:${Y_VK_THIRD_PARTY_DIR}/DirectXShaderCompiler/include>
    )
    target_link_libraries(${target_name} PUBLIC
        yvk_project_options
        yvk_rendercore
        yvk_engine
        yvk_scene
        yvk_rhi
    )
endfunction()

function(yvk_add_renderer target_name)
    cmake_parse_arguments(MODULE "" "" "SOURCES;LINK_LIBS" ${ARGN})

    add_library(${target_name} STATIC ${MODULE_SOURCES})
    yvk_setup_renderer_target(${target_name})
    target_link_libraries(${target_name} PUBLIC ${MODULE_LINK_LIBS})
endfunction()

file(GLOB_RECURSE YVK_RAYTRACING_RENDERER_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/raytracing/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/raytracing/*.cpp
)
yvk_add_renderer(yvk_renderer_raytracing SOURCES "${YVK_RAYTRACING_RENDERER_SOURCES}")

file(GLOB_RECURSE YVK_VXGI_RENDERER_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/vxgi/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/vxgi/*.cpp
)
yvk_add_renderer(yvk_renderer_vxgi SOURCES "${YVK_VXGI_RENDERER_SOURCES}")

file(GLOB_RECURSE YVK_PBR_RENDERER_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/pbr/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/pbr/*.cpp
)
yvk_add_renderer(yvk_renderer_pbr SOURCES "${YVK_PBR_RENDERER_SOURCES}")
target_link_libraries(yvk_renderer_pbr PUBLIC yvk_renderer_raytracing)

add_library(yvk_renderer INTERFACE)
target_link_libraries(yvk_renderer INTERFACE
    yvk_renderer_pbr
    yvk_renderer_vxgi
    yvk_renderer_raytracing
)
target_include_directories(yvk_renderer INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

# Backward-compat aliases for transitional references.
add_library(yvk_render_module_pbr ALIAS yvk_renderer_pbr)
add_library(yvk_render_module_vxgi ALIAS yvk_renderer_vxgi)
add_library(yvk_render_module_raytracing ALIAS yvk_renderer_raytracing)
