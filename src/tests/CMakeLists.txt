# The tests written in C++: they start 'bo server' (the built binary, or the command from
# BO_TEST_SERVER, for example "wine ./bo.exe") and talk to it over a raw socket. The parts of
# bo that implement the protocol, the sockets and TLS are linked into the test; the
# application under test is a separate process.
# The python test scripts in tests/ are registered in the top level CMakeLists.txt.

set(BO_TEST_BO_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/bo_utils.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/bo_yaml.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/bo_socket.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/bo_tls.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/bo_process.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/md5/md5.cpp"
)

# test_bo_protocol: the conformance test of the protocol (docs/PROTOCOL.md)
add_executable(test_bo_protocol
    bo_test_utils.cpp
    bo_test_protocol.cpp
    test_bo_protocol.cpp
    test_bo_protocol_commands.cpp
    test_bo_protocol_tls.cpp
    ${BO_TEST_BO_SOURCES}
)
target_include_directories(test_bo_protocol PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_compile_definitions(test_bo_protocol PRIVATE
    BO_TEST_BINARY="$<TARGET_FILE:bo>"
    BO_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
)
if(WIN32)
    target_link_libraries(test_bo_protocol ws2_32)
else()
    target_link_libraries(test_bo_protocol pthread ${CMAKE_DL_LIBS})
endif()
# not EXECUTABLE_OUTPUT_PATH of the top level (the root of the repository): the build directory
set_target_properties(test_bo_protocol PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")

add_test(NAME test_bo_protocol COMMAND test_bo_protocol)
set_tests_properties(test_bo_protocol PROPERTIES
    ENVIRONMENT "BO_TEST_CLIENT=$<TARGET_FILE:bo>;BO_TEST_SERVER=$<TARGET_FILE:bo>"
)
