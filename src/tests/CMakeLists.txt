# The tests of bo, written in C++: they start 'bo server' (the built binary, or the command
# from BO_TEST_SERVER, for example "wine ./bo.exe") as a subprocess and run the client or
# a raw socket against it. The parts of bo that implement the protocol, the sockets and TLS
# are linked into the tests; the applications under test are separate processes.
#
#   test_bo_protocol   the conformance test of the protocol (docs/PROTOCOL.md), a raw socket
#   test_bo_sync       the end-to-end test of 'bo sync': the file trees have to match
#   test_bo_remote     remote commands, error handling and the CLI
#   test_bo_tls        TLS, the fingerprint pinning, the trust question, mutual authentication
#   test_bo_server     the settings of the server: bo-server.yml, 'bo server init', --config-dir
#   test_bo_self_crypto  the own crypto of bo (SHA-256, HMAC, HKDF, X25519, the Noise handshake):
#                       a unit test without the server

# The own crypto of bo ('tls-impl: self-crypto'): behind Socket::startTls, so every test that
# links the socket links it too; test_bo_self_crypto tests it as a whole
set(BO_TEST_CRYPTO_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/crypto/bo_sha256.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/crypto/bo_random.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/crypto/bo_noise.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/crypto/bo_keys.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/monocypher/monocypher.c"
)

set(BO_TEST_BO_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/utils/bo_utils.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/utils/bo_yaml.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/bo_socket.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/bo_tls.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/bo_tls_impl.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/bo_self_crypto.cpp"
    ${BO_TEST_CRYPTO_SOURCES}
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/utils/bo_process.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/bo_ignore.cpp" # listFilesRecursive needs it
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/server/bo_server_processes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/md5/md5.cpp"
)

# the helpers of the tests: the checks, the files, the server and the client as subprocesses,
# a TCP proxy, a raw client of the protocol and the cache snapshots
set(BO_TEST_HELPERS bo_test_utils.cpp bo_test_protocol.cpp)

add_executable(test_bo_protocol
    test_bo_protocol.cpp
    test_bo_protocol_commands.cpp
    test_bo_protocol_tls.cpp
    ${BO_TEST_HELPERS}
    ${BO_TEST_BO_SOURCES}
)
add_executable(test_bo_sync test_bo_sync.cpp ${BO_TEST_HELPERS} ${BO_TEST_BO_SOURCES})
# The cache of the files of the server and the cache of the client are SQLite databases: the
# tests of them work with the bases through the classes themselves — both are on the wrapper
# of sea5kg (bo_server_database, bo_client_database)
set(BO_TEST_WRAPPER "${CMAKE_CURRENT_SOURCE_DIR}/../../src.wsjcpp/sea5kg_sqlite3_wrapper/sea5kg_sqlite3_wrapper.cpp")
set(BO_TEST_CACHE_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/server/bo_server_cache_files.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/server/bo_server_database.cpp"
    ${BO_TEST_WRAPPER}
)
add_executable(test_bo_remote test_bo_remote.cpp ${BO_TEST_HELPERS} ${BO_TEST_BO_SOURCES} ${BO_TEST_CACHE_SOURCES}
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/client/bo_client_files_cache.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/client/bo_client_database.cpp"
)
add_executable(test_bo_tls test_bo_tls.cpp ${BO_TEST_HELPERS} ${BO_TEST_BO_SOURCES})
# the test of the settings uses the configuration of the server itself and its cache of the
# files (that one is an SQLite database)
add_executable(test_bo_server test_bo_server.cpp "${CMAKE_CURRENT_SOURCE_DIR}/../bo/server/bo_server_config.cpp"
    ${BO_TEST_HELPERS} ${BO_TEST_BO_SOURCES} ${BO_TEST_CACHE_SOURCES}
)

foreach(BO_TEST_TARGET test_bo_protocol test_bo_sync test_bo_remote test_bo_tls test_bo_server)
    target_include_directories(${BO_TEST_TARGET} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
    target_compile_definitions(${BO_TEST_TARGET} PRIVATE
        BO_TEST_BINARY="$<TARGET_FILE:bo>"
        BO_TEST_BINARY_DIR="${CMAKE_BINARY_DIR}"
    )
    if(WIN32)
        target_link_libraries(${BO_TEST_TARGET} ws2_32)
    else()
        target_link_libraries(${BO_TEST_TARGET} pthread ${CMAKE_DL_LIBS})
    endif()
    # not EXECUTABLE_OUTPUT_PATH of the top level (the root of the repository): the build directory
    set_target_properties(${BO_TEST_TARGET} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")

    add_test(NAME ${BO_TEST_TARGET} COMMAND ${BO_TEST_TARGET})
    set_tests_properties(${BO_TEST_TARGET} PROPERTIES
        ENVIRONMENT "BO_TEST_CLIENT=$<TARGET_FILE:bo>;BO_TEST_SERVER=$<TARGET_FILE:bo>"
    )
endforeach()

# The own crypto of bo ('tls-impl: self-crypto'): SHA-256, HMAC, HKDF, the randomness, X25519,
# the Noise handshake and the files of the keys — on the vectors of the RFCs and of the Noise
# protocol. A fast test without the server: only the crypto, the utils of bo (the files of the
# keys need them) and Monocypher are linked into it
add_executable(test_bo_self_crypto test_bo_self_crypto.cpp
    ${BO_TEST_CRYPTO_SOURCES}
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/utils/bo_utils.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../bo/bo_ignore.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/md5/md5.cpp"
)
target_include_directories(test_bo_self_crypto PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/.." "${PROJECT_SOURCE_DIR}/src/third_party"
)
if(WIN32)
    target_link_libraries(test_bo_self_crypto bcrypt)
endif()
set_target_properties(test_bo_self_crypto PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
add_test(NAME test_bo_self_crypto COMMAND test_bo_self_crypto)

# the base of the cache of the files
foreach(BO_TEST_TARGET test_bo_server test_bo_remote)
    target_include_directories(${BO_TEST_TARGET} PRIVATE "${PROJECT_SOURCE_DIR}/src/third_party/sqlite3/src")
    target_link_libraries(${BO_TEST_TARGET} sqlite3-static ${CMAKE_DL_LIBS})
endforeach()
