file(GLOB_RECURSE WC_ENGINE_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
add_library(webconfig_engine STATIC ${WC_ENGINE_SOURCES})
target_include_directories(webconfig_engine PUBLIC include)
target_link_libraries(webconfig_engine
  PUBLIC nlohmann_json::nlohmann_json spdlog::spdlog PkgConfig::SQLITE
  PRIVATE PkgConfig::YAMLCPP PkgConfig::ARGON2 OpenSSL::Crypto)

