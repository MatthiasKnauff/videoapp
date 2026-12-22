add_library(vaengine STATIC source.cpp compositor.cpp exporter.cpp)
target_include_directories(vaengine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(vaengine PUBLIC vacore vamedia varender Qt6::Core Qt6::Gui Qt6::OpenGL)
