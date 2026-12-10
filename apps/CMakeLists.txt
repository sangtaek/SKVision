add_executable(skvision skvision_main.cpp)
target_link_libraries(skvision PRIVATE skv::runtime)
target_compile_definitions(skvision PRIVATE SKV_SOURCE_DESIGNER_DIR="${PROJECT_SOURCE_DIR}/designer")

# Copy the designer next to the executable so the build folder is self-contained.
add_custom_command(TARGET skvision POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_SOURCE_DIR}/designer $<TARGET_FILE_DIR:skvision>/designer)

install(TARGETS skvision RUNTIME DESTINATION bin)
install(DIRECTORY ${PROJECT_SOURCE_DIR}/designer DESTINATION bin)
