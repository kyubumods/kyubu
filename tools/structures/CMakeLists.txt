# kyubu-structures: the structure preview tool (section 4). It draws what a
# .structure.toml generates with the loader's own structgen sources (loader/src/structgen), so the tool shows what the game builds.
# structgen decides layouts with integers only, so the tool's SSE build and the loader's x87 build give the same layouts.
# The pure code (scene, check, pieceedit, shot) is also built into kyubu_tests (tests/CMakeLists.txt).
set(KYUBU_STRUCTURES_CORE ${CMAKE_CURRENT_SOURCE_DIR}/scene.cpp ${CMAKE_CURRENT_SOURCE_DIR}/check.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/pieceedit.cpp ${CMAKE_CURRENT_SOURCE_DIR}/shot.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/capworld.cpp PARENT_SCOPE)

set(A ${CMAKE_SOURCE_DIR}/tools/animator)
file(GLOB KYUBU_STRUCTGEN_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/loader/src/structgen/*.cpp)
add_executable(kyubu-structures WIN32 main.cpp app.cpp scene.cpp check.cpp pieceedit.cpp shot.cpp capworld.cpp preview.cpp modhost.cpp
  ${KYUBU_STRUCTGEN_SOURCES}
  ${A}/camera.cpp ${A}/cubmesh.cpp)
target_include_directories(kyubu-structures PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${A} ${CMAKE_SOURCE_DIR}/sdk/include ${CMAKE_SOURCE_DIR}/loader/src
  ${CMAKE_SOURCE_DIR}/loader/src/core ${CMAKE_SOURCE_DIR}/mods-dev/anim_capture/src ${CMAKE_SOURCE_DIR}/third_party/toml)
target_compile_definitions(kyubu-structures PRIVATE KYUBU_STRUCTURES_VERSION="${PROJECT_VERSION}" NOMINMAX)
if(NOT MSVC)
  target_compile_options(kyubu-structures PRIVATE -msse2 -mfpmath=sse)
endif()
target_link_libraries(kyubu-structures PRIVATE imgui miniz d3d9 gdi32 dwmapi imm32 comdlg32 shell32 ${KYUBU_STATIC_LINK})   # no MinGW runtime DLLs beside it

# Its batch check on the fixtures runs under ctest (tests/CMakeLists.txt, structures_check_*).
