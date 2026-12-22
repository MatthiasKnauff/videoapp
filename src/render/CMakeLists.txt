add_library(varender STATIC stitcher.cpp)
target_include_directories(varender PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(varender PUBLIC vacore vamedia Qt6::Gui Qt6::OpenGL)
