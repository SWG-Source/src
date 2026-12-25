cmake_minimum_required(VERSION 2.8)

project(webAPI)

add_library(webAPI
	webAPI.h
	webAPI.cpp
	jsonWebAPI.h
	jsonWebAPI.cpp
	json.hpp
)

target_include_directories(webAPI PUBLIC ${CURL_INCLUDE_DIRS})
target_link_libraries(webAPI ${CURL_LIBRARIES})
