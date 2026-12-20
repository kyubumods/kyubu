# KyubuServer.exe: runs Server.exe in a sandbox. It takes only the loader files it needs, not the loader.
add_executable(kyubu_server
  main.cpp box_core.cpp sandbox.cpp
  ${CMAKE_SOURCE_DIR}/loader/src/core/common.cpp
  ${CMAKE_SOURCE_DIR}/loader/src/core/config_edit.cpp
  ${CMAKE_SOURCE_DIR}/loader/src/core/sha256.cpp)
set_target_properties(kyubu_server PROPERTIES OUTPUT_NAME KyubuServer)
# The router port (portmap.hpp, upnp.hpp, miniupnpc) is shared with the ServerX mod.
target_include_directories(kyubu_server PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/loader/src/core)
target_link_libraries(kyubu_server PRIVATE kyubu_headers miniupnpc ws2_32 advapi32 user32 ole32 ${KYUBU_STATIC_LINK})
if(NOT MSVC)
  target_link_options(kyubu_server PRIVATE -municode)
endif()
