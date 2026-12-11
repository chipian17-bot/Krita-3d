set(KRITA_VIEWPORT3D_SOURCES
    Viewport3DPlugin.cpp
    Viewport3DDock.cpp
    Viewport3DWidget.cpp
    ModelLoader.cpp
)

kis_add_library(kritaviewport3d MODULE ${KRITA_VIEWPORT3D_SOURCES})
target_link_libraries(kritaviewport3d kritaui assimp::assimp)
install(TARGETS kritaviewport3d DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})
