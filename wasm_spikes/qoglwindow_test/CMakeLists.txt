# Throwaway spike, not part of the real app: does a real on-screen QOpenGLWindow give drape a
# usable, single, non-shared GL context under Qt for WebAssembly? (QOffscreenSurface already
# confirmed broken there -- see Performant-Labs/organicmaps#18.) Delete this directory once
# the question is answered and the real single-context redesign lands.
project(qoglwindow_test)

omim_add_executable(${PROJECT_NAME} main.cpp)

target_link_libraries(${PROJECT_NAME} PRIVATE drape platform Qt6::Gui Qt6::OpenGL)
