include(GoogleTest)

find_program(NODE_EXECUTABLE NAMES node nodejs REQUIRED)
add_test(NAME frontend
  COMMAND ${NODE_EXECUTABLE} --test ${CMAKE_CURRENT_SOURCE_DIR}/frontend/update_status_test.mjs)

function(webconfig_test name library)
  add_executable(${name} ${ARGN})
  target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_definitions(${name} PRIVATE WEBCONFIG_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
  target_link_libraries(${name} PRIVATE ${library} GTest::gtest_main)
  gtest_discover_tests(${name})
endfunction()

file(GLOB ENGINE_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/engine/*.cpp)
webconfig_test(engine_tests webconfig_engine ${ENGINE_TESTS})

webconfig_test(istate_tests webconfig_istate istate/client_test.cpp)
target_link_libraries(istate_tests PRIVATE webconfig_engine OpenSSL::Crypto)

if(TARGET webconfig_app)
  file(GLOB DAEMON_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/daemon/*.cpp)
  if(DAEMON_TESTS)
    webconfig_test(daemon_tests webconfig_app ${DAEMON_TESTS})
  endif()
endif()

if(TARGET webconfigd)
  add_executable(fake_istate_server fake_istate_server.cpp)
  target_compile_definitions(fake_istate_server PRIVATE WEBCONFIG_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
  target_link_libraries(fake_istate_server PRIVATE webconfig_engine webconfig_istate)
  add_test(NAME transport
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/transport_test.sh $<TARGET_FILE:webconfigd> ${PROJECT_SOURCE_DIR}
      $<TARGET_FILE:fake_istate_server>)

  enable_language(C)
  add_library(slow_disk MODULE slow_disk.c)
  target_link_libraries(slow_disk PRIVATE ${CMAKE_DL_LIBS})
  # Without the sanitizers: it is loaded before their runtime.
  set_target_properties(slow_disk PROPERTIES COMPILE_OPTIONS "" LINK_OPTIONS "")
  add_test(NAME slow_disk
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/slow_disk_test.sh $<TARGET_FILE:webconfigd> ${PROJECT_SOURCE_DIR}
      $<TARGET_FILE:fake_istate_server> $<TARGET_FILE:slow_disk>)
endif()
