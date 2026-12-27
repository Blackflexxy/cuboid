# cmd_formats.cpp and cmd_dee.cpp each register commands; see Commands.h.
file(GLOB srcs CONFIGURE_DEPENDS *.cpp)
add_executable(cuboid ${srcs})
foreach(m formats dee render import)
  if(TARGET cuboid_${m})
    target_link_libraries(cuboid PRIVATE cuboid_${m})
  endif()
endforeach()
target_link_libraries(cuboid PRIVATE cuboid_scene)
