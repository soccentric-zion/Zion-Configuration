file(READ ${PROJECT_SOURCE_DIR}/board-manifests/zion.json ZION_MANIFEST)
file(READ ${PROJECT_SOURCE_DIR}/board-manifests/generic.yaml GENERIC_MANIFEST)
configure_file(manifests.h.in ${CMAKE_CURRENT_BINARY_DIR}/manifests.h @ONLY)

pkg_check_modules(SYSTEMD REQUIRED IMPORTED_TARGET libsystemd)

# Everything except the Drogon transport, so tests can drive it directly.
add_library(webconfig_app STATIC
  src/app.cpp src/backends.cpp src/jobs.cpp src/settings.cpp src/setup_code.cpp src/upload.cpp src/tls.cpp
  src/api/common.cpp src/api/system.cpp src/api/network.cpp src/api/settings.cpp src/api/services.cpp
  src/api/security.cpp src/api/updates.cpp src/api/io.cpp src/api/misc.cpp src/api/hq.cpp)
target_include_directories(webconfig_app
  PUBLIC src
  PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(webconfig_app PUBLIC webconfig_engine webconfig_istate PkgConfig::SYSTEMD OpenSSL::SSL OpenSSL::Crypto)

# The clock of a board without an RTC battery cannot be right if it is earlier
# than this. CMake honours SOURCE_DATE_EPOCH here, so builds stay reproducible.
string(TIMESTAMP WEBCONFIG_BUILD_EPOCH "%s" UTC)
set_source_files_properties(src/tls.cpp PROPERTIES
  COMPILE_DEFINITIONS WEBCONFIG_BUILD_EPOCH=${WEBCONFIG_BUILD_EPOCH})

add_executable(webconfigd src/main.cpp src/server.cpp)
target_compile_definitions(webconfigd PRIVATE WEBCONFIG_VERSION="${PROJECT_VERSION}")
target_compile_definitions(webconfig_app PRIVATE WEBCONFIG_VERSION="${PROJECT_VERSION}")
target_link_libraries(webconfigd PRIVATE webconfig_app Drogon::Drogon)
install(TARGETS webconfigd RUNTIME DESTINATION bin)
