set(KRITA_VIEWPORT3D_SOURCES
    Viewport3DPlugin.cpp
    Viewport3DDock.cpp
    Viewport3DWidget.cpp
    ModelLoader.cpp
    UVOverlayDecoration.cpp
    Viewport3DStrokeController.cpp
    Viewport3DDocumentState.cpp
    TextureExport.cpp
    Viewport3DTextureSets.cpp
)

kis_add_library(kritaviewport3d MODULE ${KRITA_VIEWPORT3D_SOURCES})
target_link_libraries(kritaviewport3d kritaui assimp::assimp)
install(TARGETS kritaviewport3d DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})

# Developer render check, off by default:  -DKRITA_VIEWPORT3D_RENDER_TEST=ON
option(KRITA_VIEWPORT3D_RENDER_TEST "Build the 3D viewport offscreen render check" OFF)
if(KRITA_VIEWPORT3D_RENDER_TEST)
    add_executable(viewport3d_render_test Viewport3DRenderTest.cpp Viewport3DWidget.cpp ModelLoader.cpp Viewport3DStrokeController.cpp)
    target_link_libraries(viewport3d_render_test kritaui kritaimage kritapigment assimp::assimp
        Qt${QT_MAJOR_VERSION}::Widgets KF${KF_MAJOR}::I18n)
endif()
