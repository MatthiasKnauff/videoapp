add_library(vacore STATIC
  pb.cpp lens.cpp rig.cpp dji.cpp insta.cpp imu.cpp stabilize.cpp color.cpp project.cpp beats.cpp track.cpp
)
target_include_directories(vacore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(vacore PUBLIC Qt6::Core glm::glm)
