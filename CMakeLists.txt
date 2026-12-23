##################################################################################
#
# bo v0.2.3
#
# ______
# ___  /_______    ____________  _______________
# __  __ \  __ \   __  ___/_  / / /_  __ \  ___/
# _  /_/ / /_/ /   _(__  )_  /_/ /_  / / / /__
# /_.___/\____/    /____/ _\__, / /_/ /_/\___/
#                         /____/
#
# MIT License
#
# Copyright (c) 2025-2026 Evgenii Sopov
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.
#
# Original repository: https://github.com/sea5kg/bo
#
##################################################################################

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
list (APPEND WSJCPP_SOURCES "src/bo/utils/bo_utils.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/utils/bo_yaml.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_socket.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_tls.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_tls_impl.cpp")
# the own crypto of bo ('tls-impl: self-crypto'): on the primitives of Monocypher (vendored, not changed)
list (APPEND WSJCPP_SOURCES "src/bo/crypto/bo_sha256.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/crypto/bo_random.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/crypto/bo_noise.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/crypto/bo_keys.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_self_crypto.cpp")
list (APPEND WSJCPP_SOURCES "src/third_party/monocypher/monocypher.c")
# the warnings of the vendored C code are not ours to fix
set_source_files_properties(src/third_party/monocypher/monocypher.c PROPERTIES COMPILE_OPTIONS "-w")
list (APPEND WSJCPP_SOURCES "src/bo/utils/bo_process.cpp")

list (APPEND WSJCPP_SOURCES "src/bo/client/bo_client_files_cache.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/client/bo_client_database.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_ignore.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/client/bo_client_diff.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/client/bo_client_socket_protocol.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/client/bo_client.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/client/bo_client_config.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_server.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/server/bo_server_config.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/server/bo_server_database.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/server/bo_server_cache_files.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/server/bo_server_processes.cpp")
list (APPEND WSJCPP_SOURCES "src/bo/bo_win_service.cpp")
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
list (APPEND WSJCPP_INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/third_party/monocypher")

include_directories(${WSJCPP_INCLUDE_DIRS})

add_executable (bo ${WSJCPP_SOURCES})

if(WIN32)
    # winsock; LSA (the rights of a service account); the randomness of the system
    # (BCryptGenRandom). LoadLibrary needs no library
    target_link_libraries(bo ${WSJCPP_LIBRARIES} ws2_32 secur32 bcrypt)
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
