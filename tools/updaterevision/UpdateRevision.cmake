#!/usr/bin/cmake -P

# UpdateRevision.cmake
#
# Public domain. This program uses git commands command to get
# various bits of repository status for a particular directory
# and writes it into a header file so that it can be used for a
# project's versioning.

# Boilerplate to return a variable from a function.
macro(ret_var VAR)
	set(${VAR} "${${VAR}}" PARENT_SCOPE)
endmacro()

# Populate variables "Hash", "Tag", and "Timestamp" with relevant information
# from source repository.  If anything goes wrong return something in "Error."
function(query_repo_info)
	if(DEFINED ENV{GIT_DESCRIBE})
		set(Tag "$ENV{GIT_DESCRIBE}")
	else()
		execute_process(
			COMMAND git describe --tags --dirty=-m
			RESULT_VARIABLE Error
			OUTPUT_VARIABLE Tag
			ERROR_QUIET
			OUTPUT_STRIP_TRAILING_WHITESPACE
		)
		if(NOT "${Error}" STREQUAL "0")
			ret_var(Error)
			return()
		endif()
	endif()

	execute_process(
		COMMAND git log -1 "--format=%ai;%H"
		RESULT_VARIABLE Error
		OUTPUT_VARIABLE CommitInfo
		ERROR_QUIET
		OUTPUT_STRIP_TRAILING_WHITESPACE
	)
	if(NOT "${Error}" STREQUAL "0")
		ret_var(Error)
		return()
	endif()

	list(GET CommitInfo 0 Timestamp)
	list(GET CommitInfo 1 Hash)

	ret_var(Tag)
	ret_var(Timestamp)
	ret_var(Hash)
endfunction()

function(main)
	if(NOT CMAKE_ARGC EQUAL 4) # cmake -P UpdateRevision.cmake <OutputFile>
		message("Usage: ${CMAKE_ARGV2} <path to gitinfo.h>")
		return()
	endif()
	set(OutputFile "${CMAKE_ARGV3}")

	get_filename_component(ScriptDir "${CMAKE_SCRIPT_MODE_FILE}" DIRECTORY)

	query_repo_info()
	if(NOT Hash)
		message("Failed to get commit info: ${Error}")
		set(Hash "0")
		set(Tag "<unknown version>")
		set(Timestamp "")
	endif()

	# Adding a release tag or changing GIT_DESCRIBE can change the version
	# without moving HEAD. configure_file writes only when the contents change.
	configure_file("${ScriptDir}/gitinfo.h.in" "${OutputFile}")
	message("${OutputFile} version: ${Tag}.")
endfunction()

main()
