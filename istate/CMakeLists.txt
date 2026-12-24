# Client of the on-device hub (istate). The .proto files are byte-identical
# copies owned by Zion-Instrumentation; see `make check-protos`.
find_package(Protobuf REQUIRED)
pkg_check_modules(GRPCPP REQUIRED IMPORTED_TARGET grpc++)
find_program(WC_PROTOC protoc REQUIRED)
find_program(WC_GRPC_PLUGIN grpc_cpp_plugin REQUIRED)

set(WC_PROTO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/proto)
set(WC_PROTO_OUT ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${WC_PROTO_OUT})
set(WC_PROTO_SRCS)
foreach(p common telemetry faults logmanager istate)
  set(outs ${WC_PROTO_OUT}/${p}.pb.cc ${WC_PROTO_OUT}/${p}.pb.h)
  # lite: no descriptors or reflection, which saves memory at run time.
  set(cmd ${WC_PROTOC} --cpp_out=lite:${WC_PROTO_OUT} -I${WC_PROTO_DIR} ${WC_PROTO_DIR}/${p}.proto)
  if(p STREQUAL istate)
    # Only the hub's own services are used; the spokes' are not generated.
    list(APPEND outs ${WC_PROTO_OUT}/${p}.grpc.pb.cc ${WC_PROTO_OUT}/${p}.grpc.pb.h)
    list(INSERT cmd 1 --grpc_out=${WC_PROTO_OUT} --plugin=protoc-gen-grpc=${WC_GRPC_PLUGIN})
  endif()
  add_custom_command(OUTPUT ${outs} COMMAND ${cmd}
    DEPENDS ${WC_PROTO_DIR}/${p}.proto ${WC_PROTO_DIR}/common.proto VERBATIM)
  list(APPEND WC_PROTO_SRCS ${outs})
endforeach()

add_library(webconfig_istate_proto STATIC ${WC_PROTO_SRCS})
target_include_directories(webconfig_istate_proto SYSTEM PUBLIC ${WC_PROTO_OUT})
target_compile_definitions(webconfig_istate_proto PUBLIC GRPC_USE_PROTO_LITE)
target_compile_options(webconfig_istate_proto PRIVATE -w)
target_link_libraries(webconfig_istate_proto PUBLIC PkgConfig::GRPCPP protobuf::libprotobuf)

add_library(webconfig_istate STATIC src/client.cpp)
target_include_directories(webconfig_istate PUBLIC include)
target_link_libraries(webconfig_istate PUBLIC webconfig_istate_proto)
