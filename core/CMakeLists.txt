add_library(skv_core
  src/filters.cpp
  src/io.cpp
  src/draw.cpp
  src/shape_match.cpp
  src/measure.cpp
  src/blob.cpp
)
add_library(skv::core ALIAS skv_core)
target_include_directories(skv_core PUBLIC include)
target_include_directories(skv_core SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/stb)
find_package(Threads REQUIRED)
target_link_libraries(skv_core PUBLIC Threads::Threads)
