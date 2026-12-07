# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: LGPL-3.0-or-later

# Embeds cmake/windows/s7.manifest (UTF-8 active code page, asInvoker) in every
# executable defined in this source tree, tests included, so that every S7
# program reads its arguments and narrow paths as UTF-8 on Windows (GitHub
# issue #29). Vendored code under external/ and fetched dependencies keep
# their own settings. Call once, after every add_subdirectory().

set(S7_WINDOWS_MANIFEST "${CMAKE_CURRENT_LIST_DIR}/windows/s7.manifest")

function(s7_collect_executables directory out)
	set(found)
	get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
	foreach(target IN LISTS targets)
		get_target_property(type ${target} TYPE)
		if(type STREQUAL "EXECUTABLE")
			list(APPEND found ${target})
		endif()
	endforeach()
	get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
	foreach(child IN LISTS children)
		cmake_path(IS_PREFIX PROJECT_SOURCE_DIR "${child}" NORMALIZE inside)
		cmake_path(IS_PREFIX S7_EXTERNAL_DIR "${child}" NORMALIZE vendored)
		if(inside AND NOT vendored)
			s7_collect_executables("${child}" nested)
			list(APPEND found ${nested})
		endif()
	endforeach()
	set(${out} ${found} PARENT_SCOPE)
endfunction()

function(s7_embed_windows_manifests)
	if(NOT WIN32)
		return()
	endif()
	set(S7_EXTERNAL_DIR "${PROJECT_SOURCE_DIR}/external")
	if(MSVC)
		# The MSVC linker merges .manifest sources into the manifest it generates.
		set(source "${S7_WINDOWS_MANIFEST}")
	else()
		# MinGW links no manifest of its own: embed it as resource 1, type RT_MANIFEST.
		set(source "${CMAKE_BINARY_DIR}/s7_manifest.rc")
		file(CONFIGURE OUTPUT "${source}" CONTENT "1 24 \"${S7_WINDOWS_MANIFEST}\"\n")
	endif()
	s7_collect_executables("${PROJECT_SOURCE_DIR}" executables)
	foreach(target IN LISTS executables)
		target_sources(${target} PRIVATE "${source}")
	endforeach()
	list(LENGTH executables count)
	message(STATUS "Windows manifest (UTF-8 code page) embedded in ${count} executables")
endfunction()
