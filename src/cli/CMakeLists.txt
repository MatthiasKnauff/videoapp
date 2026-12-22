add_executable(videoapp-cli main.cpp)
target_link_libraries(videoapp-cli PRIVATE vacore vamedia varender Qt6::Core Qt6::Gui)
