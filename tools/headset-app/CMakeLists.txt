# The app that shows the emulator's headset pictures on another machine (main.cpp). Built on its own, not with the
# emulator; PyroWave (https://github.com/Themaister/pyrowave) and OpenXR-SDK have to be there.
cmake_minimum_required(VERSION 3.22)
project(headset-app LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(PYROWAVE_DIR "" CACHE PATH "PyroWave's source, built in PYROWAVE_BUILD")
set(PYROWAVE_BUILD "" CACHE PATH "Where pyrowave-shared was built")
set(OPENXR_DIR "" CACHE PATH "OpenXR-SDK's source")
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(DYNAMIC_LOADER OFF CACHE BOOL "" FORCE)
add_subdirectory(${OPENXR_DIR} openxr EXCLUDE_FROM_ALL)
add_executable(headset-app main.cpp ${PYROWAVE_DIR}/Granite/third_party/volk/volk.c)
target_include_directories(headset-app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src/graphics/presentation
	${PYROWAVE_DIR} ${PYROWAVE_DIR}/Granite/third_party/volk
	${PYROWAVE_DIR}/Granite/third_party/khronos/vulkan-headers/include)
target_compile_definitions(headset-app PRIVATE VK_NO_PROTOTYPES)
if (WIN32)
	target_compile_definitions(headset-app PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
	target_link_libraries(headset-app PRIVATE ws2_32 winmm ${PYROWAVE_BUILD}/pyrowave-shared.lib)
else()
	target_link_libraries(headset-app PRIVATE ${PYROWAVE_BUILD}/libpyrowave-shared.so ${CMAKE_DL_LIBS} pthread)
endif()
target_link_libraries(headset-app PRIVATE openxr_loader)
