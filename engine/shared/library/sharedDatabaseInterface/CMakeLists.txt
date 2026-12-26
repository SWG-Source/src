cmake_minimum_required(VERSION 2.8)

project(sharedDatabaseInterface)

include_directories(
	${CMAKE_CURRENT_SOURCE_DIR}/include/public
)

add_subdirectory(src)
if(SWG_DATABASE STREQUAL "POSTGRESQL")
    add_subdirectory(src_postgresql)
else()
    add_subdirectory(src_oci)
endif()
