# Throwaway spike for issue #25: does a real df::DrapeEngine, constructed via the real
# map::Framework and driven by the new DrapeEngine::RenderWebFrame() once per paintGL() tick,
# render real map-shape geometry (World.mwm/WorldCoasts.mwm, already bundled per issue #13)
# through the real FrontendRenderer/BackendRenderer message-handling code paths under Qt for
# WebAssembly -- not just a solid-color clear like the #18/#24 spikes. Delete this directory once
# the question is answered and the real single-context redesign (#18) hosts this inside qt/'s
# actual widget layout.
project(drape_engine_test)

omim_add_executable(${PROJECT_NAME} main.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE map platform drape drape_frontend Qt6::Gui Qt6::OpenGL)

if (PLATFORM_WEB)
  # Same minimal resource set as qt/CMakeLists.txt's PLATFORM_WEB preload block, minus the
  # UI-only welcome.html/copyright.html this headless spike never displays.
  set(SPIKE_DATA_DIR ${OMIM_ROOT}/data)
  foreach(resource IN ITEMS
    countries-strings fonts symbols
    categories.txt categories_cuisines.txt classificator.txt colors.txt
    countries.json drules_default.bin drules_outdoors.bin drules_vehicle.bin
    editor.config packed_polygons.bin patterns.txt transit_colors.txt types.txt
    World.mwm WorldCoasts.mwm
  )
    target_link_options(${PROJECT_NAME} PRIVATE "SHELL:--preload-file ${SPIKE_DATA_DIR}/${resource}@/data/${resource}")
  endforeach()
endif()
