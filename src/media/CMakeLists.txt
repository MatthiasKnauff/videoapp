add_library(vamedia STATIC probe.cpp decoder.cpp encoder.cpp)
target_include_directories(vamedia PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(vamedia PUBLIC vacore ffmpeg::ffmpeg)
