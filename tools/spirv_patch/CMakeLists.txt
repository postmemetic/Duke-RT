cmake_minimum_required( VERSION 3.16 )

if( NOT CMAKE_CROSSCOMPILING )
	add_executable( spirv_clear_dontinline
		spirv_clear_dontinline.cpp )
	set_target_properties( spirv_clear_dontinline PROPERTIES
		CXX_STANDARD 17
		CXX_STANDARD_REQUIRED ON )
	set( CROSS_EXPORTS ${CROSS_EXPORTS} spirv_clear_dontinline PARENT_SCOPE )
endif()
