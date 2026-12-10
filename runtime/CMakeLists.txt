add_library(skv_runtime
  src/value.cpp
  src/expr.cpp
  src/tools.cpp
  src/job.cpp
  src/demo.cpp
  src/station.cpp
  src/http_api.cpp
  src/camera/camera.cpp
  src/camera/camera_pylon.cpp
  src/plc/plc_table.cpp
  src/plc/modbus_server.cpp
  src/plc/opcua_server.cpp
)
add_library(skv::runtime ALIAS skv_runtime)
target_include_directories(skv_runtime PUBLIC include)
target_link_libraries(skv_runtime PUBLIC skv::core nlohmann_json::nlohmann_json PRIVATE skv_httplib)
if(WIN32)
  target_link_libraries(skv_runtime PRIVATE ws2_32)
endif()

if(SKV_WITH_OPCUA)
  target_compile_definitions(skv_runtime PRIVATE SKV_WITH_OPCUA)
  target_link_libraries(skv_runtime PRIVATE open62541::open62541)
endif()

if(SKV_WITH_PYLON)
  find_package(pylon 7.0 REQUIRED)
  target_compile_definitions(skv_runtime PRIVATE SKV_WITH_PYLON)
  target_link_libraries(skv_runtime PRIVATE pylon::pylon)
endif()
