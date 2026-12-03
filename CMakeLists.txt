cmake_minimum_required(VERSION 3.18)

project(bo)

include(${CMAKE_CURRENT_SOURCE_DIR}/src.wsjcpp/CMakeLists.txt)

#### BEGIN_WSJCPP_APPEND
#### END_WSJCPP_APPEND

set(CMAKE_CXX_STANDARD 17)
set(EXECUTABLE_OUTPUT_PATH ${bo_SOURCE_DIR})
# set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_SOURCE_DIR}/cmake/Modules/")

# Sources

# include header dirs
list (APPEND WSJCPP_INCLUDE_DIRS "src")
list (APPEND WSJCPP_INCLUDE_DIRS "src/include")
list (APPEND WSJCPP_INCLUDE_DIRS "src/third_party")

list (APPEND WSJCPP_SOURCES "src/third_party/md5/md5.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_utils.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_yaml.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_socket.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_tls.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_process.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_config.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_files_cache.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_client_socket_protocol.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_client.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_server.cpp")
list (APPEND WSJCPP_SOURCES "src/main.cpp")

add_subdirectory(src/third_party/sqlite3)
# https://www.sqlite.org/threadsafe.html
# target_compile_definitions(sqlite3-static
#   PRIVATE
#     SQLITE_THREADSAFE=0
# )
list (APPEND WSJCPP_LIBRARIES sqlite3-static)
list (APPEND WSJCPP_INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/third_party/sqlite3/src")
list (APPEND WSJCPP_INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/third_party")

include_directories(${WSJCPP_INCLUDE_DIRS})

add_executable (bo ${WSJCPP_SOURCES})

if(WIN32)
    target_link_libraries(bo ${WSJCPP_LIBRARIES} ws2_32)  # winsock; LoadLibrary needs no library
else()
    target_link_libraries(bo ${WSJCPP_LIBRARIES} pthread ${CMAKE_DL_LIBS})
endif()

install(
    TARGETS
        bo
    RUNTIME DESTINATION
        ${CMAKE_INSTALL_PREFIX}/bin
)

# enable testing functionality: the tests written in C++ (src/tests) and the python ones
enable_testing()
add_subdirectory(src/tests)

# tests: the python test scripts in tests/ (they need python3 with the module 'yaml');
# the end-to-end ones are run against the built binary (BO_TEST_CLIENT / BO_TEST_SERVER).
# For a cross build (e.g. mingw) the binary can not be run here: run the tests yourself,
# e.g. BO_TEST_SERVER="wine ./bo.exe" tmp/release/tests/test_bo_protocol
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND AND NOT CMAKE_CROSSCOMPILING)
    execute_process(
        COMMAND ${Python3_EXECUTABLE} -c "import yaml"
        RESULT_VARIABLE BO_PYYAML_FOUND
        OUTPUT_QUIET ERROR_QUIET
    )
    if(BO_PYYAML_FOUND EQUAL 0)
        foreach(BO_TEST test_bo_sync test_bo_remote test_bo_tls)
            add_test(NAME ${BO_TEST} COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/${BO_TEST}.py)
        endforeach()
        set_tests_properties(test_bo_sync test_bo_remote test_bo_tls PROPERTIES
            ENVIRONMENT "BO_TEST_CLIENT=$<TARGET_FILE:bo>;BO_TEST_SERVER=$<TARGET_FILE:bo>")
    else()
        message(STATUS "python module 'yaml' is not installed: the tests are not registered in ctest")
    endif()
elseif(NOT Python3_FOUND)
    message(STATUS "python3 is not found: the tests are not registered in ctest")
endif()
