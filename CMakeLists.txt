cmake_minimum_required(VERSION 3.24)

project(SkyrimFPV VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# --- CommonLibSSE-NG, alandtse fork (supports Skyrim 1.5.97, 1.6.x and 1.7.104) ---
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(COMMONLIB_PREBUILT OFF CACHE BOOL "" FORCE)  # we use the static CRT, so build it from source
include(FetchContent)
FetchContent_Declare(
	CommonLibSSE
	GIT_REPOSITORY https://github.com/alandtse/CommonLibVR.git
	GIT_TAG v20.0.0
	GIT_SHALLOW TRUE
	GIT_SUBMODULES_RECURSE TRUE
)
FetchContent_MakeAvailable(CommonLibSSE)
include("${commonlibsse_SOURCE_DIR}/cmake/CommonLibSSE.cmake")

add_commonlibsse_plugin(
	${PROJECT_NAME}
	NAME "SkyrimFPV"
	AUTHOR "Riley"
	VERSION ${PROJECT_VERSION}
	SOURCES
		src/Plugin.cpp
		src/Drone.cpp
		src/Overlay.cpp
		src/FlightModel.cpp
		src/Input.cpp
		src/Config.cpp
)

target_include_directories(${PROJECT_NAME} PRIVATE src)
target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)
# These use <Windows.h> directly and don't need CommonLib
set_source_files_properties(src/Config.cpp src/Input.cpp src/FlightModel.cpp src/Overlay.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
find_package(imgui CONFIG REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE imgui::imgui d3d11 dxgi dinput8 dxguid xinput)
target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)

# Package: dist/ layout that drops straight into Skyrim's Data folder
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_SOURCE_DIR}/dist/SKSE/Plugins"
	COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${PROJECT_NAME}>" "${CMAKE_SOURCE_DIR}/dist/SKSE/Plugins/"
)
