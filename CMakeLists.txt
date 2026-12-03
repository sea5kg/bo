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

# enable testing functionality: the tests written in C++ (src/tests)
enable_testing()
add_subdirectory(src/tests)
