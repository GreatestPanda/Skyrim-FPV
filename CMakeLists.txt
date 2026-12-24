cmake_minimum_required(VERSION 3.24)

project(SkyrimFPV VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(cmake/CommonLib.cmake)

# Shown in the log and the crash log, so a report always says which build it's about.
set(BUILD_ID "local")
if(DEFINED ENV{GITHUB_SHA})
	string(SUBSTRING "$ENV{GITHUB_SHA}" 0 7 BUILD_ID)
endif()

add_commonlibsse_plugin(
	${PROJECT_NAME}
	NAME "SkyrimFPV"
	AUTHOR "SlowBlinkFPV"
	VERSION ${PROJECT_VERSION}
	SOURCES
		src/Blaster.cpp
		src/Calibration.cpp
		src/Caster.cpp
		src/Config.cpp
		src/CrashTrail.cpp
		src/Drone.cpp
		src/FlightModel.cpp
		src/Hooks.cpp
		src/Input.cpp
		src/Menu.cpp
		src/Overlay.cpp
		src/Plugin.cpp
		src/Portal.cpp
		src/Settings.cpp
		src/SettingsDraw.cpp
		src/View.cpp
		src/World.cpp
)

target_include_directories(${PROJECT_NAME} PRIVATE src)
target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)
# These don't need CommonLib, and some use <Windows.h> directly, which doesn't mix with it
set_source_files_properties(
	src/Calibration.cpp src/Config.cpp src/CrashTrail.cpp src/FlightModel.cpp src/Input.cpp src/Overlay.cpp
	src/Settings.cpp src/SettingsDraw.cpp
	PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
find_package(imgui CONFIG REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE imgui::imgui d3d11 dxgi dinput8 dxguid xinput)
target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN SKYRIMFPV_BUILD="${BUILD_ID}")
# Tells which function an address in SkyrimFPV.crash.log belongs to
target_link_options(${PROJECT_NAME} PRIVATE "/MAP:$<TARGET_FILE_DIR:${PROJECT_NAME}>/SkyrimFPV.map")

# Package: dist/ is laid out like Skyrim's Data folder
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_SOURCE_DIR}/dist/SKSE/Plugins"
	COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${PROJECT_NAME}>" "${CMAKE_SOURCE_DIR}/dist/SKSE/Plugins/"
)
