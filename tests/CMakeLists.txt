include(GoogleTest)

function(webconfig_test name library)
  add_executable(${name} ${ARGN})
  target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_definitions(${name} PRIVATE WEBCONFIG_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
  target_link_libraries(${name} PRIVATE ${library} GTest::gtest_main)
  gtest_discover_tests(${name})
endfunction()

file(GLOB ENGINE_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/engine/*.cpp)
webconfig_test(engine_tests webconfig_engine ${ENGINE_TESTS})

if(TARGET webconfig_app)
  file(GLOB DAEMON_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/daemon/*.cpp)
  if(DAEMON_TESTS)
    webconfig_test(daemon_tests webconfig_app ${DAEMON_TESTS})
  endif()
endif()
