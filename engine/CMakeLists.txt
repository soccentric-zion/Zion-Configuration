file(GLOB_RECURSE WC_ENGINE_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
add_library(webconfig_engine STATIC ${WC_ENGINE_SOURCES})
target_include_directories(webconfig_engine PUBLIC include)
target_link_libraries(webconfig_engine
  PUBLIC nlohmann_json::nlohmann_json spdlog::spdlog PkgConfig::SQLITE
  PRIVATE PkgConfig::YAMLCPP PkgConfig::ARGON2 OpenSSL::Crypto)

# Device identity checked against firmware bundles.
set(WEBCONFIG_PLATFORM "zion" CACHE STRING "Platform an update bundle must target")
set(WEBCONFIG_VARIANT "" CACHE STRING "Optional variant an update bundle must target")
target_compile_definitions(webconfig_engine PRIVATE WEBCONFIG_PLATFORM="${WEBCONFIG_PLATFORM}")
if(WEBCONFIG_VARIANT)
    target_compile_definitions(webconfig_engine PRIVATE WEBCONFIG_VARIANT="${WEBCONFIG_VARIANT}")
endif()
