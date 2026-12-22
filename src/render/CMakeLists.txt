add_library(varender STATIC render.cpp)
target_include_directories(varender PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(varender PUBLIC vacore Qt6::Gui Qt6::OpenGL)
