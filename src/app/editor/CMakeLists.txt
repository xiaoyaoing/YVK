set(EDITOR_SOURCES
    main.cpp
    EditorApplication.cpp
    EditorApplication.h
    Renderer.h
    RendererRegistry.cpp
    RendererRegistry.h
)

add_executable(yvk_editor ${EDITOR_SOURCES} ${shaders_src})
target_link_libraries(yvk_editor
    PRIVATE
        yvk_app
        yvk_renderer
        yvk_renderer_raytracing
)
target_include_directories(yvk_editor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../..
)

if (TARGET nsight_aftermath)
    add_custom_command(TARGET yvk_editor POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:nsight_aftermath>
            $<TARGET_FILE_DIR:yvk_editor>
    )
endif()
