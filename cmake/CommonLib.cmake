# CommonLibSSE-NG, alandtse fork (supports Skyrim 1.5.97, 1.6.x and 1.7.104).
#
# Compiling it takes most of a build, so CI compiles it once, installs it into .deps/commonlib and
# caches that. When the folder is there the mod links against it; otherwise it's built from source.
# CI's cache key hashes this file: changing the version here makes a new copy.
#
# The upstream prebuilt bundles are no use to us: they need the dynamic CRT, and we ship a static one.
set(COMMONLIB_TAG v20.0.0)
set(COMMONLIB_BUNDLE "${CMAKE_SOURCE_DIR}/.deps/commonlib" CACHE PATH "Installed CommonLib to link against")

if(EXISTS "${COMMONLIB_BUNDLE}/lib/CommonLibSSE.lib")
	message(STATUS "CommonLib: using the compiled copy in ${COMMONLIB_BUNDLE}")
	find_package(spdlog CONFIG REQUIRED)
	find_package(directxtk CONFIG REQUIRED)

	# Mirrors the imported target in CommonLib's own CMakeLists.txt (its prebuilt branch).
	add_library(CommonLibSSE STATIC IMPORTED GLOBAL)
	set_target_properties(CommonLibSSE PROPERTIES
		IMPORTED_CONFIGURATIONS "RELEASE;DEBUG"
		IMPORTED_LOCATION_RELEASE "${COMMONLIB_BUNDLE}/lib/CommonLibSSE.lib"
		IMPORTED_LOCATION_DEBUG "${COMMONLIB_BUNDLE}/lib/CommonLibSSE-debug-build-from-source.lib"
		MAP_IMPORTED_CONFIG_RELWITHDEBINFO Release
		MAP_IMPORTED_CONFIG_MINSIZEREL Release
	)
	add_library(CommonLibSSE::CommonLibSSE ALIAS CommonLibSSE)
	target_compile_features(CommonLibSSE INTERFACE cxx_std_23)
	target_include_directories(CommonLibSSE INTERFACE "${COMMONLIB_BUNDLE}/include")
	target_compile_definitions(CommonLibSSE INTERFACE
		WINVER=0x0601 _WIN32_WINNT=0x0601
		ENABLE_SKYRIM_SE=1 ENABLE_SKYRIM_AE=1 ENABLE_SKYRIM_VR=1 HAS_SKYRIM_MULTI_TARGETING=1
		SKSE_SUPPORT_PATCH_SAFETY=1
	)
	target_compile_options(CommonLibSSE INTERFACE
		/Zc:preprocessor
		/wd4005 /wd4061 /wd4068 /wd4200 /wd4201 /wd4265 /wd4266 /wd4371 /wd4514 /wd4582 /wd4583 /wd4623
		/wd4625 /wd4626 /wd4702 /wd4710 /wd4711 /wd4820 /wd4996 /wd5026 /wd5027 /wd5045 /wd5053 /wd5204 /wd5220
	)
	target_link_libraries(CommonLibSSE INTERFACE
		"${COMMONLIB_BUNDLE}/lib/commonlib-shared.lib" "${COMMONLIB_BUNDLE}/lib/openvr_api.lib"
		spdlog::spdlog Microsoft::DirectXTK
		advapi32 bcrypt d3d11 d3dcompiler dbghelp dxgi ole32 shell32 user32 version ws2_32
	)
	include("${COMMONLIB_BUNDLE}/lib/cmake/CommonLibSSE/CommonLibSSE.cmake")
else()
	message(STATUS "CommonLib: no compiled copy, building ${COMMONLIB_TAG} from source")
	set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
	set(COMMONLIB_PREBUILT OFF CACHE BOOL "" FORCE)
	# Whole-program objects only link with the exact compiler that made them, so not for a stored copy.
	set(COMMONLIB_ENABLE_IPO OFF CACHE BOOL "" FORCE)
	include(FetchContent)
	FetchContent_Declare(
		CommonLibSSE
		GIT_REPOSITORY https://github.com/alandtse/CommonLibVR.git
		GIT_TAG ${COMMONLIB_TAG}
		GIT_SHALLOW TRUE
		GIT_SUBMODULES_RECURSE TRUE
	)
	FetchContent_MakeAvailable(CommonLibSSE)
	include("${commonlibsse_SOURCE_DIR}/cmake/CommonLibSSE.cmake")
endif()
