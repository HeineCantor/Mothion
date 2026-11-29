# ---------------------------------------------------------------------------
# mothion_core: plain C++20, NO Qt. Input samples, pressure curve, smoothing.
# Anything here must stay usable from a future engine / tests without Qt.
# ---------------------------------------------------------------------------
add_library(mothion_core STATIC
    core/PenSample.h
    core/PressureCurve.h core/PressureCurve.cpp
    core/StrokeSmoother.h core/StrokeSmoother.cpp
    core/RateMeter.h core/RateMeter.cpp

    core/brush/Random.h
    core/brush/Effector.h core/brush/Effector.cpp
    core/brush/BrushStyle.h
    core/brush/DabGenerator.h core/brush/DabGenerator.cpp
    core/brush/Hardness.h
    core/brush/StrokeShaper.h core/brush/StrokeShaper.cpp
    core/brush/VelocityMeter.h core/brush/VelocityMeter.cpp

    core/document/Blend.h core/document/Blend.cpp
    core/fill/FloodFill.h core/fill/FloodFill.cpp
    core/fill/FillShape.h core/fill/FillShape.cpp
    core/tween/Flow.h core/tween/Flow.cpp
    core/tween/Morph.h core/tween/Morph.cpp
    core/perspective/PerspectiveGrid.h core/perspective/PerspectiveGrid.cpp

    core/puppet/Geometry.h
    core/puppet/Contour.h core/puppet/Contour.cpp
    core/puppet/Triangulation.h core/puppet/Triangulation.cpp
    core/puppet/ArapDeformer.h core/puppet/ArapDeformer.cpp
    core/puppet/PuppetRig.h core/puppet/PuppetRig.cpp
    core/puppet/WarpRaster.h core/puppet/WarpRaster.cpp
    core/deform/Field.h core/deform/Field.cpp
    core/deform/BoneField.h core/deform/BoneField.cpp
    core/deform/CurveField.h core/deform/CurveField.cpp
    core/deform/DeformRaster.h core/deform/DeformRaster.cpp
    core/rig3d/Math3d.h
    core/rig3d/Model.h
    core/rig3d/Pose.h core/rig3d/Pose.cpp
    core/rig3d/Combine.cpp
    core/rig3d/Surface.h core/rig3d/Surface.cpp
    core/rig3d/GltfLoader.h core/rig3d/GltfLoader.cpp
    core/rig3d/Skinning.h core/rig3d/Skinning.cpp
    core/rig3d/JointLimit.h core/rig3d/JointLimit.cpp
    core/rig3d/Ik.h core/rig3d/Ik.cpp
    core/rig3d/SoftwareRaster.h core/rig3d/SoftwareRaster.cpp

    core/document/Tile.h
    core/document/TiledImage.h core/document/TiledImage.cpp
    core/document/Ids.h
    core/document/Drawing.h
    core/document/Timing.h core/document/Timing.cpp
    core/document/Cel.h core/document/Cel.cpp
    core/document/Document.h core/document/Document.cpp
    core/document/Command.h
    core/document/Audio.h
    core/document/Camera.h core/document/Camera.cpp
    core/document/History.h core/document/History.cpp
    core/document/commands/GroupCommand.h core/document/commands/GroupCommand.cpp
    core/document/commands/PaintCommand.h core/document/commands/PaintCommand.cpp
    core/document/commands/StrokeCommands.h core/document/commands/StrokeCommands.cpp
    core/document/VectorStroke.h
    core/document/commands/DrawingCommands.h core/document/commands/DrawingCommands.cpp
    core/document/commands/TimingCommands.h core/document/commands/TimingCommands.cpp
    core/document/commands/CelCommands.h core/document/commands/CelCommands.cpp
    core/document/commands/LayerCommands.h core/document/commands/LayerCommands.cpp
    core/document/commands/AudioCommands.h core/document/commands/AudioCommands.cpp
    core/document/commands/CompositingCommands.h core/document/commands/CompositingCommands.cpp
    core/document/commands/CameraCommands.h core/document/commands/CameraCommands.cpp
    core/document/commands/MarkerCommands.h core/document/commands/MarkerCommands.cpp
    core/document/commands/MotionCommands.h core/document/commands/MotionCommands.cpp
    core/document/commands/BlenderLinkCommands.h core/document/commands/BlenderLinkCommands.cpp
    core/document/CelMotion.h core/document/CelMotion.cpp
    core/document/Deformer.h
    core/document/ModelCel.h core/document/ModelCel.cpp
    core/document/LipSync.h core/document/LipSync.cpp
    core/document/Compositing.h
)
set_target_properties(mothion_core PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_include_directories(mothion_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(mothion_core PUBLIC cxx_std_20) # our headers need C++20
target_link_libraries(mothion_core PRIVATE Eigen3::Eigen mothion_cgltf) # puppet warp solver; glTF reader (.cpp only)
mothion_set_warnings(mothion_core)

# ---------------------------------------------------------------------------
# mothion_gui: everything Qt (input adapter, canvas, tools state, UI shell).
# A static library so tests and tools can link it without main().
# ---------------------------------------------------------------------------
qt_add_library(mothion_gui STATIC
    document/DocumentController.h document/DocumentController.cpp
    document/Tween.h document/Tween.cpp
    document/Tween.h document/Tween.cpp

    io/ProjectFile.h io/ProjectFile.cpp
    io/ProjectThumbnail.h
    io/Autosave.h io/Autosave.cpp
    io/FrameExport.h io/FrameExport.cpp
    io/VideoExport.h io/VideoExport.cpp
    io/VideoImport.h io/VideoImport.cpp
    io/LipSyncJob.h
    io/RhubarbLipSync.h io/RhubarbLipSync.cpp
    io/Fbank.h io/Fbank.cpp
    io/ZipaLipSync.h io/ZipaLipSync.cpp
    io/BlenderLinkServer.h io/BlenderLinkServer.cpp
    io/BlenderFrameCache.h io/BlenderFrameCache.cpp
    io/BlenderAddOn.h io/BlenderAddOn.cpp
    io/BlenderModel.h io/BlenderModel.cpp

    tools/ToolState.h tools/ToolState.cpp
    tools/Preferences.h tools/Preferences.cpp
    tools/BrushDefinition.h
    tools/BrushPreset.h tools/BrushPreset.cpp
    tools/BuiltInBrushes.h tools/BuiltInBrushes.cpp
    tools/SubToolMemory.h tools/SubToolMemory.cpp
    tools/BrushLibrary.h tools/BrushLibrary.cpp
    tools/ColorSetLibrary.h tools/ColorSetLibrary.cpp
    tools/SutImporter.h tools/SutImporter.cpp

    input/TabletInputAdapter.h input/TabletInputAdapter.cpp
    input/ProximityFilter.h input/ProximityFilter.cpp
    input/TabletBackend.h input/TabletBackend.cpp

    canvas/DebugOverlay.h canvas/DebugOverlay.cpp
    canvas/DabStamper.h canvas/DabStamper.cpp
    canvas/TileQt.h canvas/TileQt.cpp
    canvas/StrokeSession.h canvas/StrokeSession.cpp
    canvas/VectorRender.h canvas/VectorRender.cpp
    canvas/VectorErase.h canvas/VectorErase.cpp
    canvas/VectorWarp.h canvas/VectorWarp.cpp
    canvas/VectorEraseTool.h canvas/VectorEraseTool.cpp
    canvas/VectorPoints.h canvas/VectorPoints.cpp
    canvas/VectorPointTool.h canvas/VectorPointTool.cpp
    canvas/Symmetry.h canvas/Symmetry.cpp
    canvas/ColorAdjust.h canvas/ColorAdjust.cpp
    canvas/SymmetryGizmo.h canvas/SymmetryGizmo.cpp
    canvas/BlendDraw.h canvas/BlendDraw.cpp
    canvas/FrameRenderer.h canvas/FrameRenderer.cpp
    canvas/PerspectiveGizmo.h canvas/PerspectiveGizmo.cpp
    canvas/CameraGizmo.h canvas/CameraGizmo.cpp
    canvas/TrajectoryGizmo.h canvas/TrajectoryGizmo.cpp
    canvas/BoneGizmo.h canvas/BoneGizmo.cpp
    canvas/ModelRenderer.h canvas/ModelRenderer.cpp
    canvas/ModelGizmo.h canvas/ModelGizmo.cpp
    canvas/DragThrottle.h canvas/DragThrottle.cpp
    canvas/CurveGizmo.h canvas/CurveGizmo.cpp
    canvas/ViewTransform.h canvas/ViewTransform.cpp
    canvas/NavigationGesture.h canvas/NavigationGesture.cpp
    canvas/CanvasTool.h
    canvas/MoveTool.h canvas/MoveTool.cpp
    canvas/EyedropperTool.h canvas/EyedropperTool.cpp
    canvas/FillTool.h canvas/FillTool.cpp
    canvas/ShapeTool.h canvas/ShapeTool.cpp
    canvas/PerspectiveSnap.h canvas/PerspectiveSnap.cpp
    canvas/EffectBrushTools.h canvas/EffectBrushTools.cpp
    canvas/TransformTool.h canvas/TransformTool.cpp
    canvas/Resample.h canvas/Resample.cpp
    canvas/AnimateTool.h canvas/AnimateTool.cpp
    canvas/SelectionMask.h canvas/SelectionMask.cpp
    canvas/SelectionGrow.h canvas/SelectionGrow.cpp
    canvas/SelectionTool.h canvas/SelectionTool.cpp
    canvas/PuppetTool.h canvas/PuppetTool.cpp
    canvas/CanvasView.h canvas/CanvasView.cpp

    ui/MainWindow.h ui/MainWindow.cpp
    ui/DockLayout.h ui/DockLayout.cpp
    ui/ExportDialog.h ui/ExportDialog.cpp
    ui/VideoExportDialog.h ui/VideoExportDialog.cpp
    ui/BlenderLiveLink.h ui/BlenderLiveLink.cpp
    ui/BlenderSessionDialog.h ui/BlenderSessionDialog.cpp
    ui/TweenDialog.h ui/TweenDialog.cpp
    ui/ModelDialogs.h ui/ModelDialogs.cpp
    ui/SpacingChartDialog.h ui/SpacingChartDialog.cpp
    ui/HueSaturationDialog.h ui/HueSaturationDialog.cpp
    ui/LipSyncDialog.h ui/LipSyncDialog.cpp
    ui/PanelDock.h ui/PanelDock.cpp
    ui/SplashScreen.h ui/SplashScreen.cpp
    ui/SelectionBar.h ui/SelectionBar.cpp
    ui/DiscordPresence.h ui/DiscordPresence.cpp
    ui/TransformBar.h ui/TransformBar.cpp
    ui/ShapeBar.h ui/ShapeBar.cpp
    ui/PuppetBar.h ui/PuppetBar.cpp
    ui/AutoplayWindow.h ui/AutoplayWindow.cpp
    compositing/NodeType.h compositing/NodeType.cpp
    compositing/Graph.h compositing/Graph.cpp
    compositing/Evaluator.h compositing/Evaluator.cpp
    compositing/nodes/FrameNode.h compositing/nodes/FrameNode.cpp
    compositing/nodes/BlurNode.h compositing/nodes/BlurNode.cpp
    compositing/nodes/MergeNode.h compositing/nodes/MergeNode.cpp
    compositing/nodes/ColorNode.h compositing/nodes/ColorNode.cpp
    compositing/nodes/OutputNode.h compositing/nodes/OutputNode.cpp
    compositing/nodes/ChromaticAberrationNode.h compositing/nodes/ChromaticAberrationNode.cpp
    compositing/nodes/SensorNoiseNode.h compositing/nodes/SensorNoiseNode.cpp
    compositing/nodes/GlowNode.h compositing/nodes/GlowNode.cpp
    compositing/nodes/MaskNode.h compositing/nodes/MaskNode.cpp
    compositing/nodes/ColorCorrectNode.h compositing/nodes/ColorCorrectNode.cpp
    compositing/nodes/TransformNode.h compositing/nodes/TransformNode.cpp
    compositing/nodes/OpacityNode.h compositing/nodes/OpacityNode.cpp
    compositing/nodes/SharpenNode.h compositing/nodes/SharpenNode.cpp
    compositing/nodes/DirectionalBlurNode.h compositing/nodes/DirectionalBlurNode.cpp
    compositing/nodes/LevelsNode.h compositing/nodes/LevelsNode.cpp
    compositing/nodes/VignetteNode.h compositing/nodes/VignetteNode.cpp
    compositing/nodes/LensDistortionNode.h compositing/nodes/LensDistortionNode.cpp
    compositing/nodes/DropShadowNode.h compositing/nodes/DropShadowNode.cpp
    compositing/MaskData.h compositing/MaskData.cpp
    compositing/ImageOps.h compositing/ImageOps.cpp
    ui/compositing/NodeGraphView.h ui/compositing/NodeGraphView.cpp
    ui/compositing/CompositingWindow.h ui/compositing/CompositingWindow.cpp
    ui/compositing/ImagePreview.h ui/compositing/ImagePreview.cpp
    ui/compositing/RangeSlider.h ui/compositing/RangeSlider.cpp
    diagnostics/CrashHandler.h diagnostics/CrashHandler.cpp
    ui/AdvancedToolSettings.h ui/AdvancedToolSettings.cpp
    ui/IconFactory.h ui/IconFactory.cpp
    ui/TrajectoryMenu.h ui/TrajectoryMenu.cpp
    audio/AudioAnalyzer.h audio/AudioAnalyzer.cpp
    audio/AudioPlayer.h audio/AudioPlayer.cpp
    ui/Shortcuts.h ui/Shortcuts.cpp
    ui/SettingsDialog.h ui/SettingsDialog.cpp
    ui/ImportSequenceDialog.h ui/ImportSequenceDialog.cpp
    ui/NewProjectDialog.h ui/NewProjectDialog.cpp
    ui/BackupDialog.h ui/BackupDialog.cpp
    ui/Theme.h ui/Theme.cpp
    ui/panels/ToolPalettePanel.h ui/panels/ToolPalettePanel.cpp
    ui/panels/ToolPropertiesPanel.h ui/panels/ToolPropertiesPanel.cpp
    ui/panels/SliderField.h ui/panels/SliderField.cpp
    ui/panels/PressureCurveEditor.h ui/panels/PressureCurveEditor.cpp
    ui/panels/SubToolPanel.h ui/panels/SubToolPanel.cpp
    ui/panels/VerticalValueSlider.h ui/panels/VerticalValueSlider.cpp
    ui/panels/BrushSlidersPanel.h ui/panels/BrushSlidersPanel.cpp
    ui/panels/BrushSizePanel.h ui/panels/BrushSizePanel.cpp
    ui/panels/ColorWheel.h ui/panels/ColorWheel.cpp
    ui/panels/ColorWheelPanel.h ui/panels/ColorWheelPanel.cpp
    ui/panels/ColorSetPanel.h ui/panels/ColorSetPanel.cpp
    ui/panels/NavigatorPanel.h ui/panels/NavigatorPanel.cpp
    ui/panels/MouthChartPanel.h ui/panels/MouthChartPanel.cpp
    ui/panels/BlendModes.h
    ui/panels/LayersPanel.h ui/panels/LayersPanel.cpp
    ui/panels/timeline/TimelineMetrics.h
    ui/panels/timeline/TimelinePlayer.h ui/panels/timeline/TimelinePlayer.cpp
    ui/panels/timeline/TimelineView.h ui/panels/timeline/TimelineView.cpp
    ui/panels/timeline/TimelinePanel.h ui/panels/timeline/TimelinePanel.cpp
)
qt_add_resources(mothion_gui "mothion_resources"
    PREFIX "/"
    BASE "${PROJECT_SOURCE_DIR}/resources"
    FILES
        "${PROJECT_SOURCE_DIR}/resources/theme/dark.qss"
        "${PROJECT_SOURCE_DIR}/resources/icon/mothion.png"
        "${PROJECT_SOURCE_DIR}/resources/fonts/Montserrat-Bold.ttf"
)
# The Blender add-on (blender/mothion_link) is zipped here and kept in the program, to be installed from it.
file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/blender")
file(ARCHIVE_CREATE OUTPUT "${PROJECT_BINARY_DIR}/blender/mothion_link.zip"
     PATHS blender_manifest.toml __init__.py
     WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/blender/mothion_link"
     FORMAT zip)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/blender/mothion_link/blender_manifest.toml" "${PROJECT_SOURCE_DIR}/blender/mothion_link/__init__.py")
qt_add_resources(mothion_gui "mothion_addon"
    PREFIX "/"
    BASE "${PROJECT_BINARY_DIR}"
    FILES "${PROJECT_BINARY_DIR}/blender/mothion_link.zip"
)
# The script that makes a .blend a model to pose (blender/export_model.py), kept in the program for io::exportBlendModel().
qt_add_resources(mothion_gui "mothion_export_model"
    PREFIX "/"
    BASE "${PROJECT_SOURCE_DIR}"
    FILES "${PROJECT_SOURCE_DIR}/blender/export_model.py"
)
# Tablet backend selection: Wintab needs Qt's private GUI API, Windows only.
if(WIN32 AND MOTHION_ENABLE_WINTAB)
    # Qt 6.9 and later keep the private API in a package of its own; before, Gui brings Qt6::GuiPrivate with it.
    if(NOT TARGET Qt6::GuiPrivate)
        find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)
    endif()
    target_sources(mothion_gui PRIVATE input/TabletBackend_wintab.cpp)
    target_link_libraries(mothion_gui PRIVATE Qt6::GuiPrivate)
else()
    target_sources(mothion_gui PRIVATE input/TabletBackend_nowintab.cpp)
endif()

target_include_directories(mothion_gui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
find_package(Qt6 REQUIRED COMPONENTS Sql) # .sut brushes and .moth projects are SQLite databases
find_package(Qt6 REQUIRED COMPONENTS Network) # the local socket of Discord's Rich Presence
target_link_libraries(mothion_gui PUBLIC mothion_core Qt6::Widgets Qt6::Network PRIVATE Qt6::Sql Qt6::Multimedia Qt6::OpenGL) # (Network is public: the link server is in a header the tests use)
mothion_set_warnings(mothion_gui)

# ONNX Runtime (MIT), which runs the ZIPA phone recognizer of the lip sync from the audio. Optional: without it the lip
# sync has Rhubarb alone. scripts/fetch-onnxruntime.sh puts it in third_party/onnxruntime (include/, lib/).
set(MOTHION_ONNXRUNTIME_DIR "${PROJECT_SOURCE_DIR}/third_party/onnxruntime" CACHE PATH
    "ONNX Runtime for the ZIPA lip sync (a folder with include/ and lib/)")
find_path(MOTHION_ONNXRUNTIME_INCLUDE onnxruntime_cxx_api.h PATHS "${MOTHION_ONNXRUNTIME_DIR}/include" NO_DEFAULT_PATH)
find_library(MOTHION_ONNXRUNTIME_LIBRARY onnxruntime PATHS "${MOTHION_ONNXRUNTIME_DIR}/lib" NO_DEFAULT_PATH)
if(MOTHION_ONNXRUNTIME_INCLUDE AND MOTHION_ONNXRUNTIME_LIBRARY)
    message(STATUS "ONNX Runtime: ${MOTHION_ONNXRUNTIME_LIBRARY} (the lip sync can use ZIPA)")
    # ORT_API_MANUAL_INIT: the API is looked up when ZIPA is first loaded, not as the program starts.
    target_compile_definitions(mothion_gui PRIVATE MOTHION_HAVE_ONNXRUNTIME ORT_API_MANUAL_INIT)
    target_include_directories(mothion_gui SYSTEM PRIVATE "${MOTHION_ONNXRUNTIME_INCLUDE}")
    target_link_libraries(mothion_gui PRIVATE "${MOTHION_ONNXRUNTIME_LIBRARY}")
    if(WIN32)
        # Loaded when ZIPA first runs (so the tests and a Mothion without the DLL start all the same), from beside
        # mothion.exe (which the DLL is copied to): Windows has an onnxruntime.dll of its own in System32.
        target_link_libraries(mothion_gui PUBLIC delayimp)
        target_link_options(mothion_gui INTERFACE "/DELAYLOAD:onnxruntime.dll")
        find_file(MOTHION_ONNXRUNTIME_DLL onnxruntime.dll PATHS "${MOTHION_ONNXRUNTIME_DIR}/lib" NO_DEFAULT_PATH)
    endif()
else()
    message(STATUS "ONNX Runtime not found in ${MOTHION_ONNXRUNTIME_DIR}: the lip sync has Rhubarb alone "
                   "(scripts/fetch-onnxruntime.sh fetches it)")
endif()

# ---------------------------------------------------------------------------
# mothion: the executable, just main().
# ---------------------------------------------------------------------------
qt_add_executable(mothion WIN32 MACOSX_BUNDLE app/main.cpp)
target_compile_definitions(mothion PRIVATE MOTHION_VERSION="${MOTHION_VERSION}")
target_link_libraries(mothion PRIVATE mothion_gui)
if(MOTHION_ONNXRUNTIME_DLL)
    add_custom_command(TARGET mothion POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                       "${MOTHION_ONNXRUNTIME_DLL}" "$<TARGET_FILE_DIR:mothion>")
endif()
if(WIN32)
    target_link_libraries(mothion_gui PRIVATE dbghelp) # the minidump a crash writes
else()
    set_target_properties(mothion PROPERTIES ENABLE_EXPORTS ON) # function names in a crash report's stack
endif()
if(WIN32)
    target_sources(mothion PRIVATE "${PROJECT_SOURCE_DIR}/resources/icon/mothion.rc")
endif()
mothion_set_warnings(mothion)

# ---------------------------------------------------------------------------
# mothion_thumbnails: Windows Explorer thumbnails of .moth projects, a COM
# DLL built next to mothion.exe (register it with regsvr32). Plain Win32,
# without Qt or the C++ runtime DLLs: Explorer loads it on its own.
# ---------------------------------------------------------------------------
if(WIN32)
    add_library(mothion_thumbnails SHARED
        shell/ThumbnailProvider.cpp shell/mothion_thumbnails.def io/ProjectThumbnail.h)
    target_include_directories(mothion_thumbnails PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(mothion_thumbnails PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
    target_link_libraries(mothion_thumbnails PRIVATE ole32 shlwapi shell32 windowscodecs uuid)
    set_target_properties(mothion_thumbnails PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    mothion_set_warnings(mothion_thumbnails)
endif()

# ---------------------------------------------------------------------------
# Developer tools, off by default.
# mothion_brushsheet: renders test strokes of brushes (.sut too) to a PNG.
# ---------------------------------------------------------------------------
if(MOTHION_BUILD_DEVTOOLS)
    qt_add_executable(mothion_brushsheet devtools/brushsheet.cpp)
    target_link_libraries(mothion_brushsheet PRIVATE mothion_gui)
    mothion_set_warnings(mothion_brushsheet)
    qt_add_executable(mothion_lipsyncsample devtools/lipsyncsample.cpp)
    target_link_libraries(mothion_lipsyncsample PRIVATE mothion_gui)
    mothion_set_warnings(mothion_lipsyncsample)
endif()
